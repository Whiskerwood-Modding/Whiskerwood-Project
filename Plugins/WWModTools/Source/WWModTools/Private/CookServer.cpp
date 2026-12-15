#include "CookServer.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"

DEFINE_LOG_CATEGORY_STATIC(LogWWCookServer, Log, All);

namespace
{
	FCriticalSection GServerLock;
	FProcHandle GProc;
	void* GPipeRead = nullptr;
	void* GPipeWrite = nullptr;
	int32 GRequestCount = 0;
	FString GLoopDir;

	FString GetEditorCmdPath()
	{
		const FString EngineDir = FPaths::ConvertRelativePathToFull(FPaths::EngineDir());
#if PLATFORM_WINDOWS
		const FString Candidate = EngineDir / TEXT("Binaries/Win64/UnrealEditor-Cmd.exe");
#else
		const FString Candidate = EngineDir / TEXT("Binaries/Linux/UnrealEditor-Cmd");
#endif
		return FPaths::FileExists(Candidate) ? Candidate : FString();
	}

	void CloseProcessHandlesLocked()
	{
		if (GPipeRead || GPipeWrite)
		{
			FPlatformProcess::ClosePipe(GPipeRead, GPipeWrite);
			GPipeRead = nullptr;
			GPipeWrite = nullptr;
		}
		if (GProc.IsValid())
		{
			FPlatformProcess::CloseProc(GProc);
		}
		GRequestCount = 0;
	}

	void KillProcessLocked()
	{
		if (GProc.IsValid() && FPlatformProcess::IsProcRunning(GProc))
		{
			FPlatformProcess::TerminateProc(GProc, true);
		}
		CloseProcessHandlesLocked();
	}

	bool WriteRequestFile(const FString& LoopDir, const FString& Request)
	{
		const FString TmpPath = LoopDir / TEXT("request.tmp");
		const FString ReqPath = LoopDir / TEXT("request");
		if (!FFileHelper::SaveStringToFile(Request, *TmpPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			return false;
		}
		return IFileManager::Get().Move(*ReqPath, *TmpPath, true, true);
	}

	bool HasDoneCount(const FString& LoopDir, int32 ExpectedCount)
	{
		const FString DonePath = LoopDir / TEXT("done");
		if (!FPaths::FileExists(DonePath))
		{
			return false;
		}
		FString Contents;
		if (!FFileHelper::LoadFileToString(Contents, *DonePath))
		{
			return false;
		}
		Contents.TrimStartAndEndInline();
		return FCString::Atoi(*Contents) >= ExpectedCount;
	}

	bool ParseCookLine(const FString& Line, FString& OutStatus)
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
		if (Line.Contains(TEXT("LogPakFile:")))
		{
			OutStatus = TEXT("Building pak...");
			return true;
		}
		return false;
	}

	void DrainOutputLocked(TFunctionRef<void(const FString&)> OnStatus, FString& InOutLastStatus)
	{
		if (!GPipeRead)
		{
			return;
		}
		const FString Chunk = FPlatformProcess::ReadPipe(GPipeRead);
		if (Chunk.IsEmpty())
		{
			return;
		}

		UE_LOG(LogWWCookServer, Log, TEXT("%s"), *Chunk);

		TArray<FString> Lines;
		Chunk.ParseIntoArrayLines(Lines);
		for (const FString& Line : Lines)
		{
			FString Status;
			if (ParseCookLine(Line.TrimStartAndEnd(), Status) && Status != InOutLastStatus)
			{
				InOutLastStatus = Status;
				OnStatus(Status);
			}
		}
	}

	bool WaitForDoneLocked(
		int32 ExpectedCount,
		TFunctionRef<void(const FString&)> OnStatus,
		const TAtomic<bool>* CancelFlag,
		FString& OutError)
	{
		FString LastStatus;
		while (true)
		{
			DrainOutputLocked(OnStatus, LastStatus);

			if (HasDoneCount(GLoopDir, ExpectedCount))
			{
				return true;
			}

			if (IsEngineExitRequested() || (CancelFlag && CancelFlag->Load()))
			{
				KillProcessLocked();
				OutError = TEXT("Cancelled");
				return false;
			}

			if (!GProc.IsValid() || !FPlatformProcess::IsProcRunning(GProc))
			{
				DrainOutputLocked(OnStatus, LastStatus);
				if (HasDoneCount(GLoopDir, ExpectedCount))
				{
					return true;
				}
				int32 ExitCode = -1;
				if (GProc.IsValid())
				{
					FPlatformProcess::GetProcReturnCode(GProc, &ExitCode);
				}
				CloseProcessHandlesLocked();
				OutError = FString::Printf(TEXT("Cook server exited unexpectedly (exit %d). See output log"), ExitCode);
				return false;
			}

			FPlatformProcess::Sleep(0.01f);
		}
	}

