// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#pragma once

#include "GitPatch.h"
#include "GitTypes.h"
#include "Process/GitProcess.h"

namespace GitCore
{
	/** Decides timeouts and whether credential prompts may appear. */
	enum class ECallKind : uint8
	{
		/** Quick local reads such as rev-parse or config. */
		LocalQuick,
		/** Local reads that scale with repository size (status, ls-files, log, diff). */
		LocalScan,
		/** Local index/worktree changes (add, restore, update-ref). */
		LocalMutate,
		/** Commands that run user hooks (commit), which may be silent for a long time. */
		Hooked,
		/** Fetch or lock checks started by the editor in the background: never prompts. */
		BackgroundNetwork,
		/** Network work the user asked for (fetch, push, lock): may show a credential window. */
		UserNetwork,
		/** Commands that rewrite the worktree from the network or history (merge, rebase, LFS fetch). */
		Integrate,
		/** Exporting one file revision (may download an LFS object). */
		Blob
	};

	/** How Integrate brings in pulled commits. */
	enum class EIntegrate : uint8
	{
		/** No local commits: move to the pulled commit. */
		FastForward,
		/** Replay local commits on top of the pulled ones. */
		Rebase,
		/** Join both histories with a merge commit. */
		Merge
	};

	struct FGitCall
	{
		ECallKind Kind = ECallKind::LocalScan;
		TArray<FString> Args;
		TArray<uint8> Stdin;
		/** Lets git refresh the index stat cache (used by the serialized status refresh). */
		bool bOptionalLocks = false;
		/** Treats pathspecs literally. Git LFS commands must turn this off: they match internally with wildcards. */
		bool bLiteralPathspecs = true;
		FCancelTokenPtr Cancel;
		TFunction<bool(const uint8* Data, int32 Size)> StdoutSink;
		/** Environment variables for this call only, set over the usual ones. */
		TMap<FString, FString> Environment;
	};

	/** Outcome of a repository operation with a short user-facing message and raw details for the log. */
	struct FOpResult
	{
		bool bOk = false;
		/** The request never got to the server, which could not be reached (ssh could not connect, say), so it can go again. */
		bool bUnreached = false;
		FString Message;
		FString Details;

		static FOpResult Success(FString InMessage = FString())
		{
			FOpResult Result;
			Result.bOk = true;
			Result.Message = MoveTemp(InMessage);
			return Result;
		}
		static FOpResult Failure(FString InMessage, FString InDetails = FString())
		{
			FOpResult Result;
			Result.Message = MoveTemp(InMessage);
			Result.Details = MoveTemp(InDetails);
			return Result;
		}
	};

	/** A new directory of one command's own in the user's temp directory, deleted with all in it at the end of the scope. */
	struct FScopedTempDirectory
	{
		UE_NONCOPYABLE(FScopedTempDirectory);
		/** Purpose goes in the directory's name, such as "locks". */
		explicit FScopedTempDirectory(const TCHAR* Purpose);
		~FScopedTempDirectory();

		FString Path;
	};

	/** Versions reported by `git version` and `git lfs version`; empty when the tool is missing. */
	struct FToolVersions
	{
		FString Git;
		FString Lfs;

		/** Git is new enough for every command this plugin runs (merge-tree --write-tree needs 2.38). */
		bool IsGitSupported() const;
	};

	/**
	 * Git commands for one worktree. Thread-safe for concurrent reads; callers serialize
	 * mutations (the repository session does). Never call from the game thread.
	 */
	class FGitRepository
	{
	public:
		/** Opens the worktree containing Path. Returns null with OutError when Path is not inside a repository. */
		static TSharedPtr<FGitRepository, ESPMode::ThreadSafe> Open(const FString& Binary, const FString& Path, FString& OutError);
		/** Asks the git executable (and git-lfs next to it) for their versions. */
		static FToolVersions ReadToolVersions(const FString& Binary);

		const FString& GetGitBinary() const { return GitBinary; }
		/** Absolute worktree root with forward slashes and no trailing slash. */
		const FString& GetRoot() const { return Root; }
		const FString& GetGitDir() const { return GitDir; }
		const FString& GetCommonDir() const { return CommonDir; }

		FProcessResult Run(const FGitCall& Call) const;
		FProcessResult Run(ECallKind Kind, TArray<FString> Args) const;
		/** Runs with paths passed through stdin as NUL-separated pathspecs (`--pathspec-from-file=- --pathspec-file-nul`). */
		FProcessResult RunWithPathspecs(ECallKind Kind, TArray<FString> Args, const TArray<FString>& Paths) const;

		/** Repository-relative path for an absolute filename, or empty when outside this worktree. */
		FString ToRelative(const FString& AbsolutePath) const;
		/** Absolute filename, spelled the way the repository was opened (the editor's spelling behind symlinks). */
		FString ToAbsolute(const FString& RelativePath) const;

