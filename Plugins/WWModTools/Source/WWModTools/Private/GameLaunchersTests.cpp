#if WITH_DEV_AUTOMATION_TESTS

#include "GameLaunchers.h"
#include "WWModToolsSettings.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"

#if PLATFORM_LINUX
#include <cstdlib>
#include <sys/stat.h>

namespace
{
	struct FScopedMockHome
	{
		FString OldHome;
		FString TempHome;

		FScopedMockHome()
		{
			OldHome = FPlatformMisc::GetEnvironmentVariable(TEXT("HOME"));
			TempHome = FPaths::Combine(
				TEXT("/tmp"),
				FString::Printf(TEXT("ww-launchers-test-%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
			IFileManager::Get().MakeDirectory(*TempHome, true);
			setenv("HOME", TCHAR_TO_UTF8(*TempHome), 1);
		}

		~FScopedMockHome()
		{
			if (!OldHome.IsEmpty())
			{
				setenv("HOME", TCHAR_TO_UTF8(*OldHome), 1);
			}
			IFileManager::Get().DeleteDirectory(*TempHome, false, true);
		}

		void ClearHome() const
		{
			IFileManager::Get().DeleteDirectory(*TempHome, false, true);
			IFileManager::Get().MakeDirectory(*TempHome, true);
		}
	};

	bool WriteTextFile(const FString& Path, const FString& Content)
	{
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
		return FFileHelper::SaveStringToFile(Content, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FWWGameLaunchersLinuxTest,
	"WWModTools.GameLaunchers.Linux",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWWGameLaunchersLinuxTest::RunTest(const FString& Parameters)
{
	FScopedMockHome Mock;

	// 0. Supported launchers on Linux exclude Windows-only GOG Galaxy
	{
		const TArray<EWWGameLauncher> Supported = GameLaunchers::GetSupportedLaunchers();
		TestTrue(TEXT("Linux supports Auto"), Supported.Contains(EWWGameLauncher::Auto));
		TestTrue(TEXT("Linux supports Steam"), Supported.Contains(EWWGameLauncher::Steam));
		TestTrue(TEXT("Linux supports Heroic"), Supported.Contains(EWWGameLauncher::Heroic));
		TestTrue(TEXT("Linux supports Lutris"), Supported.Contains(EWWGameLauncher::Lutris));
		TestTrue(TEXT("Linux supports Custom"), Supported.Contains(EWWGameLauncher::Custom));
		TestFalse(TEXT("Linux excludes GOG Galaxy"), Supported.Contains(EWWGameLauncher::GOG));
		TestFalse(TEXT("Linux excludes Epic Games"), Supported.Contains(EWWGameLauncher::Epic));
	}

	// 1. Empty HOME: all detected launchers fail cleanly, GOG reports Windows-only
	{
		FString ModsFolder, Error;
		EWWGameLauncher Resolved = EWWGameLauncher::Auto;
		FGameLauncherConfig Config;

		Config.Launcher = EWWGameLauncher::Auto;
		TestFalse(TEXT("Auto fails when nothing is installed"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));
		TestEqual(TEXT("Auto error"), Error, FString(TEXT("Whiskerwood install not found")));

		Config.Launcher = EWWGameLauncher::Steam;
		TestFalse(TEXT("Steam fails when absent"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));

		Config.Launcher = EWWGameLauncher::Heroic;
		TestFalse(TEXT("Heroic fails when absent"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));

		Config.Launcher = EWWGameLauncher::Lutris;
		TestFalse(TEXT("Lutris fails when absent"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));

		Config.Launcher = EWWGameLauncher::GOG;
		TestFalse(TEXT("GOG fails on Linux"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));
		TestEqual(TEXT("GOG Linux error"), Error, FString(TEXT("GOG Galaxy is only supported on Windows")));

		Config.Launcher = EWWGameLauncher::Epic;
		TestFalse(TEXT("Epic fails on Linux"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));
		TestEqual(TEXT("Epic Linux error"), Error, FString(TEXT("Epic Games is only supported on Windows")));
	}

	// 2. Steam secondary library via libraryfolders.vdf + Proton prefix
	{
		const FString SteamRoot = Mock.TempHome / TEXT(".local/share/Steam");
		const FString Lib2 = Mock.TempHome / TEXT("steam-lib-2");
		const FString SavedDir = Lib2 / TEXT("steamapps/compatdata/2489330/pfx/drive_c/users/steamuser/AppData/Local/Whiskerwood/Saved");
		IFileManager::Get().MakeDirectory(*SavedDir, true);
		WriteTextFile(
			SteamRoot / TEXT("steamapps/libraryfolders.vdf"),
			FString::Printf(TEXT("\"libraryfolders\"\n{\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"%s\"\n\t}\n}\n"), *Lib2));

		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Auto;

		FGameLaunchTarget Target;
		FString Error;
		TestTrue(TEXT("Auto resolves Steam via libraryfolders.vdf"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Auto resolved launcher is Steam"), Target.ResolvedLauncher, EWWGameLauncher::Steam);
		TestEqual(TEXT("Steam launch command"), Target.Command, FString(TEXT("steam://rungameid/2489330")));
		TestEqual(TEXT("Steam mods folder"), Target.ModsFolder, SavedDir / TEXT("mods"));

		// Verify settings preview reflects Auto vs explicit Steam
		UWWModToolsSettings* Settings = NewObject<UWWModToolsSettings>();
		Settings->Launcher = EWWGameLauncher::Auto;
		Settings->RefreshModsFolderPreview();
		TestEqual(TEXT("Auto preview shows launcher name"), Settings->ModsFolderPreview, FString::Printf(TEXT("%s (Steam)"), *(SavedDir / TEXT("mods"))));

		Settings->Launcher = EWWGameLauncher::Steam;
		Settings->RefreshModsFolderPreview();
		TestEqual(TEXT("Explicit Steam preview shows path only"), Settings->ModsFolderPreview, SavedDir / TEXT("mods"));
	}

	// 3. Flatpak Steam with appmanifest only (no compatdata/pfx yet)
	{
		Mock.ClearHome();
		const FString FlatpakSteam = Mock.TempHome / TEXT(".var/app/com.valvesoftware.Steam/.local/share/Steam");
		WriteTextFile(FlatpakSteam / TEXT("steamapps/appmanifest_2489330.acf"), TEXT("\"AppState\" {}"));

		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Auto;

		FString ModsFolder, Error;
		EWWGameLauncher Resolved = EWWGameLauncher::Auto;
		TestTrue(TEXT("Flatpak Steam resolves from manifest"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));
		TestEqual(TEXT("Flatpak Steam resolved launcher"), Resolved, EWWGameLauncher::Steam);
		TestEqual(
			TEXT("Flatpak Steam mods folder"),
			ModsFolder,
			FlatpakSteam / TEXT("steamapps/compatdata/2489330/pfx/drive_c/users/steamuser/AppData/Local/Whiskerwood/Saved/mods"));
	}

	// 4. Heroic (native + missing prefix error + Flatpak)
	{
		Mock.ClearHome();
		const FString HeroicConfig = Mock.TempHome / TEXT(".config/heroic");
		const FString HeroicPrefix = Mock.TempHome / TEXT("Prefixes/Whiskerwood");
		const FString HeroicSaved = HeroicPrefix / TEXT("drive_c/users/wineuser/AppData/Local/Whiskerwood/Saved");
		IFileManager::Get().MakeDirectory(*HeroicSaved, true);

		WriteTextFile(
			HeroicConfig / TEXT("gog_store/installed.json"),
			TEXT("{\"installed\":[{\"appName\":\"1924240273\",\"install_path\":\"/games/Whiskerwood\"}]}"));

		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Heroic;
		FGameLaunchTarget Target;
		FString Error;
		TestFalse(TEXT("Heroic fails without GamesConfig prefix"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Heroic missing prefix error"), Error, FString(TEXT("Heroic Wine prefix not found for Whiskerwood")));

		WriteTextFile(
			HeroicConfig / TEXT("GamesConfig/1924240273.json"),
			FString::Printf(TEXT("{\"1924240273\":{\"winePrefix\":\"%s\"}}"), *HeroicPrefix));

		Config.Launcher = EWWGameLauncher::Auto;
		TestTrue(TEXT("Auto resolves Heroic"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Auto resolved launcher is Heroic"), Target.ResolvedLauncher, EWWGameLauncher::Heroic);
		TestEqual(TEXT("Heroic launch command"), Target.Command, FString(TEXT("heroic://launch/gog/1924240273")));
		TestEqual(TEXT("Heroic mods folder"), Target.ModsFolder, HeroicSaved / TEXT("mods"));

		// Flatpak Heroic
		Mock.ClearHome();
		const FString FlatpakHeroic = Mock.TempHome / TEXT(".var/app/com.heroicgameslauncher.hgl/config/heroic");
		IFileManager::Get().MakeDirectory(*HeroicSaved, true);
		WriteTextFile(
			FlatpakHeroic / TEXT("gog_store/installed.json"),
			TEXT("{\"installed\":[{\"appName\":\"1924240273\",\"install_path\":\"/games/Whiskerwood\"}]}"));
		WriteTextFile(
			FlatpakHeroic / TEXT("GamesConfig/1924240273.json"),
			FString::Printf(TEXT("{\"1924240273\":{\"winePrefix\":\"%s\"}}"), *HeroicPrefix));

		Config.Launcher = EWWGameLauncher::Heroic;
		TestTrue(TEXT("Flatpak Heroic resolves"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Flatpak Heroic mods folder"), Target.ModsFolder, HeroicSaved / TEXT("mods"));

		// Epic (Legendary) install in Heroic
		Mock.ClearHome();
		IFileManager::Get().MakeDirectory(*HeroicSaved, true);
		WriteTextFile(
			HeroicConfig / TEXT("legendaryConfig/legendary/installed.json"),
			TEXT("{\"WhiskerwoodEpicApp\":{\"install_path\":\"/games/Whiskerwood\",\"executable\":\"Whiskerwood.exe\",\"title\":\"Whiskerwood\"}}"));
		WriteTextFile(
			HeroicConfig / TEXT("GamesConfig/WhiskerwoodEpicApp.json"),
			FString::Printf(TEXT("{\"WhiskerwoodEpicApp\":{\"winePrefix\":\"%s\"}}"), *HeroicPrefix));

		Config.Launcher = EWWGameLauncher::Heroic;
		TestTrue(TEXT("Heroic Epic (Legendary) resolves"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Heroic Epic launch command"), Target.Command, FString(TEXT("heroic://launch/legendary/WhiskerwoodEpicApp")));
		TestEqual(TEXT("Heroic Epic mods folder"), Target.ModsFolder, HeroicSaved / TEXT("mods"));
	}

	// 5. Lutris (native + Flatpak)
	{
		Mock.ClearHome();
		const FString LutrisPrefix = Mock.TempHome / TEXT("LutrisPfx/whiskerwood");
		const FString LutrisSaved = LutrisPrefix / TEXT("drive_c/users/lutrisuser/AppData/Local/Whiskerwood/Saved");
		IFileManager::Get().MakeDirectory(*LutrisSaved, true);

		WriteTextFile(
			Mock.TempHome / TEXT(".local/share/lutris/games/whiskerwood-1700000000.yml"),
			FString::Printf(TEXT("game:\n  exe: /games/Whiskerwood/Whiskerwood.exe\n  prefix: %s\n"), *LutrisPrefix));

		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Auto;
		FGameLaunchTarget Target;
		FString Error;
		TestTrue(TEXT("Auto resolves Lutris"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Auto resolved launcher is Lutris"), Target.ResolvedLauncher, EWWGameLauncher::Lutris);
		TestEqual(TEXT("Lutris launch command strips timestamp"), Target.Command, FString(TEXT("lutris:rungame/whiskerwood")));
		TestEqual(TEXT("Lutris mods folder"), Target.ModsFolder, LutrisSaved / TEXT("mods"));

		// Flatpak Lutris
		Mock.ClearHome();
		IFileManager::Get().MakeDirectory(*LutrisSaved, true);
		WriteTextFile(
			Mock.TempHome / TEXT(".var/app/net.lutris.Lutris/data/lutris/games/whiskerwood-gog-1711111111.yml"),
			FString::Printf(TEXT("game:\n  exe: /games/Whiskerwood/Whiskerwood.exe\n  prefix: %s\n"), *LutrisPrefix));

		Config.Launcher = EWWGameLauncher::Lutris;
		TestTrue(TEXT("Flatpak Lutris resolves"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Flatpak Lutris slug"), Target.Command, FString(TEXT("lutris:rungame/whiskerwood-gog")));
	}

	// 6. Custom launcher (empty, folder-only, script with args, missing exe, URI)
	{
		Mock.ClearHome();
		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Custom;

		FString ModsFolder, Error;
		EWWGameLauncher Resolved = EWWGameLauncher::Auto;
		FGameLaunchTarget Target;

		TestFalse(TEXT("Custom mods folder fails when empty"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));
		TestEqual(TEXT("Custom mods folder error"), Error, FString(TEXT("Custom mods folder is not set")));

		TestFalse(TEXT("Custom launch fails when empty"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Custom launch error"), Error, FString(TEXT("Custom launch command is not set")));

		// Folder only: ResolveModsFolder succeeds, ResolveLaunch still fails
		Config.CustomModsFolder = Mock.TempHome / TEXT("custom-mods");
		TestTrue(TEXT("Custom mods folder works without launch command"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));
		TestEqual(TEXT("Custom mods folder value"), ModsFolder, Config.CustomModsFolder);
		TestFalse(TEXT("Custom launch still fails when command empty"), GameLaunchers::ResolveLaunch(Config, Target, Error));

		// Missing binary fails cleanly on Launch
		Config.CustomLaunchCommand = Mock.TempHome / TEXT("does-not-exist.sh");
		TestFalse(TEXT("Custom missing binary fails on Launch"), GameLaunchers::Launch(Config, Error));
		TestTrue(TEXT("Missing binary error mentions command"), Error.StartsWith(TEXT("Launch command not found:")));

		// URI scheme preserved
		Config.CustomLaunchCommand = TEXT("steam://rungameid/2489330");
		TestTrue(TEXT("Custom URI resolves"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Custom URI command"), Target.Command, FString(TEXT("steam://rungameid/2489330")));
		TestTrue(TEXT("Custom URI args empty"), Target.Args.IsEmpty());

		// Real script in a path with spaces + arguments
		const FString ScriptPath = Mock.TempHome / TEXT("dir with spaces/run game.sh");
		const FString MarkerPath = Mock.TempHome / TEXT("launched.txt");
		WriteTextFile(ScriptPath, FString::Printf(TEXT("#!/bin/sh\nprintf '%%s' \"$*\" > \"%s\"\n"), *MarkerPath));
		chmod(TCHAR_TO_UTF8(*ScriptPath), 0755);

		Config.CustomLaunchCommand = FString::Printf(TEXT("\"%s\" --foo bar"), *ScriptPath);
		TestTrue(TEXT("Custom script launches"), GameLaunchers::Launch(Config, Error));

		// Wait briefly for the detached shell script to write the marker file
		FString MarkerText;
		for (int32 i = 0; i < 50 && !FPaths::FileExists(MarkerPath); ++i)
		{
			FPlatformProcess::Sleep(0.05f);
		}
		TestTrue(TEXT("Custom script wrote marker file"), FFileHelper::LoadFileToString(MarkerText, *MarkerPath));
		TestEqual(TEXT("Custom script received args"), MarkerText, FString(TEXT("--foo bar")));
	}

	return true;
}

#endif // PLATFORM_LINUX

#if PLATFORM_WINDOWS
#include <cstdlib>
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/HideWindowsPlatformTypes.h"

namespace
{
	struct FScopedWinEnvVar
	{
		FString Name;
		FString OldValue;

		FScopedWinEnvVar(const TCHAR* InName, const FString& NewValue)
			: Name(InName)
			, OldValue(FPlatformMisc::GetEnvironmentVariable(InName))
		{
			_wputenv_s(*Name, *NewValue);
		}

		~FScopedWinEnvVar()
		{
			_wputenv_s(*Name, *OldValue);
		}
	};

	struct FScopedWinTempDir
	{
		FString Dir;

		FScopedWinTempDir()
		{
			Dir = FPaths::ConvertRelativePathToFull(
				FPaths::Combine(
					FPlatformProcess::UserTempDir(),
					FString::Printf(TEXT("ww-launchers-test-%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits))));
			FPaths::MakePlatformFilename(Dir);
			IFileManager::Get().MakeDirectory(*Dir, true);
		}

		~FScopedWinTempDir()
		{
			IFileManager::Get().DeleteDirectory(*Dir, false, true);
		}
	};

	bool WriteWinTextFile(const FString& Path, const FString& Content)
	{
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
		return FFileHelper::SaveStringToFile(Content, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	struct FScopedHklmString
	{
		FString SubKey;
		FString ValueName;
		bool bCreatedKey = false;
		bool bHadOldValue = false;
		FString OldValue;
		bool bValid = false;

		FScopedHklmString(const FString& InSubKey, const FString& InValueName, const FString& NewValue)
			: SubKey(InSubKey)
			, ValueName(InValueName)
		{
			bHadOldValue = FWindowsPlatformMisc::QueryRegKey(HKEY_LOCAL_MACHINE, *SubKey, *ValueName, OldValue);

			HKEY Key = nullptr;
			DWORD Disposition = 0;
			if (RegCreateKeyExW(
				HKEY_LOCAL_MACHINE, *SubKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &Key, &Disposition) == ERROR_SUCCESS)
			{
				bCreatedKey = (Disposition == REG_CREATED_NEW_KEY);
				const DWORD ByteSize = static_cast<DWORD>((NewValue.Len() + 1) * sizeof(TCHAR));
				bValid = RegSetValueExW(
					Key, *ValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(*NewValue), ByteSize) == ERROR_SUCCESS;
				RegCloseKey(Key);
			}
		}

		~FScopedHklmString()
		{
			if (!bValid)
			{
				return;
			}
			if (bCreatedKey)
			{
				RegDeleteKeyW(HKEY_LOCAL_MACHINE, *SubKey);
			}
			else if (bHadOldValue)
			{
				HKEY Key = nullptr;
				if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, *SubKey, 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
				{
					const DWORD ByteSize = static_cast<DWORD>((OldValue.Len() + 1) * sizeof(TCHAR));
					RegSetValueExW(Key, *ValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(*OldValue), ByteSize);
					RegCloseKey(Key);
				}
			}
			else
			{
				HKEY Key = nullptr;
				if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, *SubKey, 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
				{
					RegDeleteValueW(Key, *ValueName);
					RegCloseKey(Key);
				}
			}
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FWWGameLaunchersWindowsTest,
	"WWModTools.GameLaunchers.Windows",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWWGameLaunchersWindowsTest::RunTest(const FString& Parameters)
{
	FScopedWinTempDir Temp;
	const FString MockLocalAppData = Temp.Dir / TEXT("LocalAppData");
	const FString MockAppData = Temp.Dir / TEXT("AppData");
	const FString MockProgramData = Temp.Dir / TEXT("ProgramData");
	IFileManager::Get().MakeDirectory(*MockLocalAppData, true);
	IFileManager::Get().MakeDirectory(*MockAppData, true);
	IFileManager::Get().MakeDirectory(*MockProgramData, true);

	FScopedWinEnvVar LocalAppDataGuard(TEXT("LOCALAPPDATA"), MockLocalAppData);
	FScopedWinEnvVar AppDataGuard(TEXT("APPDATA"), MockAppData);
	FScopedWinEnvVar ProgramDataGuard(TEXT("PROGRAMDATA"), MockProgramData);

	FString ExpectedModsFolder = FPaths::ConvertRelativePathToFull(MockLocalAppData / TEXT("Whiskerwood/Saved/mods"));
	FPaths::MakePlatformFilename(ExpectedModsFolder);

	// 0. Supported launchers on Windows exclude Linux-only Lutris
	{
		const TArray<EWWGameLauncher> Supported = GameLaunchers::GetSupportedLaunchers();
		TestTrue(TEXT("Windows supports Auto"), Supported.Contains(EWWGameLauncher::Auto));
		TestTrue(TEXT("Windows supports Steam"), Supported.Contains(EWWGameLauncher::Steam));
		TestTrue(TEXT("Windows supports GOG Galaxy"), Supported.Contains(EWWGameLauncher::GOG));
		TestTrue(TEXT("Windows supports Epic Games"), Supported.Contains(EWWGameLauncher::Epic));
		TestTrue(TEXT("Windows supports Heroic"), Supported.Contains(EWWGameLauncher::Heroic));
		TestTrue(TEXT("Windows supports Custom"), Supported.Contains(EWWGameLauncher::Custom));
		TestFalse(TEXT("Windows excludes Lutris"), Supported.Contains(EWWGameLauncher::Lutris));
	}

	// 1. Lutris fails cleanly on Windows
	{
		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Lutris;
		FString ModsFolder, Error;
		EWWGameLauncher Resolved = EWWGameLauncher::Auto;
		TestFalse(TEXT("Lutris fails on Windows"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));
		TestEqual(TEXT("Lutris Windows error"), Error, FString(TEXT("Lutris is only supported on Linux")));
	}

	// 2. Explicit Steam resolves %LOCALAPPDATA%\Whiskerwood\Saved\mods and steam:// URL
	{
		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Steam;
		FGameLaunchTarget Target;
		FString Error;
		TestTrue(TEXT("Steam resolves on Windows"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Steam resolved launcher"), Target.ResolvedLauncher, EWWGameLauncher::Steam);
		TestEqual(TEXT("Steam launch command"), Target.Command, FString(TEXT("steam://rungameid/2489330")));
		TestEqual(TEXT("Steam mods folder"), Target.ModsFolder, ExpectedModsFolder);

		UWWModToolsSettings* Settings = NewObject<UWWModToolsSettings>();
		Settings->Launcher = EWWGameLauncher::Steam;
		Settings->RefreshModsFolderPreview();
		TestEqual(TEXT("Steam settings preview"), Settings->ModsFolderPreview, ExpectedModsFolder);
	}

	// 3. Heroic on Windows via %APPDATA%\heroic\gog_store\installed.json
	{
		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Heroic;
		FGameLaunchTarget Target;
		FString Error;
		TestFalse(TEXT("Heroic fails when not installed"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Heroic missing error"), Error, FString(TEXT("Heroic install of Whiskerwood not found")));

		WriteWinTextFile(
			MockAppData / TEXT("heroic/gog_store/installed.json"),
			TEXT("{\"installed\":[{\"appName\":\"1924240273\",\"install_path\":\"C:\\\\Games\\\\Whiskerwood\"}]}"));

		TestTrue(TEXT("Heroic resolves on Windows"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Heroic resolved launcher"), Target.ResolvedLauncher, EWWGameLauncher::Heroic);
		TestEqual(TEXT("Heroic launch command"), Target.Command, FString(TEXT("heroic://launch/gog/1924240273")));
		TestEqual(TEXT("Heroic mods folder"), Target.ModsFolder, ExpectedModsFolder);

		// Epic (Legendary) install in Heroic on Windows
		IFileManager::Get().Delete(*(MockAppData / TEXT("heroic/gog_store/installed.json")));
		WriteWinTextFile(
			MockAppData / TEXT("heroic/legendaryConfig/legendary/installed.json"),
			TEXT("{\"WhiskerwoodEpicApp\":{\"install_path\":\"C:\\\\Games\\\\Whiskerwood\",\"executable\":\"Whiskerwood.exe\",\"title\":\"Whiskerwood\"}}"));

		TestTrue(TEXT("Heroic Epic resolves on Windows"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Heroic Epic launch command"), Target.Command, FString(TEXT("heroic://launch/legendary/WhiskerwoodEpicApp")));
		TestEqual(TEXT("Heroic Epic mods folder"), Target.ModsFolder, ExpectedModsFolder);
	}

	// 3b. Epic Games Launcher on Windows via %PROGRAMDATA%\Epic\EpicGamesLauncher\Data\Manifests\*.item
	{
		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Epic;
		FGameLaunchTarget Target;
		FString Error;
		TestFalse(TEXT("Epic fails when not installed"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Epic missing error"), Error, FString(TEXT("Epic Games install of Whiskerwood not found")));

		WriteWinTextFile(
			MockProgramData / TEXT("Epic/EpicGamesLauncher/Data/Manifests/whiskerwood.item"),
			TEXT("{\"DisplayName\":\"Whiskerwood\",\"InstallLocation\":\"C:\\\\Games\\\\Whiskerwood\",\"LaunchExecutable\":\"Whiskerwood.exe\",\"CatalogNamespace\":\"ns123\",\"CatalogItemId\":\"item456\",\"AppName\":\"app789\"}"));

		TestTrue(TEXT("Epic resolves on Windows"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Epic resolved launcher"), Target.ResolvedLauncher, EWWGameLauncher::Epic);
		TestEqual(
			TEXT("Epic launch command"),
			Target.Command,
			FString(TEXT("com.epicgames.launcher://apps/ns123%3Aitem456%3Aapp789?action=launch&silent=true")));
		TestEqual(TEXT("Epic mods folder"), Target.ModsFolder, ExpectedModsFolder);
	}

	// 4. GOG Galaxy on Windows via registry (GalaxyClient.exe and direct exe fallback)
	{
		const FString GogInstallDir = Temp.Dir / TEXT("GogWhiskerwood");
		const FString GogClientDir = Temp.Dir / TEXT("GogGalaxy");
		FString ExpectedExe = FPaths::ConvertRelativePathToFull(GogInstallDir / TEXT("Whiskerwood.exe"));
		FPaths::MakePlatformFilename(ExpectedExe);
		FString ExpectedGalaxy = FPaths::ConvertRelativePathToFull(GogClientDir / TEXT("GalaxyClient.exe"));
		FPaths::MakePlatformFilename(ExpectedGalaxy);

		WriteWinTextFile(ExpectedExe, TEXT(""));

		FScopedHklmString GameKey(
			TEXT("SOFTWARE\\WOW6432Node\\GOG.com\\Games\\1924240273"),
			TEXT("path"),
			GogInstallDir);
		if (GameKey.bValid)
		{
			FScopedHklmString ClientKey(
				TEXT("SOFTWARE\\WOW6432Node\\GOG.com\\GalaxyClient\\paths"),
				TEXT("client"),
				GogClientDir);

			FGameLauncherConfig Config;
			Config.Launcher = EWWGameLauncher::GOG;
			FGameLaunchTarget Target;
			FString Error;

			// Without GalaxyClient.exe: falls back to Whiskerwood.exe directly
			TestTrue(TEXT("GOG resolves without GalaxyClient.exe"), GameLaunchers::ResolveLaunch(Config, Target, Error));
			TestEqual(TEXT("GOG resolved launcher"), Target.ResolvedLauncher, EWWGameLauncher::GOG);
			TestEqual(TEXT("GOG mods folder"), Target.ModsFolder, ExpectedModsFolder);
			TestEqual(TEXT("GOG fallback exe"), Target.Command, ExpectedExe);
			TestTrue(TEXT("GOG fallback args empty"), Target.Args.IsEmpty());

			// With GalaxyClient.exe: launches through GalaxyClient.exe
			WriteWinTextFile(ExpectedGalaxy, TEXT(""));
			TestTrue(TEXT("GOG resolves with GalaxyClient.exe"), GameLaunchers::ResolveLaunch(Config, Target, Error));
			TestEqual(TEXT("GOG GalaxyClient exe"), Target.Command, ExpectedGalaxy);
			TestEqual(
				TEXT("GOG GalaxyClient args"),
				Target.Args,
				FString::Printf(TEXT("/command=runGame /gameId=1924240273 /path=\"%s\""), *GogInstallDir));
		}
		else
		{
			AddInfo(TEXT("Skipped HKLM GOG registry mock (not running elevated)"));
		}
	}

	// 5. Custom launcher (empty, folder-only, missing exe, URI, real .bat script with spaces and args)
	{
		FGameLauncherConfig Config;
		Config.Launcher = EWWGameLauncher::Custom;
		FString ModsFolder, Error;
		EWWGameLauncher Resolved = EWWGameLauncher::Auto;
		FGameLaunchTarget Target;

		TestFalse(TEXT("Custom mods folder fails when empty"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));
		TestEqual(TEXT("Custom mods folder error"), Error, FString(TEXT("Custom mods folder is not set")));

		TestFalse(TEXT("Custom launch fails when empty"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Custom launch error"), Error, FString(TEXT("Custom launch command is not set")));

		FString CustomMods = FPaths::ConvertRelativePathToFull(Temp.Dir / TEXT("custom-mods"));
		FPaths::MakePlatformFilename(CustomMods);
		Config.CustomModsFolder = CustomMods;
		TestTrue(TEXT("Custom mods folder works without launch command"), GameLaunchers::ResolveModsFolder(Config, ModsFolder, Resolved, Error));
		TestEqual(TEXT("Custom mods folder value"), ModsFolder, CustomMods);

		Config.CustomLaunchCommand = Temp.Dir / TEXT("does-not-exist.bat");
		TestFalse(TEXT("Custom missing binary fails on Launch"), GameLaunchers::Launch(Config, Error));
		TestTrue(TEXT("Missing binary error mentions command"), Error.StartsWith(TEXT("Launch command not found:")));

		Config.CustomLaunchCommand = TEXT("steam://rungameid/2489330");
		TestTrue(TEXT("Custom URI resolves"), GameLaunchers::ResolveLaunch(Config, Target, Error));
		TestEqual(TEXT("Custom URI command"), Target.Command, FString(TEXT("steam://rungameid/2489330")));

		FString ScriptPath = FPaths::ConvertRelativePathToFull(Temp.Dir / TEXT("dir with spaces/run game.bat"));
		FPaths::MakePlatformFilename(ScriptPath);
		FString MarkerPath = FPaths::ConvertRelativePathToFull(Temp.Dir / TEXT("launched.txt"));
		FPaths::MakePlatformFilename(MarkerPath);
		WriteWinTextFile(ScriptPath, FString::Printf(TEXT("@echo off\r\necho %%*>\"%s\"\r\n"), *MarkerPath));

		Config.CustomLaunchCommand = FString::Printf(TEXT("\"%s\" --foo bar"), *ScriptPath);
		TestTrue(TEXT("Custom .bat script launches"), GameLaunchers::Launch(Config, Error));

		FString MarkerText;
		for (int32 i = 0; i < 60 && !FPaths::FileExists(MarkerPath); ++i)
		{
			FPlatformProcess::Sleep(0.05f);
		}
		TestTrue(TEXT("Custom .bat script wrote marker file"), FFileHelper::LoadFileToString(MarkerText, *MarkerPath));
		TestEqual(TEXT("Custom .bat script received args"), MarkerText.TrimStartAndEnd(), FString(TEXT("--foo bar")));
	}

	return true;
}

#endif // PLATFORM_WINDOWS
#endif // WITH_DEV_AUTOMATION_TESTS
