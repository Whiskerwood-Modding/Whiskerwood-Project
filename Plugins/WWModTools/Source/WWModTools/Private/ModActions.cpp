#include "ModActions.h"
#include "CookServer.h"
#include "WWModToolsSettings.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "Engine/DataAsset.h"
#include "Engine/PrimaryAssetLabel.h"
#include "Factories/BlueprintFactory.h"
#include "Factories/DataAssetFactory.h"
#include "WidgetBlueprintFactory.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Widgets/Notifications/SNotificationList.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Async/Async.h"
#include "UObject/SavePackage.h"
#include "Editor.h"
#include "Misc/FileHelper.h"
#include "Misc/MessageDialog.h"
#include "HAL/PlatformMisc.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonWriter.h"
#include "Serialization/JsonSerializer.h"
#include "DesktopPlatformModule.h"
#include "IDesktopPlatform.h"
#include "Framework/Application/SlateApplication.h"
#include "NewModDialog.h"

DEFINE_LOG_CATEGORY_STATIC(LogWWModTools, Log, All);

static void ShowNotification(const FString& Message, bool bSuccess)
{
	FNotificationInfo Info(FText::FromString(Message));
	Info.ExpireDuration = 5.f;
	Info.bFireAndForget = true;
	Info.Image = bSuccess
		? FCoreStyle::Get().GetBrush(TEXT("Icons.SuccessWithColor"))
		: FCoreStyle::Get().GetBrush(TEXT("Icons.ErrorWithColor"));
	FSlateNotificationManager::Get().AddNotification(Info);
}

static FString GetCookedPaksDir()
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir())
		/ TEXT("Windows/Whiskerwood/Content/Paks");
}

static int32 FindNextChunkId()
{
	TSet<int32> Used;

	IAssetRegistry& AR =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

	// Chunk IDs from PAL anywhere in the project
	{
		FARFilter Filter;
		Filter.PackagePaths.Add(TEXT("/Game"));
		Filter.bRecursivePaths = true;
		Filter.ClassPaths.Add(UPrimaryAssetLabel::StaticClass()->GetClassPathName());
		Filter.bRecursiveClasses = true;

		TArray<FAssetData> Labels;
		AR.GetAssets(Filter, Labels);

		for (const FAssetData& Data : Labels)
		{
			UPrimaryAssetLabel* Label = Cast<UPrimaryAssetLabel>(Data.GetAsset());
			if (Label && Label->Rules.ChunkId > 0)
			{
				Used.Add(Label->Rules.ChunkId);
			}
		}
	}

	// Chunk IDs assigned directly to assets (Asset Actions > Assign to Chunk), e.g. mods without a PAL
	{
		FARFilter Filter;
		Filter.PackagePaths.Add(TEXT("/Game"));
		Filter.bRecursivePaths = true;

		TArray<FAssetData> Assets;
		AR.GetAssets(Filter, Assets);

		for (const FAssetData& Data : Assets)
		{
			for (const int32 ChunkId : Data.GetChunkIDs())
			{
				if (ChunkId > 0) Used.Add(ChunkId);
			}
		}
	}

	// Anything already present in the cook output
	{
		const FString PaksDir = GetCookedPaksDir();
		TArray<FString> PakFiles;
		IFileManager::Get().FindFiles(PakFiles, *(PaksDir / TEXT("pakchunk*-Windows.pak")), true, false);
		for (const FString& File : PakFiles)
		{
			const FString Digits = File.Mid(8, File.Find(TEXT("-")) - 8);
			if (Digits.IsNumeric())
			{
				const int32 ChunkId = FCString::Atoi(*Digits);
				if (ChunkId > 0) Used.Add(ChunkId);
			}
		}
	}

	for (int32 Id = 1; Id <= 300; ++Id)
	{
		if (!Used.Contains(Id)) return Id;
	}

	return -1;
}

static const TCHAR* SteamAppId = TEXT("2489330");

#if PLATFORM_LINUX
// Finds Steam libraries from default native and Flatpak installs plus libraryfolders.vdf.
static TArray<FString> SteamLibraries()
{
	const FString Home = FPlatformMisc::GetEnvironmentVariable(TEXT("HOME"));
	if (Home.IsEmpty()) return {};

	const TArray<FString> Roots = {
		Home / TEXT(".steam/steam"),
		Home / TEXT(".local/share/Steam"),
		Home / TEXT(".var/app/com.valvesoftware.Steam/.local/share/Steam"),
		Home / TEXT(".var/app/com.valvesoftware.Steam/.steam/steam"),
	};

	TArray<FString> Libraries;
	for (const FString& Root : Roots)
	{
		if (!IFileManager::Get().DirectoryExists(*Root)) continue;
		Libraries.AddUnique(FPaths::ConvertRelativePathToFull(Root));

		FString LibraryFolders;
		if (!FFileHelper::LoadFileToString(LibraryFolders, *(Root / TEXT("steamapps/libraryfolders.vdf")))) continue;

		TArray<FString> Lines;
		LibraryFolders.ParseIntoArrayLines(Lines);
		for (const FString& Line : Lines)
		{
			TArray<FString> Fields;
			Line.ParseIntoArray(Fields, TEXT("\""), true);
			Fields.RemoveAll([](const FString& Field) { return Field.TrimStartAndEnd().IsEmpty(); });
			if (Fields.Num() == 2 && Fields[0] == TEXT("path"))
			{
				Libraries.AddUnique(Fields[1]);
			}
		}
	}
	return Libraries;
}

