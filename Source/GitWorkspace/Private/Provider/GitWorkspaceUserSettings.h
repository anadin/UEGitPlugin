// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "GitWorkspaceUserSettings.generated.h"

/** Per-user preferences for Git Workspace (Editor Preferences > Revision Control > Git Workspace). */
UCLASS(config = EditorPerProjectUserSettings, meta = (DisplayName = "Git Workspace"))
class UGitWorkspaceUserSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UGitWorkspaceUserSettings();

	virtual FName GetContainerName() const override { return TEXT("Editor"); }
	virtual FName GetCategoryName() const override { return TEXT("Revision Control"); }

	/** Copies preferences saved while the plugin was named GitSourceControl, the first time, and reloads them. */
	static void ImportEarlierSettings();
	/** The copy itself, within the config file Ini. True when anything was copied. */
	static bool CopyEarlierSettings(const FString& Ini);

	/** Seconds between automatic status refreshes while the editor is in focus. */
	UPROPERTY(config, EditAnywhere, Category = "Refresh", meta = (ClampMin = "10", ClampMax = "3600"))
	int32 StatusRefreshSeconds = 60;

	/** Seconds between automatic checks of who holds which locks. */
	UPROPERTY(config, EditAnywhere, Category = "Refresh", meta = (ClampMin = "30", ClampMax = "3600"))
	int32 LockRefreshSeconds = 180;

	/** Seconds between automatic fetches from the remote; 0 turns background fetching off. */
	UPROPERTY(config, EditAnywhere, Category = "Refresh", meta = (ClampMin = "0", ClampMax = "86400"))
	int32 BackgroundFetchSeconds = 300;

	/** Submit (Check In) pushes the new commit after committing it. */
	UPROPERTY(config, EditAnywhere, Category = "Submit")
	bool bPushOnSubmit = true;

	/** Pull replays your unpushed commits on top of the pulled ones. Off: it joins both with a merge commit. Also set by the Git panel's Pull dialog. */
	UPROPERTY(config, EditAnywhere, Category = "Pull", meta = (DisplayName = "Rebase instead of merge"))
	bool bPullRebase = true;

	/** Pull sets local changes that are in the way aside and puts them back afterwards. Off: it stops instead. Also set by the Git panel's Pull dialog. */
	UPROPERTY(config, EditAnywhere, Category = "Pull", meta = (DisplayName = "Stash and reapply local changes"))
	bool bPullStash = true;

	/** How many revert backups to keep in Saved/GitSourceControl/Backups. */
	UPROPERTY(config, EditAnywhere, Category = "Backups", meta = (ClampMin = "1", ClampMax = "200"))
	int32 BackupsToKeep = 20;

	/** Days to keep revert backups. */
	UPROPERTY(config, EditAnywhere, Category = "Backups", meta = (ClampMin = "1", ClampMax = "365"))
	int32 BackupDays = 14;

	/** The Git panel lists files in their folders. Off: one list of paths. */
	UPROPERTY(config, EditAnywhere, Category = "Git Panel")
	bool bShowFolders = true;

	/** Request photos for visible commit authors from gravatar.com. Sends a SHA-256 hash of each author's email address. */
	UPROPERTY(config, EditAnywhere, Category = "Git Panel", meta = (DisplayName = "Show Gravatar photos in History"))
	bool bShowGravatarPhotos = false;

	/** Diffs wrap long lines instead of scrolling sideways. */
	UPROPERTY(config, EditAnywhere, Category = "Git Panel")
	bool bWrapDiffLines = false;

	/** Set once the "prompt for check out" suggestion has been shown. */
	UPROPERTY(config)
	bool bOfferedCheckoutPrompt = false;

	/** How the Changes tab shares its height between the Changes and Staged lists (set by dragging the divider). */
	UPROPERTY(config)
	float ChangesListShare = 0.6f;

	UPROPERTY(config)
	float StagedListShare = 0.4f;
};
