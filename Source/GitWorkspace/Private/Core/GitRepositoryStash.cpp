// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#include "GitRepository.h"
#include "GitParse.h"

#include "HAL/FileManager.h"
#include "Misc/Paths.h"

namespace GitCore
{
	namespace
	{
		bool IsStashSelector(const FString& Selector)
		{
			return Selector.StartsWith(TEXT("stash@{")) && Selector.EndsWith(TEXT("}"));
		}

		FString StashMessage(const FString& Message)
		{
			return Message.IsEmpty() ? FString(TEXT("Stashed in Unreal Editor")) : Message;
		}

		/** All zeros: status's object id for a file the index deletes. */
		bool IsNullOid(const FString& Oid)
		{
			if (Oid.IsEmpty())
			{
				return false;
			}
			for (const TCHAR Char : Oid)
			{
				if (Char != TEXT('0'))
				{
					return false;
				}
			}
			return true;
		}

		/** Lines for `-z --stdin`, `-z --index-info` or `--pathspec-file-nul`. */
		TArray<uint8> NulTerminated(const TArray<FString>& Lines)
		{
			TArray<uint8> Bytes;
			for (const FString& Line : Lines)
			{
				AppendUtf8(Bytes, Line);
				Bytes.Add(0);
			}
			return Bytes;
		}
	}

	bool FGitRepository::ReadStashes(TArray<FStashEntry>& Out, FString& OutError) const
	{
		Out.Reset();
		const FProcessResult Result = Run(ECallKind::LocalScan, {TEXT("stash"), TEXT("list"), TEXT("-z"), TEXT("--format=%gd%x00%H%x00%gs")});
		TArray<FString> Fields;
		if (!Result.Succeeded() || !SplitNulRecords(Result.Stdout, Fields) || Fields.Num() % 3 != 0)
		{
			OutError = Result.Succeeded() ? TEXT("The stash list was incomplete.") : DescribeFailure(Result, TEXT("Listing stashes"));
			return false;
		}
		for (int32 Index = 0; Index < Fields.Num(); Index += 3)
		{
			FStashEntry Entry;
			Entry.Selector = Fields[Index];
			Entry.Oid = Fields[Index + 1];
			Entry.Message = Fields[Index + 2];
			if (!IsStashSelector(Entry.Selector) || !IsObjectId(Entry.Oid))
			{
				OutError = TEXT("The stash list contained an invalid entry.");
				Out.Reset();
				return false;
			}
			Out.Add(MoveTemp(Entry));
		}
		return true;
	}

	bool FGitRepository::ReadStashPaths(const FString& Selector, TArray<FString>& Out, FString& OutError) const
	{
		if (!IsStashSelector(Selector))
		{
			OutError = TEXT("Select a stash.");
			return false;
		}
		const FProcessResult Result = Run(ECallKind::LocalScan, {TEXT("stash"), TEXT("show"), TEXT("--include-untracked"), TEXT("--name-only"), TEXT("--no-renames"), TEXT("-z"), Selector});
		if (!Result.Succeeded() || !SplitNulRecords(Result.Stdout, Out))
		{
			OutError = Result.Succeeded() ? TEXT("The stash's file list was incomplete.") : DescribeFailure(Result, TEXT("Reading the stash"));
			return false;
		}
		Out.RemoveAll([](const FString& Path) { return Path.IsEmpty(); });
		return true;
	}

	FOpResult FGitRepository::StashPush(const FString& Message, bool bIncludeUntracked) const
	{
		TArray<FString> Args = {TEXT("stash"), TEXT("push")};
		if (bIncludeUntracked)
		{
			Args.Add(TEXT("--include-untracked"));
		}
		Args.Append({TEXT("-m"), StashMessage(Message)});
		FGitCall Call;
		// Putting files back to HEAD can need LFS downloads, so this has no timeout.
		Call.Kind = ECallKind::Integrate;
		// A global --literal-pathspecs stops `stash push --include-untracked` from removing the new files it stashed.
		Call.bLiteralPathspecs = false;
		Call.Args = MoveTemp(Args);
		const FProcessResult Result = Run(Call);
		if (!Result.Succeeded())
		{
			return FOpResult::Failure(DescribeFailure(Result, TEXT("Stashing")), Result.ErrorText());
		}
		if (Result.StdoutText().Contains(TEXT("No local changes to save")))
		{
			return FOpResult::Failure(TEXT("There are no changes to stash."));
		}
		return FOpResult::Success();
	}

