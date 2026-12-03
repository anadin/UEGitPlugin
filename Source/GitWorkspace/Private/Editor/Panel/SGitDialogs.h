// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#pragma once

#include "CoreMinimal.h"
#include "Core/GitTypes.h"

/** Small modal dialogs used by the Git panel. In unattended runs they answer Cancel. */
namespace GitWorkspaceDialogs
{
	/** One sentence, an optional list of files and one primary button. True when the user chose it. */
	bool Confirm(const FText& Title, const FText& Message, const TArray<FString>& Paths, const FText& PrimaryLabel);
	/**
	 * Asks before a push creates a branch on the server or changes the branch this one follows
	 * (FPushTarget::NeedsAgreement). True when the user agreed. bCommitFirst: the action commits, then pushes.
	 */
	bool ConfirmPush(const GitCore::FPushTarget& Target, bool bCommitFirst);
	/**
	 * The Git panel's Pull: which remote branch to pull into the branch Into, and how. RemoteBranches lists each
	 * remote's branches; InOutOptions comes in with the ones to show picked. False when cancelled.
	 */
	bool AskPull(const FString& Into, const TMap<FString, TArray<FString>>& RemoteBranches, GitCore::FPullOptions& InOutOptions);
	/**
	 * Asks for one line of text. Validate returns an error to show, or empty text when the value is fine. With
	 * bSpacesAsDashes (branch names), typing a space types a dash, and spaces that come with pasted text become dashes.
	 */
	bool AskForText(const FText& Title, const FText& Prompt, const FText& Hint, FString& InOutValue, TFunction<FText(const FString&)> Validate = nullptr,
		bool bSpacesAsDashes = false);
	/** Asks what to name a stash of the changes to Paths. False when cancelled. */
	bool AskForStashName(const TArray<FString>& Paths, FString& OutName);
	/** For a text box's OnKeyCharHandler: a space typed into it types a dash instead, as Git clients do in branch names. */
	FReply TypeDashForSpace(const FGeometry& Geometry, const FCharacterEvent& Event);
	/** Text as a branch name takes it: trimmed, with its spaces (and other blanks) as dashes. */
	FString SpacesAsDashes(const FString& Text);

	/** While one is alive, Confirm shows nothing: it keeps each question and gives the answer (tests). */
	struct FScopedConfirmAnswer
	{
		explicit FScopedConfirmAnswer(bool bInAnswer);
		~FScopedConfirmAnswer();

		bool bAnswer;
		TArray<FText> Questions;
	};
}