// Resolves the Proton mods folder from the Steam library containing Whiskerwood's app manifest.
static bool ResolveSteamProtonModsRoot(FString& OutModsRoot)
{
	const FString ManifestName = FString::Printf(TEXT("appmanifest_%s.acf"), SteamAppId);
	for (const FString& Library : SteamLibraries())
	{
		if (FPaths::FileExists(Library / TEXT("steamapps") / ManifestName))
		{
			OutModsRoot = Library / TEXT("steamapps/compatdata") / SteamAppId
				/ TEXT("pfx/drive_c/users/steamuser/AppData/Local/Whiskerwood/Saved/mods");
			return true;
		}
	}
	return false;
}
#endif

bool ModActions::ResolveModsInstallRoot(FString& OutModsRoot, FString& OutError)
{
	OutModsRoot.Reset();
	OutError.Reset();

	const UWWModToolsSettings* Settings = GetDefault<UWWModToolsSettings>();
	const FString OverridePath = Settings->ModsFolderOverride.Path.TrimStartAndEnd();
	if (!OverridePath.IsEmpty())
	{
		OutModsRoot = FPaths::ConvertRelativePathToFull(OverridePath);
		FPaths::MakePlatformFilename(OutModsRoot);
		return true;
	}

#if PLATFORM_WINDOWS
	const FString LocalAppData = FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA"));
	if (LocalAppData.IsEmpty())
	{
		OutError = TEXT("Could not resolve %LOCALAPPDATA%. Set Mods Folder in Whiskerwood Mod Tools settings");
		return false;
	}
	OutModsRoot = LocalAppData / TEXT("Whiskerwood/Saved/mods");
	FPaths::MakePlatformFilename(OutModsRoot);
	return true;
#elif PLATFORM_LINUX
	if (ResolveSteamProtonModsRoot(OutModsRoot))
	{
		FPaths::MakePlatformFilename(OutModsRoot);
		return true;
	}
	OutError = TEXT("Could not find a Steam install of Whiskerwood. Install it via Steam or set Mods Folder in Whiskerwood Mod Tools settings");
	return false;
#else
	OutError = TEXT("Set Mods Folder in Whiskerwood Mod Tools settings");
	return false;
#endif
}

FString ModActions::GetSourceUPluginPath(const FString& ModName)
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir())
		/ TEXT("Mods") / ModName / (ModName + TEXT(".uplugin"));
}

const TArray<FModFieldDef>& ModActions::GetModFieldDefs()
{
	static const TArray<FModFieldDef> Defs =
	{
		{ ModFields::Name,          TEXT("Display Name"),   TEXT("{ModName}"), TEXT("My Awesome Mod"), true  },
		{ ModFields::Description,   TEXT("Description"),    TEXT(""),          TEXT("The best mod ever!"),   true  },
		{ ModFields::Version,       TEXT("Version"),        TEXT("1.0"),       TEXT("1.0"),            true  },
		{ ModFields::CreatedBy,     TEXT("Created by"),     TEXT(""),          TEXT("Your name"),      true  },
		{ ModFields::EngineVersion, TEXT("Engine version"), TEXT("5.8"),       TEXT("5.8"),            false },
	};
	return Defs;
}

FString ModActions::ResolveFieldDefault(const FModFieldDef& Def, const FString& ModName)
{
	return Def.DefaultValue.Replace(TEXT("{ModName}"), *ModName);
}

void ModActions::ApplyFieldDefaults(FModInfo& Info)
{
	for (const FModFieldDef& Def : GetModFieldDefs())
	{
		const FString Default = ResolveFieldDefault(Def, Info.FolderName);

		if (!Def.bUserEditable)
		{
			Info.Set(Def.Key, Default);
			continue;
		}

		if (!Info.Has(Def.Key) || (Info.Get(Def.Key).IsEmpty() && !Default.IsEmpty()))
		{
			Info.Set(Def.Key, Default);
		}
	}
}

bool ModActions::NeedsDetailsPrompt(const FModInfo& Info)
{
	for (const FModFieldDef& Def : GetModFieldDefs())
	{
		if (Def.bUserEditable && !Info.Has(Def.Key))
		{
			return true;
		}
	}
	return false;
}

