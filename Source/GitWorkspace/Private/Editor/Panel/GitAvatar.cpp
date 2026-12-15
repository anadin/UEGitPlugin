// Copyright UEGitPlugin contributors. Distributed under the MIT license.
#include "GitAvatar.h"

#include "Brushes/SlateDynamicImageBrush.h"
#include "HttpModule.h"
#include "IImageWrapperModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/App.h"
#include "Misc/Guid.h"
#include "Modules/ModuleManager.h"
#include "SAvatar.h"
#include "Types/ISlateMetaData.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"

THIRD_PARTY_INCLUDES_START
#include <openssl/sha.h>
THIRD_PARTY_INCLUDES_END

namespace GitAvatar
{
	FString GravatarUrl(const FString& Email)
	{
		const FString Address = Email.TrimStartAndEnd().ToLower();
		int32 At;
		if (!Address.FindChar(TEXT('@'), At) || At == 0 || At == Address.Len() - 1 || Address.EndsWith(TEXT(".invalid")))
		{
			return FString();
		}
		const FTCHARToUTF8 Utf8(*Address);
		uint8 Digest[SHA256_DIGEST_LENGTH];
		SHA256(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length(), Digest);
		// Ask for a miss instead of Gravatar's default image so the local initial stays in place.
		return TEXT("https://gravatar.com/avatar/") + BytesToHex(Digest, sizeof(Digest)).ToLower() + TEXT("?s=64&d=404&r=g");
	}

	/** Only decode small, square photos. Check dimensions before allocating the pixels. */
	static TSharedPtr<FSlateDynamicImageBrush> DecodePhoto(const TArray<uint8>& Data)
	{
		if (Data.IsEmpty() || Data.Num() > 256 * 1024)
		{
			return nullptr;
		}
		IImageWrapperModule& Images = FModuleManager::LoadModuleChecked<IImageWrapperModule>("ImageWrapper");
		const EImageFormat Format = Images.DetectImageFormat(Data.GetData(), Data.Num());
		if (Format != EImageFormat::JPEG && Format != EImageFormat::PNG)
		{
			return nullptr;
		}
		const TSharedPtr<IImageWrapper> Header = Images.CreateImageWrapper(Format);
		if (!Header || !Header->SetCompressed(Data.GetData(), Data.Num()) || Header->GetWidth() != Header->GetHeight()
			|| Header->GetWidth() < 1 || Header->GetWidth() > 256)
		{
			return nullptr;
		}
		FImage Image;
		if (!Images.DecompressImage(Data.GetData(), Data.Num(), Image))
		{
			return nullptr;
		}
		Image.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
		const FName Resource(*(TEXT("GitWorkspace.Avatar.") + FGuid::NewGuid().ToString()));
		const TArray<uint8> Pixels(MoveTemp(Image.RawData));
		TSharedPtr<FSlateDynamicImageBrush> Brush = FSlateDynamicImageBrush::CreateWithImageData(Resource, FVector2D(Image.SizeX, Image.SizeY), Pixels);
		if (Brush)
		{
			Brush->DrawAs = ESlateBrushDrawType::RoundedBox;
		}
		return Brush;
	}

	struct FPhoto : TSharedFromThis<FPhoto>
	{
		FHttpRequestPtr Request;
		TSharedPtr<FSlateDynamicImageBrush> Brush;
		TArray<TWeakPtr<SBox>> Waiting;

		~FPhoto()
		{
			if (Request)
			{
				Request->OnProcessRequestComplete().Unbind();
				Request->CancelRequest();
			}
		}

		void ShowIn(const TSharedRef<SBox>& Box)
		{
			if (Brush)
			{
				// The widget can outlive its cache entry.
				Box->SetContent(SNew(SImage).Image_Lambda([Image = Brush]() { return Image.Get(); }));
			}
			else if (Request)
			{
				Waiting.Add(Box);
			}
		}

		void OnComplete(FHttpRequestPtr, FHttpResponsePtr Response, bool bSucceeded)
		{
			Request.Reset();
			if (bSucceeded && Response && Response->GetResponseCode() == 200)
			{
				Brush = DecodePhoto(Response->GetContent());
				for (const TWeakPtr<SBox>& Weak : Waiting)
				{
					if (const TSharedPtr<SBox> Box = Weak.Pin())
					{
						ShowIn(Box.ToSharedRef());
					}
				}
			}
			Waiting.Reset();
		}
	};

	TSharedPtr<FPhoto> FCache::FindOrRequest(const FString& Url)
	{
		if (Url.IsEmpty() || !FApp::CanEverRender())
		{
			return nullptr;
		}
		if (const TSharedPtr<FPhoto>* Found = Photos.FindAndTouch(Url))
		{
			return *Found;
		}
		const TSharedRef<FPhoto> Photo = MakeShared<FPhoto>();
		Photos.Add(Url, Photo);
		const FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
		Photo->Request = Request;
		Request->SetURL(Url);
		Request->SetVerb(TEXT("GET"));
		Request->SetHeader(TEXT("Accept"), TEXT("image/jpeg, image/png"));
		Request->SetTimeout(8.0f);
		Request->OnProcessRequestComplete().BindSP(Photo, &FPhoto::OnComplete);
		if (!Request->ProcessRequest())
		{
			Photo->Request.Reset();
		}
		return Photo;
	}

	bool FCache::IsLoading(const FString& Url) const
	{
		const TSharedPtr<FPhoto>* Photo = Photos.Find(Url);
		return Photo && (*Photo)->Request.IsValid();
	}

	TSharedRef<SWidget> WithLabel(const FString& Name, const TSharedRef<SWidget>& Label, const FText& Tooltip, const TSharedPtr<FPhoto>& Photo, float Size)
	{
		const FString Trimmed = Name.TrimStartAndEnd();
		const TSharedRef<SBox> Avatar = SNew(SBox)
			.AddMetaData<FTagMetaData>(TEXT("GitPanel.Avatar"))
			.WidthOverride(Size)
			.HeightOverride(Size)
			[
				SNew(SAvatar)
				.Identifier(Trimmed.ToUpper())
				.Description(Trimmed.IsEmpty() ? TEXT("?") : Trimmed)
				.WidthOverride(Size)
				.HeightOverride(Size)
			];
		if (Photo)
		{
			Photo->ShowIn(Avatar);
		}
		return SNew(SHorizontalBox)
			.ToolTipText(Tooltip)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(0.0f, 0.0f, 5.0f, 0.0f)
			[
				Avatar
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.VAlign(VAlign_Center)
			[
				Label
			];
	}
}