	FOpResult FGitRepository::StashFiles(const TArray<FString>& Paths, const FString& Message) const
	{
		// The stash is made as `git stash` makes one (a commit of the index's versions, one of the working versions on top,
		// and one of the new files), from a temporary index that starts at HEAD and takes only these files.
		FStatusSnapshot Status;
		FString Error;
		if (!ReadStatus(Status, Error, true))
		{
			return FOpResult::Failure(Error);
		}
		if (Status.HasConflicts() || Status.bOperationInProgress)
		{
			return FOpResult::Failure(TEXT("Finish the merge or rebase in progress (or resolve its conflicts) before stashing."));
		}
		TArray<FString> IndexInfo;
		TArray<FString> IndexRemoves;
		TArray<FString> Tracked;
		TArray<FString> NewFiles;
		for (const FStatusEntry& Entry : Status.Entries)
		{
			if (!Paths.ContainsByPredicate([&Entry](const FString& Path) { return Path.Equals(Entry.Path, ESearchCase::CaseSensitive); }))
			{
				continue;
			}
			if (Entry.bSubmodule)
			{
				return FOpResult::Failure(FString::Printf(TEXT("%s is a submodule, which cannot be stashed. Leave it out."), *Entry.Path));
			}
			if (Entry.bUntracked)
			{
				NewFiles.Add(Entry.Path);
				continue;
			}
			Tracked.Add(Entry.Path);
			if (IsNullOid(Entry.IndexOid))
			{
				IndexRemoves.Add(Entry.Path);
			}
			else
			{
				IndexInfo.Add(FString::Printf(TEXT("%s %s 0\t%s"), *Entry.IndexMode, *Entry.IndexOid, *Entry.Path));
			}
			// Without its old name, a rename's deletion would stay staged.
			if (Entry.Index == TEXT('R') && !Entry.OriginalPath.IsEmpty())
			{
				Tracked.Add(Entry.OriginalPath);
				IndexRemoves.Add(Entry.OriginalPath);
			}
		}
		if (Tracked.IsEmpty() && NewFiles.IsEmpty())
		{
			return FOpResult::Failure(TEXT("The selected files have no changes to stash."));
		}
		const FProcessResult HeadLog = Run(ECallKind::LocalQuick, {TEXT("log"), TEXT("-1"), TEXT("--no-show-signature"), TEXT("--format=%H%n%h %s")});
		FString Head;
		FString HeadLine;
		const bool bHead = HeadLog.Succeeded() && HeadLog.StdoutText().TrimEnd().Split(TEXT("\n"), &Head, &HeadLine);
		Head.TrimStartAndEndInline();
		HeadLine.TrimStartAndEndInline();
		if (!bHead || !IsObjectId(Head))
		{
			return FOpResult::Failure(TEXT("Stashing needs a commit to start from. Commit first."), HeadLog.ErrorText());
		}
		// The names Git gives a stash's commits, such as "index on main: 1a2b3c4 Subject".
		const FString On = Status.Branch.IsEmpty() ? FString(TEXT("(no branch)")) : Status.Branch;
		const FString Base = On + TEXT(": ") + HeadLine;
		const FString Subject = TEXT("On ") + On + TEXT(": ") + StashMessage(Message);

		FScopedTempDirectory Scratch(TEXT("stash"));
		const FString IndexFile = Scratch.Path / TEXT("index");
		FProcessResult Result;
		auto Git = [this, &Result](ECallKind Kind, TArray<FString> Args, const FString& Index, const TArray<FString>& Lines = TArray<FString>())
		{
			FGitCall Call;
			Call.Kind = Kind;
			Call.Args = MoveTemp(Args);
			Call.Stdin = NulTerminated(Lines);
			if (!Index.IsEmpty())
			{
				Call.Environment.Add(TEXT("GIT_INDEX_FILE"), Index);
			}
			Result = Run(Call);
			return Result.Succeeded();
		};
		auto WriteTree = [&Git, &Result](const FString& Index, FString& OutTree)
		{
			OutTree = Git(ECallKind::LocalMutate, {TEXT("write-tree")}, Index) ? Result.StdoutText().TrimStartAndEnd() : FString();
			return IsObjectId(OutTree);
		};
		// As git stash does, the commits are by "git stash" when no name or email is set up, and never signed.
		TMap<FString, FString> Identity;
		auto CommitTree = [this, &Result, &Identity](const FString& Tree, const TArray<FString>& Parents, const FString& Text, FString& OutCommit)
		{
			for (int32 Attempt = 0; Attempt < 2; ++Attempt)
			{
				FGitCall Call;
				Call.Kind = ECallKind::LocalMutate;
				Call.Args = {TEXT("commit-tree"), TEXT("--no-gpg-sign"), Tree, TEXT("-m"), Text};
				for (const FString& Parent : Parents)
				{
					Call.Args.Append({TEXT("-p"), Parent});
				}
				Call.Environment = Identity;
				Result = Run(Call);
				OutCommit = Result.Succeeded() ? Result.StdoutText().TrimStartAndEnd() : FString();
				if (IsObjectId(OutCommit) || !Identity.IsEmpty())
				{
					break;
				}
				Identity = {{TEXT("GIT_AUTHOR_NAME"), TEXT("git stash")}, {TEXT("GIT_AUTHOR_EMAIL"), TEXT("git@stash")},
					{TEXT("GIT_COMMITTER_NAME"), TEXT("git stash")}, {TEXT("GIT_COMMITTER_EMAIL"), TEXT("git@stash")}};
			}
			return IsObjectId(OutCommit);
		};
		auto Failed = [&Result]() { return FOpResult::Failure(FGitRepository::DescribeFailure(Result, TEXT("Stashing")), Result.ErrorText()); };

		// The index's version of each file, or that the index deletes it.
		FString IndexTree;
		FString IndexCommit;
		if (!Git(ECallKind::LocalMutate, {TEXT("read-tree"), Head}, IndexFile)
			|| (!IndexInfo.IsEmpty() && !Git(ECallKind::LocalMutate, {TEXT("update-index"), TEXT("-z"), TEXT("--index-info")}, IndexFile, IndexInfo))
			|| (!IndexRemoves.IsEmpty() && !Git(ECallKind::LocalMutate, {TEXT("update-index"), TEXT("--force-remove"), TEXT("-z"), TEXT("--stdin")}, IndexFile, IndexRemoves))
			|| !WriteTree(IndexFile, IndexTree) || !CommitTree(IndexTree, {Head}, TEXT("index on ") + Base, IndexCommit))
		{
			return Failed();
		}
		// Then the working versions, through the filters `git add` uses (Git LFS keeps a pointer), and the new files.
		FString WorkTree;
		if ((!Tracked.IsEmpty() && !Git(ECallKind::Integrate, {TEXT("update-index"), TEXT("--add"), TEXT("--remove"), TEXT("-z"), TEXT("--stdin")}, IndexFile, Tracked))
			|| !WriteTree(IndexFile, WorkTree))
		{
			return Failed();
		}
		TArray<FString> Parents = {Head, IndexCommit};
		if (!NewFiles.IsEmpty())
		{
			const FString NewIndexFile = Scratch.Path / TEXT("untracked");
			FString NewTree;
			FString NewCommit;
			if (!Git(ECallKind::Integrate, {TEXT("update-index"), TEXT("--add"), TEXT("-z"), TEXT("--stdin")}, NewIndexFile, NewFiles)
				|| !WriteTree(NewIndexFile, NewTree) || !CommitTree(NewTree, {}, TEXT("untracked files on ") + Base, NewCommit))
			{
				return Failed();
			}
			Parents.Add(NewCommit);
		}
		FString StashCommit;
		if (!CommitTree(WorkTree, Parents, Subject, StashCommit) || !Git(ECallKind::LocalMutate, {TEXT("stash"), TEXT("store"), TEXT("-m"), Subject, StashCommit}, FString()))
		{
			return Failed();
		}

		// The stash holds the changes now: their files go back as they are at HEAD, and the new ones go.
		const FString BothPlaces = TEXT("The changes were stashed, but not all of their files could be put back as they were at the last commit, so some changes are in both places. Discard them, or delete the stash.");
		if (!Tracked.IsEmpty() && !Git(ECallKind::Integrate,
			{TEXT("restore"), TEXT("--source=") + Head, TEXT("--staged"), TEXT("--worktree"), TEXT("--pathspec-from-file=-"), TEXT("--pathspec-file-nul")}, FString(), Tracked))
		{
			return FOpResult::Failure(BothPlaces, Result.ErrorText());
		}
		TArray<FString> Kept;
		for (const FString& Path : NewFiles)
		{
			const FString File = ToAbsolute(Path);
			if (!IFileManager::Get().Delete(*File, false, true, true))
			{
				Kept.Add(Path);
				continue;
			}
			// Folders the new files leave empty go too, as with `git stash push -u`.
			FString Folder = FPaths::GetPath(File);
			while (Folder.Len() > Root.Len() && IFileManager::Get().DeleteDirectory(*Folder, false, false))
			{
				Folder = FPaths::GetPath(Folder);
			}
		}
		if (!Kept.IsEmpty())
		{
			return FOpResult::Failure(BothPlaces, TEXT("Not deleted: ") + FString::Join(Kept, TEXT(", ")));
		}
		return FOpResult::Success();
	}