		/** Turns a failed process into a short message, recognizing credential and lock-file problems. */
		static FString DescribeFailure(const FProcessResult& Result, const FString& What);

		// Status (GitRepositoryStatus.cpp)
		bool ReadStatus(FStatusSnapshot& Out, FString& OutError, bool bAllowIndexRefresh, const TArray<FString>* OnlyPaths = nullptr) const;
		bool ReadTrackedPaths(TSet<FString>& Out, FString& OutError) const;
		bool ReadAttributes(const TArray<FString>& Paths, TMap<FString, FFileAttributes>& Out, FString& OutError) const;
		/** Which of Paths are stored through Git LFS, as the attribute files say now; none when the attributes cannot be read. */
		TSet<FString> FindLfsPaths(const TArray<FString>& Paths) const;
		FString ReadIndexToken() const;
		bool IsOperationInProgress() const;

		// Index and worktree changes (GitRepositoryChanges.cpp)
		FOpResult Stage(const TArray<FString>& Paths) const;
		FOpResult Unstage(const TArray<FString>& Paths) const;
		/** Commits exactly the current index. Fails if HEAD or the staged content changed since they were reviewed (FStatusSnapshot::StagedToken). */
		FOpResult CommitIndex(const FString& Message, const FString& ReviewedHead, const FString& ReviewedStagedToken, FString& OutCommit) const;
		/** Commits the working-tree content of Paths only, leaving other staged entries staged. */
		FOpResult CommitPaths(const TArray<FString>& Paths, const TArray<FString>& NewPaths, const FString& Message, FString& OutCommit) const;
		/** Restores Paths in the index and working tree to HEAD. Paths absent from HEAD are unstaged and deleted. */
		FOpResult RestorePaths(const TArray<FString>& Paths) const;
		/** One file's diff, the same whatever the user's diff settings, so its lines can be picked for ApplyLines. */
		FOpResult Diff(const FString& Path, bool bStaged, FString& OutText) const;
		/** Applies a patch to the index (bIndex) or the working tree; bReverse undoes it instead. */
		FOpResult ApplyPatch(const FString& Patch, bool bIndex, bool bReverse) const;
		/**
		 * Stages, unstages or discards some lines of a file: Lines were picked in ShownDiff, its staged diff for
		 * Unstage and its unstaged one otherwise (from Diff, or NewFileDiff for a file Git does not track). Nothing
		 * changes when the file's diff is no longer ShownDiff. BeforeDiscard runs just before the working tree changes.
		 */
		FOpResult ApplyLines(const FString& Path, ELineAction Action, const FString& ShownDiff, const FLineSelection& Lines,
			const TFunction<void()>& BeforeDiscard = nullptr) const;

		// LFS locks (GitRepositoryLocks.cpp)
		bool ResolveLockEndpoint(const FString& Remote, FString& OutEndpoint, FString& OutError) const;
		/** Verifies locks against the server into Out (Out keeps its previous locks when verification fails). */
		bool VerifyLocks(const FString& Remote, ECallKind Kind, FLockSnapshot& Out) const;
		/** bAlongsideOthers: other lock requests run at the same time (see RunLockRequests), so this one keeps its own lock cache. */
		FOpResult Lock(const FString& Remote, const FString& Path, FLockInfo& OutLock, bool bAlongsideOthers = false) const;
		/**
		 * bAlongsideOthers: as for Lock. That cache starts as the last VerifyLocks left Git LFS's, so Git LFS finds the lock's
		 * file there and need not ask the server.
		 */
		FOpResult Unlock(const FString& Remote, const FString& LockId, bool bForce, bool bAlongsideOthers = false) const;

