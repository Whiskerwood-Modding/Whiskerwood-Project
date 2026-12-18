#include "LoomConfig.h"

#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	FString TrimTrailingSlash(FString Path)
	{
		Path.ReplaceInline(TEXT("\\"), TEXT("/"));
		while (Path.EndsWith(TEXT("/")))
		{
			Path.LeftChopInline(1);
		}
		return Path;
	}

	bool PackageIsUnder(const FString& Package, const FString& Prefix)
	{
		const FString Clean = TrimTrailingSlash(Prefix);
		return Package == Clean || Package.StartsWith(Clean + TEXT("/"));
	}

	TArray<FLoomConfig::FMount> DiscoverMounts()
	{
		TArray<FLoomConfig::FMount> Mounts;
		const FString ProjectDir = TrimTrailingSlash(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()));

		FLoomConfig::FMount Game;
		Game.Name = TEXT("/Game");
		Game.ContentDir = TrimTrailingSlash(FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir()));
		Game.RelContentDir = TEXT("Content");
		Mounts.Add(MoveTemp(Game));

		for (const TSharedRef<IPlugin>& Plugin : IPluginManager::Get().GetEnabledPlugins())
		{
			if (Plugin->GetLoadedFrom() != EPluginLoadedFrom::Project || !Plugin->CanContainContent())
			{
				continue;
			}
			const FString ContentDir = TrimTrailingSlash(FPaths::ConvertRelativePathToFull(Plugin->GetContentDir()));
			FString Rel = ContentDir;
			if (!FPaths::MakePathRelativeTo(Rel, *(ProjectDir + TEXT("/"))))
			{
				continue;
			}
			Rel = TrimTrailingSlash(Rel);
			if (Rel.StartsWith(TEXT("..")))
			{
				continue;
			}
			FLoomConfig::FMount Mount;
			Mount.Name = TEXT("/") + Plugin->GetName();
			Mount.ContentDir = ContentDir;
			Mount.RelContentDir = Rel;
			Mounts.Add(MoveTemp(Mount));
		}
		return Mounts;
	}

	bool NormalizePrefix(const FString& Raw, const TArray<FLoomConfig::FMount>& Mounts, FString& OutPrefix)
	{
		const FString Clean = TrimTrailingSlash(Raw.TrimStartAndEnd());
		if (Clean.StartsWith(TEXT("/")))
		{
			OutPrefix = Clean;
			return true;
		}
		for (const FLoomConfig::FMount& Mount : Mounts)
		{
			if (Clean == Mount.RelContentDir)
			{
				OutPrefix = Mount.Name;
				return true;
			}
			const FString DirPrefix = Mount.RelContentDir + TEXT("/");
			if (Clean.StartsWith(DirPrefix))
			{
				OutPrefix = Mount.Name + TEXT("/") + Clean.RightChop(DirPrefix.Len());
				return true;
			}
		}
		return false;
	}

	const FLoomConfig::FMount* FindMountForPackage(const FString& Package, const TArray<FLoomConfig::FMount>& Mounts, FString& OutTail)
	{
		const FString Clean = TrimTrailingSlash(Package);
		if (!Clean.StartsWith(TEXT("/")))
		{
			return nullptr;
		}
		const FString Rest = Clean.RightChop(1);
		FString Head;
		if (!Rest.Split(TEXT("/"), &Head, &OutTail))
		{
			Head = Rest;
			OutTail.Empty();
		}
		const FString MountName = TEXT("/") + Head;
		for (const FLoomConfig::FMount& Mount : Mounts)
		{
			if (Mount.Name == MountName)
			{
				return &Mount;
			}
		}
		return nullptr;
	}

	void ReadStringArray(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, TArray<FString>& Out, bool& bOutFound)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Obj->TryGetArrayField(Field, Values))
		{
			return;
		}
		bOutFound = true;
		Out.Reset();
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			FString Str;
			if (Value->TryGetString(Str))
			{
				Out.Add(Str);
			}
		}
	}

	void ApplyFile(const FString& Path, FLoomConfig& Config, bool& bHasRoots)
	{
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			return;
		}
		TSharedPtr<FJsonObject> Json;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Json) || !Json.IsValid())
		{
			return;
		}
		Config.bHasFile = true;
		ReadStringArray(Json, TEXT("roots"), Config.Roots, bHasRoots);
		bool bDummy = false;
		ReadStringArray(Json, TEXT("exclude"), Config.Exclude, bDummy);
		const TSharedPtr<FJsonObject>* Instancing = nullptr;
		if (Json->TryGetObjectField(TEXT("instancing"), Instancing) && Instancing && Instancing->IsValid())
		{
			Config.bHasInstancing = true;
			Config.InstancingAllow.Reset();
			Config.InstancingDeny.Reset();
			ReadStringArray(*Instancing, TEXT("allow"), Config.InstancingAllow, bDummy);
			ReadStringArray(*Instancing, TEXT("deny"), Config.InstancingDeny, bDummy);
		}
	}
}

