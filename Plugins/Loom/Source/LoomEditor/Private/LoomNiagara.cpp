#include "LoomNiagara.h"

#include "NiagaraComponent.h"
#include "NiagaraDataInterface.h"
#include "NiagaraSystem.h"
#include "NiagaraTypes.h"
#include "NiagaraVariant.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

const TCHAR* const LoomNiagara::OverridesProperty = TEXT("TemplateParameterOverrides");

namespace
{
	using FType = FNiagaraTypeDefinition;

	/** The property of a component that holds the system its user parameters come from. */
	const TCHAR* const AssetProperty = TEXT("Asset");

	/**
	 * A parameter's type in Loom's spelling, as a Blueprint holds a value of it: a Vector for a
	 * Vector3f, as the Details panel and Blueprint's setters take one.
	 */
	FString LoomType(const FType& Type)
	{
		if (Type == FType::GetFloatDef()) return TEXT("float32");
		if (Type == FType::GetIntDef()) return TEXT("int");
		if (Type == FType::GetBoolDef()) return TEXT("bool");
		if (Type == FType::GetVec2Def()) return TEXT("struct:/Script/CoreUObject.Vector2D");
		if (Type == FType::GetVec3Def() || Type == FType::GetPositionDef()) return TEXT("struct:/Script/CoreUObject.Vector");
		if (Type == FType::GetVec4Def()) return TEXT("struct:/Script/CoreUObject.Vector4");
		if (Type == FType::GetColorDef()) return TEXT("struct:/Script/CoreUObject.LinearColor");
		if (Type == FType::GetQuatDef()) return TEXT("struct:/Script/CoreUObject.Quat");
		if (Type.IsEnum() && Type.GetEnum()) return TEXT("enum:") + Type.GetEnum()->GetPathName();
		// A data interface is an object the component owns, which a source writes with its fields.
		if (Type.IsUObject() && Type.GetClass()) return TEXT("object:") + Type.GetClass()->GetPathName();
		// A struct no literal writes, which Loom cannot set.
		return TEXT("unknown:") + Type.GetName();
	}

	/** A parameter's type as the system declares it, by full path. */
	FString TypePath(const FType& Type)
	{
		if (Type.IsEnum() && Type.GetEnum()) return Type.GetEnum()->GetPathName();
		if (Type.IsUObject() && Type.GetClass()) return Type.GetClass()->GetPathName();
		return GetPathNameSafe(Type.GetScriptStruct());
	}

	TArray<FNiagaraVariable> UserParameters(const UNiagaraSystem* System)
	{
		// Each by its name without the User namespace, as the Details panel shows it.
		TArray<FNiagaraVariable> Parameters;
		System->GetExposedParameters().GetUserParameters(Parameters);
		return Parameters;
	}

	/** A value set from text, of a parameter's type. */
	bool ValueOf(const FType& Type, const FString& Text, FNiagaraVariant& Out, FString& OutError)
	{
		if (Type.IsDataInterface())
		{
			OutError = TEXT("a data interface given as text, where its class and fields are given");
			return false;
		}
		if (Type.IsUObject())
		{
			UObject* Object = nullptr;
			if (Text != TEXT("None"))
			{
				Object = LoadObject<UObject>(nullptr, *Text);
				if (!Object || (Type.GetClass() && !Object->IsA(Type.GetClass())))
				{
					OutError = FString::Printf(TEXT("%s, which is no %s"), *Text, *GetNameSafe(Type.GetClass()));
					return false;
				}
			}
			Out = FNiagaraVariant(TObjectPtr<UObject>(Object));
			return true;
		}
		if (Type.IsEnum())
		{
			const int64 Value = Type.GetEnum() ? Type.GetEnum()->GetValueByNameString(Text) : INDEX_NONE;
			if (Value == INDEX_NONE)
			{
				OutError = FString::Printf(TEXT("%s, which %s does not name"), *Text, *GetNameSafe(Type.GetEnum()));
				return false;
			}
			const int32 Stored = static_cast<int32>(Value);
			Out = FNiagaraVariant(&Stored, sizeof(Stored));
			return true;
		}
		if (Type == FType::GetBoolDef())
		{
			if (Text != TEXT("true") && Text != TEXT("false"))
			{
				OutError = FString::Printf(TEXT("%s, which is not true or false"), *Text);
				return false;
			}
			FNiagaraBool Value;
			Value.SetValue(Text == TEXT("true"));
			Out = FNiagaraVariant(&Value, sizeof(Value));
			return true;
		}
		if (Type == FType::GetFloatDef())
		{
			float Value = 0.f;
			if (!LexTryParseString(Value, *Text))
			{
				OutError = FString::Printf(TEXT("%s, which is not a number"), *Text);
				return false;
			}
			Out = FNiagaraVariant(&Value, sizeof(Value));
			return true;
		}
		if (Type == FType::GetIntDef())
		{
			int32 Value = 0;
			if (!LexTryParseString(Value, *Text))
			{
				OutError = FString::Printf(TEXT("%s, which is not a whole number"), *Text);
				return false;
			}
			Out = FNiagaraVariant(&Value, sizeof(Value));
			return true;
		}
		// A struct of named fields, such as a Vector3f, imported from text as its Blueprint twin
		// writes it: (X=1,Y=2,Z=3).
		UScriptStruct* Struct = Type.GetScriptStruct();
		if (!Struct)
		{
			OutError = FString::Printf(TEXT("a %s, which Loom cannot set"), *Type.GetName());
			return false;
		}
		TArray<uint8> Bytes;
		Bytes.SetNumZeroed(Struct->GetStructureSize());
		Struct->InitializeStruct(Bytes.GetData());
		const TCHAR* Rest = Struct->ImportText(*Text, Bytes.GetData(), nullptr, PPF_None, nullptr, Struct->GetName());
		if (!Rest)
		{
			Struct->DestroyStruct(Bytes.GetData());
			OutError = FString::Printf(TEXT("%s, which is not a %s"), *Text, *Struct->GetName());
			return false;
		}
		Out = FNiagaraVariant(Bytes);
		Struct->DestroyStruct(Bytes.GetData());
		return true;
	}

