#include "LoomConvert.h"

#include "Animation/AnimBlueprint.h"
#include "Engine/Blueprint.h"
#include "Engine/UserDefinedEnum.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "LoomApplier.h"
#include "LoomBuild.h"
#include "LoomConfig.h"
#include "LoomCooked.h"
#include "LoomTypes.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopedSlowTask.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StructUtils/UserDefinedStruct.h"

DEFINE_LOG_CATEGORY_STATIC(LogLoomConvert, Log, All);

bool FLoomConvert::Converts(const UClass* AssetClass)
{
	// An Animation Blueprint is a Blueprint, but its anim graph is not something loom writes.
	return AssetClass && ((AssetClass->IsChildOf<UBlueprint>() && !AssetClass->IsChildOf<UAnimBlueprint>())
		|| AssetClass->IsChildOf<UUserDefinedStruct>() || AssetClass->IsChildOf<UUserDefinedEnum>());
}

bool FLoomConvert::Converts(const UObject* Asset)
{
	if (!Asset || !Converts(Asset->GetClass()))
	{
		return false;
	}
	if (const UBlueprint* Blueprint = Cast<UBlueprint>(Asset); Blueprint && Blueprint->BlueprintType == BPTYPE_MacroLibrary)
	{
		return false;
	}
	return true;
}

namespace
{
	/// What an asset is called, for a line about it: convert takes structs and enums too.
	const TCHAR* Noun(const UObject* Asset)
	{
		if (Asset->IsA<UUserDefinedStruct>())
		{
			return TEXT("struct");
		}
		return Asset->IsA<UUserDefinedEnum>() ? TEXT("enum") : TEXT("Blueprint");
	}
}

