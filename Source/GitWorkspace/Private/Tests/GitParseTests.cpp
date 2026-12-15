// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#if WITH_DEV_AUTOMATION_TESTS

#include "Core/GitParse.h"
#include "Process/GitProcess.h"
#include "Misc/AutomationTest.h"

namespace
{
	constexpr EAutomationTestFlags ParseTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;

	TArray<uint8> NulRecords(const TArray<FString>& Records)
	{
		TArray<uint8> Bytes;
		for (const FString& Record : Records)
		{
			GitCore::AppendUtf8(Bytes, Record);
			Bytes.Add(0);
		}
		return Bytes;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGitParseStatusTest, "GitWorkspace.Parse.Status", ParseTestFlags)
bool FGitParseStatusTest::RunTest(const FString&)
{
	const TArray<uint8> Bytes = NulRecords({
		TEXT("# branch.oid 0123456789012345678901234567890123456789"), TEXT("# branch.head feature/test"),
		TEXT("# branch.upstream origin/feature/test"), TEXT("# branch.ab +2 -3"),
		TEXT("1 MM N... 100644 100644 100644 aaa bbb Content/my asset.uasset"),
		TEXT("2 R. N... 100644 100644 100644 aaa bbb R100 renamed.txt"), TEXT("original with space.txt"),
		TEXT("? untracked\nfile.txt"),
		TEXT("u UU N... 100644 100644 100644 100644 aaa bbb ccc conflict.txt"),
		TEXT("1 .M S.M. 160000 160000 160000 aaa aaa Plugins/Sub")});
	GitCore::FStatusSnapshot Status;
	FString Error;
	if (!TestTrue(TEXT("Mixed records parse"), GitCore::ParseStatus(Bytes, Status, Error)))
	{
		AddError(Error);
		return false;
	}
	TestEqualSensitive(TEXT("Branch"), Status.Branch, FString(TEXT("feature/test")));
	TestEqualSensitive(TEXT("Upstream"), Status.Upstream, FString(TEXT("origin/feature/test")));
	TestTrue(TEXT("Ahead and behind"), Status.Ahead == 2 && Status.Behind == 3);
	TestEqual(TEXT("Five entries"), Status.Entries.Num(), 5);
	// Find matches paths ignoring case, as Unreal's maps do; the parser must keep them exactly as git wrote them.
	auto FindExactly = [&Status](const TCHAR* Path)
	{
		const GitCore::FStatusEntry* Entry = Status.Find(Path);
		return Entry && Entry->Path.Equals(Path, ESearchCase::CaseSensitive) ? Entry : nullptr;
	};
	const GitCore::FStatusEntry* Both = FindExactly(TEXT("Content/my asset.uasset"));
	TestTrue(TEXT("A file can be staged and have later edits"), Both && Both->HasStaged() && Both->HasUnstaged());
	const GitCore::FStatusEntry* Renamed = FindExactly(TEXT("renamed.txt"));
	TestTrue(TEXT("Rename source kept"), Renamed && Renamed->OriginalPath.Equals(TEXT("original with space.txt"), ESearchCase::CaseSensitive));
	const GitCore::FStatusEntry* Untracked = FindExactly(TEXT("untracked\nfile.txt"));
	TestTrue(TEXT("Untracked paths may contain newlines"), Untracked && Untracked->bUntracked && !Untracked->HasStaged());
	TestTrue(TEXT("Conflicts are reported"), Status.HasConflicts());
	const GitCore::FStatusEntry* Submodule = FindExactly(TEXT("Plugins/Sub"));
	TestTrue(TEXT("Submodules are flagged"), Submodule && Submodule->bSubmodule);

	GitCore::FStatusSnapshot Unborn;
	TestTrue(TEXT("Unborn branch parses"), GitCore::ParseStatus(NulRecords({TEXT("# branch.oid (initial)"), TEXT("# branch.head main")}), Unborn, Error));
	TestTrue(TEXT("Unborn has no head"), Unborn.bUnborn && Unborn.Head.IsEmpty());
	GitCore::FStatusSnapshot Detached;
	GitCore::ParseStatus(NulRecords({TEXT("# branch.oid 0123456789012345678901234567890123456789"), TEXT("# branch.head (detached)")}), Detached, Error);
	TestTrue(TEXT("Detached HEAD has no branch"), Detached.Branch.IsEmpty());

	TArray<uint8> Truncated = Bytes;
	Truncated.Pop();
	TestFalse(TEXT("Truncated output is rejected"), GitCore::ParseStatus(Truncated, Status, Error));
	TestFalse(TEXT("A rename without its source is rejected"), GitCore::ParseStatus(NulRecords({TEXT("2 R. N... 100644 100644 100644 aaa bbb R100 renamed.txt")}), Status, Error));
	TestFalse(TEXT("Unknown records are rejected"), GitCore::ParseStatus(NulRecords({TEXT("nonsense")}), Status, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGitParseLocksTest, "GitWorkspace.Parse.Locks", ParseTestFlags)
bool FGitParseLocksTest::RunTest(const FString&)
{
	TMap<FString, GitCore::FLockInfo> Locks;
	FString Error;
	const FString Entry = TEXT("{\"id\":\"abc\",\"path\":\"Content/水 asset.uasset\",\"owner\":{\"name\":\"me\"},\"locked_at\":\"2026-10-02T00:00:00Z\"}");
	TestTrue(TEXT("An empty complete response parses"), GitCore::ParseVerifiedLocks(TEXT("{\"ours\":[],\"theirs\":[]}"), Locks, Error));
	TestTrue(TEXT("Ownership comes from the server group"), GitCore::ParseVerifiedLocks(TEXT("{\"ours\":[],\"theirs\":[") + Entry + TEXT("]}"), Locks, Error));
	TestTrue(TEXT("A matching display name does not make a lock ours"), Locks.Num() == 1 && !Locks.CreateConstIterator().Value().bOurs);
	TestFalse(TEXT("Duplicate locks are rejected"), GitCore::ParseVerifiedLocks(TEXT("{\"ours\":[") + Entry + TEXT("],\"theirs\":[") + Entry + TEXT("]}"), Locks, Error));
	TestTrue(TEXT("Rejected responses leave no partial locks"), Locks.IsEmpty());
	for (const TCHAR* Invalid : {TEXT("{}"), TEXT("{\"ours\":null,\"theirs\":[]}"), TEXT("{\"ours\":[],\"theirs\":[],\"next_cursor\":\"next\"}"),
		TEXT("{\"ours\":[],\"theirs\":[],\"message\":\"failed\"}"), TEXT("garbage"),
		TEXT("{\"ours\":[{\"id\":\"x\",\"path\":\"../escape\",\"locked_at\":\"2026-10-02T00:00:00Z\"}],\"theirs\":[]}")})
	{
		TestFalse(FString::Printf(TEXT("Rejects %s"), Invalid), GitCore::ParseVerifiedLocks(Invalid, Locks, Error));
	}

	TArray<GitCore::FLockInfo> Created;
	TestTrue(TEXT("A single lock response parses"), GitCore::ParseLockResponse(Entry, Created, Error) && Created.Num() == 1 && Created[0].bOurs);
	TestTrue(TEXT("An array lock response parses"), GitCore::ParseLockResponse(TEXT("[") + Entry + TEXT("]"), Created, Error) && Created.Num() == 1);
	TestFalse(TEXT("A malformed lock response is rejected"), GitCore::ParseLockResponse(TEXT("{\"id\":\"\"}"), Created, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGitParseSshFailureTest, "GitWorkspace.Parse.SshFailure", ParseTestFlags)
bool FGitParseSshFailureTest::RunTest(const FString&)
{
	// Git LFS 3.8.1's trace when the server refuses connections: each try at signing in fails, and what ssh says runs
	// over two lines.
	const FString Refused = FString(
		TEXT("14:53:26.120001 git.c:815               trace: exec: git-lfs lock --json -- Content/A.uasset\n")
		TEXT("14:53:26.170000 trace git-lfs: exec: ssh git@host 'git-lfs-authenticate team/game.git upload'\n")
		TEXT("14:53:26.171000 trace git-lfs: ssh: git@host failed, error: exit status 255, message: Permission denied (publickey). (try: 0/6)\n")
		TEXT("14:53:26.183938 trace git-lfs: ssh: git@host failed, error: exit status 255, message: ")
		TEXT("kex_exchange_identification: Connection closed by remote host\r\nConnection closed by 127.0.0.1 port 22 (try: 5/6)\n")
		TEXT("14:53:26.190000 trace git-lfs: run_command: 'git' version\n"));
	TestEqualSensitive(TEXT("The last failure, its lines joined"), GitCore::ParseSshFailure(Refused),
		FString(TEXT("kex_exchange_identification: Connection closed by remote host; Connection closed by 127.0.0.1 port 22")));
	// Without "(try: ...)", the message ends where the next trace record starts.
	const FString Untried = FString(
		TEXT("10:00:00.000001 trace git-lfs: ssh: git@host failed, error: exit status 255, message: ssh: Could not resolve hostname host\n")
		TEXT("10:00:00.000002 trace git-lfs: HTTP: 200\n"));
	TestEqualSensitive(TEXT("A message on one line"), GitCore::ParseSshFailure(Untried), FString(TEXT("ssh: Could not resolve hostname host")));
	TestTrue(TEXT("Nothing when ssh did not fail"),
		GitCore::ParseSshFailure(TEXT("10:00:00.000001 trace git-lfs: pure SSH protocol connection failed (upload, origin): EOF\n")).IsEmpty());
	TestTrue(TEXT("Nothing from an empty trace"), GitCore::ParseSshFailure(FString()).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGitParseHistoryTest, "GitWorkspace.Parse.History", ParseTestFlags)
bool FGitParseHistoryTest::RunTest(const FString&)
{
	const FString Hash = FString::ChrN(40, TEXT('a'));
	const FString Parent = FString::ChrN(40, TEXT('b'));
	TArray<uint8> Bytes = NulRecords({Hash, Parent, TEXT("Artist 水"), TEXT("Artist@example.invalid"), TEXT("2026-10-06T10:00:00+10:00"), TEXT("quoted \"message\"")});
	TArray<GitCore::FHistoryCommit> Commits;
	FString Error;
	if (!TestTrue(TEXT("Complete metadata parses"), GitCore::ParseLog(Bytes, Commits, Error)))
	{
		return false;
	}
	TestTrue(TEXT("Fields are literal"), Commits[0].Author.Equals(TEXT("Artist 水"), ESearchCase::CaseSensitive) && Commits[0].Parents.Num() == 1);
	TestEqualSensitive(TEXT("The email is separate from the author name"), Commits[0].AuthorEmail, FString(TEXT("Artist@example.invalid")));
	Bytes.Pop();
	TestFalse(TEXT("Truncated history is rejected"), GitCore::ParseLog(Bytes, Commits, Error));
	TestTrue(TEXT("No partial history leaks"), Commits.IsEmpty());
	TestFalse(TEXT("Invalid commit ids are rejected"), GitCore::ParseLog(NulRecords({TEXT("HEAD"), TEXT(""), TEXT("A"), TEXT(""), TEXT("2026-10-06T00:00:00Z"), TEXT("s")}), Commits, Error));
	TestFalse(TEXT("Invalid dates are rejected"), GitCore::ParseLog(NulRecords({Hash, TEXT(""), TEXT("A"), TEXT(""), TEXT("unknown"), TEXT("s")}), Commits, Error));
	TestTrue(TEXT("A message of several lines parses without an email"), GitCore::ParseLog(NulRecords({Hash, TEXT(""), TEXT("A"), TEXT(""), TEXT("2026-10-06T00:00:00Z"), TEXT("Fix the hero\nAlso the lights\n")}), Commits, Error));
	TestEqualSensitive(TEXT("The subject is the first line"), Commits.IsEmpty() ? FString() : Commits[0].Subject, FString(TEXT("Fix the hero")));

	// File history: 0x01 starts each commit; renames carry two paths.
	TArray<uint8> FileLog;
	auto AddCommit = [&FileLog](const FString& Oid, const FString& Subject, const TArray<FString>& Changes)
	{
		FileLog.Add(0x01);
		for (const FString& Field : {Oid, FString(TEXT("Artist")), FString(TEXT("2026-10-21T13:33:28+10:00")), Subject})
		{
			GitCore::AppendUtf8(FileLog, Field);
			FileLog.Add(0);
		}
		FileLog.Add('\n');
		for (const FString& Change : Changes)
		{
			GitCore::AppendUtf8(FileLog, Change);
			FileLog.Add(0);
		}
	};
	AddCommit(Hash, TEXT("rename it"), {TEXT("R100"), TEXT("a.txt"), TEXT("b b.txt")});
	AddCommit(Parent, TEXT("first"), {TEXT("A"), TEXT("a.txt")});
	TArray<GitCore::FFileRevision> Revisions;
	if (TestTrue(TEXT("File history parses"), GitCore::ParseFileLog(FileLog, Revisions, Error)) && TestEqual(TEXT("Two revisions"), Revisions.Num(), 2))
	{
		TestTrue(TEXT("Renames use the new path"), Revisions[0].Action == TEXT('R') && Revisions[0].Path.Equals(TEXT("b b.txt"), ESearchCase::CaseSensitive));
		TestTrue(TEXT("Older revisions keep their own path"), Revisions[1].Action == TEXT('A') && Revisions[1].Path.Equals(TEXT("a.txt"), ESearchCase::CaseSensitive));
	}

	TArray<uint8> Raw = NulRecords({TEXT(":000000 100644 ") + FString::ChrN(40, TEXT('0')) + TEXT(" ") + Hash + TEXT(" A"), TEXT("dir/new file.txt"),
		TEXT(":100644 000000 ") + Hash + TEXT(" ") + FString::ChrN(40, TEXT('0')) + TEXT(" D"), TEXT("old.txt")});
	TArray<GitCore::FHistoryChange> Changes;
	TestTrue(TEXT("Raw diff parses"), GitCore::ParseRawDiff(Raw, Changes, Error) && Changes.Num() == 2 && Changes[0].Status == TEXT('A'));
	TestFalse(TEXT("Unsafe paths are rejected"), GitCore::ParseRawDiff(NulRecords({TEXT(":100644 100644 ") + Hash + TEXT(" ") + Parent + TEXT(" M"), TEXT("../x")}), Changes, Error));
	return true;
}

#endif