	FOpResult FGitRepository::StashApply(const FString& Selector, bool bRestoreIndex, bool bDrop) const
	{
		if (!IsStashSelector(Selector))
		{
			return FOpResult::Failure(TEXT("Select a stash."));
		}
		// Git brings back what was staged by unstaging everything first, and when another file is staged it then fails
		// and leaves that file unstaged. So what is staged is set aside meanwhile, and staged again after.
		FString StagedTree;
		TArray<FString> Staged;
		if (bRestoreIndex)
		{
			const FProcessResult Tree = Run(ECallKind::LocalMutate, {TEXT("write-tree")});
			const FProcessResult Names = Run(ECallKind::LocalScan, {TEXT("diff"), TEXT("--cached"), TEXT("--name-only"), TEXT("--no-renames"), TEXT("-z"), TEXT("HEAD")});
			StagedTree = Tree.StdoutText().TrimStartAndEnd();
			// Neither works mid-merge or before the first commit, where the stash then fails or applies as before.
			if (Tree.Succeeded() && IsObjectId(StagedTree) && Names.Succeeded() && SplitNulRecords(Names.Stdout, Staged))
			{
				Staged.RemoveAll([](const FString& Path) { return Path.IsEmpty(); });
			}
			else
			{
				Staged.Reset();
			}
			if (!Staged.IsEmpty())
			{
				const FProcessResult Reset = Run(ECallKind::LocalMutate, {TEXT("reset"), TEXT("-q")});
				if (!Reset.Succeeded())
				{
					return FOpResult::Failure(DescribeFailure(Reset, TEXT("Applying the stash")), Reset.ErrorText());
				}
			}
		}
		TArray<FString> Args = {TEXT("stash"), bDrop ? TEXT("pop") : TEXT("apply")};
		if (bRestoreIndex)
		{
			Args.Add(TEXT("--index"));
		}
		Args.Add(Selector);
		FGitCall Call;
		Call.Kind = ECallKind::Integrate;
		Call.bLiteralPathspecs = false;
		Call.Args = MoveTemp(Args);
		const FProcessResult Result = Run(Call);
		FOpResult Outcome = FOpResult::Success();
		if (!Result.Succeeded())
		{
			const FString Output = Result.StdoutText() + Result.ErrorText();
			if (Output.Contains(TEXT("CONFLICT")) || Output.Contains(TEXT("conflict")))
			{
				Outcome = FOpResult::Failure(TEXT("The stash conflicts with your current files. It was kept; resolve the conflicts or revert them."), Output);
			}
			else if (Output.Contains(TEXT("would be overwritten")) || Output.Contains(TEXT("already exists")))
			{
				Outcome = FOpResult::Failure(TEXT("Applying the stash would overwrite local changes. Commit, stash or revert those files first; the stash was kept."), Output);
			}
			else
			{
				Outcome = FOpResult::Failure(DescribeFailure(Result, TEXT("Applying the stash")), Output);
			}
		}
		if (!Staged.IsEmpty())
		{
			FGitCall Restage;
			Restage.Kind = ECallKind::LocalMutate;
			Restage.Args = {TEXT("restore"), TEXT("--source=") + StagedTree, TEXT("--staged"), TEXT("--pathspec-from-file=-"), TEXT("--pathspec-file-nul")};
			Restage.Stdin = NulTerminated(Staged);
			const FProcessResult Restaged = Run(Restage);
			if (!Restaged.Succeeded())
			{
				const FString Unstaged = FString::Printf(TEXT("These files you had staged are no longer staged: %s. Stage them again."), *FString::Join(Staged, TEXT(", ")));
				Outcome = Outcome.bOk ? FOpResult::Failure(TEXT("The stash was applied. ") + Unstaged, Restaged.ErrorText())
					: FOpResult::Failure(Outcome.Message + TEXT(" ") + Unstaged, Outcome.Details + TEXT("\n") + Restaged.ErrorText());
			}
		}
		return Outcome;
	}

	FOpResult FGitRepository::StashDrop(const FString& Selector) const
	{
		if (!IsStashSelector(Selector))
		{
			return FOpResult::Failure(TEXT("Select a stash."));
		}
		const FProcessResult Result = Run(ECallKind::LocalMutate, {TEXT("stash"), TEXT("drop"), Selector});
		return Result.Succeeded() ? FOpResult::Success() : FOpResult::Failure(DescribeFailure(Result, TEXT("Deleting the stash")), Result.ErrorText());
	}
}
