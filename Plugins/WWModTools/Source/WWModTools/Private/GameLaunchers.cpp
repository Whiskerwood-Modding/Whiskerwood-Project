#include "GameLaunchers.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
	const TCHAR* SteamAppId = TEXT("2489330");
	const TCHAR* GogProductId = TEXT("1924240273");
	const TCHAR* GameExe = TEXT("Whiskerwood.exe");

	FString FormatModsPath(const FString& Path)
	{
		FString Full = FPaths::ConvertRelativePathToFull(Path);
		FPaths::MakePlatformFilename(Full);
		return Full;
	}

	TSharedPtr<FJsonObject> ReadJsonFile(const FString& Path)
	{
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			return nullptr;
		}
		TSharedPtr<FJsonObject> Json;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		return FJsonSerializer::Deserialize(Reader, Json) ? Json : nullptr;
	}

	void CollectSteamLibrariesFromVdf(const FString& SteamRoot, TArray<FString>& OutLibraries)
	{
		if (!IFileManager::Get().DirectoryExists(*SteamRoot))
		{
			return;
		}
		OutLibraries.AddUnique(FPaths::ConvertRelativePathToFull(SteamRoot));

		FString LibraryFolders;
		if (!FFileHelper::LoadFileToString(LibraryFolders, *(SteamRoot / TEXT("steamapps/libraryfolders.vdf"))))
		{
			return;
		}

		TArray<FString> Lines;
		LibraryFolders.ParseIntoArrayLines(Lines);
		for (const FString& Line : Lines)
		{
			TArray<FString> Fields;
			Line.ParseIntoArray(Fields, TEXT("\""), true);
			Fields.RemoveAll([](const FString& Field) { return Field.TrimStartAndEnd().IsEmpty(); });
			if (Fields.Num() == 2 && Fields[0] == TEXT("path"))
			{
				FString LibraryPath = Fields[1].Replace(TEXT("\\\\"), TEXT("\\"));
				OutLibraries.AddUnique(FPaths::ConvertRelativePathToFull(LibraryPath));
			}
		}
	}