static bool WriteUPlugin(const FModInfo& Info, const FString& Path)
{
	FModInfo Normalised = Info;
	ModActions::ApplyFieldDefaults(Normalised);

	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();

	TSet<FString> Written;
	for (const FModFieldDef& Def : ModActions::GetModFieldDefs())
	{
		Json->SetStringField(Def.Key, Normalised.Get(Def.Key));
		Written.Add(Def.Key);
	}

	for (const TPair<FString, FString>& Pair : Normalised.Values)
	{
		if (!Written.Contains(Pair.Key))
		{
			Json->SetStringField(Pair.Key, Pair.Value);
		}
	}

	FString Out;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
	if (!FJsonSerializer::Serialize(Json, Writer)) return false;

	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
	return FFileHelper::SaveStringToFile(Out, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

static bool CopyInstalledFile(const FString& Src, const FString& Dest, FString& OutError);

static TSharedPtr<FJsonObject> ReadUPlugin(const FString& Path)
{
	FString Contents;
	if (!FFileHelper::LoadFileToString(Contents, *Path)) return nullptr;

	TSharedPtr<FJsonObject> Json;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Contents);
	if (!FJsonSerializer::Deserialize(Reader, Json) || !Json.IsValid()) return nullptr;
	return Json;
}

static bool ReadModInfoFromFile(const FString& Path, const FString& ModName, FModInfo& OutInfo)
{
	TSharedPtr<FJsonObject> Json = ReadUPlugin(Path);
	if (!Json.IsValid()) return false;

	OutInfo = FModInfo();
	OutInfo.FolderName = ModName;

	for (const auto& Pair : Json->Values)
	{
		FString Value;
		if (Pair.Value.IsValid() && Pair.Value->TryGetString(Value))
		{
			OutInfo.Set(FString(*Pair.Key), Value);
		}
	}

	return true;
}

bool ModActions::LoadModInfo(const FString& ModName, FModInfo& OutInfo)
{
	return ReadModInfoFromFile(GetSourceUPluginPath(ModName), ModName, OutInfo);
}

bool ModActions::SaveModInfo(const FModInfo& Info)
{
	const FString SourcePath = GetSourceUPluginPath(Info.FolderName);
	if (!WriteUPlugin(Info, SourcePath))
	{
		UE_LOG(LogWWModTools, Warning, TEXT("Failed to write %s"), *SourcePath);
		return false;
	}

	// Keep an already installed copy in sync
	FString ModsRoot, ModsRootError;
	if (ResolveModsInstallRoot(ModsRoot, ModsRootError))
	{
		const FString InstalledPath =
			ModsRoot / Info.FolderName / (Info.FolderName + TEXT(".uplugin"));
		if (FPaths::FileExists(InstalledPath))
		{
			FString CopyError;
			if (!CopyInstalledFile(SourcePath, InstalledPath, CopyError))
			{
				UE_LOG(LogWWModTools, Warning, TEXT("Failed to update installed %s (%s)"),
					*InstalledPath, *CopyError);
			}
		}
	}

	return true;
}

static bool PromptForModDetails(const FString& ModName, FModInfo& InOutInfo)
{
	InOutInfo.FolderName = ModName;
	ModActions::ApplyFieldDefaults(InOutInfo);

	if (!SNewModDialog::ShowModal(
			InOutInfo,
			FText::FromString(FString::Printf(TEXT("Mod Details for '%s'"), *ModName)),
			/*bLockName=*/true))
	{
		return false;
	}

	InOutInfo.FolderName = ModName;
	if (!ModActions::SaveModInfo(InOutInfo))
	{
		ShowNotification(FString::Printf(TEXT("Failed to write %s.uplugin"), *ModName), false);
		return false;
	}

	return true;
}

static bool LoadExistingModInfo(const FString& ModName, FModInfo& OutInfo)
{
	if (ModActions::LoadModInfo(ModName, OutInfo))
	{
		return true;
	}

	// Mods made before this plugin existed have no project side .uplugin, but may have been installed by hand already
	FString ModsRoot, ModsRootError;
	if (ModActions::ResolveModsInstallRoot(ModsRoot, ModsRootError))
	{
		const FString InstalledPath = ModsRoot / ModName / (ModName + TEXT(".uplugin"));
		if (ReadModInfoFromFile(InstalledPath, ModName, OutInfo))
		{
			UE_LOG(LogWWModTools, Display, TEXT("Adopted existing %s into the project"), *InstalledPath);
			return true;
		}
	}

	return false;
}

static bool RefreshModInfo(FModInfo& InOutInfo)
{
	FModInfo Normalised = InOutInfo;
	ModActions::ApplyFieldDefaults(Normalised);
	if (Normalised.Values.OrderIndependentCompareEqual(InOutInfo.Values)
		&& FPaths::FileExists(ModActions::GetSourceUPluginPath(InOutInfo.FolderName)))
	{
		return true;
	}

	InOutInfo = MoveTemp(Normalised);
	return ModActions::SaveModInfo(InOutInfo);
}

static bool ValidateModInfo(const FString& ModName, FString& OutError)
{
	FModInfo Info;
	if (!LoadExistingModInfo(ModName, Info))
	{
		OutError = FString::Printf(
			TEXT("No mod details recorded for '%s' (%s). Create the mod or set its details in the editor first"),
			*ModName, *ModActions::GetSourceUPluginPath(ModName));
		return false;
	}

	if (ModActions::NeedsDetailsPrompt(Info))
	{
		OutError = FString::Printf(
			TEXT("'%s' is missing some mod details. Set them with Update Mod Details in the editor first"),
			*ModName);
		return false;
	}

	if (!RefreshModInfo(Info))
	{
		OutError = FString::Printf(TEXT("Failed to update %s"), *ModActions::GetSourceUPluginPath(ModName));
		return false;
	}

	return true;
}

bool ModActions::EnsureModInfo(const FString& ModName, FModInfo& OutInfo)
{
	const bool bFound = LoadExistingModInfo(ModName, OutInfo);
	if (!bFound)
	{
		OutInfo = FModInfo();
		OutInfo.FolderName = ModName;
	}

	// A mod recorded before a field was added has no value for it
	if (!bFound || NeedsDetailsPrompt(OutInfo))
	{
		return PromptForModDetails(ModName, OutInfo);
	}

	// Nothing to ask for, but the file may still need the owned fields refreshing, such as after an engine upgrade
	return RefreshModInfo(OutInfo);
}

void ModActions::GetModFolderNames(TArray<FString>& OutModNames)
{
	OutModNames.Reset();

	const FString ModsDir =
		FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir()) / TEXT("Mods");

	TArray<FString> Dirs;
	IFileManager::Get().FindFiles(Dirs, *(ModsDir / TEXT("*")), false, true);
	OutModNames = MoveTemp(Dirs);
	OutModNames.Sort();
}

