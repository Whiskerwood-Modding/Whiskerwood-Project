#include "WWModToolsSettings.h"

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