#if PLATFORM_WINDOWS
	bool ResolveWindowsModsFolder(FString& OutFolder, FString& OutError)
	{
		const FString LocalAppData = FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA"));
		if (LocalAppData.IsEmpty())
		{
			OutError = TEXT("%LOCALAPPDATA% is not set");
			return false;
		}
		OutFolder = FormatModsPath(LocalAppData / TEXT("Whiskerwood/Saved/mods"));
		return true;
	}

	bool IsSteamInstalledOnWindows()
	{
		TArray<FString> Roots;
		FString SteamPath;
		if (FWindowsPlatformMisc::QueryRegKey(HKEY_CURRENT_USER, TEXT("Software\\Valve\\Steam"), TEXT("SteamPath"), SteamPath) && !SteamPath.IsEmpty())
		{
			Roots.AddUnique(SteamPath);
		}
		if (FWindowsPlatformMisc::QueryRegKey(HKEY_LOCAL_MACHINE, TEXT("SOFTWARE\\WOW6432Node\\Valve\\Steam"), TEXT("InstallPath"), SteamPath) && !SteamPath.IsEmpty())
		{
			Roots.AddUnique(SteamPath);
		}

		TArray<FString> Libraries;
		for (const FString& Root : Roots)
		{
			CollectSteamLibrariesFromVdf(Root, Libraries);
		}

		const FString ManifestName = FString::Printf(TEXT("appmanifest_%s.acf"), SteamAppId);
		for (const FString& Library : Libraries)
		{
			if (FPaths::FileExists(Library / TEXT("steamapps") / ManifestName))
			{
				return true;
			}
		}
		return false;
	}

	bool ResolveGogWindows(FGameLaunchTarget& OutTarget, FString& OutError)
	{
		FString InstallDir;
		const FString Wow64Key = FString::Printf(TEXT("SOFTWARE\\WOW6432Node\\GOG.com\\Games\\%s"), GogProductId);
		const FString NativeKey = FString::Printf(TEXT("SOFTWARE\\GOG.com\\Games\\%s"), GogProductId);
		if (!FWindowsPlatformMisc::QueryRegKey(HKEY_LOCAL_MACHINE, *Wow64Key, TEXT("path"), InstallDir)
			&& !FWindowsPlatformMisc::QueryRegKey(HKEY_LOCAL_MACHINE, *NativeKey, TEXT("path"), InstallDir))
		{
			OutError = TEXT("GOG Galaxy install of Whiskerwood not found");
			return false;
		}
		InstallDir.TrimStartAndEndInline();
		if (InstallDir.IsEmpty() || !IFileManager::Get().DirectoryExists(*InstallDir))
		{
			OutError = TEXT("GOG Galaxy install of Whiskerwood not found");
			return false;
		}

		if (!ResolveWindowsModsFolder(OutTarget.ModsFolder, OutError))
		{
			return false;
		}

		FString ClientDir;
		if (!FWindowsPlatformMisc::QueryRegKey(HKEY_LOCAL_MACHINE, TEXT("SOFTWARE\\WOW6432Node\\GOG.com\\GalaxyClient\\paths"), TEXT("client"), ClientDir)
			|| ClientDir.IsEmpty())
		{
			ClientDir = TEXT("C:\\Program Files (x86)\\GOG Galaxy");
		}

		const FString GalaxyExe = ClientDir / TEXT("GalaxyClient.exe");
		if (FPaths::FileExists(GalaxyExe))
		{
			OutTarget.Command = FormatModsPath(GalaxyExe);
			OutTarget.Args = FString::Printf(TEXT("/command=runGame /gameId=%s /path=\"%s\""), GogProductId, *InstallDir);
		}
		else
		{
			OutTarget.Command = FormatModsPath(InstallDir / GameExe);
			OutTarget.Args.Reset();
		}

		OutTarget.ResolvedLauncher = EWWGameLauncher::GOG;
		return true;
	}

	bool ResolveEpicWindows(FGameLaunchTarget& OutTarget, FString& OutError)
	{
		FString ProgramData = FPlatformMisc::GetEnvironmentVariable(TEXT("PROGRAMDATA"));
		if (ProgramData.IsEmpty())
		{
			ProgramData = TEXT("C:\\ProgramData");
		}

		const FString ManifestsDir = ProgramData / TEXT("Epic/EpicGamesLauncher/Data/Manifests");
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(ManifestsDir / TEXT("*.item")), true, false);
		for (const FString& File : Files)
		{
			const TSharedPtr<FJsonObject> Item = ReadJsonFile(ManifestsDir / File);
			if (!Item)
			{
				continue;
			}

			FString DisplayName, InstallLocation, LaunchExecutable;
			Item->TryGetStringField(TEXT("DisplayName"), DisplayName);
			Item->TryGetStringField(TEXT("InstallLocation"), InstallLocation);
			Item->TryGetStringField(TEXT("LaunchExecutable"), LaunchExecutable);

			const bool bMatches =
				LaunchExecutable.EndsWith(GameExe)
				|| DisplayName.Equals(TEXT("Whiskerwood"), ESearchCase::IgnoreCase)
				|| (!InstallLocation.IsEmpty() && FPaths::FileExists(InstallLocation / GameExe));
			if (!bMatches)
			{
				continue;
			}

			if (!ResolveWindowsModsFolder(OutTarget.ModsFolder, OutError))
			{
				return false;
			}

			FString CatalogNamespace, CatalogItemId, AppName;
			Item->TryGetStringField(TEXT("CatalogNamespace"), CatalogNamespace);
			Item->TryGetStringField(TEXT("CatalogItemId"), CatalogItemId);
			Item->TryGetStringField(TEXT("AppName"), AppName);

			if (!CatalogNamespace.IsEmpty() && !CatalogItemId.IsEmpty() && !AppName.IsEmpty())
			{
				OutTarget.Command = FString::Printf(
					TEXT("com.epicgames.launcher://apps/%s%%3A%s%%3A%s?action=launch&silent=true"),
					*CatalogNamespace, *CatalogItemId, *AppName);
			}
			else if (!InstallLocation.IsEmpty() && !LaunchExecutable.IsEmpty())
			{
				OutTarget.Command = FormatModsPath(InstallLocation / LaunchExecutable);
			}
			else
			{
				OutTarget.Command = FormatModsPath(InstallLocation / GameExe);
			}

			OutTarget.ResolvedLauncher = EWWGameLauncher::Epic;
			return true;
		}

		OutError = TEXT("Epic Games install of Whiskerwood not found");
		return false;
	}