	bool EnsureServerStartedAndCookedLocked(
		TFunctionRef<void(const FString&)> OnStatus,
		const TAtomic<bool>* CancelFlag,
		FString& OutError)
	{
		if (GProc.IsValid() && FPlatformProcess::IsProcRunning(GProc))
		{
			OnStatus(TEXT("Cooking assets..."));
			if (!WriteRequestFile(GLoopDir, TEXT("mods")))
			{
				OutError = FString::Printf(TEXT("Failed to write cook request in %s"), *GLoopDir);
				return false;
			}
			++GRequestCount;
			return WaitForDoneLocked(GRequestCount, OnStatus, CancelFlag, OutError);
		}

		CloseProcessHandlesLocked();

		const FString EditorCmd = GetEditorCmdPath();
		if (EditorCmd.IsEmpty())
		{
			OutError = TEXT("UnrealEditor-Cmd not found in engine binaries");
			return false;
		}

		const FString SavedDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir());
		GLoopDir = SavedDir / TEXT("CookServerLoop") / FString::FromInt(FPlatformProcess::GetCurrentProcessId());

		IFileManager& FM = IFileManager::Get();
		FM.DeleteDirectory(*GLoopDir, false, true);
		FM.MakeDirectory(*GLoopDir, true);

		const FString ProjectPath = FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath());
		const FString ModsDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir()) / TEXT("Mods");

		const FString Args = FString::Printf(
			TEXT("\"%s\" -run=Cook"
				" -TargetPlatform=Windows"
				" -ExtraMaterialPlatforms=Mac"
				" -unversioned -fileopenlog -stdout -unattended -NoLogTimes"
				" -iterate -legacyiterativerequireexe"
				" -notraceserver -NoAssetRegistryCacheWrite -fastexit"
				" -CookSkipRequests -cookdir=\"%s\""
				" -CookServerLoop=\"%s\" -CookServerKeepCooked"),
			*ProjectPath, *ModsDir, *GLoopDir);

		UE_LOG(LogWWCookServer, Display, TEXT("Starting persistent cook server: %s %s"), *EditorCmd, *Args);
		OnStatus(TEXT("Starting cook server..."));

		FPlatformProcess::CreatePipe(GPipeRead, GPipeWrite);
		GProc = FPlatformProcess::CreateProc(
			*EditorCmd, *Args,
			false, true, true,
			nullptr, 0, nullptr, GPipeWrite, nullptr);

		if (!GProc.IsValid())
		{
			CloseProcessHandlesLocked();
			OutError = TEXT("Failed to launch UnrealEditor-Cmd");
			return false;
		}

		GRequestCount = 1;
		return WaitForDoneLocked(GRequestCount, OnStatus, CancelFlag, OutError);
	}

	void FindCookedFilesForPackage(const FString& CookedDir, const FString& PackageRelPath, TArray<FString>& OutFiles)
	{
		OutFiles.Reset();
		const FString PackageFull = CookedDir / PackageRelPath;
		const FString ParentDir = FPaths::GetPath(PackageFull);
		const FString BaseName = FPaths::GetCleanFilename(PackageFull);

		TArray<FString> Matches;
		IFileManager::Get().FindFiles(Matches, *(ParentDir / (BaseName + TEXT(".*"))), true, false);
		Matches.Sort();
		for (const FString& FileName : Matches)
		{
			OutFiles.Add(ParentDir / FileName);
		}
	}

	bool BuildPakPlan(
		int32 ChunkId,
		const FString& PaksDir,
		FString& OutPakCommandsPath,
		FString& OutPakPath,
		FString& OutError)
	{
		const FString SavedDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir());
		const FString CookedDir = SavedDir / TEXT("Cooked/Windows");
		const FString ManifestsDir = CookedDir / TEXT("Whiskerwood/Metadata/ChunkManifest");
		const FString PlanDir = SavedDir / TEXT("DirectPak");

		IFileManager& FM = IFileManager::Get();
		FM.MakeDirectory(*PlanDir, true);
		FM.MakeDirectory(*PaksDir, true);

		const FString TargetChunk = FString::Printf(TEXT("pakchunk%d"), ChunkId);
		const FString ManifestPath = ManifestsDir / (TargetChunk + TEXT(".txt"));
		TArray<FString> Lines;
		if (!FFileHelper::LoadFileToStringArray(Lines, *ManifestPath))
		{
			OutError = FString::Printf(TEXT("Failed to read %s"), *ManifestPath);
			return false;
		}

		TArray<FString> TargetFiles;
		const FString CookedMarker = TEXT("/Saved/Cooked/Windows/");
		for (FString& Line : Lines)
		{
			Line.TrimStartAndEndInline();
			Line.ReplaceInline(TEXT("\\"), TEXT("/"));
			const int32 MarkerIdx = Line.Find(CookedMarker, ESearchCase::IgnoreCase);
			if (MarkerIdx == INDEX_NONE)
			{
				continue;
			}

			TArray<FString> CookedFiles;
			FindCookedFilesForPackage(CookedDir, Line.Mid(MarkerIdx + CookedMarker.Len()), CookedFiles);
			TargetFiles.Append(CookedFiles);
		}

		if (TargetFiles.Num() == 0)
		{
			OutError = FString::Printf(TEXT("No cooked files found for %s"), *TargetChunk);
			return false;
		}

		FString CookedDirPrefix = CookedDir;
		CookedDirPrefix.ReplaceInline(TEXT("\\"), TEXT("/"));
		if (!CookedDirPrefix.EndsWith(TEXT("/")))
		{
			CookedDirPrefix += TEXT("/");
		}

		FString PakListContent;
		for (const FString& FilePath : TargetFiles)
		{
			FString NormPath = FilePath;
			NormPath.ReplaceInline(TEXT("\\"), TEXT("/"));
			FString RelPath = NormPath;
			if (RelPath.StartsWith(CookedDirPrefix, ESearchCase::IgnoreCase))
			{
				RelPath.RightChopInline(CookedDirPrefix.Len());
			}
			PakListContent += FString::Printf(TEXT("\"%s\" \"../../../%s\" -compress\n"), *NormPath, *RelPath);
		}

		const FString PakListPath = PlanDir / FString::Printf(TEXT("PakList_%s-Windows.txt"), *TargetChunk);
		if (!FFileHelper::SaveStringToFile(PakListContent, *PakListPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			OutError = FString::Printf(TEXT("Failed to write %s"), *PakListPath);
			return false;
		}

		OutPakPath = PaksDir / FString::Printf(TEXT("%s-Windows.pak"), *TargetChunk);
		FM.Delete(*OutPakPath, false, true);

		OutPakCommandsPath = PlanDir / TEXT("PakCommands.txt");
		const FString PakCommandsContent = FString::Printf(TEXT("\"%s\" -create=\"%s\"\n"), *OutPakPath, *PakListPath);
		if (!FFileHelper::SaveStringToFile(PakCommandsContent, *OutPakCommandsPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			OutError = FString::Printf(TEXT("Failed to write %s"), *OutPakCommandsPath);
			return false;
		}

		return true;
	}
}

