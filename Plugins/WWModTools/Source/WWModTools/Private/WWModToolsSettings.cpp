#include "WWModToolsSettings.h"

#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "PropertyHandle.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Text/STextBlock.h"

void UWWModToolsSettings::PostInitProperties()
{
	Super::PostInitProperties();
	RefreshModsFolderPreview();
}

void UWWModToolsSettings::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	RefreshModsFolderPreview();
}

FGameLauncherConfig UWWModToolsSettings::GetLauncherConfig() const
{
	FGameLauncherConfig Config;
	Config.Launcher = Launcher;
	Config.CustomModsFolder = CustomModsFolder.Path;
	Config.CustomLaunchCommand = CustomLaunchCommand;
	return Config;
}

void UWWModToolsSettings::RefreshModsFolderPreview()
{
	FString Folder;
	EWWGameLauncher Resolved = Launcher;
	FString Error;
	if (GameLaunchers::ResolveModsFolder(GetLauncherConfig(), Folder, Resolved, Error))
	{
		ModsFolderPreview = Launcher == EWWGameLauncher::Auto
			? FString::Printf(TEXT("%s (%s)"), *Folder, GameLaunchers::GetDisplayName(Resolved))
			: Folder;
	}
	else
	{
		ModsFolderPreview = Error;
	}
}

TSharedRef<IDetailCustomization> FWWModToolsSettingsCustomization::MakeInstance()
{
	return MakeShared<FWWModToolsSettingsCustomization>();
}

void FWWModToolsSettingsCustomization::CustomizeDetails(IDetailLayoutBuilder& DetailBuilder)
{
	TSharedRef<IPropertyHandle> LauncherHandle =
		DetailBuilder.GetProperty(GET_MEMBER_NAME_CHECKED(UWWModToolsSettings, Launcher));

	LauncherOptions.Reset();
	for (const EWWGameLauncher Supported : GameLaunchers::GetSupportedLaunchers())
	{
		LauncherOptions.Add(MakeShared<EWWGameLauncher>(Supported));
	}

	uint8 CurrentRaw = 0;
	LauncherHandle->GetValue(CurrentRaw);
	const EWWGameLauncher CurrentLauncher = static_cast<EWWGameLauncher>(CurrentRaw);

	TSharedPtr<EWWGameLauncher> InitialItem;
	for (const TSharedPtr<EWWGameLauncher>& Option : LauncherOptions)
	{
		if (*Option == CurrentLauncher)
		{
			InitialItem = Option;
			break;
		}
	}

	IDetailCategoryBuilder& GameCategory = DetailBuilder.EditCategory(TEXT("Game"));
	IDetailPropertyRow& LauncherRow = GameCategory.AddProperty(LauncherHandle);
	LauncherRow.CustomWidget()
	.NameContent()
	[
		LauncherHandle->CreatePropertyNameWidget()
	]
	.ValueContent()
	[
		SNew(SComboBox<TSharedPtr<EWWGameLauncher>>)
		.OptionsSource(&LauncherOptions)
		.InitiallySelectedItem(InitialItem)
		.OnGenerateWidget_Lambda([](TSharedPtr<EWWGameLauncher> Item) -> TSharedRef<SWidget>
		{
			const TCHAR* Name = Item.IsValid() ? GameLaunchers::GetDisplayName(*Item) : TEXT("");
			return SNew(STextBlock)
				.Font(IDetailLayoutBuilder::GetDetailFont())
				.Text(FText::FromString(Name));
		})
		.OnSelectionChanged_Lambda([LauncherHandle](TSharedPtr<EWWGameLauncher> Selected, ESelectInfo::Type)
		{
			if (Selected.IsValid())
			{
				LauncherHandle->SetValue(static_cast<uint8>(*Selected));
			}
		})
		[
			SNew(STextBlock)
			.Font(IDetailLayoutBuilder::GetDetailFont())
			.Text_Lambda([LauncherHandle]()
			{
				uint8 Raw = 0;
				LauncherHandle->GetValue(Raw);
				return FText::FromString(GameLaunchers::GetDisplayName(static_cast<EWWGameLauncher>(Raw)));
			})
		]
	];
}