#endif

#if PLATFORM_LINUX
	FString HomeDir()
	{
		return FPlatformMisc::GetEnvironmentVariable(TEXT("HOME"));
	}

	// Proton uses "steamuser"; plain Wine uses the Linux username. Prefer whichever already has Saved/.
	FString ModsFolderInPrefix(const FString& Prefix)
	{
		TArray<FString> Users;
		IFileManager::Get().FindFiles(Users, *(Prefix / TEXT("drive_c/users/*")), false, true);
		for (const FString& User : Users)
		{
			const FString Saved = Prefix / TEXT("drive_c/users") / User / TEXT("AppData/Local/Whiskerwood/Saved");
			if (IFileManager::Get().DirectoryExists(*Saved))
			{
				return FormatModsPath(Saved / TEXT("mods"));
			}
		}

		const FString User = Users.Contains(TEXT("steamuser"))
			? FString(TEXT("steamuser"))
			: FPlatformMisc::GetEnvironmentVariable(TEXT("USER"));
		return FormatModsPath(Prefix / TEXT("drive_c/users") / User / TEXT("AppData/Local/Whiskerwood/Saved/mods"));
	}

	TArray<FString> LinuxSteamLibraries()
	{
		const FString Home = HomeDir();
		if (Home.IsEmpty())
		{
			return {};
		}

		const TArray<FString> Roots = {
			Home / TEXT(".steam/steam"),
			Home / TEXT(".local/share/Steam"),
			Home / TEXT(".var/app/com.valvesoftware.Steam/.local/share/Steam"),
			Home / TEXT(".var/app/com.valvesoftware.Steam/.steam/steam"),
		};

		TArray<FString> Libraries;
		for (const FString& Root : Roots)
		{
			CollectSteamLibrariesFromVdf(Root, Libraries);
		}
		return Libraries;
	}

	bool ResolveSteamLinux(FGameLaunchTarget& OutTarget, FString& OutError)
	{
		const FString ManifestName = FString::Printf(TEXT("appmanifest_%s.acf"), SteamAppId);
		const TArray<FString> Libraries = LinuxSteamLibraries();

		for (const FString& Library : Libraries)
		{
			const FString Prefix = Library / TEXT("steamapps/compatdata") / SteamAppId / TEXT("pfx");
			if (IFileManager::Get().DirectoryExists(*Prefix))
			{
				OutTarget.ResolvedLauncher = EWWGameLauncher::Steam;
				OutTarget.ModsFolder = ModsFolderInPrefix(Prefix);
				OutTarget.Command = FString::Printf(TEXT("steam://rungameid/%s"), SteamAppId);
				return true;
			}
		}

		for (const FString& Library : Libraries)
		{
			if (FPaths::FileExists(Library / TEXT("steamapps") / ManifestName))
			{
				const FString Prefix = Library / TEXT("steamapps/compatdata") / SteamAppId / TEXT("pfx");
				OutTarget.ResolvedLauncher = EWWGameLauncher::Steam;
				OutTarget.ModsFolder = FormatModsPath(
					Prefix / TEXT("drive_c/users/steamuser/AppData/Local/Whiskerwood/Saved/mods"));
				OutTarget.Command = FString::Printf(TEXT("steam://rungameid/%s"), SteamAppId);
				return true;
			}
		}

		OutError = TEXT("Steam install of Whiskerwood not found");
		return false;
	}

	bool ResolveLutrisLinux(FGameLaunchTarget& OutTarget, FString& OutError)
	{
		const FString Home = HomeDir();
		if (Home.IsEmpty())
		{
			OutError = TEXT("Lutris install of Whiskerwood not found");
			return false;
		}

		const TArray<FString> Dirs = {
			Home / TEXT(".local/share/lutris/games"),
			Home / TEXT(".config/lutris/games"),
			Home / TEXT(".var/app/net.lutris.Lutris/data/lutris/games"),
		};

		for (const FString& Dir : Dirs)
		{
			TArray<FString> Files;
			IFileManager::Get().FindFiles(Files, *(Dir / TEXT("*.yml")), true, false);
			for (const FString& File : Files)
			{
				TArray<FString> Lines;
				if (!FFileHelper::LoadFileToStringArray(Lines, *(Dir / File)))
				{
					continue;
				}

				bool bInGame = false;
				FString Exe, Prefix;
				for (const FString& Line : Lines)
				{
					if (!Line.IsEmpty() && !FChar::IsWhitespace(Line[0]))
					{
						bInGame = Line.TrimEnd() == TEXT("game:");
						continue;
					}
					if (!bInGame)
					{
						continue;
					}

					FString Key, Value;
					if (Line.TrimStart().Split(TEXT(":"), &Key, &Value))
					{
						Value = Value.TrimStartAndEnd().TrimQuotes();
						if (Key == TEXT("exe"))
						{
							Exe = Value;
						}
						else if (Key == TEXT("prefix"))
						{
							Prefix = Value;
						}
					}
				}

				if (!Exe.EndsWith(GameExe) || Prefix.IsEmpty())
				{
					continue;
				}

				FString Slug = FPaths::GetBaseFilename(File);
				int32 Dash = INDEX_NONE;
				if (Slug.FindLastChar('-', Dash) && Slug.Mid(Dash + 1).IsNumeric())
				{
					Slug.LeftInline(Dash);
				}

				OutTarget.ResolvedLauncher = EWWGameLauncher::Lutris;
				OutTarget.Command = FString::Printf(TEXT("lutris:rungame/%s"), *Slug);
				OutTarget.ModsFolder = ModsFolderInPrefix(Prefix);
				return true;
			}
		}

		OutError = TEXT("Lutris install of Whiskerwood not found");
		return false;
	}