bool ModActions::CreateMod(const FModInfo& Info)
{
	const FString& ModName = Info.FolderName;
	const FString PackageBase = FString::Printf(TEXT("/Game/Mods/%s"), *ModName);

	{
		IAssetRegistry& AR =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		TArray<FAssetData> Existing;
		FARFilter Filter;
		Filter.PackagePaths.Add(FName(*PackageBase));
		AR.GetAssets(Filter, Existing);
		if (Existing.Num() > 0)
		{
			ShowNotification(
				FString::Printf(TEXT("Mod '%s' already exists"), *ModName), false);
			return false;
		}
	}

	const int32 ChunkId = FindNextChunkId();
	if (ChunkId < 0)
	{
		ShowNotification(TEXT("No free ChunkID available in range 1-300"), false);
		return false;
	}

	FAssetToolsModule& AssetToolsModule =
		FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));
	IAssetTools& AssetTools = AssetToolsModule.Get();

	bool bAllOk = true;

	{
		UDataAssetFactory* Factory = NewObject<UDataAssetFactory>();
		Factory->DataAssetClass = UPrimaryAssetLabel::StaticClass();
		const FString PALName = FString::Printf(TEXT("PAL_%s"), *ModName);
		UObject* Asset = AssetTools.CreateAsset(
			PALName, PackageBase, UPrimaryAssetLabel::StaticClass(), Factory);
		if (UPrimaryAssetLabel* Label = Cast<UPrimaryAssetLabel>(Asset))
		{
			Label->Rules.ChunkId = ChunkId;
			Label->Rules.CookRule = EPrimaryAssetCookRule::AlwaysCook;
			Label->bLabelAssetsInMyDirectory = true;
			// ReSharper disable once CppExpressionWithoutSideEffects
			Label->MarkPackageDirty();

			UPackage* Pkg = Label->GetOutermost();
			const FString DiskPath = FPackageName::LongPackageNameToFilename(
				Pkg->GetName(), FPackageName::GetAssetPackageExtension());
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			SaveArgs.SaveFlags = SAVE_NoError;
			UPackage::SavePackage(Pkg, Label, *DiskPath, SaveArgs);
		}
		else
		{
			UE_LOG(LogWWModTools, Warning, TEXT("Failed to create PAL_%s"), *ModName);
			bAllOk = false;
		}
	}

	if (bAllOk && !SaveModInfo(Info))
	{
		bAllOk = false;
	}

	if (bAllOk)
	{
		ShowNotification(
			FString::Printf(TEXT("Mod '%s' created (ChunkID %d)"), *ModName, ChunkId), true);
	}
	return bAllOk;
}

static FString GetRunUATPath()
{
	const UWWModToolsSettings* Settings = GetDefault<UWWModToolsSettings>();
	if (!Settings->RunUATOverride.FilePath.IsEmpty()
		&& FPaths::FileExists(Settings->RunUATOverride.FilePath))
	{
		return Settings->RunUATOverride.FilePath;
	}

	const FString EngineDir = FPaths::ConvertRelativePathToFull(FPaths::EngineDir());
#if PLATFORM_WINDOWS
	const FString Candidate = EngineDir / TEXT("Build/BatchFiles/RunUAT.bat");
#else
	const FString Candidate = EngineDir / TEXT("Build/BatchFiles/RunUAT.sh");
#endif
	if (FPaths::FileExists(Candidate)) return Candidate;

	return FString();
}

static int32 GetChunkIdForMod(const FString& ModName)
{
	IAssetRegistry& AR =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

	const FSoftObjectPath PALPath(FString::Printf(
		TEXT("/Game/Mods/%s/PAL_%s.PAL_%s"), *ModName, *ModName, *ModName));
	FAssetData Data = AR.GetAssetByObjectPath(PALPath);
	if (!Data.IsValid())
	{
		// In a commandlet (or before the initial editor scan finishes) the mod folder may not be indexed yet
		AR.ScanPathsSynchronous({ FString::Printf(TEXT("/Game/Mods/%s"), *ModName) }, true);
		Data = AR.GetAssetByObjectPath(PALPath);
	}

	if (UPrimaryAssetLabel* Label = Cast<UPrimaryAssetLabel>(Data.GetAsset()))
	{
		return Label->Rules.ChunkId;
	}
	return -1;
}

