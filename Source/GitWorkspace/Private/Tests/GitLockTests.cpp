// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#if WITH_DEV_AUTOMATION_TESTS

#include "GitTestFixtures.h"

namespace
{
	constexpr EAutomationTestFlags LockTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGitLockLifecycleTest, "GitWorkspace.Locks.Lifecycle", LockTestFlags)
bool FGitLockLifecycleTest::RunTest(const FString&)
{
	GitTest::FLockedTeam Team(*this);
	if (!Team.IsReady())
	{
		return false;
	}
	const GitCore::FGitRepositoryPtr Alice = GitTest::OpenRepository(*this, Team.Alice);
	const GitCore::FGitRepositoryPtr Bob = GitTest::OpenRepository(*this, Team.Bob);
	if (!Alice.IsValid() || !Bob.IsValid())
	{
		return false;
	}
	FString Endpoint;
	FString Error;
	TestTrue(TEXT("The lock endpoint resolves"), Alice->ResolveLockEndpoint(TEXT("origin"), Endpoint, Error) && Endpoint.Contains(TEXT("/users/alice/"), ESearchCase::CaseSensitive));

	GitCore::FLockSnapshot AliceLocks;
	TestTrue(TEXT("Verification succeeds"), Alice->VerifyLocks(TEXT("origin"), GitCore::ECallKind::UserNetwork, AliceLocks) && AliceLocks.bVerified);
	TestTrue(TEXT("Nothing is locked yet"), AliceLocks.ByPath.IsEmpty());

	GitCore::FLockInfo Taken;
	const GitCore::FOpResult Locked = Alice->Lock(TEXT("origin"), TEXT("Content/Hero.uasset"), Taken);
	TestTrue(TEXT("Alice takes the lock: ") + Locked.Message, Locked.bOk && !Taken.Id.IsEmpty() && Taken.bOurs);
	GitCore::FLockSnapshot BobLocks;
	Bob->VerifyLocks(TEXT("origin"), GitCore::ECallKind::UserNetwork, BobLocks);
	const GitCore::FLockInfo* Seen = BobLocks.Find(TEXT("Content/Hero.uasset"));
	TestTrue(TEXT("Bob sees the lock as someone else's"), Seen && !Seen->bOurs && !Seen->Owner.IsEmpty());
	GitCore::FLockInfo Refused;
	const GitCore::FOpResult Conflict = Bob->Lock(TEXT("origin"), TEXT("Content/Hero.uasset"), Refused);
	TestFalse(TEXT("Bob cannot take the same lock"), Conflict.bOk);
	TestTrue(TEXT("The refusal says it is already locked"), Conflict.Message.Contains(TEXT("already locked"), ESearchCase::CaseSensitive));
	TestFalse(TEXT("Bob cannot release Alice's lock without forcing"), Bob->Unlock(TEXT("origin"), Taken.Id, false).bOk);

	TestTrue(TEXT("Alice releases by id"), Alice->Unlock(TEXT("origin"), Taken.Id, false).bOk);
	Bob->VerifyLocks(TEXT("origin"), GitCore::ECallKind::UserNetwork, BobLocks);
	TestTrue(TEXT("The lock is gone"), BobLocks.ByPath.IsEmpty());

	// A failed check keeps the last known locks and explains why they are old.
	Alice->Lock(TEXT("origin"), TEXT("Content/Map.umap"), Taken);
	Alice->VerifyLocks(TEXT("origin"), GitCore::ECallKind::UserNetwork, AliceLocks);
	Team.Server->SetMode(TEXT("offline"));
	TestFalse(TEXT("An unreachable server fails verification"), Alice->VerifyLocks(TEXT("origin"), GitCore::ECallKind::BackgroundNetwork, AliceLocks));
	TestTrue(TEXT("Known locks are kept"), AliceLocks.Find(TEXT("Content/Map.umap")) != nullptr);
	TestFalse(TEXT("The failure is explained"), AliceLocks.Error.IsEmpty());
	Team.Server->SetMode(TEXT(""));
	TestTrue(TEXT("Verification recovers"), Alice->VerifyLocks(TEXT("origin"), GitCore::ECallKind::UserNetwork, AliceLocks) && AliceLocks.Error.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGitLfsPushTest, "GitWorkspace.Locks.LfsUploadBeforePush", LockTestFlags)
bool FGitLfsPushTest::RunTest(const FString&)
{
	GitTest::FLockedTeam Team(*this);
	if (!Team.IsReady())
	{
		return false;
	}
	const GitCore::FGitRepositoryPtr Alice = GitTest::OpenRepository(*this, Team.Alice);
	const GitCore::FGitRepositoryPtr Bob = GitTest::OpenRepository(*this, Team.Bob);
	if (!Alice.IsValid() || !Bob.IsValid())
	{
		return false;
	}
	// No pre-push hook: the explicit upload must still happen before the ref update.
	IFileManager::Get().DeleteDirectory(*(Team.Alice / TEXT(".git/test-hooks")), false, true);
	GitTest::WriteFile(Team.Alice, TEXT("Content/Hero.uasset"), TEXT("hero v2 from alice\n"));
	GitTest::CommitAll(Team.Alice, TEXT("Hero v2"));
	GitCore::FStatusSnapshot Status;
	FString Error;
	Alice->ReadStatus(Status, Error, true);
	const GitCore::FOpResult Pushed = GitTest::PushBranch(*Alice, Status, TEXT("origin"));
	TestTrue(TEXT("Push succeeds: ") + Pushed.Message, Pushed.bOk);

	TestTrue(TEXT("Bob fetches"), Bob->Fetch(TEXT("origin"), GitCore::ECallKind::UserNetwork, nullptr).bOk);
	TestTrue(TEXT("Bob fast-forwards and LFS downloads the new asset"), Bob->Integrate(TEXT("origin/main"), GitCore::EIntegrate::FastForward, nullptr).bOk);
	TestEqualSensitive(TEXT("Bob has the real bytes"), GitTest::ReadFile(Team.Bob, TEXT("Content/Hero.uasset")), FString(TEXT("hero v2 from alice\n")));

	Team.Server->SetMode(TEXT("uploadfail"));
	GitTest::WriteFile(Team.Alice, TEXT("Content/Hero.uasset"), TEXT("hero v3\n"));
	GitTest::CommitAll(Team.Alice, TEXT("Hero v3"));
	Alice->ReadStatus(Status, Error, true);
	const FString RemoteBefore = GitTest::Output(GitTest::Git(Team.Origin, {TEXT("rev-parse"), TEXT("main")}));
	TestFalse(TEXT("A failed LFS upload stops the push"), GitTest::PushBranch(*Alice, Status, TEXT("origin")).bOk);
	TestEqualSensitive(TEXT("The remote branch did not move"), GitTest::Output(GitTest::Git(Team.Origin, {TEXT("rev-parse"), TEXT("main")})), RemoteBefore);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGitLockRetryTest, "GitWorkspace.Locks.RetryUnreached", LockTestFlags)
bool FGitLockRetryTest::RunTest(const FString&)
{
	using GitCore::ELockReply;
	constexpr double Pause = 0.01;
	auto Describe = [](const TArray<int32>& Counts) { return FString::JoinBy(Counts, TEXT(", "), [](int32 Count) { return FString::FromInt(Count); }); };

	// A server that cannot be reached: the first request goes again after a pause, and no other goes.
	TArray<int32> Sent;
	Sent.Init(0, 6);
	TestFalse(TEXT("The requests stop"), GitCore::RunLockRequests(6, nullptr, [&Sent](int32 Index, bool)
	{
		++Sent[Index];
		return ELockReply::Unreached;
	}, Pause));
	TestTrue(TEXT("Only the first went, twice: ") + Describe(Sent), Sent == TArray<int32>({2, 0, 0, 0, 0, 0}));

	// One that does not get through among several at once goes again alone, and after it the rest go one at a time.
	std::atomic<int32> Calls[12] = {};
	std::atomic<bool> bRetried{false};
	std::atomic<bool> bAtOnceAfterRetry{false};
	TestTrue(TEXT("All are sent once the server answers again"), GitCore::RunLockRequests(12, nullptr,
		[&Calls, &bRetried, &bAtOnceAfterRetry](int32 Index, bool bAlongsideOthers)
	{
		if (bRetried && bAlongsideOthers)
		{
			bAtOnceAfterRetry = true;
		}
		if (++Calls[Index] == 1 && Index == 3)
		{
			return ELockReply::Unreached;
		}
		if (Index == 3)
		{
			bRetried = true;
		}
		return ELockReply::Granted;
	}, Pause));
	int32 SentOnce = 0;
	for (int32 Index = 0; Index < 12; ++Index)
	{
		SentOnce += Index != 3 && Calls[Index] == 1 ? 1 : 0;
	}
	TestEqual(TEXT("The one that did not get through went twice"), Calls[3].load(), 2);
	TestEqual(TEXT("Each other one went once"), SentOnce, 11);
	TestFalse(TEXT("After it went again, the rest went one at a time"), bAtOnceAfterRetry.load());

	// The server saying no is an answer: the rest still go.
	Sent.Init(0, 4);
	TestTrue(TEXT("Refused requests do not stop the rest"), GitCore::RunLockRequests(4, nullptr, [&Sent](int32 Index, bool)
	{
		++Sent[Index];
		return ELockReply::Refused;
	}, Pause));
	TestTrue(TEXT("Each went once: ") + Describe(Sent), Sent == TArray<int32>({1, 1, 1, 1}));

	// Cancelled while waiting to send one again: it does not go again, and cancelling is not the server refusing.
	const GitCore::FCancelTokenPtr Cancel = MakeShared<GitCore::FCancelToken, ESPMode::ThreadSafe>();
	Sent.Init(0, 3);
	const double Start = FPlatformTime::Seconds();
	TestTrue(TEXT("Cancelling ends the requests"), GitCore::RunLockRequests(3, Cancel, [&Sent, &Cancel](int32 Index, bool)
	{
		++Sent[Index];
		Cancel->Cancel();
		return ELockReply::Unreached;
	}, 30.0));
	TestTrue(TEXT("Only the first went: ") + Describe(Sent), Sent == TArray<int32>({1, 0, 0}));
	TestTrue(TEXT("The pause ends when cancelled"), FPlatformTime::Seconds() - Start < 5.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGitLockOverSshTest, "GitWorkspace.Locks.OverSsh", LockTestFlags)
bool FGitLockOverSshTest::RunTest(const FString&)
{
	GitTest::FFixture Fixture;
	GitTest::FLockServer Server(*this, Fixture.Root / TEXT("server"));
	if (!Server.IsRunning())
	{
		return false;
	}
	const FString Repo = Fixture.InitRepo(TEXT("alice"), TEXT("Alice"));
	GitTest::EnableLfs(Repo, Server.Endpoint(TEXT("alice")));
	const GitTest::FSshLockServer Ssh(*this, Server, Repo, TEXT("alice"));
	const TArray<FString> Files = {TEXT("Content/A.uasset"), TEXT("Content/B.uasset"), TEXT("Content/C.uasset")};
	for (const FString& File : Files)
	{
		GitTest::WriteFile(Repo, File, File + TEXT("\n"));
	}
	GitTest::CommitAll(Repo, TEXT("base"));
	GitTest::Git(Repo, {TEXT("remote"), TEXT("add"), TEXT("origin"), Fixture.InitBare()});
	const GitCore::FGitRepositoryPtr Repository = GitTest::OpenRepository(*this, Repo);
	if (!Repository.IsValid())
	{
		return false;
	}
	const FString Remote = TEXT("origin");

	// Locked together: Git LFS asks the server once for its own SSH protocol, which it lacks, and after that only signs in.
	TArray<GitCore::FLockInfo> Locks;
	Locks.SetNum(Files.Num());
	TestTrue(TEXT("All three are locked"), GitCore::RunLockRequests(Files.Num(), nullptr, [&Repository, &Remote, &Files, &Locks](int32 Index, bool bAlongsideOthers)
	{
		return GitCore::ReplyOf(Repository->Lock(Remote, Files[Index], Locks[Index], bAlongsideOthers));
	}));
	TestEqual(TEXT("Git LFS asked for git-lfs-transfer once"), Ssh.CountRuns(TEXT("git-lfs-transfer")), 1);
	TestEqual(TEXT("One sign-in for each lock"), Ssh.CountRuns(TEXT("git-lfs-authenticate")), Files.Num());

	// Released together: one sign-in each, and none asks the server which file its lock is on.
	GitCore::FLockSnapshot Verified;
	TestTrue(TEXT("The locks verify"), Repository->VerifyLocks(Remote, GitCore::ECallKind::UserNetwork, Verified) && Verified.ByPath.Num() == Files.Num());
	Ssh.ForgetRuns();
	TestTrue(TEXT("All three are released"), GitCore::RunLockRequests(Files.Num(), nullptr, [&Repository, &Remote, &Locks](int32 Index, bool bAlongsideOthers)
	{
		return GitCore::ReplyOf(Repository->Unlock(Remote, Locks[Index].Id, false, bAlongsideOthers));
	}));
	TestEqual(TEXT("One sign-in for each release"), Ssh.CountRuns(TEXT("git-lfs-authenticate")), Files.Num());
	TestEqual(TEXT("No more asking for git-lfs-transfer"), Ssh.CountRuns(TEXT("git-lfs-transfer")), 0);
	TestEqual(TEXT("No release looked its lock up"), Server.CountRequests(TEXT("/locks?id=")), 0);

	// The server refuses connections: the first request goes again after a pause, then no more, and ssh's words are kept.
	Ssh.SetDown(true);
	TArray<GitCore::FOpResult> Results;
	Results.SetNum(Files.Num());
	TArray<int32> Sent;
	Sent.Init(0, Files.Num());
	TestFalse(TEXT("Locking stops"), GitCore::RunLockRequests(Files.Num(), nullptr, [&Repository, &Remote, &Files, &Results, &Sent](int32 Index, bool bAlongsideOthers)
	{
		++Sent[Index];
		GitCore::FLockInfo Lock;
		Results[Index] = Repository->Lock(Remote, Files[Index], Lock, bAlongsideOthers);
		return GitCore::ReplyOf(Results[Index]);
	}, 0.01));
	TestTrue(TEXT("Only the first went, twice"), Sent == TArray<int32>({2, 0, 0}));
	TestTrue(TEXT("It did not reach the server"), Results[0].bUnreached);
	TestTrue(TEXT("The message has what ssh said: ") + Results[0].Message,
		Results[0].Message.Contains(TEXT("could not be reached over SSH. ssh said: kex_exchange_identification: Connection closed by remote host"), ESearchCase::CaseSensitive));
	GitCore::FLockSnapshot Refused = Verified;
	TestFalse(TEXT("Checking locks fails"), Repository->VerifyLocks(Remote, GitCore::ECallKind::UserNetwork, Refused));
	TestTrue(TEXT("Its error has what ssh said: ") + Refused.Error, Refused.Error.Contains(TEXT("Connection closed by remote host"), ESearchCase::CaseSensitive));
	Ssh.SetDown(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGitLockHttpsUnreachedTest, "GitWorkspace.Locks.HttpsUnreached", LockTestFlags)
bool FGitLockHttpsUnreachedTest::RunTest(const FString&)
{
	GitTest::FFixture Fixture;
	const FString Repo = Fixture.InitRepo(TEXT("alice"), TEXT("Alice"));
	// Nothing listens on port 1, so each connection is refused. The address has "409" in it, as an HTTP status would.
	GitTest::EnableLfs(Repo, TEXT("http://127.0.0.1:1/team409/lfs"));
	const TArray<FString> Files = {TEXT("Content/A.uasset"), TEXT("Content/B.uasset"), TEXT("Content/C.uasset")};
	for (const FString& File : Files)
	{
		GitTest::WriteFile(Repo, File, File + TEXT("\n"));
	}
	GitTest::CommitAll(Repo, TEXT("base"));
	GitTest::Git(Repo, {TEXT("remote"), TEXT("add"), TEXT("origin"), Fixture.InitBare()});
	const GitCore::FGitRepositoryPtr Repository = GitTest::OpenRepository(*this, Repo);
	if (!Repository.IsValid())
	{
		return false;
	}
	const FString Remote = TEXT("origin");

	// As over SSH: the first request goes again after a pause, then no more.
	TArray<GitCore::FOpResult> Results;
	Results.SetNum(Files.Num());
	TArray<int32> Sent;
	Sent.Init(0, Files.Num());
	TestFalse(TEXT("Locking stops"), GitCore::RunLockRequests(Files.Num(), nullptr, [&Repository, &Remote, &Files, &Results, &Sent](int32 Index, bool bAlongsideOthers)
	{
		++Sent[Index];
		GitCore::FLockInfo Lock;
		Results[Index] = Repository->Lock(Remote, Files[Index], Lock, bAlongsideOthers);
		return GitCore::ReplyOf(Results[Index]);
	}, 0.01));
	TestTrue(TEXT("Only the first went, twice"), Sent == TArray<int32>({2, 0, 0}));
	TestTrue(TEXT("It did not reach the server"), Results[0].bUnreached);
	TestTrue(TEXT("The message says so, not that someone else has the file: ") + Results[0].Message,
		Results[0].Message.Equals(TEXT("Locking A.uasset failed: the remote could not be reached. Check your network connection."), ESearchCase::CaseSensitive));
	TestTrue(TEXT("The details have Git LFS's error: ") + Results[0].Details, Results[0].Details.Contains(TEXT("dial tcp 127.0.0.1:1"), ESearchCase::CaseSensitive));

	// A release does not get there either.
	const GitCore::FOpResult Released = Repository->Unlock(Remote, TEXT("7"), false, true);
	TestTrue(TEXT("The release did not reach the server: ") + Released.Message, !Released.bOk && Released.bUnreached);
	return true;
}

#endif
