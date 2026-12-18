#include "CoreMinimal.h"
#include "Modules/ModuleInterface.h"
#include "Modules/ModuleManager.h"
#include "ToolMenus.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "ContentBrowserDelegates.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "ISettingsModule.h"
#include "PropertyEditorModule.h"
#include "Editor.h"
#include "Styling/AppStyle.h"
#include "Styling/SlateStyleRegistry.h"
#include "Styling/SlateStyle.h"
#include "Brushes/SlateImageBrush.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"

#include "CookServer.h"
#include "GameLaunchers.h"
#include "NewModDialog.h"
#include "ModActions.h"
#include "WWModToolsSettings.h"

class FWWModToolsModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		RegisterStyle();

		UToolMenus::RegisterStartupCallback(
			FSimpleMulticastDelegate::FDelegate::CreateRaw(
				this, &FWWModToolsModule::RegisterMenus));

		FContentBrowserModule& CBModule =
			FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));

		auto Extender = FContentBrowserMenuExtender_SelectedPaths::CreateStatic(
			&FWWModToolsModule::ExtendPathContextMenu);
		PathExtenderHandle = Extender.GetHandle();
		CBModule.GetAllPathViewContextMenuExtenders().Add(MoveTemp(Extender));

		PreExitHandle = FCoreDelegates::OnPreExit.AddStatic(&CookServer::Shutdown);

		FPropertyEditorModule& PropertyModule =
			FModuleManager::LoadModuleChecked<FPropertyEditorModule>(TEXT("PropertyEditor"));
		PropertyModule.RegisterCustomClassLayout(
			UWWModToolsSettings::StaticClass()->GetFName(),
			FOnGetDetailCustomizationInstance::CreateStatic(
				&FWWModToolsSettingsCustomization::MakeInstance));
	}

	virtual void ShutdownModule() override
	{
		FCoreDelegates::OnPreExit.Remove(PreExitHandle);
		CookServer::Shutdown();

		if (FPropertyEditorModule* PropertyModule =
			FModuleManager::GetModulePtr<FPropertyEditorModule>(TEXT("PropertyEditor")))
		{
			PropertyModule->UnregisterCustomClassLayout(
				UWWModToolsSettings::StaticClass()->GetFName());
		}

		UToolMenus::UnregisterOwner(this);

		if (FContentBrowserModule* CB =
			FModuleManager::GetModulePtr<FContentBrowserModule>(TEXT("ContentBrowser")))
		{
			CB->GetAllPathViewContextMenuExtenders().RemoveAll(
				[H = PathExtenderHandle](const FContentBrowserMenuExtender_SelectedPaths& D)
				{
					return D.GetHandle() == H;
				});
		}

		UnregisterStyle();
	}

