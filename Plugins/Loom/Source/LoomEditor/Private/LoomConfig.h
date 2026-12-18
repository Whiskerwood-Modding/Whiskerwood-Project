#pragma once

#include "CoreMinimal.h"

/**
 * Project-level Loom settings read from `<ProjectDir>/loom.json` (with optional
 * `<ProjectDir>/loom.local.json` overrides), plus Unreal content-mount resolution.
 */
struct FLoomConfig
{
	struct FMount
	{
		/** Mount prefix without trailing slash, e.g. `/Game` or `/TestPluginMod`. */
		FString Name;
		/** Full normalized path to the mount's `Content` directory. */
		FString ContentDir;
		/** Project-relative path to the mount's `Content` directory, with `/` separators. */
		FString RelContentDir;
	};

	bool bHasFile = false;
	TArray<FString> Roots;
	TArray<FString> Exclude;
	bool bHasInstancing = false;
	TArray<FString> InstancingAllow;
	TArray<FString> InstancingDeny;

	/** Loads `loom.json` and optional `loom.local.json` from the current project directory. */
	static FLoomConfig Load();

	/** Returns the full disk directories to watch for `.lm` changes. */
	TArray<FString> WatchDirs() const;

	/**
	 * Maps an Unreal package path (`/Game/X/BP` or `/MyPlugin/X/BP`) to its project-relative `.lm`
	 * source path if it is covered by `Roots` and not in `Exclude`. Otherwise returns false and
	 * sets `OutKind` and `OutReason`.
	 */
	bool SourceOf(const FString& Package, FString& OutSource, FString& OutKind, FString& OutReason) const;
};
