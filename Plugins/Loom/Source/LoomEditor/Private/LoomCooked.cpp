#include "LoomCooked.h"

#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Components/ActorComponent.h"
#include "Components/PanelSlot.h"
#include "Components/PanelWidget.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/DynamicBlueprintBinding.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/UserDefinedEnum.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "LoomBytecode.h"
#include "LoomNiagara.h"
#include "StructUtils/UserDefinedStruct.h"
#include "UObject/EnumProperty.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"

namespace LoomCookedWriting
{
	const TCHAR* Format = TEXT("loom.cooked");
	constexpr int32 Version = 2;

	/** A property saved with what holds it. One that isn't never reaches anything a source sets. */
	bool IsSaved(const FProperty* Property)
	{
		return !Property->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_SkipSerialization);
	}

	TSharedRef<FJsonValue> Whole(int64 Value)
	{
		return MakeShared<FJsonValueNumberString>(LexToString(Value));
	}

	TSharedRef<FJsonValue> Path(const UObject* Object)
	{
		return Object ? StaticCastSharedRef<FJsonValue>(MakeShared<FJsonValueString>(Object->GetPathName())) : StaticCastSharedRef<FJsonValue>(MakeShared<FJsonValueNull>());
	}

	TSharedRef<FJsonObject> Values(const UStruct* Struct, const void* Data, const UStruct* DefaultsStruct, const void* Defaults, const TSet<FName>& Skip);

	/** A text: its source string, with its key and namespace or its string table where it has them. */
	TSharedRef<FJsonValue> TextOf(const FText& Held)
	{
		FName Table;
		FString TableKey;
		if (FTextInspector::GetTableIdAndKey(Held, Table, TableKey))
		{
			TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
			Out->SetStringField(TEXT("table"), Table.ToString());
			Out->SetStringField(TEXT("key"), TableKey);
			return MakeShared<FJsonValueObject>(Out);
		}
		const FString* Source = FTextInspector::GetSourceString(Held);
		const FString SourceString = Source ? *Source : Held.ToString();
		const TOptional<FString> Key = FTextInspector::GetKey(Held);
		const TOptional<FString> Namespace = FTextInspector::GetNamespace(Held);
		if (!Key.IsSet() || Key->IsEmpty() || Held.IsCultureInvariant())
		{
			return MakeShared<FJsonValueString>(SourceString);
		}
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("source"), SourceString);
		Out->SetStringField(TEXT("key"), *Key);
		if (Namespace.IsSet() && !Namespace->IsEmpty())
		{
			Out->SetStringField(TEXT("namespace"), *Namespace);
		}
		return MakeShared<FJsonValueObject>(Out);
	}

	/** One value of a property, whole: a struct with every field it keeps. */
	TSharedRef<FJsonValue> ValueOf(const FProperty* Property, const void* Value)
	{
		if (const FBoolProperty* Bool = CastField<FBoolProperty>(Property))
		{
			return MakeShared<FJsonValueBoolean>(Bool->GetPropertyValue(Value));
		}
		if (const FEnumProperty* Enum = CastField<FEnumProperty>(Property))
		{
			const int64 Number = Enum->GetUnderlyingProperty()->GetSignedIntPropertyValue(Value);
			return MakeShared<FJsonValueString>(Enum->GetEnum()->GetNameStringByValue(Number));
		}
		if (const FByteProperty* Byte = CastField<FByteProperty>(Property); Byte && Byte->Enum)
		{
			return MakeShared<FJsonValueString>(Byte->Enum->GetNameStringByValue(Byte->GetPropertyValue(Value)));
		}
		if (const FNumericProperty* Number = CastField<FNumericProperty>(Property))
		{
			if (Number->IsFloatingPoint())
			{
				return MakeShared<FJsonValueNumber>(Number->GetFloatingPointPropertyValue(Value));
			}
			if (CastField<FUInt64Property>(Property))
			{
				return MakeShared<FJsonValueNumberString>(LexToString(Number->GetUnsignedIntPropertyValue(Value)));
			}
			return Whole(Number->GetSignedIntPropertyValue(Value));
		}
		if (const FStrProperty* Str = CastField<FStrProperty>(Property))
		{
			return MakeShared<FJsonValueString>(Str->GetPropertyValue(Value));
		}
		if (const FNameProperty* Name = CastField<FNameProperty>(Property))
		{
			return MakeShared<FJsonValueString>(Name->GetPropertyValue(Value).ToString());
		}
		if (const FTextProperty* Text = CastField<FTextProperty>(Property))
		{
			return TextOf(Text->GetPropertyValue(Value));
		}
		if (const FSoftObjectProperty* Soft = CastField<FSoftObjectProperty>(Property))
		{
			const FSoftObjectPath Held = Soft->GetPropertyValue(Value).ToSoftObjectPath();
			return Held.IsNull() ? StaticCastSharedRef<FJsonValue>(MakeShared<FJsonValueNull>()) : StaticCastSharedRef<FJsonValue>(MakeShared<FJsonValueString>(Held.ToString()));
		}
		if (const FObjectPropertyBase* Object = CastField<FObjectPropertyBase>(Property))
		{
			return Path(Object->GetObjectPropertyValue(Value));
		}
		if (CastField<FInterfaceProperty>(Property))
		{
			return Path(static_cast<const FScriptInterface*>(Value)->GetObject());
		}
		if (const FStructProperty* Struct = CastField<FStructProperty>(Property))
		{
			// Every field, since a struct written out starts every field it leaves out at zero.
			return MakeShared<FJsonValueObject>(Values(Struct->Struct, Value, nullptr, nullptr, {}));
		}
		if (const FArrayProperty* Array = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper Helper(Array, Value);
			TArray<TSharedPtr<FJsonValue>> Items;
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				Items.Add(ValueOf(Array->Inner, Helper.GetRawPtr(Index)));
			}
			return MakeShared<FJsonValueArray>(Items);
		}
		if (const FSetProperty* Set = CastField<FSetProperty>(Property))
		{
			FScriptSetHelper Helper(Set, Value);
			TArray<TSharedPtr<FJsonValue>> Items;
			for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
			{
				if (Helper.IsValidIndex(Index))
				{
					Items.Add(ValueOf(Set->ElementProp, Helper.GetElementPtr(Index)));
				}
			}
			return MakeShared<FJsonValueArray>(Items);
		}
		if (const FMapProperty* Map = CastField<FMapProperty>(Property))
		{
			FScriptMapHelper Helper(Map, Value);
			TArray<TSharedPtr<FJsonValue>> Entries;
			for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
			{
				if (Helper.IsValidIndex(Index))
				{
					TArray<TSharedPtr<FJsonValue>> Pair{ValueOf(Map->KeyProp, Helper.GetKeyPtr(Index)), ValueOf(Map->ValueProp, Helper.GetValuePtr(Index))};
					Entries.Add(MakeShared<FJsonValueArray>(Pair));
				}
			}
			return MakeShared<FJsonValueArray>(Entries);
		}
		// A delegate has no value a source writes.
		return MakeShared<FJsonValueNull>();
	}

	/**
	 * Every property of Struct that Data holds differently from Defaults: a struct field by field,
	 * anything else whole. A property Defaults has no place for, such as a Blueprint's own variable
	 * against its parent's defaults, is written whole, and so is every property with no Defaults.
	 */
	TSharedRef<FJsonObject> Values(const UStruct* Struct, const void* Data, const UStruct* DefaultsStruct, const void* Defaults, const TSet<FName>& Skip)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			const FProperty* Property = *It;
			if (!IsSaved(Property) || Skip.Contains(Property->GetFName()))
			{
				continue;
			}
			const UStruct* Owner = Property->GetOwnerStruct();
			const bool bCompared = Defaults && DefaultsStruct && Owner && DefaultsStruct->IsChildOf(Owner);
			if (Property->ArrayDim > 1)
			{
				bool bSame = bCompared;
				for (int32 Index = 0; bSame && Index < Property->ArrayDim; ++Index)
				{
					bSame = Property->Identical(Property->ContainerPtrToValuePtr<void>(Data, Index), Property->ContainerPtrToValuePtr<void>(Defaults, Index));
				}
				if (!bSame)
				{
					TArray<TSharedPtr<FJsonValue>> Items;
					for (int32 Index = 0; Index < Property->ArrayDim; ++Index)
					{
						Items.Add(ValueOf(Property, Property->ContainerPtrToValuePtr<void>(Data, Index)));
					}
					Out->SetArrayField(Property->GetName(), Items);
				}
				continue;
			}
			const void* Value = Property->ContainerPtrToValuePtr<void>(Data);
			if (!bCompared)
			{
				Out->SetField(Property->GetName(), ValueOf(Property, Value));
				continue;
			}
			const void* Default = Property->ContainerPtrToValuePtr<void>(Defaults);
			if (Property->Identical(Value, Default))
			{
				continue;
			}
			if (const FStructProperty* Field = CastField<FStructProperty>(Property))
			{
				Out->SetObjectField(Property->GetName(), Values(Field->Struct, Value, Field->Struct, Default, {}));
				continue;
			}
			Out->SetField(Property->GetName(), ValueOf(Property, Value));
		}
		return Out;
	}

	/** What an object sets that its class's defaults don't. */
	TSharedRef<FJsonObject> Differences(const UObject* Object, const TSet<FName>& Skip)
	{
		const UClass* Class = Object->GetClass();
		return Values(Class, Object, Class, Class->GetDefaultObject(), Skip);
	}

	TSharedRef<FJsonObject> ComponentOf(const FString& Name, const UObject* Template)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("name"), Name);
		Out->SetStringField(TEXT("class"), Template->GetClass()->GetPathName());
		TSharedRef<FJsonObject> Values = Differences(Template, {});
		// A Niagara component's user parameters, as their names, types and values. Its parameter
		// store is what the system and the overrides make, so it is not written.
		if (LoomNiagara::IsComponent(Template))
		{
			for (const TCHAR* Store : { LoomNiagara::OverridesProperty, TEXT("InstanceParameterOverrides"), TEXT("OverrideParameters") })
			{
				Values->RemoveField(Store);
			}
			if (TSharedPtr<FJsonValue> Overrides = LoomNiagara::CookedOverrides(Template, [](const UObject* Object) { return Differences(Object, { FName(TEXT("MergeId")) }); }))
			{
				Values->SetField(LoomNiagara::OverridesProperty, Overrides);
			}
		}
		Out->SetObjectField(TEXT("values"), Values);
		// Its default subobjects, which its class's constructor makes inside it, each by the field
		// that holds it, with what it sets that the same subobject of its archetype doesn't.
		TSharedRef<FJsonObject> Subobjects = MakeShared<FJsonObject>();
		for (TFieldIterator<FObjectProperty> It(Template->GetClass()); It; ++It)
		{
			const FObjectProperty* Held = *It;
			const UObject* Object = Held->ArrayDim == 1 && IsSaved(Held) ? Held->GetObjectPropertyValue_InContainer(Template) : nullptr;
			if (!Object || Object->GetOuter() != Template || !Object->HasAnyFlags(RF_DefaultSubObject))
			{
				continue;
			}
			const UObject* Archetype = Object->GetArchetype();
			Subobjects->SetObjectField(Held->GetName(), LoomCookedWriting::Values(Object->GetClass(), Object, Archetype ? Archetype->GetClass() : nullptr, Archetype, {}));
		}
		if (Subobjects->Values.Num() > 0)
		{
			Out->SetObjectField(TEXT("subobjects"), Subobjects);
		}
		return Out;
	}

	TSharedRef<FJsonObject> WidgetOf(const UWidget* Widget)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("name"), Widget->GetName());
		Out->SetStringField(TEXT("class"), Widget->GetClass()->GetPathName());
		Out->SetObjectField(TEXT("values"), Differences(Widget, {TEXT("Slot"), TEXT("Slots"), TEXT("bIsVariable"), TEXT("NamedSlotBindings")}));
		// A user widget's named slots that hold a widget of the tree, each with that widget.
		if (const UUserWidget* User = Cast<UUserWidget>(Widget))
		{
			TArray<TSharedPtr<FJsonValue>> Named;
			TArray<FName> SlotNames;
			User->GetSlotNames(SlotNames);
			for (const FName SlotName : SlotNames)
			{
				const UWidget* Content = User->GetContentForSlot(SlotName);
				if (!Content)
				{
					continue;
				}
				TSharedRef<FJsonObject> SlotOut = MakeShared<FJsonObject>();
				SlotOut->SetStringField(TEXT("name"), SlotName.ToString());
				SlotOut->SetObjectField(TEXT("content"), WidgetOf(Content));
				Named.Add(MakeShared<FJsonValueObject>(SlotOut));
			}
			if (!Named.IsEmpty())
			{
				Out->SetArrayField(TEXT("named_slots"), Named);
			}
		}
		if (const UPanelWidget* Panel = Cast<UPanelWidget>(Widget))
		{
			TArray<TSharedPtr<FJsonValue>> Slots;
			for (const UPanelSlot* Slot : Panel->GetSlots())
			{
				if (!Slot || !Slot->Content)
				{
					continue;
				}
				TSharedRef<FJsonObject> SlotOut = MakeShared<FJsonObject>();
				SlotOut->SetStringField(TEXT("class"), Slot->GetClass()->GetPathName());
				SlotOut->SetObjectField(TEXT("values"), Differences(Slot, {TEXT("Content"), TEXT("Parent")}));
				SlotOut->SetObjectField(TEXT("content"), WidgetOf(Slot->Content));
				Slots.Add(MakeShared<FJsonValueObject>(SlotOut));
			}
			if (!Slots.IsEmpty())
			{
				Out->SetArrayField(TEXT("slots"), Slots);
			}
		}
		return Out;
	}

	TSharedPtr<FJsonObject> FunctionOf(const UFunction* Function, FString& OutError)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("name"), Function->GetName());
		auto Flag = [&](const TCHAR* Key, EFunctionFlags Bit)
		{
			if (Function->HasAnyFunctionFlags(Bit))
			{
				Out->SetBoolField(Key, true);
			}
		};
		Flag(TEXT("pure"), FUNC_BlueprintPure);
		Flag(TEXT("constant"), FUNC_Const);
		Flag(TEXT("is_static"), FUNC_Static);
		Flag(TEXT("event"), FUNC_Event);
		if (Function->HasAnyFunctionFlags(FUNC_Private))
		{
			Out->SetStringField(TEXT("access"), TEXT("private"));
		}
		else if (Function->HasAnyFunctionFlags(FUNC_Protected))
		{
			Out->SetStringField(TEXT("access"), TEXT("protected"));
		}
		if (Function->GetSuperFunction())
		{
			Out->SetBoolField(TEXT("overrides"), true);
		}
		TArray<TSharedPtr<FJsonValue>> Properties;
		for (TFieldIterator<FProperty> It(Function); It; ++It)
		{
			Properties.Add(MakeShared<FJsonValueObject>(FLoomBytecode::Property(*It)));
		}
		Out->SetArrayField(TEXT("properties"), Properties);
		if (!Function->Script.IsEmpty())
		{
			TArray<TSharedPtr<FJsonValue>> Statements;
			if (!FLoomBytecode::Read(Function, Statements, OutError))
			{
				return nullptr;
			}
			Out->SetArrayField(TEXT("bytecode"), Statements);
		}
		return Out;
	}

	TSharedPtr<FJsonObject> BlueprintAsset(UBlueprint* Blueprint, FString& OutError)
	{
		// What the class compiled to is read, so it must be compiled as the graphs now stand.
		if (Blueprint->Status != BS_UpToDate)
		{
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
		}
		UBlueprintGeneratedClass* Class = Cast<UBlueprintGeneratedClass>(Blueprint->GeneratedClass);
		if (!Class || Blueprint->Status == BS_Error)
		{
			OutError = FString::Printf(TEXT("%s does not compile"), *Blueprint->GetPathName());
			return nullptr;
		}
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("kind"), TEXT("blueprint"));
		Out->SetStringField(TEXT("path"), Blueprint->GetOutermost()->GetName());
		Out->SetStringField(TEXT("class"), Class->GetName());
		Out->SetBoolField(TEXT("widget"), Blueprint->IsA<UWidgetBlueprint>());
		Out->SetStringField(TEXT("parent"), GetPathNameSafe(Class->GetSuperClass()));

		TArray<TSharedPtr<FJsonValue>> Interfaces;
		for (const FBPInterfaceDescription& Interface : Blueprint->ImplementedInterfaces)
		{
			Interfaces.Add(MakeShared<FJsonValueString>(GetPathNameSafe(Interface.Interface)));
		}
		Out->SetArrayField(TEXT("interfaces"), Interfaces);

		TArray<TSharedPtr<FJsonValue>> Properties;
		for (TFieldIterator<FProperty> It(Class, EFieldIteratorFlags::ExcludeSuper); It; ++It)
		{
			Properties.Add(MakeShared<FJsonValueObject>(FLoomBytecode::Property(*It)));
		}
		Out->SetArrayField(TEXT("properties"), Properties);

		// The class's own variables whole, and what it sets of its parent's that differs.
		const UClass* Parent = Class->GetSuperClass();
		Out->SetObjectField(TEXT("defaults"), Values(Class, Class->GetDefaultObject(), Parent, Parent->GetDefaultObject(), {TEXT("UberGraphFrame")}));

		TArray<TSharedPtr<FJsonValue>> Components;
		if (Blueprint->SimpleConstructionScript)
		{
			const USimpleConstructionScript* Construction = Blueprint->SimpleConstructionScript;
			for (const USCS_Node* Node : Construction->GetAllNodes())
			{
				if (Node && Node->ComponentTemplate)
				{
					TSharedRef<FJsonObject> Made = ComponentOf(Node->GetVariableName().ToString(), Node->ComponentTemplate);
					// The node of its own construction script it hangs under, as that node's child.
					if (const USCS_Node* ParentNode = Construction->FindParentNode(const_cast<USCS_Node*>(Node)))
					{
						Made->SetStringField(TEXT("parent"), ParentNode->GetVariableName().ToString());
					}
					else if (Node->ParentComponentOrVariableName != NAME_None)
					{
						// A root of this script under a component the class inherits.
						Made->SetStringField(TEXT("parent"), Node->ParentComponentOrVariableName.ToString());
					}
					Components.Add(MakeShared<FJsonValueObject>(Made));
				}
			}
		}
		Out->SetArrayField(TEXT("components"), Components);
		TArray<TSharedPtr<FJsonValue>> Templates;
		for (const UActorComponent* Template : Class->ComponentTemplates)
		{
			if (Template)
			{
				Templates.Add(MakeShared<FJsonValueObject>(ComponentOf(Template->GetName(), Template)));
			}
		}
		if (!Templates.IsEmpty())
		{
			Out->SetArrayField(TEXT("component_templates"), Templates);
		}

		TArray<TSharedPtr<FJsonValue>> Functions;
		for (TFieldIterator<UFunction> It(Class, EFieldIteratorFlags::ExcludeSuper); It; ++It)
		{
			FString Error;
			const TSharedPtr<FJsonObject> Made = FunctionOf(*It, Error);
			if (!Made)
			{
				OutError = FString::Printf(TEXT("%s: %s"), *Blueprint->GetPathName(), *Error);
				return nullptr;
			}
			Functions.Add(MakeShared<FJsonValueObject>(Made.ToSharedRef()));
		}
		// In the order the Blueprint keeps its function graphs, which is the order its functions
		// were declared in, where the class's own list runs the other way. Anything without a
		// graph of its own, such as an event's stub, keeps its place after them.
		TMap<FName, int32> Declared;
		for (const UEdGraph* Graph : Blueprint->FunctionGraphs)
		{
			if (Graph)
			{
				Declared.Add(Graph->GetFName(), Declared.Num());
			}
		}
		Functions.StableSort([&Declared](const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B)
		{
			const int32* First = Declared.Find(FName(A->AsObject()->GetStringField(TEXT("name"))));
			const int32* Second = Declared.Find(FName(B->AsObject()->GetStringField(TEXT("name"))));
			return First && (!Second || *First < *Second);
		});
		Out->SetArrayField(TEXT("functions"), Functions);

		// The objects the class binds the events its nodes compiled through, such as its input key
		// events' binding, each with every property.
		if (const UBlueprintGeneratedClass* Generated = Cast<UBlueprintGeneratedClass>(Class))
		{
			TArray<TSharedPtr<FJsonValue>> Bindings;
			for (const UDynamicBlueprintBinding* Binding : Generated->DynamicBindingObjects)
			{
				if (Binding)
				{
					TSharedRef<FJsonObject> Made = MakeShared<FJsonObject>();
					Made->SetStringField(TEXT("class"), Binding->GetClass()->GetPathName());
					Made->SetObjectField(TEXT("values"), Values(Binding->GetClass(), Binding, nullptr, nullptr, {}));
					Bindings.Add(MakeShared<FJsonValueObject>(Made));
				}
			}
			if (!Bindings.IsEmpty())
			{
				Out->SetArrayField(TEXT("dynamic_bindings"), Bindings);
			}
		}

		if (const UWidgetBlueprintGeneratedClass* WidgetClass = Cast<UWidgetBlueprintGeneratedClass>(Class))
		{
			if (const UWidgetTree* Tree = WidgetClass->GetWidgetTreeArchetype(); Tree && Tree->RootWidget)
			{
				Out->SetObjectField(TEXT("widget_tree"), WidgetOf(Tree->RootWidget));
			}
			// Its widgets' fields bound to what they read their values from, each by the names of
			// its path.
			TArray<TSharedPtr<FJsonValue>> WidgetBindings;
			for (const FDelegateRuntimeBinding& Binding : WidgetClass->Bindings)
			{
				TSharedRef<FJsonObject> Made = MakeShared<FJsonObject>();
				Made->SetStringField(TEXT("widget"), Binding.ObjectName);
				Made->SetStringField(TEXT("field"), Binding.PropertyName.ToString());
				TArray<TSharedPtr<FJsonValue>> Path;
				for (int32 Index = 0; Index < Binding.SourcePath.GetNumSegments(); ++Index)
				{
					Path.Add(MakeShared<FJsonValueString>(Binding.SourcePath.GetSegment(Index).GetName().ToString()));
				}
				Made->SetArrayField(TEXT("path"), Path);
				WidgetBindings.Add(MakeShared<FJsonValueObject>(Made));
			}
			if (!WidgetBindings.IsEmpty())
			{
				Out->SetArrayField(TEXT("widget_bindings"), WidgetBindings);
			}
			// What the widget compiler copies from the Widget Blueprint's Class Settings into its
			// class, where it differs from a new Widget Blueprint's.
			if (WidgetClass->bCanCallInitializedWithoutPlayerContext)
			{
				TSharedRef<FJsonObject> Settings = MakeShared<FJsonObject>();
				Settings->SetBoolField(TEXT("bCanCallInitializedWithoutPlayerContext"), true);
				Out->SetObjectField(TEXT("settings"), Settings);
			}
		}
		return Out;
	}

	TSharedRef<FJsonObject> StructAsset(const UUserDefinedStruct* Struct)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("kind"), TEXT("struct"));
		Out->SetStringField(TEXT("path"), Struct->GetOutermost()->GetName());
		TArray<TSharedPtr<FJsonValue>> Fields;
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			Fields.Add(MakeShared<FJsonValueObject>(FLoomBytecode::Property(*It)));
		}
		Out->SetArrayField(TEXT("fields"), Fields);
		Out->SetObjectField(TEXT("defaults"), Values(Struct, Struct->GetDefaultInstance(), nullptr, nullptr, {}));
		return Out;
	}

	TSharedRef<FJsonObject> EnumAsset(const UUserDefinedEnum* Enum)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("kind"), TEXT("enum"));
		Out->SetStringField(TEXT("path"), Enum->GetOutermost()->GetName());
		TArray<TSharedPtr<FJsonValue>> Items;
		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			const FString Name = Enum->GetNameStringByIndex(Index);
			if (Name.EndsWith(TEXT("_MAX")))
			{
				continue;
			}
			TSharedRef<FJsonObject> Value = MakeShared<FJsonObject>();
			Value->SetStringField(TEXT("name"), Name);
			Value->SetField(TEXT("value"), Whole(Enum->GetValueByIndex(Index)));
			// Its display name, a text with its key where the enum editor gave it one.
			const FText Shown = Enum->GetDisplayNameTextByIndex(Index);
			const FString Label = Shown.ToString();
			if (!Label.IsEmpty() && (Label != Name || FTextInspector::GetKey(Shown).IsSet()))
			{
				Value->SetField(TEXT("label"), TextOf(Shown));
			}
			Items.Add(MakeShared<FJsonValueObject>(Value));
		}
		Out->SetArrayField(TEXT("values"), Items);
		return Out;
	}
}