static bool CopyInstalledFile(const FString& Src, const FString& Dest, FString& OutError)
{
	IFileManager& FM = IFileManager::Get();
	FString NormalizedSrc = FPaths::ConvertRelativePathToFull(Src);
	FString NormalizedDest = FPaths::ConvertRelativePathToFull(Dest);
	FPaths::MakePlatformFilename(NormalizedSrc);
	FPaths::MakePlatformFilename(NormalizedDest);

	if (!FPaths::FileExists(NormalizedSrc))
	{
		OutError = FString::Printf(TEXT("Source file not found: %s"), *NormalizedSrc);
		return false;
	}

	const FString DestDir = FPaths::GetPath(NormalizedDest);
	FM.MakeDirectory(*DestDir, true);

	const uint32 CopyResult = FM.Copy(*NormalizedDest, *NormalizedSrc, true, true, false);
	if (CopyResult == COPY_OK)
	{
		return true;
	}

#if PLATFORM_WINDOWS
	// Fallback to cmd copy /Y
	// bit nasty but does the job if fm can't do it
	const FString CopyArgs = FString::Printf(
		TEXT("/C copy /Y \"%s\" \"%s\" >nul"),
		*NormalizedSrc, *NormalizedDest);

	int32 ExitCode = -1;
	FString StdOut;
	FString StdErr;
	const bool bRan = FPlatformProcess::ExecProcess(
		TEXT("cmd.exe"), *CopyArgs, &ExitCode, &StdOut, &StdErr);

	if (bRan && ExitCode == 0)
	{
		return true;
	}

	OutError = FString::Printf(
		TEXT("Copy failed (IFileManager=%u, cmd exit=%d)"),
		CopyResult, ExitCode);
	if (!StdErr.IsEmpty())
	{
		OutError += TEXT(" ") + StdErr.TrimStartAndEnd();
	}
#else
	OutError = FString::Printf(TEXT("Copy failed (IFileManager=%u)"), CopyResult);
#endif

	return false;
}

// Installs to the game's mods folder (<ModsRoot>/<ModName>/):
//   pakchunk<Id>-Windows.pak -> <ModName>.pak
//   Content/Mods/<ModName>/<ModName>.uplugin -> <ModName>.uplugin (generated with defaults if missing)
static bool InstallCookedChunkFiles(
	const FString& ModName,
	const FString& PaksDir,
	const FString& ModsRoot,
	int32 ChunkId,
	int32& OutInstalled,
	FString& OutError)
{
	OutInstalled = 0;
	OutError.Reset();

	const FString PakName = FString::Printf(TEXT("pakchunk%d-Windows.pak"), ChunkId);
	const FString PakSrc = PaksDir / PakName;
	if (!FPaths::FileExists(PakSrc))
	{
		OutError = FString::Printf(
			TEXT("No cooked %s found for '%s' in %s"), *PakName, *ModName, *PaksDir);
		return false;
	}

	const FString ModInstallDir = ModsRoot / ModName;
	IFileManager::Get().MakeDirectory(*ModInstallDir, true);

	const FString PakDest = ModInstallDir / (ModName + TEXT(".pak"));
	if (!CopyInstalledFile(PakSrc, PakDest, OutError))
	{
		UE_LOG(LogWWModTools, Warning,
			TEXT("Failed to copy: %s -> %s (%s)"), *PakSrc, *PakDest, *OutError);
		return false;
	}
	++OutInstalled;
	UE_LOG(LogWWModTools, Display, TEXT("Installed: %s"), *PakDest);

	const FString UPluginSrc = ModActions::GetSourceUPluginPath(ModName);
	if (!FPaths::FileExists(UPluginSrc))
	{
		OutError = FString::Printf(TEXT("No mod details recorded (%s missing)"), *UPluginSrc);
		return false;
	}

	const FString UPluginDest = ModInstallDir / (ModName + TEXT(".uplugin"));
	if (!CopyInstalledFile(UPluginSrc, UPluginDest, OutError))
	{
		UE_LOG(LogWWModTools, Warning,
			TEXT("Failed to copy: %s -> %s (%s)"), *UPluginSrc, *UPluginDest, *OutError);
		return false;
	}
	++OutInstalled;
	UE_LOG(LogWWModTools, Display, TEXT("Installed: %s"), *UPluginDest);

	return true;
}

struct FModCookJob
{
	FString ModName;
	int32 ChunkId = -1;
	FString OutputRoot;
	bool bIsExport = false;
	FString RunUAT;
	FString Args;
};

static bool PrepareModCook(
	const FString& ModName,
	FModCookJob& OutJob,
	FString& OutError,
	const FString* ExportRoot = nullptr,
	bool bRequireRunUAT = false)
{
	OutJob = FModCookJob();
	OutJob.ModName = ModName;

	if (ExportRoot)
	{
		OutJob.OutputRoot = *ExportRoot;
		OutJob.bIsExport = true;
	}
	else if (!ModActions::ResolveModsInstallRoot(OutJob.OutputRoot, OutError))
	{
		return false;
	}

	OutJob.ChunkId = GetChunkIdForMod(ModName);
	if (OutJob.ChunkId < 0)
	{
		OutError = FString::Printf(TEXT("Cannot find PAL_%s or its ChunkID"), *ModName);
		return false;
	}

	if (!bRequireRunUAT)
	{
		return true;
	}

	OutJob.RunUAT = GetRunUATPath();
	if (OutJob.RunUAT.IsEmpty())
	{
		OutError = TEXT("RunUAT not found. Check Whiskerwood Mod Tools settings");
		return false;
	}

	const FString ProjectPath =
		FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath());
	const FString OutputDir =
		FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	const FString ModsDir =
		FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir()) / TEXT("Mods");

	OutJob.Args = FString::Printf(
		TEXT("BuildCookRun"
			" -project=\"%s\""
			" -platform=Win64"
			" -clientconfig=Shipping"
			" -cook -stage -pak -SkipStagingTargets"
			" -cookdir=\"%s\""
			" -ChunksToPak=pakchunk%d"
			" -archive -archivedirectory=\"%s\""
			" -nocompileeditor -nocompileuat -installed -iterativecooking -cookincremental"
			" -nop4 -utf8output -unattended"
			" -WaitForUATMutex"
			" -AdditionalCookerOptions=\"-ExtraMaterialPlatforms=Mac -notraceserver -CookSkipRequests -NoAssetRegistryCacheWrite -fastexit\""),
		*ProjectPath, *ModsDir, OutJob.ChunkId, *OutputDir);
	return true;
}

