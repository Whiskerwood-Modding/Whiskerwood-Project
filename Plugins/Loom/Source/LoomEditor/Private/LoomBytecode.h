#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

/**
 * A compiled function's script, read from memory as loom.cooked's statements: each with its
 * offset in the script, as `at`, and its expression tagged by `token`.
 */
struct FLoomBytecode
{
	/** The function's statements, or false with why the script could not be read. */
	static bool Read(const UFunction* Function, TArray<TSharedPtr<FJsonValue>>& OutStatements, FString& OutError);

	/** A property as loom.cooked describes one: its name, type, and how a parameter is passed. */
	static TSharedRef<FJsonObject> Property(const FProperty* Property);

	/** A property's type, tagged by `kind`. */
	static TSharedRef<FJsonObject> Type(const FProperty* Property);
};