TSharedPtr<FJsonObject> FLoomCooked::Asset(UObject* Asset, FString& OutError)
{
	if (UBlueprint* Blueprint = Cast<UBlueprint>(Asset))
	{
		return LoomCookedWriting::BlueprintAsset(Blueprint, OutError);
	}
	if (const UUserDefinedStruct* Struct = Cast<UUserDefinedStruct>(Asset))
	{
		return LoomCookedWriting::StructAsset(Struct);
	}
	if (const UUserDefinedEnum* Enum = Cast<UUserDefinedEnum>(Asset))
	{
		return LoomCookedWriting::EnumAsset(Enum);
	}
	OutError = FString::Printf(TEXT("%s is not a Blueprint, a struct or an enum"), *GetPathNameSafe(Asset));
	return nullptr;
}

TSharedRef<FJsonObject> FLoomCooked::Input(const TArray<UObject*>& Assets, TArray<FString>& OutErrors)
{
	TArray<TSharedPtr<FJsonValue>> Written;
	for (UObject* Asset : Assets)
	{
		FString Error;
		if (const TSharedPtr<FJsonObject> Made = FLoomCooked::Asset(Asset, Error))
		{
			Written.Add(MakeShared<FJsonValueObject>(Made.ToSharedRef()));
		}
		else
		{
			OutErrors.Add(Error);
		}
	}
	TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
	Out->SetStringField(TEXT("format"), LoomCookedWriting::Format);
	Out->SetNumberField(TEXT("version"), LoomCookedWriting::Version);
	Out->SetArrayField(TEXT("assets"), Written);
	return Out;
}

TSharedRef<FJsonValue> FLoomCooked::Value(const FProperty* Property, const void* Value)
{
	return LoomCookedWriting::ValueOf(Property, Value);
}
