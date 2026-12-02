// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#include "GitRepository.h"
#include "GitParse.h"

#include "Async/Async.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"

namespace GitCore
{
	namespace
	{
		/** Removes user:password@ from a URL so endpoints can be shown and used as keys safely. */
		FString WithoutCredentials(const FString& Url)
		{
			const int32 Scheme = Url.Find(TEXT("://"));
			if (Scheme == INDEX_NONE)
			{
				return Url;
			}
			const int32 HostStart = Scheme + 3;
			const int32 PathStart = Url.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromStart, HostStart);
			const int32 At = Url.Find(TEXT("@"), ESearchCase::CaseSensitive, ESearchDir::FromStart, HostStart);
			if (At == INDEX_NONE || (PathStart != INDEX_NONE && At > PathStart))
			{
				return Url;
			}
			return Url.Left(HostStart) + Url.Mid(At + 1);
		}

		FGitCall LfsCall(ECallKind Kind, const FString& Remote, TArray<FString> LfsArgs, const FString& Storage = FString())
		{
			FGitCall Call;
			Call.Kind = Kind;
			// Git LFS matches paths internally; literal pathspec mode makes it silently skip work.
			Call.bLiteralPathspecs = false;
			Call.Args = {TEXT("-c"), TEXT("remote.lfsdefault=") + Remote, TEXT("-c"), TEXT("remote.lfspushdefault=") + Remote};
			if (!Storage.IsEmpty())
			{
				Call.Args.Append({TEXT("-c"), TEXT("lfs.storage=") + Storage});
			}
			Call.Args.Add(TEXT("lfs"));
			Call.Args.Append(MoveTemp(LfsArgs));
			return Call;
		}

		/** A new directory of one command's own, deleted with all in it at the end of the scope. */
		struct FScopedTempDirectory
		{
			UE_NONCOPYABLE(FScopedTempDirectory);
			FString Path = FPaths::Combine(FPlatformProcess::UserTempDir(), TEXT("git-workspace-locks-") + FGuid::NewGuid().ToString(EGuidFormats::Digits));
			FScopedTempDirectory() { IFileManager::Get().MakeDirectory(*Path, true); }
			~FScopedTempDirectory() { IFileManager::Get().DeleteDirectory(*Path, false, true); }
		};

		/**
		 * A lock or unlock request. Git LFS rewrites its lock cache file in place after each, with no lock between processes:
		 * two at once can lose an entry or leave a file it then cannot read. So one alongside others keeps its cache in
		 * Scratch, a directory of its own. The shared cache can miss or still list such locks until `git lfs locks --verify`
		 * refreshes it; the plugin never reads that cache.
		 */
		FGitCall LockCall(const FString& Remote, TArray<FString> Args, bool bAlongsideOthers, const FScopedTempDirectory& Scratch)
		{
			return LfsCall(ECallKind::UserNetwork, Remote, MoveTemp(Args), bAlongsideOthers ? Scratch.Path : FString());
		}

		/**
		 * Whether a lock command that failed with these errors never got to the server. Git LFS reports how ssh ended, and
		 * ssh ends with 255 for its own errors, such as not connecting or not signing in; "dial tcp" is a connection that
		 * failed over HTTPS.
		 */
		bool NeverReachedServer(const FString& Errors)
		{
			return Errors.Contains(TEXT("exit status 255"), ESearchCase::CaseSensitive) || Errors.Contains(TEXT("dial tcp"), ESearchCase::CaseSensitive);
		}

		/** A failed lock command as a result, with what ssh said (SshSaid) when ssh failed. */
		FOpResult LockFailure(const FProcessResult& Result, const FString& What, const FString& SshSaid)
		{
			const FString Errors = Result.ErrorText();
			FOpResult Failure = FOpResult::Failure(FGitRepository::DescribeFailure(Result, What), Errors);
			Failure.bUnreached = Result.Exited() && NeverReachedServer(Errors);
			const bool bSshFailed = Errors.Contains(TEXT("exit status 255"), ESearchCase::CaseSensitive);
			if (!SshSaid.IsEmpty())
			{
				Failure.Message = bSshFailed
					? FString::Printf(TEXT("%s failed: the lock server could not be reached over SSH. ssh said: %s"), *What, *SshSaid)
					: FString::Printf(TEXT("%s failed. ssh said: %s"), *What, *SshSaid);
				Failure.Details += TEXT("\nssh: ") + SshSaid;
			}
			else if (bSshFailed)
			{
				Failure.Message = FString::Printf(TEXT("%s failed: the lock server could not be reached over SSH (ssh ended with exit status 255)."), *What);
			}
			return Failure;
		}

