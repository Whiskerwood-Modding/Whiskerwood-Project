#pragma once

#include "CoreMinimal.h"
#include "GameLaunchers.generated.h"

UENUM()
enum class EWWGameLauncher : uint8
{
	Auto    UMETA(DisplayName="Auto"),
	Steam   UMETA(DisplayName="Steam"),
	GOG     UMETA(DisplayName="GOG Galaxy"),
	Epic    UMETA(DisplayName="Epic Games"),
	Heroic  UMETA(DisplayName="Heroic"),
	Lutris  UMETA(DisplayName="Lutris"),
	Custom  UMETA(DisplayName="Custom"),
};

struct FGameLauncherConfig
{
	EWWGameLauncher Launcher = EWWGameLauncher::Auto;
	FString CustomModsFolder;
	FString CustomLaunchCommand;
};

struct FGameLaunchTarget
{
	EWWGameLauncher ResolvedLauncher = EWWGameLauncher::Auto;
	FString ModsFolder;
	FString Command;
	FString Args;
};

namespace GameLaunchers
{
	const TCHAR* GetDisplayName(EWWGameLauncher Launcher);

	// Launchers available on the current host platform.
	TArray<EWWGameLauncher> GetSupportedLaunchers();

	// Resolves the game's mods folder as a platform-formatted path.
	bool ResolveModsFolder(
		const FGameLauncherConfig& Config,
		FString& OutModsFolder,
		EWWGameLauncher& OutLauncher,
		FString& OutError);

	// Resolves both the mods folder and launch command for the configured launcher.
	bool ResolveLaunch(
		const FGameLauncherConfig& Config,
		FGameLaunchTarget& OutTarget,
		FString& OutError);

	// Launches the game using the configured launcher.
	bool Launch(const FGameLauncherConfig& Config, FString& OutError);
}