static bool ParseUATLine(const FString& Line, FString& OutStatus)
{
	if (Line.StartsWith(TEXT("[")))
	{
		int32 Slash, Close;
		if (Line.FindChar('/', Slash) && Line.FindChar(']', Close) && Close > Slash)
		{
			const FString Rest = Line.Mid(Close + 1).TrimStart();
			if (!Rest.IsEmpty())
			{
				OutStatus = Line.Left(Close + 1) + TEXT(" ") + Rest.Left(60);
				return true;
			}
		}
	}
	if (Line.Contains(TEXT("LogCook:")) && Line.Contains(TEXT("Cooking")))
	{
		OutStatus = TEXT("Cooking assets...");
		return true;
	}
	if (Line.Contains(TEXT("LogCook:")) && Line.Contains(TEXT("Finish")))
	{
		OutStatus = TEXT("Finalising cook...");
		return true;
	}
	if (Line.Contains(TEXT("Stage:")) || Line.Contains(TEXT("Staging")))
	{
		OutStatus = TEXT("Staging files...");
		return true;
	}
	if (Line.Contains(TEXT("Pak:")) || Line.Contains(TEXT("UnrealPak")))
	{
		OutStatus = TEXT("Building pak...");
		return true;
	}
	if (Line.Contains(TEXT("Archive:")))
	{
		OutStatus = TEXT("Archiving...");
		return true;
	}
	return false;
}

static bool RunModCook(
	const FModCookJob& Job,
	TFunctionRef<void(const FString&)> OnStatus,
	const TAtomic<bool>* CancelFlag,
	int32& OutInstalled,
	FString& OutError)
{
	OutInstalled = 0;

	UE_LOG(LogWWModTools, Display, TEXT("Cooking '%s' (chunk %d): %s %s"),
		*Job.ModName, Job.ChunkId, *Job.RunUAT, *Job.Args);

	void* PipeRead  = nullptr;
	void* PipeWrite = nullptr;
	FPlatformProcess::CreatePipe(PipeRead, PipeWrite);

	FProcHandle Proc = FPlatformProcess::CreateProc(
		*Job.RunUAT, *Job.Args,
		false, true, true,
		nullptr, 0, nullptr, PipeWrite, PipeRead);

	if (!Proc.IsValid())
	{
		FPlatformProcess::ClosePipe(PipeRead, PipeWrite);
		OutError = TEXT("Failed to launch RunUAT");
		return false;
	}

	bool bCancelled = false;
	FString LastStatus;
	auto ReadOutput = [&]()
	{
		const FString Chunk = FPlatformProcess::ReadPipe(PipeRead);
		if (Chunk.IsEmpty()) return;

		UE_LOG(LogWWModTools, Log, TEXT("[UAT] %s"), *Chunk);

		TArray<FString> Lines;
		Chunk.ParseIntoArrayLines(Lines);
		for (const FString& Line : Lines)
		{
			FString Status;
			if (ParseUATLine(Line.TrimStartAndEnd(), Status) && Status != LastStatus)
			{
				LastStatus = Status;
				OnStatus(Status);
			}
		}
	};

	while (FPlatformProcess::IsProcRunning(Proc))
	{
		if (IsEngineExitRequested() || (CancelFlag && CancelFlag->Load()))
		{
			FPlatformProcess::TerminateProc(Proc, true);
			bCancelled = true;
			break;
		}

		ReadOutput();
		FPlatformProcess::Sleep(0.2f);
	}
	ReadOutput();

	int32 ExitCode = 0;
	FPlatformProcess::GetProcReturnCode(Proc, &ExitCode);
	FPlatformProcess::ClosePipe(PipeRead, PipeWrite);
	FPlatformProcess::CloseProc(Proc);

	if (bCancelled)
	{
		UE_LOG(LogWWModTools, Warning, TEXT("Cook cancelled for '%s'"), *Job.ModName);
		OutError = FString::Printf(TEXT("Cancelled '%s'"), *Job.ModName);
		return false;
	}

	if (ExitCode != 0)
	{
		OutError = FString::Printf(TEXT("Cook failed (exit %d). See output log"), ExitCode);
		return false;
	}

	OnStatus(Job.bIsExport ? TEXT("Exporting...") : TEXT("Installing..."));

	FString CopyError;
	if (!InstallCookedChunkFiles(Job.ModName, GetCookedPaksDir(), Job.OutputRoot, Job.ChunkId, OutInstalled, CopyError))
	{
		OutError = FString::Printf(
			TEXT("'%s' %s failed: %s"),
			*Job.ModName,
			Job.bIsExport ? TEXT("export") : TEXT("install"),
			*CopyError);
		return false;
	}

	return true;
}

static bool RunModCookWithServer(
	const FModCookJob& Job,
	TFunctionRef<void(const FString&)> OnStatus,
	const TAtomic<bool>* CancelFlag,
	int32& OutInstalled,
	FString& OutError)
{
	OutInstalled = 0;

	if (!CookServer::CookAndPakChunk(Job.ChunkId, GetCookedPaksDir(), OnStatus, CancelFlag, OutError))
	{
		return false;
	}

	OnStatus(Job.bIsExport ? TEXT("Exporting...") : TEXT("Installing..."));

	FString CopyError;
	if (!InstallCookedChunkFiles(Job.ModName, GetCookedPaksDir(), Job.OutputRoot, Job.ChunkId, OutInstalled, CopyError))
	{
		OutError = FString::Printf(
			TEXT("'%s' %s failed: %s"),
			*Job.ModName,
			Job.bIsExport ? TEXT("export") : TEXT("install"),
			*CopyError);
		return false;
	}

	return true;
}