TSharedRef<FJsonObject> FLoomConvert::Run(const TArray<UObject*>& Assets)
{
	TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
	TArray<FString> Errors;
	TArray<TSharedPtr<FJsonValue>> Converted;
	TArray<TSharedPtr<FJsonValue>> Refused;
	auto Finish = [&]()
	{
		TArray<TSharedPtr<FJsonValue>> ErrorValues;
		for (const FString& Error : Errors)
		{
			ErrorValues.Add(MakeShared<FJsonValueString>(Error));
		}
		Report->SetBoolField(TEXT("ok"), Errors.IsEmpty() && Refused.IsEmpty());
		Report->SetArrayField(TEXT("converted"), Converted);
		Report->SetArrayField(TEXT("refused"), Refused);
		Report->SetArrayField(TEXT("errors"), ErrorValues);
		UE_LOG(LogLoomConvert, Display, TEXT("LoomConvert: %d converted, %d refused, %d errors"), Converted.Num(), Refused.Num(), Errors.Num());
		return Report;
	};
	// Each refusal says what the person converting can do about it: change the Blueprint, keep it
	// as one for now, or report a bug in Loom.
	auto Refuse = [&](const FString& Path, const FString& Kind, const FString& Why)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("path"), Path);
		Entry->SetStringField(TEXT("kind"), Kind);
		Entry->SetStringField(TEXT("reason"), TEXT("not converted, ") + Why);
		Refused.Add(MakeShared<FJsonValueObject>(Entry));
	};

	const FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	const FLoomConfig Config = FLoomConfig::Load();
	TArray<UObject*> Taken;
	for (UObject* Asset : Assets)
	{
		const FString Package = Asset->GetOutermost()->GetName();
		FString Source;
		FString RefusalKind;
		FString RefusalReason;
		if (!Config.SourceOf(Package, Source, RefusalKind, RefusalReason))
		{
			Refuse(Package, RefusalKind, RefusalReason);
		}
		else if (FPaths::FileExists(ProjectDir / Source))
		{
			Refuse(Package, TEXT("already converted"), FString::Printf(TEXT("since it is already a Loom %s (%s)"), Noun(Asset), *Source));
		}
		else if (const UBlueprint* Blueprint = Cast<UBlueprint>(Asset); Blueprint && Blueprint->BlueprintType == BPTYPE_MacroLibrary)
		{
			Refuse(Package, TEXT("not convertible"), TEXT("since Blueprint Macro Libraries cannot be converted"));
		}
		else if (!Converts(Asset))
		{
			Refuse(Package, TEXT("not convertible"), TEXT("since only Blueprints, structs and enums convert, and not Animation Blueprints"));
		}
		else
		{
			Taken.Add(Asset);
		}
	}
	if (Taken.IsEmpty())
	{
		return Finish();
	}

	// Converting runs the compiler and then a build, each one call that cannot report its way
	// through, so the steps are what there is to show. The build's own dialog sits under this one.
	FScopedSlowTask Progress(3.0f, FText::FromString(TEXT("Converting to Loom")));
	Progress.MakeDialog();
	Progress.EnterProgressFrame(1.0f, FText::FromString(TEXT("Writing sources")));

	const FString WorkDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectIntermediateDir() / TEXT("Loom/convert"));
	const FString InputPath = WorkDir / TEXT("input.json");
	const FString LiftPath = WorkDir / TEXT("lift.json");
	IFileManager::Get().Delete(*LiftPath);
	if (!FFileHelper::SaveStringToFile(FLoomBuild::ToText(FLoomCooked::Input(Taken, Errors)), *InputPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		Errors.Add(FString::Printf(TEXT("cannot write %s"), *InputPath));
		return Finish();
	}

	// Lift reads against the types in memory, which take in the assets being converted, saved
	// where the build saves them.
	const FString TypesPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectIntermediateDir() / TEXT("Loom/types.json"));
	if (!FFileHelper::SaveStringToFile(FLoomBuild::ToText(FLoomTypes::Dump({})), *TypesPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		Errors.Add(FString::Printf(TEXT("cannot write %s"), *TypesPath));
		return Finish();
	}

	// Lift writes each source beside its asset, and says which it wrote and which it refused.
	const FString Compiler = FLoomBuild::ProgramPath(TEXT("loom"));
	if (!FPaths::FileExists(Compiler))
	{
		Errors.Add(FString::Printf(TEXT("the Loom compiler is missing from the plugin: no %s"), *Compiler));
		return Finish();
	}
	int32 Code = -1;
	FString Stdout;
	FString Stderr;
	const FString Params = FString::Printf(TEXT("lift \"%s\" --project \"%s\" --report \"%s\""), *InputPath, *ProjectDir, *LiftPath);
	FString LiftText;
	TSharedPtr<FJsonObject> Lift;
	if (!FPlatformProcess::ExecProcess(*Compiler, *Params, &Code, &Stdout, &Stderr)
		|| !FFileHelper::LoadFileToString(LiftText, *LiftPath)
		|| !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(LiftText), Lift) || !Lift.IsValid())
	{
		Errors.Add(FString::Printf(TEXT("Nothing was converted, because of a bug in Loom: lifting failed (exit %d): %s"), Code, *(Stderr.TrimStartAndEnd().IsEmpty() ? Stdout : Stderr).TrimStartAndEnd()));
		return Finish();
	}
	const TArray<TSharedPtr<FJsonValue>>* LiftRefused = nullptr;
	if (Lift->TryGetArrayField(TEXT("refused"), LiftRefused))
	{
		for (const TSharedPtr<FJsonValue>& Value : *LiftRefused)
		{
			const TSharedPtr<FJsonObject>& Entry = Value->AsObject();
			const FString Kind = Entry->GetStringField(TEXT("kind"));
			const FString What = Entry->GetStringField(TEXT("what"));
			if (Kind == TEXT("loom cannot express"))
			{
				Refuse(Entry->GetStringField(TEXT("path")), Kind, FString::Printf(TEXT("since Loom can't write %s"), *What));
			}
			else if (Kind == TEXT("not lifted yet"))
			{
				Refuse(Entry->GetStringField(TEXT("path")), Kind, FString::Printf(TEXT("since converting can't read %s yet"), *What));
			}
			else if (Kind == TEXT("the project lacks it"))
			{
				Refuse(Entry->GetStringField(TEXT("path")), Kind, FString::Printf(TEXT("since the project doesn't have %s"), *What));
			}
			else
			{
				Refuse(Entry->GetStringField(TEXT("path")), Kind, TEXT("because of a bug in Loom: ") + Entry->GetStringField(TEXT("reason")));
			}
		}
	}
	TMap<FString, FString> Written;
	const TArray<TSharedPtr<FJsonValue>>* Lifted = nullptr;
	if (Lift->TryGetArrayField(TEXT("lifted"), Lifted))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Lifted)
		{
			const TSharedPtr<FJsonObject>& Entry = Value->AsObject();
			Written.Add(Entry->GetStringField(TEXT("path")), Entry->GetStringField(TEXT("source")));
		}
	}
	if (Written.IsEmpty())
	{
		return Finish();
	}

	// The build compiles the new sources with every other, and makes each converted asset loom's
	// with the record its source compiles to, rather than building it. A new source that doesn't
	// compile is taken out, and its asset refused with its errors, and the rest are built again,
	// since one source can use another: until they compile, or none is left.
	Progress.EnterProgressFrame(1.0f, FText::FromString(TEXT("Checking the sources compile")));
	TSharedPtr<FJsonObject> Build;
	while (!Written.IsEmpty())
	{
		TSet<FString> Adopt;
		Written.GetKeys(Adopt);
		Build = FLoomBuild::Run(false, Adopt);
		TMap<FString, TArray<FString>> Failing;
		for (const TSharedPtr<FJsonValue>& Value : Build->GetArrayField(TEXT("errors")))
		{
			const TSharedPtr<FJsonObject>& Error = Value->AsObject();
			const FString File = Error->GetStringField(TEXT("file"));
			for (const TPair<FString, FString>& Source : Written)
			{
				if (Source.Value == File)
				{
					FString Where = File;
					int32 Line = 0;
					int32 Column = 0;
					if (Error->TryGetNumberField(TEXT("line"), Line) && Error->TryGetNumberField(TEXT("column"), Column))
					{
						Where += FString::Printf(TEXT(":%d:%d"), Line, Column);
					}
					Failing.FindOrAdd(Source.Key).Add(Where + TEXT(": ") + Error->GetStringField(TEXT("message")));
				}
			}
		}
		if (Failing.IsEmpty())
		{
			break;
		}
		for (const TPair<FString, TArray<FString>>& Failed : Failing)
		{
			// Left behind, it would fail every build.
			IFileManager::Get().Delete(*(ProjectDir / Written[Failed.Key]));
			Written.Remove(Failed.Key);
			Refuse(Failed.Key, TEXT("does not compile"), TEXT("because of a bug in Loom: the source it was given doesn't compile: ") + FString::Join(Failed.Value, TEXT("; ")));
		}
	}
	if (Written.IsEmpty())
	{
		return Finish();
	}
	TSet<FString> Adopted;
	for (const TSharedPtr<FJsonValue>& Value : Build->GetArrayField(TEXT("blueprints")))
	{
		const TSharedPtr<FJsonObject>& Entry = Value->AsObject();
		if (Entry->GetStringField(TEXT("status")) == TEXT("adopted"))
		{
			Adopted.Add(Entry->GetStringField(TEXT("path")));
		}
	}
	for (const TPair<FString, FString>& Source : Written)
	{
		if (Adopted.Contains(Source.Key))
		{
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("path"), Source.Key);
			Entry->SetStringField(TEXT("source"), Source.Value);
			Converted.Add(MakeShared<FJsonValueObject>(Entry));
		}
	}
	// Taking an asset as loom's leaves the Blueprint the person drew. Building it again from the
	// source it was given puts the generated Blueprint there instead, which is what converting
	// says it does, and is what they then work on. The record comes off so the build sees it as
	// changed; it is on them already, so the build may replace them now.
	for (const FString& Path : Adopted)
	{
		if (UObject* Asset = FLoomApplier::FindAsset(Path))
		{
			FLoomApplier::ClearBuildRecord(Asset);
		}
	}
	if (!Adopted.IsEmpty())
	{
		Progress.EnterProgressFrame(1.0f, FText::FromString(TEXT("Building the Blueprints")));
		FLoomBuild::Run(false, {});
	}

	if (Adopted.Num() < Written.Num())
	{
		// The new sources compile, so it's the project's own that don't, and nothing can build
		// until they do.
		TArray<FString> Broken;
		TArray<FString> Lines;
		for (const TSharedPtr<FJsonValue>& Value : Build->GetArrayField(TEXT("errors")))
		{
			const TSharedPtr<FJsonObject>& Error = Value->AsObject();
			const FString File = Error->GetStringField(TEXT("file"));
			if (!File.IsEmpty())
			{
				Broken.AddUnique(File);
			}
			Lines.Add(File.IsEmpty() ? Error->GetStringField(TEXT("message")) : File + TEXT(": ") + Error->GetStringField(TEXT("message")));
		}
		for (const TPair<FString, FString>& Source : Written)
		{
			if (!Adopted.Contains(Source.Key))
			{
				IFileManager::Get().Delete(*(ProjectDir / Source.Value));
			}
		}
		Errors.Add(Broken.IsEmpty()
			? FString(TEXT("Nothing was converted, since the project's sources don't build."))
			: FString::Printf(TEXT("Nothing was converted, since %s %s errors. Fix them, and convert again."), *FString::Join(Broken, TEXT(", ")), Broken.Num() == 1 ? TEXT("has") : TEXT("have")));
		Errors.Append(Lines);
	}
	return Finish();
}