		// Remotes (GitRepositoryRemote.cpp)
		bool ReadRemotes(TArray<FString>& Out) const;
		/** The branch's upstream remote, else "origin", else the only remote; empty when none exist. */
		FString DefaultRemote() const;
		FOpResult Fetch(const FString& Remote, ECallKind Kind, const FCancelTokenPtr& Cancel) const;
		/** Compares HEAD with its upstream using local remote-tracking refs, and works out where a push would go. */
		bool ReadRemoteState(const FStatusSnapshot& Status, const FString& FallbackRemote, FRemoteState& Out, FString& OutError) const;
		/**
		 * Where a push of the current branch goes. Like git push's default, it never goes to an upstream with
		 * another name (unless push.default is upstream): the branch is published under its own name instead.
		 * FallbackRemote is used when the branch has no upstream.
		 */
		FOpResult ResolvePush(const FStatusSnapshot& Status, const FString& FallbackRemote, FPushTarget& Out) const;
		/**
		 * Uploads LFS objects then pushes Commit to Target (setting the upstream when Target says so). With ExpectedOld,
		 * the branch on the server is replaced only while it is still at that commit (a push with lease), so pushing
		 * rewritten commits can never drop commits someone else pushed meanwhile.
		 */
		FOpResult Push(const FPushTarget& Target, const FCancelTokenPtr& Cancel, const FString& Commit = TEXT("HEAD"), const FString& ExpectedOld = FString()) const;
		/**
		 * The files a push of Commit to Remote would change there: those changed by commits none of Remote's branches
		 * have. A merge counts only for files it changed from every parent, so merging in work that is already on the
		 * server adds nothing, while deleting or renaming a file counts.
		 */
		bool ReadPushedPaths(const FString& Remote, const FString& Commit, TSet<FString>& Out, FString& OutError) const;
		/** True when merging Upstream into HEAD would conflict. */
		bool PredictConflicts(const FString& Upstream, bool& bOutConflicts, FString& OutError) const;
		/** True when the uncommitted changes, set aside and put back after integrating Upstream, would conflict. */
		bool PredictReapplyConflicts(const FString& Upstream, bool& bOutConflicts, FString& OutError) const;
		/** Brings Upstream's commits into HEAD as Mode says. Aborts cleanly on failure. */
		FOpResult Integrate(const FString& Upstream, EIntegrate Mode, const FCancelTokenPtr& Cancel) const;
		bool ChangedPaths(const FString& From, const FString& To, TSet<FString>& Out, FString& OutError) const;
		/** Downloads the LFS objects Ref needs, before HEAD moves, so a failed download changes nothing. */
		FOpResult FetchLfsObjects(const FString& Remote, const FString& Ref, const FCancelTokenPtr& Cancel) const;
		/** True when a commit not yet on any remote changes Path (so releasing its lock would be premature). */
		bool HasUnpublishedChanges(const FString& Path, bool& bOutUnpublished, FString& OutError) const;

		// History (GitRepositoryHistory.cpp)
		/**
		 * The newest Limit commits of HEAD and of Upstream (HEAD's remote-tracking branch or its commit, or empty), newest first.
		 * Commits only HEAD has are unpushed and commits only Upstream has incoming; without an upstream (or one that is gone),
		 * the commits no remote-tracking branch has are unpushed.
		 */
		bool ReadHistory(int32 Limit, const FString& Upstream, TArray<FHistoryCommit>& Out, bool& bOutHasMore, FString& OutError) const;
		bool ReadCommit(const FString& Oid, FCommitDetails& Out, FString& OutError) const;
		bool ReadFileHistory(const FString& Path, int32 Limit, TArray<FFileRevision>& Out, FString& OutError) const;
		/** Writes the filtered (LFS-smudged) bytes of Path at Revision to Destination. */
		FOpResult ExportRevision(const FString& Revision, const FString& Path, const FString& Destination) const;
		/** The text diff of Path in commit Oid against its first parent. */
		FOpResult CommitDiff(const FString& Oid, const FString& Path, FString& OutText) const;

		// Stashes (GitRepositoryStash.cpp)
		bool ReadStashes(TArray<FStashEntry>& Out, FString& OutError) const;
		/** A stash's files; both names of a renamed one. */
		bool ReadStashPaths(const FString& Selector, TArray<FString>& Out, FString& OutError) const;
		/** Puts all local changes aside, new files only with bIncludeUntracked. */
		FOpResult StashPush(const FString& Message, bool bIncludeUntracked) const;
		/**
		 * Puts the changes to Paths aside, new files among them included, and puts those files back as they are at HEAD.
		 * A renamed file's old name goes with it. Unlike `git stash push -- <paths>`, the stash holds only those files
		 * (Git's also holds every staged change) and can hold a staged deletion or rename (Git's fails on one).
		 */
		FOpResult StashFiles(const TArray<FString>& Paths, const FString& Message) const;
		/**
		 * Applies a stash, or with bDrop applies and deletes it. bRestoreIndex stages again what was staged when it was
		 * made; other staged changes are set aside meanwhile, as Git fails, unstaging them, when any is staged.
		 */
		FOpResult StashApply(const FString& Selector, bool bRestoreIndex, bool bDrop) const;
		FOpResult StashDrop(const FString& Selector) const;