bool CookServer::CookAndPakChunk(
	int32 ChunkId,
	const FString& PaksDir,
	TFunctionRef<void(const FString&)> OnStatus,
	const TAtomic<bool>* CancelFlag,
	FString& OutError)
{
	FScopeLock Lock(&GServerLock);

	if (!EnsureServerStartedAndCookedLocked(OnStatus, CancelFlag, OutError))
	{
		return false;
	}

	OnStatus(TEXT("Building pak..."));

	FString PakCommandsPath, PakPath;
	if (!BuildPakPlan(ChunkId, PaksDir, PakCommandsPath, PakPath, OutError))
	{
		return false;
	}

	const FString ProjectPath = FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath());
	const FString OpenOrder = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir())
		/ TEXT("Build/Windows/FileOpenOrder/CookerOpenOrder.log");

	FString PakCmd = FString::Printf(TEXT("pak:\"%s\""), *ProjectPath);
	if (FPaths::FileExists(OpenOrder))
	{
		PakCmd += FString::Printf(TEXT(" -secondaryOrder=\"%s\""), *OpenOrder);
	}
	PakCmd += FString::Printf(
		TEXT(" -unattended -patchpaddingalign=2048 -compressionformats=Oodle"
			" -compresslevel=4 -compressmethod=Kraken -platform=Windows"
			" -CreateMultiple=\"%s\""),
		*PakCommandsPath);

	if (!WriteRequestFile(GLoopDir, PakCmd))
	{
		OutError = FString::Printf(TEXT("Failed to write pak request in %s"), *GLoopDir);
		return false;
	}

	++GRequestCount;
	if (!WaitForDoneLocked(GRequestCount, OnStatus, CancelFlag, OutError))
	{
		return false;
	}

	if (!FPaths::FileExists(PakPath))
	{
		OutError = FString::Printf(TEXT("Packing failed: %s was not created. See output log"), *PakPath);
		return false;
	}

	return true;
}

void CookServer::Shutdown()
{
	FScopeLock Lock(&GServerLock);

	if (GProc.IsValid() && FPlatformProcess::IsProcRunning(GProc))
	{
		if (!GLoopDir.IsEmpty())
		{
			WriteRequestFile(GLoopDir, TEXT("quit"));
		}

		const double Deadline = FPlatformTime::Seconds() + 5.0;
		while (FPlatformProcess::IsProcRunning(GProc) && FPlatformTime::Seconds() < Deadline)
		{
			FPlatformProcess::Sleep(0.05f);
		}
	}

	KillProcessLocked();
	if (!GLoopDir.IsEmpty())
	{
		IFileManager::Get().DeleteDirectory(*GLoopDir, false, true);
		GLoopDir.Reset();
	}
}
