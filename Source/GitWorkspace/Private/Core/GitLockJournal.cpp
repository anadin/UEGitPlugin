// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#include "GitLockJournal.h"
#include "GitParse.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace GitCore
{
	namespace
	{
		bool IsSafeId(const FString& LockId)
		{
			if (LockId.IsEmpty() || LockId.Len() > 128)
			{
				return false;
			}
			for (const TCHAR Character : LockId)
			{
				if (!FChar::IsAlnum(Character) && Character != TEXT('-') && Character != TEXT('_'))
				{
					return false;
				}
			}
			return true;
		}
	}

	FGitLockJournal::FGitLockJournal(FString InCommonDir, FString InWorktreeRoot)
		: CommonDir(MoveTemp(InCommonDir))
		, WorktreeRoot(MoveTemp(InWorktreeRoot))
	{
	}

	FString FGitLockJournal::Directory(const FString& Endpoint) const
	{
		const FTCHARToUTF8 Utf8(*Endpoint);
		uint8 Hash[20];
		FSHA1::HashBuffer(Utf8.Get(), Utf8.Length(), Hash);
		return CommonDir / TEXT("uegit/locks-v2") / BytesToHex(Hash, 20);
	}

	bool FGitLockJournal::Record(const FString& Endpoint, const FLockInfo& Lock, FString& OutError) const
	{
		if (!IsSafeId(Lock.Id))
		{
			OutError = TEXT("The lock server returned an unusable lock id.");
			return false;
		}
		const TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("id"), Lock.Id);
		Json->SetStringField(TEXT("path"), Lock.Path);
		Json->SetStringField(TEXT("endpoint"), Endpoint);
		Json->SetStringField(TEXT("worktree"), WorktreeRoot);
		Json->SetStringField(TEXT("acquired"), FDateTime::UtcNow().ToIso8601());
		return Save(Endpoint, Lock.Id, Json, OutError);
	}

	bool FGitLockJournal::Save(const FString& Endpoint, const FString& LockId, const TSharedRef<FJsonObject>& Json, FString& OutError) const
	{
		FString Text;
		FJsonSerializer::Serialize(Json, TJsonWriterFactory<>::Create(&Text));

		const FString Folder = Directory(Endpoint);
		const FString Final = Folder / (LockId + TEXT(".json"));
		const FString Temporary = Folder / (LockId + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp"));
		IFileManager::Get().MakeDirectory(*Folder, true);
		if (!FFileHelper::SaveStringToFile(Text, *Temporary, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
			!IFileManager::Get().Move(*Final, *Temporary, true, true))
		{
			IFileManager::Get().Delete(*Temporary, false, true, true);
			OutError = FString::Printf(TEXT("Could not write the lock record %s."), *Final);
			return false;
		}
		return true;
	}

	void FGitLockJournal::Remove(const FString& Endpoint, const FString& LockId) const
	{
		if (IsSafeId(LockId))
		{
			IFileManager::Get().Delete(*(Directory(Endpoint) / (LockId + TEXT(".json"))), false, true, true);
		}
	}

	bool FGitLockJournal::IsOurs(const FString& Endpoint, const FString& LockId) const
	{
		return ReadOurs(Endpoint, LockId).IsValid();
	}

	TSharedPtr<FJsonObject> FGitLockJournal::ReadOurs(const FString& Endpoint, const FString& LockId) const
	{
		if (!IsSafeId(LockId))
		{
			return nullptr;
		}
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *(Directory(Endpoint) / (LockId + TEXT(".json")))))
		{
			return nullptr;
		}
		TSharedPtr<FJsonObject> Json;
		FString Worktree;
		return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Json) && Json.IsValid() &&
			Json->TryGetStringField(TEXT("worktree"), Worktree) && Worktree == WorktreeRoot ? Json : nullptr;
	}

	bool FGitLockJournal::SetReleaseCommit(const FString& Endpoint, const FLockInfo& Lock, const FString& Commit, FString& OutError) const
	{
		const TSharedPtr<FJsonObject> Json = ReadOurs(Endpoint, Lock.Id);
		FString Path;
		if (!Json || !Json->TryGetStringField(TEXT("path"), Path) || !Path.Equals(Lock.Path, ESearchCase::CaseSensitive))
		{
			OutError = FString::Printf(TEXT("No local record of the lock on %s."), *Lock.Path);
			return false;
		}
		if (Commit.IsEmpty())
		{
			if (!Json->HasField(TEXT("releaseCommit")))
			{
				return true;
			}
			Json->RemoveField(TEXT("releaseCommit"));
		}
		else
		{
			Json->SetStringField(TEXT("releaseCommit"), Commit);
		}
		return Save(Endpoint, Lock.Id, Json.ToSharedRef(), OutError);
	}

	FString FGitLockJournal::GetReleaseCommit(const FString& Endpoint, const FLockInfo& Lock) const
	{
		const TSharedPtr<FJsonObject> Json = ReadOurs(Endpoint, Lock.Id);
		FString Path;
		FString Commit;
		if (Json && Json->TryGetStringField(TEXT("path"), Path) && Path.Equals(Lock.Path, ESearchCase::CaseSensitive) &&
			Json->TryGetStringField(TEXT("releaseCommit"), Commit) && IsObjectId(Commit))
		{
			return Commit;
		}
		return FString();
	}

	void FGitLockJournal::Prune(const FString& Endpoint, const TSet<FString>& HeldLockIds) const
	{
		TArray<FString> Records;
		IFileManager::Get().FindFiles(Records, *(Directory(Endpoint) / TEXT("*.json")), true, false);
		for (const FString& Record : Records)
		{
			const FString LockId = FPaths::GetBaseFilename(Record);
			if (!HeldLockIds.Contains(LockId) && IsOurs(Endpoint, LockId))
			{
				Remove(Endpoint, LockId);
			}
		}
	}
}
