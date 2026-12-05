#include "WWModCookCommandlet.h"
#include "ModActions.h"

#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWWModCook, Log, All);

UWWModCookCommandlet::UWWModCookCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
}

int32 UWWModCookCommandlet::Main(const FString& Params)
{
	FString ModName;
	if (!FParse::Value(*Params, TEXT("Mod="), ModName) || ModName.IsEmpty())
	{
		UE_LOG(LogWWModCook, Error, TEXT("Usage: -run=WWModCook -Mod=<ModName>"));
		return 1;
	}

	FString Error;
	if (!ModActions::CookAndInstallModSync(ModName, Error))
	{
		UE_LOG(LogWWModCook, Error, TEXT("%s"), *Error);
		return 1;
	}

	return 0;
}