		// Branches (GitRepositoryBranches.cpp)
		bool ReadBranches(TArray<FBranchInfo>& Out, FString& OutError) const;
		/** Creates Name and switches to it: at HEAD, or at StartPoint without following it (Push then publishes Name under its own name). */
		FOpResult CreateBranch(const FString& Name, const FString& StartPoint = FString()) const;
		FOpResult SwitchBranch(const FString& Name) const;
		/**
		 * Lean branching's Finish: puts the current branch's commits on Main and switches to Main without changing a file.
		 * HEAD must contain Upstream (Main's branch on the server), which must contain Main. One commit moves Main forward to
		 * it; more are joined to Main by a merge commit whose content is exactly HEAD's. OutCommits: the branch's commits.
		 */
		FOpResult FinishBranch(const FString& Main, const FString& Upstream, int32& OutCommits) const;
		/** The commit id Revision names, or false when it names none. */
		bool ResolveCommit(const FString& Revision, FString& OutOid) const;
		/** Whether Ancestor is Descendant or one of its ancestors. */
		bool IsAncestor(const FString& Ancestor, const FString& Descendant, bool& bOut, FString& OutError) const;
		/** `git rev-list --count` over Revisions, such as {"origin/main..HEAD"}. */
		bool CountCommits(const TArray<FString>& Revisions, int32& OutCount, FString& OutError) const;

	private:
		/** What the lock commands for one remote have learned about its lock server (GitRepositoryLocks.cpp). */
		struct FLockServerNotes
		{
			/** It has no Git LFS SSH protocol (git-lfs-transfer), so Git LFS need not ask for it before each request. */
			bool bNoLfsTransfer = false;
			/** Git LFS's lock cache file as the last verification left it, which has the file of each lock then. */
			TArray<uint8> VerifiedCache;
		};

		FGitRepository() = default;
		void AddEnvironment(FProcessSpec& Spec, ECallKind Kind) const;
		/**
		 * Runs a Git LFS lock command for Remote with Git LFS tracing into Scratch, an existing directory. OutSshSaid: what
		 * ssh said if it failed, which Git LFS's own error leaves out. Learns whether the server has git-lfs-transfer.
		 */
		FProcessResult RunLockCommand(const FString& Remote, FGitCall Call, const FString& Scratch, FString& OutSshSaid) const;

		FString GitBinary;
		FString Root;
		FString GitDir;
		FString CommonDir;
		/** The editor's spelling of Root when it reaches the repository through a symlink. */
		FString AliasRoot;
		/** True when the user configured their own ssh command; we then never force BatchMode. */
		bool bUserSshCommand = false;
		mutable FCriticalSection LockNotesGuard;
		/** By remote name, guarded by LockNotesGuard. */
		mutable TMap<FString, FLockServerNotes> LockNotes;
	};

	using FGitRepositoryPtr = TSharedPtr<FGitRepository, ESPMode::ThreadSafe>;
	using FGitRepositoryRef = TSharedRef<FGitRepository, ESPMode::ThreadSafe>;

	/** Requests to the lock server sent at once at most: as many as Git LFS sends for transfers (lfs.concurrenttransfers). */
	constexpr int32 LockRequestsAtOnce = 8;

	/** Seconds RunLockRequests waits before sending again a request that did not reach the lock server. */
	constexpr double LockRetryPauseSeconds = 5.0;

	/** How a lock request went (see RunLockRequests). */
	enum class ELockReply : uint8
	{
		/** The server did what was asked. */
		Granted,
		/** Not done: the server said no, or the request was settled without it. */
		Refused,
		/** The server could not be reached, so the request never got to it. */
		Unreached
	};

	/** The reply a Lock or Unlock result stands for. */
	inline ELockReply ReplyOf(const FOpResult& Result)
	{
		return Result.bOk ? ELockReply::Granted : Result.bUnreached ? ELockReply::Unreached : ELockReply::Refused;
	}

	/**
	 * Calls Work(Index, bAlongsideOthers) for each index below Count, mostly waiting on the lock server, and returns when all
	 * are done. They run one at a time until one is granted, so a sign-in the server asks for comes up once and not once
	 * per request. Then up to LockRequestsAtOnce run at once, each on a thread of its own, and Work must be safe to call
	 * that way. Once Cancel is set, no more are started.
	 *
	 * When one does not reach the server, no more start at once: it goes again alone after PauseSeconds, and the rest
	 * follow one at a time. If a request sent again does not reach the server either, the ones not sent yet are not sent,
	 * so a server refusing connections is not asked again for each of them: RunLockRequests then returns false. Work is
	 * called again for a request sent again, and never for one not sent.
	 */
	bool RunLockRequests(int32 Count, const FCancelTokenPtr& Cancel, TFunctionRef<ELockReply(int32 Index, bool bAlongsideOthers)> Work,
		double PauseSeconds = LockRetryPauseSeconds);

	/** Finds a git executable: the configured path, common install locations, then PATH. */
	FString FindGitExecutable(const FString& ConfiguredPath = FString());

	/** How this platform's file systems compare paths: ignoring letter case, except on Linux. */
	ESearchCase::Type PathCase();

	/**
	 * A commit message as typed, made ready for Git, which takes the whole first paragraph as the summary: when more
	 * text follows the first line directly, a blank line goes between them, so the first line alone is the summary.
	 * Blank lines before it go, and line ends become \n.
	 */
	FString TidyCommitMessage(const FString& Message);
}
