// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#pragma once

#include "CoreMinimal.h"
#include "Containers/LruCache.h"

class SWidget;

namespace GitAvatar
{
	struct FPhoto;

	/** An empty URL means the commit has no usable email address. */
	FString GravatarUrl(const FString& Email);

	/** One per History view while photos are enabled. Rows and the byline share requests, images and misses. */
	class FCache
	{
	public:
		TSharedPtr<FPhoto> FindOrRequest(const FString& Url);
		bool IsLoading(const FString& Url) const;

	private:
		TLruCache<FString, TSharedPtr<FPhoto>> Photos{128};
	};

	/** Keep the avatar square even when its label wraps or the column is very narrow. */
	TSharedRef<SWidget> WithLabel(const FString& Name, const TSharedRef<SWidget>& Label, const FText& Tooltip,
		const TSharedPtr<FPhoto>& Photo = nullptr, float Size = 16.0f);
}
