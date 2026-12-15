#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "IDetailCustomization.h"
#include "GameLaunchers.h"
#include "WWModToolsSettings.generated.h"

UCLASS(Config=EditorPerProjectUserSettings, meta=(DisplayName="WW Mod Tools"))
class UWWModToolsSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }
	virtual FName GetSectionName() const override { return TEXT("WWModTools"); }

	virtual void PostInitProperties() override;
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;

	FGameLauncherConfig GetLauncherConfig() const;
	void RefreshModsFolderPreview();

	UPROPERTY(Config, EditAnywhere, Category="Build",
		meta=(DisplayName="RunUAT Path (override)",
			ToolTip="Leave blank to use the engine this project was opened with"))
	FFilePath RunUATOverride;

	UPROPERTY(Config, EditAnywhere, Category="Game",
		meta=(ToolTip="Launcher used to install mods and start Whiskerwood"))
	EWWGameLauncher Launcher = EWWGameLauncher::Auto;

	UPROPERTY(VisibleAnywhere, Transient, Category="Game",
		meta=(DisplayName="Mods Folder",
			EditCondition="Launcher != EWWGameLauncher::Custom", EditConditionHides,
			ToolTip="Detected mods folder for the selected launcher"))
	FString ModsFolderPreview;

	UPROPERTY(Config, EditAnywhere, Category="Game",
		meta=(DisplayName="Mods Folder",
			EditCondition="Launcher == EWWGameLauncher::Custom", EditConditionHides,
			ToolTip="The game's Saved/mods folder"))
	FDirectoryPath CustomModsFolder;

	UPROPERTY(Config, EditAnywhere, Category="Game",
		meta=(DisplayName="Launch Command",
			EditCondition="Launcher == EWWGameLauncher::Custom", EditConditionHides,
			ToolTip="Executable path or URL that starts the game"))
	FString CustomLaunchCommand;
};

class FWWModToolsSettingsCustomization : public IDetailCustomization
{
public:
	static TSharedRef<IDetailCustomization> MakeInstance();
	virtual void CustomizeDetails(IDetailLayoutBuilder& DetailBuilder) override;

private:
	TArray<TSharedPtr<EWWGameLauncher>> LauncherOptions;
};
