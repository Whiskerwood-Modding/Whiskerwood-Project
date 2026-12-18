#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Convert to Loom: writes a source for each Blueprint, struct or enum, beside it, from what it
 * compiled to, and makes it loom's. The asset is left as it is until its source changes, and is
 * built from the source from then on, so a conversion that misses something changes nothing
 * until the source is edited.
 *
 * A source that doesn't compile is taken away again, since every source in the project compiles
 * together, and its asset is left as it was. An asset that already has a source beside it is not
 * converted, so a source is never overwritten.
 *
 * The report:
 *   ok         whether every asset was converted
 *   converted  [{path, source}], source relative to the project
 *   refused    [{path, reason}], what lift could not write a source for, and why
 *   errors     [message]
 */
struct LOOMEDITOR_API FLoomConvert
{
	static TSharedRef<FJsonObject> Run(const TArray<UObject*>& Assets);

	/** Whether Convert to Loom can take an asset: a Blueprint, a user-defined struct or enum. */
	static bool Converts(const UObject* Asset);
	static bool Converts(const UClass* AssetClass);
};
