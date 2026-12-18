#pragma once

#include "Commandlets/Commandlet.h"
#include "LoomConvertCommandlet.generated.h"

/**
 * UnrealEditor-Cmd <project> -run=LoomConvert -assets=<package>[,<package>...] [-report=<report.json>]
 * Converts each asset, a Blueprint, a user-defined struct or a user-defined enum named by its
 * package, as Convert to Loom does in the editor, and exits 0 when every one was converted. The
 * report is FLoomConvert's.
 */
UCLASS()
class ULoomConvertCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	virtual int32 Main(const FString& Params) override;
};