static void RunModCookAsync(const FModCookJob& Job)
{
	const TSharedRef<TAtomic<bool>, ESPMode::ThreadSafe> bCancelRequested =
		MakeShared<TAtomic<bool>, ESPMode::ThreadSafe>(false);

	FNotificationInfo NotificationInfo(
		FText::FromString(FString::Printf(TEXT("Cooking '%s'"), *Job.ModName)));
	NotificationInfo.bFireAndForget = false;
	NotificationInfo.bUseThrobber = true;
	NotificationInfo.bUseSuccessFailIcons = true;
	NotificationInfo.FadeOutDuration = 3.f;
	NotificationInfo.ExpireDuration = 6.f;
	NotificationInfo.ButtonDetails.Add(FNotificationButtonInfo(
		FText::FromString(TEXT("Cancel")),
		FText::FromString(Job.bIsExport ? TEXT("Cancel cooking and export") : TEXT("Cancel cooking and installation")),
		FSimpleDelegate::CreateLambda([bCancelRequested]()
		{
			bCancelRequested->Store(true);
		}),
		SNotificationItem::CS_Pending));

	TSharedPtr<SNotificationItem> Notification =
		FSlateNotificationManager::Get().AddNotification(NotificationInfo);
	Notification->SetCompletionState(SNotificationItem::CS_Pending);

	TWeakPtr<SNotificationItem> WeakNotif = Notification;

	AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask,
		[Job, WeakNotif, bCancelRequested]()
	{
		auto UpdateNotif = [&WeakNotif](const FString& Text)
		{
			AsyncTask(ENamedThreads::GameThread, [WeakNotif, Text]()
			{
				if (TSharedPtr<SNotificationItem> Pin = WeakNotif.Pin())
				{
					Pin->SetText(FText::FromString(Text));
				}
			});
		};

		auto FinishNotif = [&WeakNotif](const FString& Text, bool bSuccess)
		{
			AsyncTask(ENamedThreads::GameThread, [WeakNotif, Text, bSuccess]()
			{
				if (TSharedPtr<SNotificationItem> Pin = WeakNotif.Pin())
				{
					Pin->SetText(FText::FromString(Text));
					Pin->SetCompletionState(
						bSuccess ? SNotificationItem::CS_Success : SNotificationItem::CS_Fail);
					Pin->ExpireAndFadeout();
				}
			});
		};

		int32 Installed = 0;
		FString Error;
		const bool bOk = RunModCookWithServer(
			Job,
			[&](const FString& Status)
			{
				UpdateNotif(FString::Printf(TEXT("Cooking '%s'\n%s"), *Job.ModName, *Status));
			},
			&bCancelRequested.Get(),
			Installed,
			Error);

		FString DoneMessage = Error;
		if (bOk)
		{
			DoneMessage = Job.bIsExport
				? FString::Printf(TEXT("'%s' exported (%d file(s)) to %s"),
					*Job.ModName, Installed, *(Job.OutputRoot / Job.ModName))
				: FString::Printf(TEXT("'%s' installed (%d file(s))"), *Job.ModName, Installed);
		}
		FinishNotif(DoneMessage, bOk);
	});
}

void ModActions::CookAndInstallMod(const FString& ModName)
{
	FModInfo Info;
	if (!EnsureModInfo(ModName, Info)) return;

	FModCookJob Job;
	FString PrepareError;
	if (!PrepareModCook(ModName, Job, PrepareError))
	{
		ShowNotification(PrepareError, false);
		return;
	}

	RunModCookAsync(Job);
}

void ModActions::CookAndExportMod(const FString& ModName)
{
	FModInfo Info;
	if (!EnsureModInfo(ModName, Info)) return;

	IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
	if (!DesktopPlatform)
	{
		ShowNotification(TEXT("Folder picker unavailable on this platform"), false);
		return;
	}

	FString SelectedDir;
	const void* ParentWindowHandle =
		FSlateApplication::IsInitialized()
			? FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr)
			: nullptr;
	const FString DefaultPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	if (!DesktopPlatform->OpenDirectoryDialog(
			ParentWindowHandle,
			FString::Printf(TEXT("Select export folder for '%s'"), *ModName),
			DefaultPath,
			SelectedDir))
	{
		return;
	}

	FModCookJob Job;
	FString PrepareError;
	if (!PrepareModCook(ModName, Job, PrepareError, &SelectedDir))
	{
		ShowNotification(PrepareError, false);
		return;
	}

	RunModCookAsync(Job);
}

bool ModActions::CookAndInstallModSync(const FString& ModName, FString& OutError)
{
	if (!ValidateModInfo(ModName, OutError))
	{
		return false;
	}

	FModCookJob Job;
	if (!PrepareModCook(ModName, Job, OutError, nullptr, /*bRequireRunUAT=*/true))
	{
		return false;
	}

	int32 Installed = 0;
	const bool bOk = RunModCook(
		Job,
		[&ModName](const FString& Status)
		{
			UE_LOG(LogWWModTools, Display, TEXT("%s: %s"), *ModName, *Status);
		},
		nullptr,
		Installed,
		OutError);

	if (bOk)
	{
		UE_LOG(LogWWModTools, Display, TEXT("'%s' installed (%d file(s)) in %s"),
			*ModName, Installed, *(Job.OutputRoot / ModName));
	}
	return bOk;
}

