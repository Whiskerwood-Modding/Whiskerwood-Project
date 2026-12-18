#include "LoomConvertCommandlet.h"

#include "LoomBuild.h"
#include "LoomConvert.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"

DEFINE_LOG_CATEGORY_STATIC(LogLoomConvertCommandlet, Log, All);

int32 ULoomConvertCommandlet::Main(const FString& Params)
{
	FString List;
	if (!FParse::Value(*Params, TEXT("assets="), List, false))
	{
		UE_LOG(LogLoomConvertCommandlet, Error, TEXT("LoomConvert: name the assets to convert with -assets=<package>,..."));
		return 1;
	}
	TArray<FString> Packages;
	List.ParseIntoArray(Packages, TEXT(","));
	TArray<UObject*> Assets;
	for (const FString& Package : Packages)
	{
		UObject* Asset = LoadObject<UObject>(nullptr, *(Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package)));
		if (!Asset)
		{
			UE_LOG(LogLoomConvertCommandlet, Error, TEXT("LoomConvert: no asset %s"), *Package);
			return 1;
		}
		Assets.Add(Asset);
	}
	const TSharedRef<FJsonObject> Report = FLoomConvert::Run(Assets);
	for (const TSharedPtr<FJsonValue>& Value : Report->GetArrayField(TEXT("refused")))
	{
		const TSharedPtr<FJsonObject>& Refused = Value->AsObject();
		UE_LOG(LogLoomConvertCommandlet, Error, TEXT("LoomConvert: %s: %s"), *Refused->GetStringField(TEXT("path")), *Refused->GetStringField(TEXT("reason")));
	}
	for (const TSharedPtr<FJsonValue>& Value : Report->GetArrayField(TEXT("errors")))
	{
		UE_LOG(LogLoomConvertCommandlet, Error, TEXT("LoomConvert: %s"), *Value->AsString());
	}
	FString ReportPath;
	if (FParse::Value(*Params, TEXT("report="), ReportPath)
		&& !FFileHelper::SaveStringToFile(FLoomBuild::ToText(Report), *ReportPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogLoomConvertCommandlet, Error, TEXT("LoomConvert: cannot write %s"), *ReportPath);
		return 1;
	}
	return Report->GetBoolField(TEXT("ok")) ? 0 : 1;
}
