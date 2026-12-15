#pragma once

#include "CoreMinimal.h"

namespace CookServer
{
	// Cooks mod content via a persistent UnrealEditor-Cmd process and packs the target chunk in-process.
	bool CookAndPakChunk(
		int32 ChunkId,
		const FString& PaksDir,
		TFunctionRef<void(const FString&)> OnStatus,
		const TAtomic<bool>* CancelFlag,
		FString& OutError);

	// Stops the persistent cook server if one is running.
	void Shutdown();
}
