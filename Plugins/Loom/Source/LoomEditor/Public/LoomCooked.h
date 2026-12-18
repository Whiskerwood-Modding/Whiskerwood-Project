#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Blueprints, structs and enums in memory, written as loom.cooked, which `loom lift` turns into
 * sources. What a class compiled to is read, not its graphs, so a Blueprint the editor made reads
 * the same as one loom built or one a game shipped.
 */
struct LOOMEDITOR_API FLoomCooked
{
	/**
	 * The whole input for the assets: each a Blueprint, a user-defined struct or a user-defined
	 * enum. One that cannot be written is left out, with why in OutErrors.
	 */
	static TSharedRef<FJsonObject> Input(const TArray<UObject*>& Assets, TArray<FString>& OutErrors);

	/** One asset, or null with why it cannot be written. */
	static TSharedPtr<FJsonObject> Asset(UObject* Asset, FString& OutError);

	/** One value of a property, as the format writes it: a struct with every field it keeps. */
	static TSharedRef<FJsonValue> Value(const FProperty* Property, const void* Value);
};