#endif

	TArray<FString> HeroicConfigDirs()
	{
		TArray<FString> Dirs;
#if PLATFORM_WINDOWS
		const FString AppData = FPlatformMisc::GetEnvironmentVariable(TEXT("APPDATA"));
		if (!AppData.IsEmpty())
		{
			Dirs.Add(AppData / TEXT("heroic"));
		}
#elif PLATFORM_LINUX
		const FString Home = HomeDir();
		if (!Home.IsEmpty())
		{
			Dirs.Add(Home / TEXT(".config/heroic"));
			Dirs.Add(Home / TEXT(".var/app/com.heroicgameslauncher.hgl/config/heroic"));
		}
#endif
		return Dirs;
	}

	bool ResolveHeroicGame(
		const FString& ConfigDir,
		const FString& Runner,
		const FString& AppName,
		FGameLaunchTarget& OutTarget,
		FString& OutError)
	{
#if PLATFORM_WINDOWS
		(void)ConfigDir;
		if (!ResolveWindowsModsFolder(OutTarget.ModsFolder, OutError))
		{
			return false;
		}
#elif PLATFORM_LINUX
		const TSharedPtr<FJsonObject> GameConfig = ReadJsonFile(ConfigDir / TEXT("GamesConfig") / (AppName + TEXT(".json")));
		const TSharedPtr<FJsonObject>* Settings = nullptr;
		FString Prefix;
		if (!GameConfig || !GameConfig->TryGetObjectField(AppName, Settings) || !(*Settings)->TryGetStringField(TEXT("winePrefix"), Prefix) || Prefix.IsEmpty())
		{
			OutError = TEXT("Heroic Wine prefix not found for Whiskerwood");
			return false;
		}
		OutTarget.ModsFolder = ModsFolderInPrefix(Prefix);
#else
		(void)ConfigDir;
		OutError = TEXT("Heroic is not supported on this platform");
		return false;
#endif

		OutTarget.ResolvedLauncher = EWWGameLauncher::Heroic;
		OutTarget.Command = FString::Printf(TEXT("heroic://launch/%s/%s"), *Runner, *AppName);
		return true;
	}

	bool ResolveHeroic(FGameLaunchTarget& OutTarget, FString& OutError)
	{
		for (const FString& Config : HeroicConfigDirs())
		{
			// GOG installs in Heroic
			const TSharedPtr<FJsonObject> GogInstalled = ReadJsonFile(Config / TEXT("gog_store/installed.json"));
			const TArray<TSharedPtr<FJsonValue>>* GogGames = nullptr;
			if (GogInstalled && GogInstalled->TryGetArrayField(TEXT("installed"), GogGames))
			{
				for (const TSharedPtr<FJsonValue>& Game : *GogGames)
				{
					const TSharedPtr<FJsonObject>* Fields = nullptr;
					FString AppName, InstallPath;
					if (!Game->TryGetObject(Fields)
						|| !(*Fields)->TryGetStringField(TEXT("appName"), AppName)
						|| !(*Fields)->TryGetStringField(TEXT("install_path"), InstallPath))
					{
						continue;
					}

					if (AppName == GogProductId || FPaths::FileExists(InstallPath / GameExe))
					{
						return ResolveHeroicGame(Config, TEXT("gog"), AppName, OutTarget, OutError);
					}
				}
			}

			// Epic (Legendary) installs in Heroic
			const TSharedPtr<FJsonObject> EpicInstalled = ReadJsonFile(Config / TEXT("legendaryConfig/legendary/installed.json"));
			if (EpicInstalled)
			{
				for (const auto& Entry : EpicInstalled->Values)
				{
					const TSharedPtr<FJsonObject>* Fields = nullptr;
					if (!Entry.Value.IsValid() || !Entry.Value->TryGetObject(Fields))
					{
						continue;
					}

					FString InstallPath, Executable, Title;
					(*Fields)->TryGetStringField(TEXT("install_path"), InstallPath);
					(*Fields)->TryGetStringField(TEXT("executable"), Executable);
					(*Fields)->TryGetStringField(TEXT("title"), Title);

					if (Executable.EndsWith(GameExe)
						|| Title.Equals(TEXT("Whiskerwood"), ESearchCase::IgnoreCase)
						|| (!InstallPath.IsEmpty() && FPaths::FileExists(InstallPath / GameExe)))
					{
						return ResolveHeroicGame(Config, TEXT("legendary"), FString(*Entry.Key), OutTarget, OutError);
					}
				}
			}
		}

		OutError = TEXT("Heroic install of Whiskerwood not found");
		return false;
	}

	bool ResolveSteam(bool bRequireDetected, FGameLaunchTarget& OutTarget, FString& OutError)
	{
#if PLATFORM_WINDOWS
		if (bRequireDetected && !IsSteamInstalledOnWindows())
		{
			OutError = TEXT("Steam install of Whiskerwood not found");
			return false;
		}
		if (!ResolveWindowsModsFolder(OutTarget.ModsFolder, OutError))
		{
			return false;
		}
		OutTarget.ResolvedLauncher = EWWGameLauncher::Steam;
		OutTarget.Command = FString::Printf(TEXT("steam://rungameid/%s"), SteamAppId);
		return true;
#elif PLATFORM_LINUX
		(void)bRequireDetected;
		return ResolveSteamLinux(OutTarget, OutError);
#else
		(void)bRequireDetected;
		OutError = TEXT("Steam detection is not supported on this platform");
		return false;
#endif
	}

	bool ResolveGog(FGameLaunchTarget& OutTarget, FString& OutError)
	{
#if PLATFORM_WINDOWS
		return ResolveGogWindows(OutTarget, OutError);
#else
		OutError = TEXT("GOG Galaxy is only supported on Windows");
		return false;
#endif
	}

	bool ResolveEpic(FGameLaunchTarget& OutTarget, FString& OutError)
	{
#if PLATFORM_WINDOWS
		return ResolveEpicWindows(OutTarget, OutError);
#else
		OutError = TEXT("Epic Games is only supported on Windows");
		return false;
#endif
	}

	bool ResolveLutris(FGameLaunchTarget& OutTarget, FString& OutError)
	{
#if PLATFORM_LINUX
		return ResolveLutrisLinux(OutTarget, OutError);
#else
		OutError = TEXT("Lutris is only supported on Linux");
		return false;
#endif
	}

	bool ResolveAuto(FGameLaunchTarget& OutTarget, FString& OutError)
	{
		FString IgnoredError;
		if (ResolveSteam(/*bRequireDetected=*/true, OutTarget, IgnoredError))
		{
			return true;
		}
#if PLATFORM_WINDOWS
		if (ResolveGog(OutTarget, IgnoredError))
		{
			return true;
		}
		if (ResolveEpic(OutTarget, IgnoredError))
		{
			return true;
		}
#endif
		if (ResolveHeroic(OutTarget, IgnoredError))
		{
			return true;
		}
#if PLATFORM_LINUX
		if (ResolveLutris(OutTarget, IgnoredError))
		{
			return true;
		}
#endif
		OutError = TEXT("Whiskerwood install not found");
		return false;
	}

	bool IsUriScheme(const FString& Command)
	{
		int32 Colon = INDEX_NONE;
		if (!Command.FindChar(':', Colon) || Colon <= 1)
		{
			return false;
		}
		for (int32 i = 0; i < Colon; ++i)
		{
			const TCHAR C = Command[i];
			if (!FChar::IsAlnum(C) && C != '+' && C != '-' && C != '.')
			{
				return false;
			}
		}
		return true;
	}

	void SplitCommandAndArgs(const FString& Input, FString& OutExe, FString& OutArgs)
	{
		const FString Trimmed = Input.TrimStartAndEnd();
		if (FPaths::FileExists(Trimmed))
		{
			OutExe = Trimmed;
			OutArgs.Reset();
			return;
		}

		if (Trimmed.StartsWith(TEXT("\"")))
		{
			int32 EndQuote = INDEX_NONE;
			if (Trimmed.FindChar('"', EndQuote) && EndQuote == 0)
			{
				EndQuote = Trimmed.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, 1);
				if (EndQuote != INDEX_NONE)
				{
					OutExe = Trimmed.Mid(1, EndQuote - 1);
					OutArgs = Trimmed.Mid(EndQuote + 1).TrimStart();
					return;
				}
			}
		}

		int32 Space = INDEX_NONE;
		if (Trimmed.FindChar(' ', Space))
		{
			OutExe = Trimmed.Left(Space);
			OutArgs = Trimmed.Mid(Space + 1).TrimStart();
		}
		else
		{
			OutExe = Trimmed;
			OutArgs.Reset();
		}
	}

	bool LaunchUri(const FString& Uri, FString& OutError)
	{
#if PLATFORM_WINDOWS
		const FString Args = FString::Printf(TEXT("/C start \"\" \"%s\""), *Uri);
		FProcHandle Proc = FPlatformProcess::CreateProc(
			TEXT("cmd.exe"), *Args, true, false, false, nullptr, 0, nullptr, nullptr, nullptr);
		if (!Proc.IsValid())
		{
			OutError = FString::Printf(TEXT("Could not open %s"), *Uri);
			return false;
		}
		return true;
#else
		FString UrlError;
		FPlatformProcess::LaunchURL(*Uri, nullptr, &UrlError);
		if (!UrlError.IsEmpty())
		{
			OutError = UrlError;
			return false;
		}
		return true;
#endif
	}
}