void ModActions::ClearCookCache()
{
	const EAppReturnType::Type Choice = FMessageDialog::Open(
		EAppMsgType::YesNo,
		FText::FromString(TEXT("Delete Saved/Cooked?\n\nThe next mod cook will be a clean cook.")));
	if (Choice != EAppReturnType::Yes)
	{
		return;
	}

	CookServer::Shutdown();

	IFileManager& FM = IFileManager::Get();
	const FString SavedDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir());
	const FString CookedDir = SavedDir / TEXT("Cooked");

	bool bOk = true;
	if (FM.DirectoryExists(*CookedDir) && !FM.DeleteDirectory(*CookedDir, false, true))
	{
		UE_LOG(LogWWModTools, Warning, TEXT("Failed to remove %s"), *CookedDir);
		bOk = false;
	}
	FM.DeleteDirectory(*(SavedDir / TEXT("DirectPak")), false, true);
	FM.DeleteDirectory(*(SavedDir / TEXT("CookServerLoop")), false, true);

	ShowNotification(
		bOk
			? TEXT("Cook cache cleared")
			: TEXT("Could not clear Saved/Cooked. Is a cook running?"),
		bOk);
}

void ModActions::InstallMod(const FString& ModName)
{
	FString ModsRoot, ModsRootError;
	if (!ResolveModsInstallRoot(ModsRoot, ModsRootError))
	{
		ShowNotification(ModsRootError, false);
		return;
	}

	FModInfo Info;
	if (!EnsureModInfo(ModName, Info)) return;

	const int32 ChunkId = GetChunkIdForMod(ModName);
	if (ChunkId < 0)
	{
		ShowNotification(
			FString::Printf(TEXT("Cannot find PAL_%s or its ChunkID"), *ModName), false);
		return;
	}

	int32 Installed = 0;
	FString InstallError;
	if (!InstallCookedChunkFiles(ModName, GetCookedPaksDir(), ModsRoot, ChunkId, Installed, InstallError))
	{
		ShowNotification(
			FString::Printf(TEXT("Install failed for '%s': %s"), *ModName, *InstallError), false);
		return;
	}

	ShowNotification(
		FString::Printf(TEXT("'%s' installed (%d file(s))"), *ModName, Installed), true);
}

void ModActions::UninstallMod(const FString& ModName)
{
	FString ModsRoot, ModsRootError;
	if (!ResolveModsInstallRoot(ModsRoot, ModsRootError))
	{
		ShowNotification(ModsRootError, false);
		return;
	}

	const FString ModInstallDir = ModsRoot / ModName;

	FModInfo Info;
	if (!EnsureModInfo(ModName, Info)) return;

	const FString PakPath = ModInstallDir / (ModName + TEXT(".pak"));
	if (!FPaths::FileExists(PakPath))
	{
		ShowNotification(FString::Printf(TEXT("No installed pak found for '%s'"), *ModName), false);
		return;
	}

	// Only the pak is removed, since the mod folder can also hold config files, localisation strings and anything else the modder makes
	const bool bRemoved = IFileManager::Get().Delete(*PakPath, false, true);

	ShowNotification(
		bRemoved
			? FString::Printf(TEXT("'%s' uninstalled"), *ModName)
			: FString::Printf(TEXT("Failed to remove %s.pak, is the game running?"), *ModName),
		bRemoved);
}

void ModActions::OpenInstalledModsDir()
{
	FString ModsRoot, ModsRootError;
	if (!ResolveModsInstallRoot(ModsRoot, ModsRootError))
	{
		ShowNotification(ModsRootError, false);
		return;
	}

	IFileManager::Get().MakeDirectory(*ModsRoot, true);
	FPlatformProcess::ExploreFolder(*FPaths::ConvertRelativePathToFull(ModsRoot));
}

void ModActions::LaunchWhiskerwood()
{
	const FString SteamUrl = FString::Printf(TEXT("steam://rungameid/%s"), SteamAppId);
#if PLATFORM_WINDOWS
	const FString Args = FString::Printf(TEXT("/C start \"\" \"%s\""), *SteamUrl);
	FPlatformProcess::CreateProc(
		TEXT("cmd.exe"),
		*Args,
		true,
		false,
		false,
		nullptr,
		0,
		nullptr,
		nullptr,
		nullptr);
#else
	FPlatformProcess::LaunchURL(*SteamUrl, nullptr, nullptr);
#endif
}

void ModActions::UpdateModDetails(const FString& ModName)
{
	FModInfo Info;
	LoadModInfo(ModName, Info);
	Info.FolderName = ModName;

	if (!PromptForModDetails(ModName, Info))
	{
		return;
	}

	ShowNotification(FString::Printf(TEXT("'%s' details updated"), *ModName), true);
}

FString ModActions::ModNameFromFolderPath(const FString& FolderPath)
{
	const FString Prefix = TEXT("/Game/Mods/");
	if (!FolderPath.StartsWith(Prefix)) return FString();
	const FString Remainder = FolderPath.Mid(Prefix.Len());
	if (Remainder.Contains(TEXT("/"))) return FString();
	return Remainder;
}
