#include "LoomEditorModule.h"

#include "Brushes/SlateImageBrush.h"
#include "ContentBrowserMenuContexts.h"
#include "DirectoryWatcherModule.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Notifications/NotificationManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "HAL/PlatformProcess.h"
#include "LoomBuild.h"
#include "LoomConfig.h"
#include "LoomConvert.h"
#include "IMessageLogListing.h"
#include "Logging/MessageLog.h"
#include "MessageLogModule.h"
#include "Misc/MessageDialog.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Styling/AppStyle.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateStyleRegistry.h"
#include "ToolMenus.h"
#include "Misc/ConfigCacheIni.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Notifications/SNotificationList.h"
#include "Widgets/SWindow.h"

#define LOCTEXT_NAMESPACE "LoomEditor"

IMPLEMENT_MODULE(FLoomEditorModule, LoomEditor)

namespace
{
	const FName LogName(TEXT("Loom"));
	constexpr float Settle = 0.5f;
}

void FLoomEditorModule::StartupModule()
{
	// Commandlets build when they are told to, with LoomBuild.
	if (IsRunningCommandlet() || !GIsEditor)
	{
		return;
	}
	FMessageLogModule& MessageLog = FModuleManager::LoadModuleChecked<FMessageLogModule>(TEXT("MessageLog"));
	MessageLog.RegisterLogListing(LogName, LOCTEXT("LogLabel", "Loom"));

	// The plug the editor's Plugins window uses, which no style names. The file is the engine's
	// own, used where it is rather than copied into the plugin.
	Style = MakeShared<FSlateStyleSet>(TEXT("LoomEditorStyle"));
	Style->SetContentRoot(FPaths::EngineContentDir() / TEXT("Editor/Slate"));
	Style->Set("Loom.ConnectAgent", new FSlateVectorImageBrush(Style->RootToContentDir(TEXT("Starship/Common/plugins"), TEXT(".svg")), CoreStyleConstants::Icon16x16));
	FSlateStyleRegistry::RegisterSlateStyle(*Style);

	FDirectoryWatcherModule& Watcher = FModuleManager::LoadModuleChecked<FDirectoryWatcherModule>(TEXT("DirectoryWatcher"));
	for (const FString& Dir : FLoomConfig::Load().WatchDirs())
	{
		FDelegateHandle Handle;
		if (Watcher.Get()->RegisterDirectoryChangedCallback_Handle(Dir,
			IDirectoryWatcher::FDirectoryChanged::CreateRaw(this, &FLoomEditorModule::OnContentChanged), Handle))
		{
			WatchHandles.Emplace(Dir, Handle);
		}
	}

	UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateLambda([this]
	{
		FToolMenuOwnerScoped Owner(this);
		FToolMenuSection& Section = UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools"))
			->FindOrAddSection(TEXT("Loom"), LOCTEXT("MenuSection", "Loom"));
		Section.AddMenuEntry(TEXT("LoomBuild"), LOCTEXT("BuildLabel", "Rebuild All Blueprints"),
			LOCTEXT("BuildTooltip", "Rebuild every Blueprint made from a Loom file, even unchanged ones."),
			FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.Refresh"), FUIAction(FExecuteAction::CreateLambda([] { BuildAndShow(true); })));
		Section.AddMenuEntry(TEXT("LoomConnectAgent"), LOCTEXT("ConnectLabel", "Connect an Agent..."),
			LOCTEXT("ConnectTooltip", "Show how to give a coding agent, such as Claude Code, Loom's MCP server for this project."),
			FSlateIcon(Style->GetStyleSetName(), "Loom.ConnectAgent"), FUIAction(FExecuteAction::CreateStatic(&FLoomEditorModule::ShowConnectAgent)));

		// Offered only when everything selected is something Loom can write a source for.
		UToolMenus::Get()->ExtendMenu(TEXT("ContentBrowser.AssetContextMenu"))->AddDynamicSection(TEXT("Loom"),
			FNewToolMenuDelegate::CreateLambda([](UToolMenu* Menu)
		{
			const UContentBrowserAssetContextMenuContext* Context = Menu->FindContext<UContentBrowserAssetContextMenuContext>();
			if (!Context || Context->SelectedAssets.IsEmpty()
				|| Context->SelectedAssets.ContainsByPredicate([](const FAssetData& Asset) { return !FLoomConvert::Converts(Asset.GetClass()); }))
			{
				return;
			}
			const TArray<FAssetData> Selected = Context->SelectedAssets;
			Menu->AddSection(TEXT("Loom"), LOCTEXT("ConvertSection", "Loom")).AddMenuEntry(TEXT("LoomConvert"),
				LOCTEXT("ConvertLabel", "Convert to Loom"),
				LOCTEXT("ConvertTooltip", "Write a Loom source beside each, from what it compiled to. The asset stays as it is until the source changes, and is built from the source after that."),
				FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.Convert"),
				FUIAction(FExecuteAction::CreateLambda([Selected] { ConvertAndShow(Selected); })));
		}));
	}));
}