const TCHAR* GameLaunchers::GetDisplayName(EWWGameLauncher Launcher)
{
	switch (Launcher)
	{
	case EWWGameLauncher::Auto:   return TEXT("Auto");
	case EWWGameLauncher::Steam:  return TEXT("Steam");
	case EWWGameLauncher::GOG:    return TEXT("GOG Galaxy");
	case EWWGameLauncher::Epic:   return TEXT("Epic Games");
	case EWWGameLauncher::Heroic: return TEXT("Heroic");
	case EWWGameLauncher::Lutris: return TEXT("Lutris");
	case EWWGameLauncher::Custom: return TEXT("Custom");
	}
	return TEXT("Unknown");
}

TArray<EWWGameLauncher> GameLaunchers::GetSupportedLaunchers()
{
	return {
		EWWGameLauncher::Auto,
		EWWGameLauncher::Steam,
#if PLATFORM_WINDOWS
		EWWGameLauncher::GOG,
		EWWGameLauncher::Epic,
#endif
#if PLATFORM_WINDOWS || PLATFORM_LINUX
		EWWGameLauncher::Heroic,
#endif
#if PLATFORM_LINUX
		EWWGameLauncher::Lutris,
#endif
		EWWGameLauncher::Custom,
	};
}

bool GameLaunchers::ResolveModsFolder(
	const FGameLauncherConfig& Config,
	FString& OutModsFolder,
	EWWGameLauncher& OutLauncher,
	FString& OutError)
{
	OutModsFolder.Reset();
	OutError.Reset();
	OutLauncher = Config.Launcher;

	if (Config.Launcher == EWWGameLauncher::Custom)
	{
		const FString CustomFolder = Config.CustomModsFolder.TrimStartAndEnd();
		if (CustomFolder.IsEmpty())
		{
			OutError = TEXT("Custom mods folder is not set");
			return false;
		}
		OutModsFolder = FormatModsPath(CustomFolder);
		return true;
	}

	FGameLaunchTarget Target;
	if (!ResolveLaunch(Config, Target, OutError))
	{
		return false;
	}

	OutModsFolder = Target.ModsFolder;
	OutLauncher = Target.ResolvedLauncher;
	return true;
}