	/** An override's value, as loom.cooked writes a parameter of its type. */
	TSharedPtr<FJsonValue> CookedValue(const FType& Type, const FNiagaraVariant& Value, TFunctionRef<TSharedRef<FJsonObject>(const UObject* Object)> Values)
	{
		if (Type.IsDataInterface())
		{
			// The object the component owns for it: its class, and what it sets that its class's
			// defaults don't.
			const UNiagaraDataInterface* Interface = Value.GetDataInterface();
			if (!Interface)
			{
				return MakeShared<FJsonValueNull>();
			}
			TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
			Out->SetStringField(TEXT("class"), Interface->GetClass()->GetPathName());
			Out->SetObjectField(TEXT("values"), Values(Interface));
			return MakeShared<FJsonValueObject>(Out);
		}
		if (Type.IsUObject())
		{
			const UObject* Object = Value.GetUObject();
			return Object ? StaticCastSharedRef<FJsonValue>(MakeShared<FJsonValueString>(Object->GetPathName())) : MakeShared<FJsonValueNull>();
		}
		const uint8* Bytes = Value.GetBytes();
		const int32 Size = Value.GetNumBytes();
		if (Type.IsEnum() || Type == FType::GetIntDef())
		{
			int32 Number = 0;
			FMemory::Memcpy(&Number, Bytes, FMath::Min<int32>(Size, sizeof(Number)));
			return MakeShared<FJsonValueNumber>(Number);
		}
		if (Type == FType::GetBoolDef())
		{
			FNiagaraBool Flag;
			FMemory::Memcpy(&Flag, Bytes, FMath::Min<int32>(Size, sizeof(Flag)));
			return MakeShared<FJsonValueBoolean>(Flag.GetValue());
		}
		if (Type == FType::GetFloatDef())
		{
			float Number = 0.f;
			FMemory::Memcpy(&Number, Bytes, FMath::Min<int32>(Size, sizeof(Number)));
			return MakeShared<FJsonValueNumber>(Number);
		}
		const UScriptStruct* Struct = Type.GetScriptStruct();
		TSharedRef<FJsonObject> Fields = MakeShared<FJsonObject>();
		if (Struct && Size >= Struct->GetStructureSize())
		{
			for (TFieldIterator<FProperty> It(Struct); It; ++It)
			{
				const void* Field = It->ContainerPtrToValuePtr<void>(Bytes);
				if (const FFloatProperty* Float = CastField<FFloatProperty>(*It))
				{
					Fields->SetNumberField(It->GetName(), Float->GetPropertyValue(Field));
				}
				else if (const FIntProperty* Int = CastField<FIntProperty>(*It))
				{
					Fields->SetNumberField(It->GetName(), Int->GetPropertyValue(Field));
				}
			}
		}
		return MakeShared<FJsonValueObject>(Fields);
	}
}

bool LoomNiagara::IsComponent(const UObject* Object)
{
	return Object && Object->IsA<UNiagaraComponent>();
}

UClass* LoomNiagara::SystemClass()
{
	return UNiagaraSystem::StaticClass();
}

FString LoomNiagara::FieldsType(const FProperty* Property)
{
	const UClass* Owner = Property->GetOwnerClass();
	if (Owner && Owner->IsChildOf<UNiagaraComponent>() && Property->GetFName() == FName(OverridesProperty))
	{
		return FString(TEXT("fields:")) + AssetProperty;
	}
	return FString();
}

void LoomNiagara::DumpSystems(const TSharedRef<FJsonObject>& Structs, const TSet<FName>& Skip)
{
	for (TObjectIterator<UNiagaraSystem> It; It; ++It)
	{
		const UNiagaraSystem* System = *It;
		if (!IsValid(System) || System->GetOutermost() == GetTransientPackage() || Skip.Contains(System->GetOutermost()->GetFName()))
		{
			continue;
		}
		TSharedRef<FJsonObject> Fields = MakeShared<FJsonObject>();
		for (const FNiagaraVariable& Parameter : UserParameters(System))
		{
			TSharedRef<FJsonObject> Field = MakeShared<FJsonObject>();
			Field->SetStringField(TEXT("type"), LoomType(Parameter.GetType()));
			Fields->SetObjectField(Parameter.GetName().ToString(), Field);
		}
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetObjectField(TEXT("fields"), Fields);
		Out->SetBoolField(TEXT("asset"), true);
		Structs->SetObjectField(System->GetPathName(), Out);
	}
}