FLoomConfig FLoomConfig::Load()
{
	FLoomConfig Config;
	bool bHasRoots = false;
	const FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	ApplyFile(ProjectDir / TEXT("loom.json"), Config, bHasRoots);
	ApplyFile(ProjectDir / TEXT("loom.local.json"), Config, bHasRoots);
	if (!bHasRoots)
	{
		Config.Roots = { TEXT("/Game") };
	}
	return Config;
}

TArray<FString> FLoomConfig::WatchDirs() const
{
	const TArray<FMount> Mounts = DiscoverMounts();
	TArray<FString> Excludes;
	for (const FString& Entry : Exclude)
	{
		FString Prefix;
		if (NormalizePrefix(Entry, Mounts, Prefix))
		{
			Excludes.Add(Prefix);
		}
	}
	TArray<FString> Dirs;
	auto AddIfValid = [&](const FString& PackagePrefix, const FString& Dir)
	{
		if (!FPaths::DirectoryExists(Dir))
		{
			return;
		}
		if (Excludes.ContainsByPredicate([&](const FString& Excl) { return PackageIsUnder(PackagePrefix, Excl); }))
		{
			return;
		}
		Dirs.AddUnique(Dir);
	};
	for (const FString& Entry : Roots)
	{
		const FString Clean = TrimTrailingSlash(Entry.TrimStartAndEnd());
		if (Clean == TEXT("Plugins/*/Content") || Clean == TEXT("Plugins/*"))
		{
			for (const FMount& Mount : Mounts)
			{
				if (Mount.Name != TEXT("/Game"))
				{
					AddIfValid(Mount.Name, Mount.ContentDir);
				}
			}
			continue;
		}
		FString Prefix;
		if (!NormalizePrefix(Clean, Mounts, Prefix))
		{
			continue;
		}
		FString Tail;
		if (const FMount* Mount = FindMountForPackage(Prefix, Mounts, Tail))
		{
			const FString Dir = Tail.IsEmpty() ? Mount->ContentDir : (Mount->ContentDir / Tail);
			AddIfValid(Prefix, Dir);
		}
	}
	return Dirs;
}

bool FLoomConfig::SourceOf(const FString& Package, FString& OutSource, FString& OutKind, FString& OutReason) const
{
	const TArray<FMount> Mounts = DiscoverMounts();
	FString Tail;
	const FMount* Mount = FindMountForPackage(Package, Mounts, Tail);
	if (!Mount || Tail.IsEmpty())
	{
		OutKind = TEXT("outside project");
		OutReason = bHasFile
			? TEXT("since it isn't under /Game or an enabled project plugin with content")
			: TEXT("since it isn't under /Game, the project's Content, where sources go (add a loom.json to include plugin roots)");
		return false;
	}
	TArray<FString> Excludes;
	for (const FString& Entry : Exclude)
	{
		FString Prefix;
		if (NormalizePrefix(Entry, Mounts, Prefix))
		{
			Excludes.Add(Prefix);
		}
	}
	if (Excludes.ContainsByPredicate([&](const FString& Excl) { return PackageIsUnder(Package, Excl); }))
	{
		OutKind = TEXT("excluded");
		OutReason = TEXT("since it is excluded by loom.json");
		return false;
	}
	bool bInRoot = false;
	for (const FString& Entry : Roots)
	{
		const FString Clean = TrimTrailingSlash(Entry.TrimStartAndEnd());
		if (Clean == TEXT("Plugins/*/Content") || Clean == TEXT("Plugins/*"))
		{
			if (Mount->Name != TEXT("/Game"))
			{
				bInRoot = true;
				break;
			}
			continue;
		}
		FString Prefix;
		if (NormalizePrefix(Clean, Mounts, Prefix) && PackageIsUnder(Package, Prefix))
		{
			bInRoot = true;
			break;
		}
	}
	if (!bInRoot)
	{
		OutKind = bHasFile ? TEXT("outside roots") : TEXT("not under /Game");
		OutReason = bHasFile
			? TEXT("since it isn't under any root listed in loom.json")
			: TEXT("since it isn't under /Game, the project's Content, where sources go (add a loom.json to include plugin roots)");
		return false;
	}
	OutSource = Mount->RelContentDir + TEXT("/") + Tail + TEXT(".lm");
	return true;
}