void FLoomEditorModule::ShutdownModule()
{
	if (!WatchHandles.IsEmpty())
	{
		if (FDirectoryWatcherModule* Watcher = FModuleManager::GetModulePtr<FDirectoryWatcherModule>(TEXT("DirectoryWatcher")))
		{
			for (const TPair<FString, FDelegateHandle>& Pair : WatchHandles)
			{
				if (Pair.Value.IsValid())
				{
					Watcher->Get()->UnregisterDirectoryChangedCallback_Handle(Pair.Key, Pair.Value);
				}
			}
		}
		WatchHandles.Reset();
	}
	if (PendingBuild.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(PendingBuild);
	}
	if (UObjectInitialized())
	{
		UToolMenus::UnRegisterStartupCallback(this);
		UToolMenus::UnregisterOwner(this);
	}
	if (Style.IsValid())
	{
		FSlateStyleRegistry::UnRegisterSlateStyle(*Style);
		Style.Reset();
	}
}

void FLoomEditorModule::OnContentChanged(const TArray<FFileChangeData>& Changes)
{
	const bool bSource = Changes.ContainsByPredicate([](const FFileChangeData& Change) { return Change.Filename.EndsWith(TEXT(".lm")); });
	if (!bSource || PendingBuild.IsValid())
	{
		return;
	}
	PendingBuild = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([this](float)
	{
		PendingBuild.Reset();
		BuildAndShow(false);
		return false;
	}), Settle);
}

TSharedRef<FJsonObject> FLoomEditorModule::BuildAndShow(bool bForce)
{
	const TSharedRef<FJsonObject> Report = FLoomBuild::Run(bForce);
	FMessageLog Log(LogName);
	const TArray<TSharedPtr<FJsonValue>>& Errors = Report->GetArrayField(TEXT("errors"));
	if (!Errors.IsEmpty())
	{
		FMessageLogModule& MessageLog = FModuleManager::LoadModuleChecked<FMessageLogModule>(TEXT("MessageLog"));
		MessageLog.GetLogListing(LogName)->ClearMessages();
	}
	for (const TSharedPtr<FJsonValue>& Value : Errors)
	{
		const TSharedPtr<FJsonObject>& Error = Value->AsObject();
		FString Where = Error->GetStringField(TEXT("file"));
		int32 Line = 0;
		if (Error->TryGetNumberField(TEXT("line"), Line))
		{
			Where += FString::Printf(TEXT(":%d:%d"), Line, (int32)Error->GetNumberField(TEXT("column")));
		}
		Log.Error(FText::FromString(Where.IsEmpty() ? Error->GetStringField(TEXT("message"))
			: Where + TEXT(": ") + Error->GetStringField(TEXT("message"))));
	}
	if (Report->HasField(TEXT("cancelled")))
	{
		Log.Notify(LOCTEXT("Cancelled", "Loom: the build was stopped, and what it had already built is built"));
		return Report;
	}
	if (!Report->GetBoolField(TEXT("ok")))
	{
		Log.Notify(LOCTEXT("Failed", "Loom: the build failed"));
		return Report;
	}
	int32 Built = 0;
	for (const TSharedPtr<FJsonValue>& Value : Report->GetArrayField(TEXT("blueprints")))
	{
		Built += Value->AsObject()->GetStringField(TEXT("status")) == TEXT("built");
	}
	if (Built > 0)
	{
		FNotificationInfo Info(FText::Format(LOCTEXT("Built", "Loom: built {0} {0}|plural(one=Blueprint,other=Blueprints)"), Built));
		Info.ExpireDuration = 3.0f;
		FSlateNotificationManager::Get().AddNotification(Info);
	}
	return Report;
}

/// Whether converting still asks first. Kept per person rather than with the project's settings,
/// since it is a preference of whoever ticked it.
namespace
{
	const TCHAR* ConvertSection = TEXT("Loom");
	const TCHAR* ConvertAsk = TEXT("bAskBeforeConverting");

	bool AsksBeforeConverting()
	{
		bool bAsk = true;
		GConfig->GetBool(ConvertSection, ConvertAsk, bAsk, GEditorPerProjectIni);
		return bAsk;
	}

