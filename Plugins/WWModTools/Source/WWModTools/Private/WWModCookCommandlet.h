#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "WWModCookCommandlet.generated.h"

// Cooks and installs a mod:
//   UnrealEditor-Cmd <project> -run=WWModCook -Mod=<ModName>
UCLASS()
class UWWModCookCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UWWModCookCommandlet();

	virtual int32 Main(const FString& Params) override;
};