bool LoomNiagara::SetOverrides(UObject* Component, const TArray<TSharedPtr<FJsonValue>>& Fields,
	TFunctionRef<bool(UObject* Object, const TSharedRef<FJsonObject>& Field, FString& OutError)> SetFields, FString& OutError)
{
	UNiagaraComponent* Niagara = Cast<UNiagaraComponent>(Component);
	if (!Niagara)
	{
		OutError = FString::Printf(TEXT("%s is no Niagara component, so it has no user parameters"), *GetNameSafe(Component));
		return false;
	}
	UNiagaraSystem* System = Niagara->GetAsset();
	if (!System)
	{
		OutError = FString::Printf(TEXT("%s has no system, so it has no user parameters"), *Niagara->GetName());
		return false;
	}
	// Setting Asset as the Details panel does, around PostEditChangeProperty, has already given the
	// component's store the system's parameters.
	const TArray<FNiagaraVariable> Parameters = UserParameters(System);
	for (const TSharedPtr<FJsonValue>& Item : Fields)
	{
		const TSharedPtr<FJsonObject> Field = Item->AsObject();
		const FString Name = Field->GetStringField(TEXT("name"));
		const FString Text = Field->GetStringField(TEXT("value"));
		const FNiagaraVariable* Parameter = Parameters.FindByPredicate([&Name](const FNiagaraVariable& P) { return P.GetName().ToString() == Name; });
		if (!Parameter)
		{
			OutError = FString::Printf(TEXT("%s has no user parameter %s"), *System->GetPathName(), *Name);
			return false;
		}
		FNiagaraVariant Value;
		FString Why;
		if (Parameter->GetType().IsDataInterface())
		{
			// A data interface is an object of the component's own, of the class the field names,
			// made as the Details panel makes one and given the fields the source sets.
			UClass* Class = LoadObject<UClass>(nullptr, *Text);
			if (!Class || !Class->IsChildOf(Parameter->GetType().GetClass()))
			{
				OutError = FString::Printf(TEXT("%s's user parameter %s cannot be a %s, which is no %s"), *System->GetName(), *Name, *Text, *GetNameSafe(Parameter->GetType().GetClass()));
				return false;
			}
			UNiagaraDataInterface* Interface = NewObject<UNiagaraDataInterface>(Niagara, Class, NAME_None, Niagara->GetMaskedFlags(RF_PropagateToSubObjects) | RF_Transactional);
			if (!SetFields(Interface, Field.ToSharedRef(), Why))
			{
				OutError = FString::Printf(TEXT("%s's user parameter %s: %s"), *System->GetName(), *Name, *Why);
				return false;
			}
			Value = FNiagaraVariant(Interface);
		}
		else if (!ValueOf(Parameter->GetType(), Text, Value, Why))
		{
			OutError = FString::Printf(TEXT("%s's user parameter %s cannot be %s"), *System->GetName(), *Name, *Why);
			return false;
		}
		// As the Details panel's user parameters do: kept in TemplateParameterOverrides, since the
		// component is a template, and applied to its store.
		Niagara->SetParameterOverride(FNiagaraVariableBase(Parameter->GetType(), Parameter->GetName()), Value);
		if (!Niagara->HasParameterOverride(FNiagaraVariableBase(Parameter->GetType(), Parameter->GetName())))
		{
			OutError = FString::Printf(TEXT("%s's user parameter %s was not overridden"), *System->GetName(), *Name);
			return false;
		}
	}
	return true;
}

TSharedPtr<FJsonValue> LoomNiagara::CookedOverrides(const UObject* Component, TFunctionRef<TSharedRef<FJsonObject>(const UObject* Object)> Values)
{
	const UNiagaraComponent* Niagara = Cast<UNiagaraComponent>(Component);
	const UNiagaraSystem* System = Niagara ? Niagara->GetAsset() : nullptr;
	if (!System)
	{
		return nullptr;
	}
	TArray<TSharedPtr<FJsonValue>> Items;
	for (const FNiagaraVariable& Parameter : UserParameters(System))
	{
		const FNiagaraVariant Value = Niagara->FindParameterOverride(Parameter);
		if (!Value.IsValid())
		{
			continue;
		}
		TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), TEXT("User.") + Parameter.GetName().ToString());
		Item->SetStringField(TEXT("type"), TypePath(Parameter.GetType()));
		Item->SetField(TEXT("value"), CookedValue(Parameter.GetType(), Value, Values));
		Items.Add(MakeShared<FJsonValueObject>(Item));
	}
	if (Items.IsEmpty())
	{
		return nullptr;
	}
	return MakeShared<FJsonValueArray>(Items);
}