	/// Says what converting does, once, and answers whether to go on with it.
	bool ConfirmConvert()
	{
		if (!AsksBeforeConverting())
		{
			return true;
		}
		bool bConvert = false;
		TSharedPtr<SCheckBox> Again;
		const TSharedRef<SWindow> Window = SNew(SWindow)
			.Title(LOCTEXT("ConvertTitle", "Convert to Loom"))
			.ClientSize(FVector2D(560, 260))
			.SupportsMinimize(false)
			.SupportsMaximize(false);
		const TWeakPtr<SWindow> WeakWindow = Window;
		const auto Done = [&bConvert, WeakWindow, &Again](bool bGoOn)
		{
			bConvert = bGoOn;
			if (bGoOn && Again.IsValid() && Again->IsChecked())
			{
				GConfig->SetBool(ConvertSection, ConvertAsk, false, GEditorPerProjectIni);
				GConfig->Flush(false, GEditorPerProjectIni);
			}
			if (const TSharedPtr<SWindow> Pinned = WeakWindow.Pin())
			{
				Pinned->RequestDestroyWindow();
			}
			return FReply::Handled();
		};
		Window->SetContent(
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
			.Padding(16.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 12.0f)
				[
					SNew(STextBlock)
					.AutoWrapText(true)
					.Text(LOCTEXT("ConvertWhat", "Converting will replace each Blueprint with one generated by Loom."))
				]
				+ SVerticalBox::Slot()
				.FillHeight(1.0f)
				[
					SNew(STextBlock)
					.AutoWrapText(true)
					.Text(LOCTEXT("ConvertHow",
						"Converting creates a .lm source file, which Loom compiles when you save it. Each compile builds the Blueprint again from the source, so any change you make in the graph is overwritten."))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 16.0f, 0.0f, 0.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.FillWidth(1.0f)
					.VAlign(VAlign_Center)
					[
						SAssignNew(Again, SCheckBox)
						[
							SNew(STextBlock).Text(LOCTEXT("ConvertAgain", "Don't ask again"))
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					[
						SNew(SButton)
						.Text(LOCTEXT("ConvertGo", "Convert"))
						.OnClicked_Lambda([&Done] { return Done(true); })
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.Padding(8.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SButton)
						.Text(LOCTEXT("ConvertCancel", "Cancel"))
						.OnClicked_Lambda([&Done] { return Done(false); })
					]
				]
			]);
		FSlateApplication::Get().AddModalWindow(Window, nullptr);
		return bConvert;
	}
}

void FLoomEditorModule::ConvertAndShow(const TArray<FAssetData>& Assets)
{
	if (!ConfirmConvert())
	{
		return;
	}
	TArray<UObject*> Loaded;
	for (const FAssetData& Asset : Assets)
	{
		if (UObject* Object = Asset.GetAsset())
		{
			Loaded.Add(Object);
		}
	}
	const TSharedRef<FJsonObject> Report = FLoomConvert::Run(Loaded);
	FMessageLogModule& MessageLog = FModuleManager::LoadModuleChecked<FMessageLogModule>(TEXT("MessageLog"));
	MessageLog.GetLogListing(LogName)->ClearMessages();
	FMessageLog Log(LogName);
	for (const TSharedPtr<FJsonValue>& Value : Report->GetArrayField(TEXT("converted")))
	{
		const TSharedPtr<FJsonObject>& Converted = Value->AsObject();
		Log.Info(FText::Format(LOCTEXT("Converted", "{0}: wrote {1}"),
			FText::FromString(Converted->GetStringField(TEXT("path"))), FText::FromString(Converted->GetStringField(TEXT("source")))));
	}
	for (const TSharedPtr<FJsonValue>& Value : Report->GetArrayField(TEXT("refused")))
	{
		const TSharedPtr<FJsonObject>& Refused = Value->AsObject();
		Log.Error(FText::Format(LOCTEXT("Refused", "{0}: {1}"),
			FText::FromString(Refused->GetStringField(TEXT("path"))), FText::FromString(Refused->GetStringField(TEXT("reason")))));
	}
	for (const TSharedPtr<FJsonValue>& Value : Report->GetArrayField(TEXT("errors")))
	{
		Log.Error(FText::FromString(Value->AsString()));
	}
	const int32 Converted = Report->GetArrayField(TEXT("converted")).Num();
	if (Report->GetBoolField(TEXT("ok")))
	{
		FNotificationInfo Info(FText::Format(LOCTEXT("ConvertedNote", "Loom: converted {0} {0}|plural(one=asset,other=assets)"), Converted));
		Info.ExpireDuration = 3.0f;
		FSlateNotificationManager::Get().AddNotification(Info);
	}
	else if (Converted == 0)
	{
		Log.Notify(LOCTEXT("ConvertedNone", "Loom: nothing was converted"));
	}
	else
	{
		// What went wrong is what to say, and the notification carries its own way to the log.
		Log.Notify(FText::Format(LOCTEXT("ConvertFailed", "Loom: {0} of {1} assets {0}|plural(one=was,other=were) not converted"),
			Assets.Num() - Converted, Assets.Num()));
	}
}

void FLoomEditorModule::ShowConnectAgent()
{
	// What to show comes from loom-mcp itself, which says the same when run from a terminal.
	const FString Program = FLoomBuild::ProgramPath(TEXT("loom-mcp"));
	const FString Params = FString::Printf(TEXT("--setup --json --project \"%s\""),
		*FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()));
	int32 Code = -1;
	FString Stdout;
	FString Stderr;
	TSharedPtr<FJsonObject> Setup;
	FString Error;
	if (!FPaths::FileExists(Program))
	{
		Error = FString::Printf(TEXT("Loom's MCP server is missing from the plugin: no %s"), *Program);
	}
	else if (!FPlatformProcess::ExecProcess(*Program, *Params, &Code, &Stdout, &Stderr))
	{
		Error = FString::Printf(TEXT("cannot run %s"), *Program);
	}
	else if (Code != 0 || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Stdout), Setup) || !Setup.IsValid())
	{
		Error = FString::Printf(TEXT("%s failed (exit %d): %s"), *Program, Code, *Stderr.TrimStartAndEnd());
	}
	if (!Error.IsEmpty())
	{
		FMessageDialog::Open(EAppMsgType::Ok, FText::FromString(Error), LOCTEXT("ConnectTitle", "Connect an Agent"));
		return;
	}

	const FString Config = Setup->GetStringField(TEXT("config"));
	const TSharedRef<SWindow> Window = SNew(SWindow)
		.Title(LOCTEXT("ConnectTitle", "Connect an Agent"))
		.ClientSize(FVector2D(820, 620))
		.SupportsMinimize(false)
		.SupportsMaximize(false);
	const TWeakPtr<SWindow> WeakWindow = Window;

	// Each way of adding the server stands with the thing to copy, so copying is next to what it
	// copies rather than at the foot of the window.
	const auto Section = [](const FText& Heading, const FString& Copied, float Height)
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 4.0f)
			[
				SNew(STextBlock).Text(Heading)
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				[
					SNew(SBox)
					.HeightOverride(Height)
					[
						SNew(SMultiLineEditableTextBox)
						.Text(FText::FromString(Copied))
						.Font(FCoreStyle::GetDefaultFontStyle(TEXT("Mono"), 10))
						.IsReadOnly(true)
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Top)
				.Padding(8.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("Copy", "Copy"))
					.OnClicked_Lambda([Copied]
					{
						FPlatformApplicationMisc::ClipboardCopy(*Copied);
						return FReply::Handled();
					})
				]
			];
	};

	const TSharedPtr<SVerticalBox> Agents = SNew(SVerticalBox);
	for (const TSharedPtr<FJsonValue>& Value : Setup->GetArrayField(TEXT("commands")))
	{
		const TSharedPtr<FJsonObject>& Each = Value->AsObject();
		const FText Heading = FText::FromString(Each->GetStringField(TEXT("agent")));
		Agents->AddSlot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 16.0f)
			[
				Section(Heading, Each->GetStringField(TEXT("command")), 48.0f)
			];
	}

	Window->SetContent(
		SNew(SBorder)
		.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
		.Padding(16.0f)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 16.0f)
			[
				SNew(STextBlock)
				.AutoWrapText(true)
				.Text(LOCTEXT("ConnectWhat", "Add the Loom MCP to your agent, scoped to this project."))
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				Agents.ToSharedRef()
			]
			+ SVerticalBox::Slot()
			.FillHeight(1.0f)
			[
				Section(LOCTEXT("ConnectOther", "Other agents"), Config, 200.0f)
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.HAlign(HAlign_Right)
			.Padding(0.0f, 16.0f, 0.0f, 0.0f)
			[
				SNew(SButton)
				.Text(LOCTEXT("Close", "Close"))
				.OnClicked_Lambda([WeakWindow]
				{
					if (const TSharedPtr<SWindow> Pinned = WeakWindow.Pin())
					{
						Pinned->RequestDestroyWindow();
					}
					return FReply::Handled();
				})
			]
		]);
	FSlateApplication::Get().AddWindow(Window);
}

#undef LOCTEXT_NAMESPACE