bool GameLaunchers::ResolveLaunch(
	const FGameLauncherConfig& Config,
	FGameLaunchTarget& OutTarget,
	FString& OutError)
{
	OutTarget = FGameLaunchTarget();
	OutError.Reset();

	switch (Config.Launcher)
	{
	case EWWGameLauncher::Auto:
		return ResolveAuto(OutTarget, OutError);
	case EWWGameLauncher::Steam:
		return ResolveSteam(/*bRequireDetected=*/false, OutTarget, OutError);
	case EWWGameLauncher::GOG:
		return ResolveGog(OutTarget, OutError);
	case EWWGameLauncher::Epic:
		return ResolveEpic(OutTarget, OutError);
	case EWWGameLauncher::Heroic:
		return ResolveHeroic(OutTarget, OutError);
	case EWWGameLauncher::Lutris:
		return ResolveLutris(OutTarget, OutError);
	case EWWGameLauncher::Custom:
	{
		const FString CustomCommand = Config.CustomLaunchCommand.TrimStartAndEnd();
		if (CustomCommand.IsEmpty())
		{
			OutError = TEXT("Custom launch command is not set");
			return false;
		}
		OutTarget.ResolvedLauncher = EWWGameLauncher::Custom;
		const FString CustomFolder = Config.CustomModsFolder.TrimStartAndEnd();
		if (!CustomFolder.IsEmpty())
		{
			OutTarget.ModsFolder = FormatModsPath(CustomFolder);
		}
		if (IsUriScheme(CustomCommand))
		{
			OutTarget.Command = CustomCommand;
		}
		else
		{
			SplitCommandAndArgs(CustomCommand, OutTarget.Command, OutTarget.Args);
		}
		return true;
	}
	}

	OutError = TEXT("Unknown launcher");
	return false;
}

bool GameLaunchers::Launch(const FGameLauncherConfig& Config, FString& OutError)
{
	FGameLaunchTarget Target;
	if (!ResolveLaunch(Config, Target, OutError))
	{
		return false;
	}

	if (IsUriScheme(Target.Command))
	{
		return LaunchUri(Target.Command, OutError);
	}

	if (!FPaths::FileExists(Target.Command))
	{
		OutError = FString::Printf(TEXT("Launch command not found: %s"), *Target.Command);
		return false;
	}

	FProcHandle Proc = FPlatformProcess::CreateProc(
		*Target.Command, *Target.Args, true, false, false, nullptr, 0, nullptr, nullptr, nullptr);
	if (!Proc.IsValid())
	{
		OutError = FString::Printf(TEXT("Could not start %s"), *Target.Command);
		return false;
	}
	return true;
}