private:
	void RegisterMenus()
	{
		FToolMenuOwnerScoped OwnerScoped(this);

		UToolMenus* ToolMenus = UToolMenus::Get();

		UToolMenu* PlayToolbar =
			ToolMenus->ExtendMenu(TEXT("LevelEditor.LevelEditorToolBar.PlayToolBar"));
		FToolMenuSection& PlaySection = PlayToolbar->FindOrAddSection(TEXT("Play"));

		FToolMenuEntry ToolbarEntry = FToolMenuEntry::InitComboButton(
			TEXT("WWModToolsToolbar"),
			FUIAction(),
			FOnGetContent::CreateRaw(this, &FWWModToolsModule::BuildToolbarMenuWidget),
			FText::FromString(TEXT("Mod Tools")),
			FText::FromString(TEXT("Whiskerwood mod tools")),
			FSlateIcon(TEXT("WWModToolsStyle"), TEXT("WWModTools.ToolbarIcon")),
			false,
			TEXT("WWModToolsToolbar"));
		ToolbarEntry.StyleNameOverride = TEXT("CalloutToolbar");
		PlaySection.AddEntry(ToolbarEntry);

		// In installed builds (the distributed modkit), UnrealGame is not shipped so standard
		// Platforms packaging/launch actions cannot work. Pre-register the menu before TurnkeySupport
		// populates it, while leaving source builds untouched.
		static const FName PlatformsMenuName(TEXT("LevelEditor.MainMenu.Platforms"));
		if (FApp::IsEngineInstalled() && !ToolMenus->IsMenuRegistered(PlatformsMenuName))
		{
			UToolMenu* PlatformsMenu = ToolMenus->RegisterMenu(PlatformsMenuName);
			FToolMenuSection& Section = PlatformsMenu->AddSection(
				TEXT("WhiskerwoodModding"),
				FText::FromString(TEXT("Whiskerwood Modding")));
			Section.AddMenuEntry(
				TEXT("UseWWModTools"),
				FText::FromString(TEXT("Use Mod Tools to build mods")),
				FText::FromString(TEXT("Open Mod Tools in the toolbar, or right-click your mod folder in the Content Browser.")),
				FSlateIcon(TEXT("WWModToolsStyle"), TEXT("WWModTools.ToolbarIcon")),
				FUIAction(
					FExecuteAction(),
					FCanExecuteAction::CreateLambda([]() { return false; })));
		}
	}

	void RegisterStyle()
	{
		if (StyleSet.IsValid())
		{
			return;
		}

		const TSharedPtr<IPlugin> Plugin =
			IPluginManager::Get().FindPlugin(TEXT("WWModTools"));
		if (!Plugin.IsValid())
		{
			return;
		}

		StyleSet = MakeShared<FSlateStyleSet>(TEXT("WWModToolsStyle"));
		StyleSet->SetContentRoot(Plugin->GetBaseDir() / TEXT("Resources"));
		StyleSet->Set(
			TEXT("WWModTools.ToolbarIcon"),
			new FSlateImageBrush(StyleSet->RootToContentDir(TEXT("Icon200.png")), FVector2D(20.f, 20.f)));

		FSlateStyleRegistry::RegisterSlateStyle(*StyleSet.Get());
	}

	void UnregisterStyle()
	{
		if (!StyleSet.IsValid())
		{
			return;
		}

		FSlateStyleRegistry::UnRegisterSlateStyle(*StyleSet.Get());
		StyleSet.Reset();
	}

	TSharedRef<SWidget> BuildToolbarMenuWidget()
	{
		FMenuBuilder MenuBuilder(true, nullptr);
		BuildModdingMenu(MenuBuilder);
		return MenuBuilder.MakeWidget();
	}

	static void BuildModActionsMenu(FMenuBuilder& Builder, const FString& ModName)
	{
		FString ModsRoot, ModsRootError;
		const bool bHasModsRoot = ModActions::ResolveModsInstallRoot(ModsRoot, ModsRootError);

		Builder.AddMenuEntry(
			FText::FromString(TEXT("Cook & Install")),
			FText::FromString(bHasModsRoot
				? FString::Printf(TEXT("Cook '%s' and copy to %s"), *ModName, *ModsRoot)
				: ModsRootError),
			FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("MainFrame.PackageProject")),
			FUIAction(FExecuteAction::CreateLambda([ModName]()
			{
				ModActions::CookAndInstallMod(ModName);
			})));

		Builder.AddMenuEntry(
			FText::FromString(TEXT("Cook & Export...")),
			FText::FromString(FString::Printf(TEXT("Cook '%s' and export its .pak and .uplugin to a chosen folder"), *ModName)),
			FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("MainFrame.PackageProject")),
			FUIAction(FExecuteAction::CreateLambda([ModName]()
			{
				ModActions::CookAndExportMod(ModName);
			})));

		Builder.AddMenuEntry(
			FText::FromString(TEXT("Install")),
			FText::FromString(bHasModsRoot
				? FString::Printf(TEXT("Install '%s' to %s (no cook)"), *ModName, *ModsRoot)
				: ModsRootError),
			FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("MainFrame.PackageProject")),
			FUIAction(FExecuteAction::CreateLambda([ModName]()
			{
				ModActions::InstallMod(ModName);
			})));

		Builder.AddMenuEntry(
			FText::FromString(TEXT("Uninstall")),
			FText::FromString(bHasModsRoot
				? FString::Printf(TEXT("Remove '%s' from %s"), *ModName, *ModsRoot)
				: ModsRootError),
			FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("Icons.Delete")),
			FUIAction(FExecuteAction::CreateLambda([ModName]()
			{
				ModActions::UninstallMod(ModName);
			})));

		Builder.AddMenuEntry(
			FText::FromString(TEXT("Update Mod Details...")),
			FText::FromString(FString::Printf(
				TEXT("Edit the name, description, version and author in %s.uplugin"), *ModName)),
			FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("Icons.Edit")),
			FUIAction(FExecuteAction::CreateLambda([ModName]()
			{
				ModActions::UpdateModDetails(ModName);
			})));
	}

	void BuildModdingMenu(FMenuBuilder& Builder)
	{
		Builder.BeginSection(TEXT("WWModsList"), FText::FromString(TEXT("Mods")));
		{
			TArray<FString> ModNames;
			ModActions::GetModFolderNames(ModNames);

			if (ModNames.Num() == 0)
			{
				Builder.AddMenuEntry(
					FText::FromString(TEXT("No mods in /Game/Mods/")),
					FText::FromString(TEXT("Use New Mod... to create a mod")),
					FSlateIcon(),
					FUIAction(
						FExecuteAction(),
						FCanExecuteAction::CreateLambda([]() { return false; })));
			}
			else
			{
				for (const FString& ModName : ModNames)
				{
					Builder.AddSubMenu(
						FText::FromString(ModName),
						FText::FromString(FString::Printf(TEXT("Cook, export, or install '%s'"), *ModName)),
						FNewMenuDelegate::CreateLambda([ModName](FMenuBuilder& SubBuilder)
						{
							BuildModActionsMenu(SubBuilder, ModName);
						}));
				}
			}
		}
		Builder.EndSection();

		Builder.BeginSection(TEXT("WWModGeneral"), FText::FromString(TEXT("Mod Tools")));
		{
			Builder.AddMenuEntry(
				FText::FromString(TEXT("New Mod...")),
				FText::FromString(TEXT("Create a new mod folder with Primary Asset Label and .uplugin")),
				FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([]()
				{
					FModInfo Info;
					if (SNewModDialog::ShowModal(Info, FText::FromString(TEXT("New Mod"))))
					{
						ModActions::CreateMod(Info);
					}
				})));

			const UWWModToolsSettings* Settings = GetDefault<UWWModToolsSettings>();
			FGameLaunchTarget LaunchTarget;
			FString LaunchError;
			const bool bHasLaunch = GameLaunchers::ResolveLaunch(
				Settings->GetLauncherConfig(), LaunchTarget, LaunchError);

			Builder.AddMenuEntry(
				FText::FromString(TEXT("Launch Whiskerwood")),
				FText::FromString(bHasLaunch
					? FString::Printf(TEXT("Launch Whiskerwood (%s)"),
						GameLaunchers::GetDisplayName(LaunchTarget.ResolvedLauncher))
					: LaunchError),
				FSlateIcon(),
				FUIAction(FExecuteAction::CreateStatic(&ModActions::LaunchWhiskerwood)));

			FString ModsRoot, ModsRootError;
			const bool bHasModsRoot = ModActions::ResolveModsInstallRoot(ModsRoot, ModsRootError);

			Builder.AddMenuEntry(
				FText::FromString(TEXT("Open Installed Mods Folder")),
				FText::FromString(bHasModsRoot
					? FString::Printf(TEXT("Open %s"), *ModsRoot)
					: ModsRootError),
				FSlateIcon(),
				FUIAction(FExecuteAction::CreateStatic(&ModActions::OpenInstalledModsDir)));

			Builder.AddMenuEntry(
				FText::FromString(TEXT("Clear Cook Cache...")),
				FText::FromString(TEXT("Delete Saved/Cooked so the next cook starts clean")),
				FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("Icons.Delete")),
				FUIAction(FExecuteAction::CreateStatic(&ModActions::ClearCookCache)));

			Builder.AddMenuEntry(
				FText::FromString(TEXT("Plugin Settings...")),
				FText::FromString(TEXT("Open Whiskerwood Mod Tools settings")),
				FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([]()
				{
					GetMutableDefault<UWWModToolsSettings>()->RefreshModsFolderPreview();
					FModuleManager::LoadModuleChecked<ISettingsModule>(TEXT("Settings"))
						.ShowViewer(TEXT("Editor"), TEXT("Plugins"), TEXT("WWModTools"));
				})));
		}
		Builder.EndSection();
	}

	static TSharedRef<FExtender> ExtendPathContextMenu(const TArray<FString>& SelectedPaths)
	{
		TSharedRef<FExtender> Extender = MakeShared<FExtender>();

		if (SelectedPaths.Num() != 1) return Extender;

		const FString ModName = ModActions::ModNameFromFolderPath(SelectedPaths[0]);
		if (ModName.IsEmpty()) return Extender;

		Extender->AddMenuExtension(
			TEXT("PathViewFolderOptions"),
			EExtensionHook::After,
			nullptr,
			FMenuExtensionDelegate::CreateLambda([ModName](FMenuBuilder& Builder)
			{
				Builder.BeginSection(TEXT("WWModActions"), FText::FromString(TEXT("Whiskerwood Mod Tools")));
				BuildModActionsMenu(Builder, ModName);
				Builder.EndSection();
			}));

		return Extender;
	}

	FDelegateHandle PathExtenderHandle;
	FDelegateHandle PreExitHandle;
	TSharedPtr<FSlateStyleSet> StyleSet;
};

IMPLEMENT_MODULE(FWWModToolsModule, WWModTools)