		/** Waits Seconds, or until Cancelled() is true, then returns false. */
		bool Pause(double Seconds, TFunctionRef<bool()> Cancelled)
		{
			const double End = FPlatformTime::Seconds() + Seconds;
			for (double Left = Seconds; Left > 0.0; Left = End - FPlatformTime::Seconds())
			{
				if (Cancelled())
				{
					return false;
				}
				FPlatformProcess::Sleep(static_cast<float>(FMath::Min(Left, 0.1)));
			}
			return !Cancelled();
		}

		/**
		 * Sends the Waiting requests up to LockRequestsAtOnce at once, until one does not reach the server, and returns
		 * whether one did not. Then Waiting holds, in order, those that did not reach it and those not sent.
		 */
		bool SendAtOnce(TArray<int32>& Waiting, TFunctionRef<bool()> Cancelled, TFunctionRef<ELockReply(int32 Index, bool bAlongsideOthers)> Work)
		{
			std::atomic<int32> Next{0};
			std::atomic<bool> bMissed{false};
			FCriticalSection Guard;
			TArray<int32> Again;
			TArray<TFuture<void>> Running;
			const int32 Threads = FMath::Min(LockRequestsAtOnce, Waiting.Num());
			for (int32 Thread = 0; Thread < Threads; ++Thread)
			{
				// Each request mostly waits on the server, so each gets a thread of its own rather than a worker of the task graph.
				Running.Add(Async(EAsyncExecution::Thread, [&Waiting, &Next, &bMissed, &Guard, &Again, &Cancelled, &Work]()
				{
					while (!bMissed && !Cancelled())
					{
						const int32 Slot = Next++;
						if (Slot >= Waiting.Num())
						{
							return;
						}
						if (Work(Waiting[Slot], true) == ELockReply::Unreached)
						{
							FScopeLock Lock(&Guard);
							Again.Add(Waiting[Slot]);
							bMissed = true;
						}
					}
				}));
			}
			for (TFuture<void>& Thread : Running)
			{
				Thread.Wait();
			}
			const int32 Sent = FMath::Min(Next.load(), Waiting.Num());
			Again.Sort();
			Again.Append(Waiting.GetData() + Sent, Waiting.Num() - Sent);
			Waiting = MoveTemp(Again);
			return bMissed;
		}
	}

	FProcessResult FGitRepository::RunLockCommand(const FString& Remote, FGitCall Call, const FString& Scratch, FString& OutSshSaid) const
	{
		{
			FScopeLock Guard(&LockNotesGuard);
			const FLockServerNotes* Notes = LockNotes.Find(Remote);
			if (Notes && Notes->bNoLfsTransfer)
			{
				// Asking would cost one more SSH sign-in each time, only to be refused.
				Call.Args.Insert({TEXT("-c"), TEXT("lfs.sshtransfer=never")}, 0);
			}
		}
		// What ssh says when it fails is only in Git LFS's trace: its error says no more than "exit status 255". The trace
		// goes to a file, so the command's output is as usual.
		const FString TraceFile = FPaths::ConvertRelativePathToFull(Scratch / TEXT("trace.txt"));
		Call.Environment.Add(TEXT("GIT_TRACE"), TraceFile);
		const FProcessResult Result = Run(Call);
		FString Trace;
		FFileHelper::LoadFileToString(Trace, *TraceFile, FFileHelper::EHashOptions::None, FILEREAD_Silent);
		const FString Errors = Result.ErrorText();
		OutSshSaid = !Result.Succeeded() && Errors.Contains(TEXT("exit status "), ESearchCase::CaseSensitive) ? ParseSshFailure(Trace) : FString();
		// Over SSH, Git LFS first asks for its own SSH protocol and goes over HTTPS when the server has none, as GitHub has
		// none. A command that got to the server that way shows it, and later ones need not ask.
		if (Result.Exited() && !NeverReachedServer(Errors) && Trace.Contains(TEXT("pure SSH protocol connection failed"), ESearchCase::CaseSensitive))
		{
			FScopeLock Guard(&LockNotesGuard);
			LockNotes.FindOrAdd(Remote).bNoLfsTransfer = true;
		}
		return Result;
	}

	bool FGitRepository::ResolveLockEndpoint(const FString& Remote, FString& OutEndpoint, FString& OutError) const
	{
		const FProcessResult Env = Run(LfsCall(ECallKind::LocalQuick, Remote, {TEXT("env")}));
		if (!Env.Succeeded())
		{
			OutError = DescribeFailure(Env, TEXT("Checking Git LFS"));
			return false;
		}
		TArray<FString> Lines;
		Env.StdoutText().ParseIntoArrayLines(Lines);
		const FString RemotePrefix = TEXT("Endpoint (") + Remote + TEXT(")=");
		FString Endpoint;
		for (const FString& Line : Lines)
		{
			const bool bRemoteLine = Line.StartsWith(RemotePrefix);
			if (bRemoteLine || (Endpoint.IsEmpty() && Line.StartsWith(TEXT("Endpoint="))))
			{
				Endpoint = Line.Mid(bRemoteLine ? RemotePrefix.Len() : 9);
				const int32 Auth = Endpoint.Find(TEXT(" (auth="));
				if (Auth != INDEX_NONE)
				{
					Endpoint.LeftInline(Auth);
				}
				if (bRemoteLine)
				{
					break;
				}
			}
		}
		if (Endpoint.IsEmpty())
		{
			OutError = FString::Printf(TEXT("Git LFS has no lock server for the remote \"%s\"."), *Remote);
			return false;
		}
		OutEndpoint = WithoutCredentials(Endpoint);
		return true;
	}

	bool FGitRepository::VerifyLocks(const FString& Remote, ECallKind Kind, FLockSnapshot& Out) const
	{
		Out.Remote = Remote;
		FString Endpoint;
		if (!ResolveLockEndpoint(Remote, Endpoint, Out.Error))
		{
			return false;
		}
		Out.Endpoint = Endpoint;
		// `locks --verify --json` can exit successfully with partial results after a server
		// error (Git LFS 3.x). Require the plain verification to succeed into a private cache,
		// then read that complete cache as JSON. A shared old cache is never trusted.
		FScopedTempDirectory Cache;
		FString SshSaid;
		const FProcessResult Verified = RunLockCommand(Remote, LfsCall(Kind, Remote, {TEXT("locks"), TEXT("--verify"), TEXT("--remote=") + Remote}, Cache.Path), Cache.Path, SshSaid);
		if (!Verified.Succeeded())
		{
			Out.Error = LockFailure(Verified, TEXT("Checking locks"), SshSaid).Message;
			return false;
		}
		const FProcessResult Cached = Run(LfsCall(ECallKind::LocalQuick, Remote, {TEXT("locks"), TEXT("--verify"), TEXT("--cached"), TEXT("--json"), TEXT("--remote=") + Remote}, Cache.Path));
		TMap<FString, FLockInfo> Locks;
		FString ParseError;
		if (!Cached.Succeeded() || !ParseVerifiedLocks(Cached.StdoutText(), Locks, ParseError))
		{
			Out.Error = Cached.Succeeded() ? ParseError : DescribeFailure(Cached, TEXT("Checking locks"));
			return false;
		}
		// Unlocks sent alongside others start from this cache (see Unlock).
		TArray<uint8> VerifiedCache;
		FFileHelper::LoadFileToArray(VerifiedCache, *(Cache.Path / TEXT("lockcache.db")), FILEREAD_Silent);
		{
			FScopeLock Guard(&LockNotesGuard);
			LockNotes.FindOrAdd(Remote).VerifiedCache = MoveTemp(VerifiedCache);
		}
		Out.ByPath = MoveTemp(Locks);
		Out.bVerified = true;
		Out.VerifiedAtUtc = FDateTime::UtcNow();
		Out.Error.Reset();
		return true;
	}

	FOpResult FGitRepository::Lock(const FString& Remote, const FString& Path, FLockInfo& OutLock, bool bAlongsideOthers) const
	{
		if (!IsSafeRelativePath(Path))
		{
			return FOpResult::Failure(FString::Printf(TEXT("Cannot lock \"%s\": it is not a file in this repository."), *Path));
		}
		FScopedTempDirectory Scratch;
		FString SshSaid;
		const FGitCall Call = LockCall(Remote, {TEXT("lock"), TEXT("--json"), TEXT("--remote=") + Remote, TEXT("--"), Path}, bAlongsideOthers, Scratch);
		const FProcessResult Result = RunLockCommand(Remote, Call, Scratch.Path, SshSaid);
		if (!Result.Succeeded())
		{
			const FString Errors = Result.ErrorText();
			// The errors include the server's address, which may have "409" in it: a request that never got there was not refused.
			if (!NeverReachedServer(Errors) && (Errors.Contains(TEXT("already"), ESearchCase::IgnoreCase) || Errors.Contains(TEXT("409"))))
			{
				return FOpResult::Failure(FString::Printf(TEXT("%s is already locked by someone else."), *FPaths::GetCleanFilename(Path)), Errors);
			}
			return LockFailure(Result, FString::Printf(TEXT("Locking %s"), *FPaths::GetCleanFilename(Path)), SshSaid);
		}
		TArray<FLockInfo> Locks;
		FString ParseError;
		if (!ParseLockResponse(Result.StdoutText(), Locks, ParseError) || Locks.Num() != 1 || Locks[0].Path != Path)
		{
			return FOpResult::Failure(TEXT("The lock server's reply could not be confirmed. Check locks before editing."), ParseError + Result.StdoutText());
		}
		OutLock = MoveTemp(Locks[0]);
		return FOpResult::Success();
	}

	FOpResult FGitRepository::Unlock(const FString& Remote, const FString& LockId, bool bForce, bool bAlongsideOthers) const
	{
		TArray<FString> Args = {TEXT("unlock"), TEXT("--json"), TEXT("--remote=") + Remote, TEXT("--id=") + LockId};
		if (bForce)
		{
			Args.Add(TEXT("--force"));
		}
		FScopedTempDirectory Scratch;
		if (bAlongsideOthers)
		{
			// With an empty cache, Git LFS would first ask the server which file the lock is on: over SSH, one more sign-in.
			// The cache the last verification left has the file.
			TArray<uint8> Seed;
			{
				FScopeLock Guard(&LockNotesGuard);
				if (const FLockServerNotes* Notes = LockNotes.Find(Remote))
				{
					Seed = Notes->VerifiedCache;
				}
			}
			if (!Seed.IsEmpty())
			{
				FFileHelper::SaveArrayToFile(Seed, *(Scratch.Path / TEXT("lockcache.db")));
			}
		}
		FString SshSaid;
		const FProcessResult Result = RunLockCommand(Remote, LockCall(Remote, MoveTemp(Args), bAlongsideOthers, Scratch), Scratch.Path, SshSaid);
		if (!Result.Succeeded())
		{
			return LockFailure(Result, TEXT("Unlocking"), SshSaid);
		}
		return FOpResult::Success();
	}

	bool RunLockRequests(int32 Count, const FCancelTokenPtr& Cancel, TFunctionRef<ELockReply(int32 Index, bool bAlongsideOthers)> Work, double PauseSeconds)
	{
		auto Cancelled = [&Cancel]() { return Cancel.IsValid() && Cancel->IsCancelled(); };
		// Still to send, in order. One that did not reach the server stays first, to go again.
		TArray<int32> Waiting;
		Waiting.Reserve(Count);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Waiting.Add(Index);
		}
		bool bGranted = false;
		// After one did not reach the server, the rest go one at a time: it may have refused so many at once.
		bool bCareful = false;
		// The last one sent did not reach the server.
		bool bMissed = false;
		while (!Waiting.IsEmpty() && !Cancelled())
		{
			if (bGranted && !bCareful && Waiting.Num() > 1)
			{
				bMissed = bCareful = SendAtOnce(Waiting, Cancelled, Work);
				continue;
			}
			if (bMissed && !Pause(PauseSeconds, Cancelled))
			{
				break;
			}
			const ELockReply Reply = Work(Waiting[0], false);
			if (Reply == ELockReply::Unreached)
			{
				if (bMissed)
				{
					return false;
				}
				bMissed = bCareful = true;
				continue;
			}
			Waiting.RemoveAt(0);
			bMissed = false;
			bGranted |= Reply == ELockReply::Granted;
		}
		return true;
	}
}
