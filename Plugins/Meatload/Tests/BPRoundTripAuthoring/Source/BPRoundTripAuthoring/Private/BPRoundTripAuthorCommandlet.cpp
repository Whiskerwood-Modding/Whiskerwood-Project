#include "BPRoundTripAuthorCommandlet.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/ActorComponent.h"
#include "Curves/CurveFloat.h"
#include "Dom/JsonObject.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/InheritableComponentHandler.h"
#include "Engine/SCS_Node.h"
#include "Components/SceneComponent.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/TimelineTemplate.h"
#include "Engine/UserDefinedEnum.h"
#include "StructUtils/UserDefinedStruct.h"
#include "Factories/Factory.h"
#include "HAL/FileManager.h"
#include "K2Node_AddPinInterface.h"
#include "K2Node_AddComponent.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_EditablePinBase.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_Switch.h"
#include "K2Node_SwitchEnum.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/EnumEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/StructureEditorUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Blueprint/WidgetTree.h"
#include "Components/PanelWidget.h"
#include "UObject/Interface.h"
#include "WidgetBlueprint.h"
#include "UObject/SavePackage.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"

DEFINE_LOG_CATEGORY_STATIC(LogBPRoundTripAuthor, Log, All);

namespace BPRoundTripAuthor
{
	using FJsonRef = TSharedPtr<FJsonObject>;

	FString GetStr(const FJsonRef& Obj, const TCHAR* Key, const FString& Default = FString())
	{
		FString Value;
		return Obj.IsValid() && Obj->TryGetStringField(Key, Value) ? Value : Default;
	}

	bool GetBool(const FJsonRef& Obj, const TCHAR* Key, bool bDefault = false)
	{
		bool bValue = bDefault;
		return Obj.IsValid() && Obj->TryGetBoolField(Key, bValue) ? bValue : bDefault;
	}

	int32 GetInt(const FJsonRef& Obj, const TCHAR* Key, int32 Default = 0)
	{
		int32 Value = Default;
		return Obj.IsValid() && Obj->TryGetNumberField(Key, Value) ? Value : Default;
	}

	TArray<FJsonRef> GetObjects(const FJsonRef& Obj, const TCHAR* Key)
	{
		TArray<FJsonRef> Result;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Obj.IsValid() && Obj->TryGetArrayField(Key, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				Result.Add(Value->AsObject());
			}
		}
		return Result;
	}

	TArray<FString> GetStrings(const FJsonRef& Obj, const TCHAR* Key)
	{
		TArray<FString> Result;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Obj.IsValid() && Obj->TryGetArrayField(Key, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				Result.Add(Value->AsString());
			}
		}
		return Result;
	}

	class FAuthor
	{
	public:
		int32 Errors = 0;

		void Error(const FString& Message)
		{
			++Errors;
			UE_LOG(LogBPRoundTripAuthor, Error, TEXT("%s: %s"), *CurrentAsset, *Message);
		}

		// Types: bool byte int int64 float double string name text vector rotator transform ...,
		// object:<class> class:<class> softobject:<class> softclass:<class> struct:<path> enum:<path> interface:<class>,
		// array<T> set<T> map<K,V>
		bool ParseType(FString Text, FEdGraphPinType& Out)
		{
			Text.TrimStartAndEndInline();
			Out = FEdGraphPinType();
			auto Inner = [&Text](int32 PrefixLen) { return Text.Mid(PrefixLen, Text.Len() - PrefixLen - 1); };
			if (Text.StartsWith(TEXT("array<")) || Text.StartsWith(TEXT("set<")))
			{
				const bool bArray = Text.StartsWith(TEXT("array<"));
				if (!ParseType(Inner(bArray ? 6 : 4), Out))
				{
					return false;
				}
				Out.ContainerType = bArray ? EPinContainerType::Array : EPinContainerType::Set;
				return true;
			}
			if (Text.StartsWith(TEXT("map<")))
			{
				const FString Args = Inner(4);
				int32 Depth = 0, Split = INDEX_NONE;
				for (int32 Index = 0; Index < Args.Len(); ++Index)
				{
					Depth += Args[Index] == TEXT('<') ? 1 : Args[Index] == TEXT('>') ? -1 : 0;
					if (Args[Index] == TEXT(',') && Depth == 0)
					{
						Split = Index;
						break;
					}
				}
				FEdGraphPinType Value;
				if (Split == INDEX_NONE || !ParseType(Args.Left(Split), Out) || !ParseType(Args.Mid(Split + 1), Value))
				{
					return false;
				}
				Out.ContainerType = EPinContainerType::Map;
				Out.PinValueType = FEdGraphTerminalType::FromPinType(Value);
				return true;
			}

			static const TMap<FString, FString> CoreStructs = {
				{ TEXT("vector"), TEXT("/Script/CoreUObject.Vector") }, { TEXT("rotator"), TEXT("/Script/CoreUObject.Rotator") },
				{ TEXT("transform"), TEXT("/Script/CoreUObject.Transform") }, { TEXT("vector2d"), TEXT("/Script/CoreUObject.Vector2D") },
				{ TEXT("linearcolor"), TEXT("/Script/CoreUObject.LinearColor") }, { TEXT("color"), TEXT("/Script/CoreUObject.Color") },
				{ TEXT("guid"), TEXT("/Script/CoreUObject.Guid") }, { TEXT("hitresult"), TEXT("/Script/Engine.HitResult") },
			};
			if (const FString* StructPath = CoreStructs.Find(Text.ToLower()))
			{
				Text = TEXT("struct:") + *StructPath;
			}

			FString Kind = Text, Path;
			Text.Split(TEXT(":"), &Kind, &Path);
			Kind = Kind.ToLower();
			if (Path.IsEmpty())
			{
				static const TMap<FString, TPair<FName, FName>> Simple = {
					{ TEXT("bool"), { UEdGraphSchema_K2::PC_Boolean, NAME_None } },
					{ TEXT("byte"), { UEdGraphSchema_K2::PC_Byte, NAME_None } },
					{ TEXT("int"), { UEdGraphSchema_K2::PC_Int, NAME_None } },
					{ TEXT("int64"), { UEdGraphSchema_K2::PC_Int64, NAME_None } },
					{ TEXT("float"), { UEdGraphSchema_K2::PC_Real, UEdGraphSchema_K2::PC_Double } },
					{ TEXT("double"), { UEdGraphSchema_K2::PC_Real, UEdGraphSchema_K2::PC_Double } },
					{ TEXT("string"), { UEdGraphSchema_K2::PC_String, NAME_None } },
					{ TEXT("name"), { UEdGraphSchema_K2::PC_Name, NAME_None } },
					{ TEXT("text"), { UEdGraphSchema_K2::PC_Text, NAME_None } },
				};
				if (const TPair<FName, FName>* Found = Simple.Find(Kind))
				{
					Out.PinCategory = Found->Key;
					Out.PinSubCategory = Found->Value;
					return true;
				}
				Error(FString::Printf(TEXT("Unknown type '%s'"), *Text));
				return false;
			}

			UObject* Object = LoadObject<UObject>(nullptr, *Path);
			if (!Object)
			{
				Error(FString::Printf(TEXT("Type object '%s' not found"), *Path));
				return false;
			}
			static const TMap<FString, FName> Categories = {
				{ TEXT("object"), UEdGraphSchema_K2::PC_Object }, { TEXT("class"), UEdGraphSchema_K2::PC_Class },
				{ TEXT("softobject"), UEdGraphSchema_K2::PC_SoftObject }, { TEXT("softclass"), UEdGraphSchema_K2::PC_SoftClass },
				{ TEXT("struct"), UEdGraphSchema_K2::PC_Struct }, { TEXT("enum"), UEdGraphSchema_K2::PC_Byte },
				{ TEXT("interface"), UEdGraphSchema_K2::PC_Interface },
			};
			const FName* Category = Categories.Find(Kind);
			if (!Category)
			{
				Error(FString::Printf(TEXT("Unknown type kind '%s'"), *Kind));
				return false;
			}
			Out.PinCategory = *Category;
			Out.PinSubCategoryObject = Object;
			return true;
		}

		void DeleteExisting(const FString& AssetPath)
		{
			const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
			const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
			if (IFileManager::Get().FileExists(*Filename))
			{
				IFileManager::Get().Delete(*Filename, false, true);
			}
		}

		UPackage* MakePackage(const FString& AssetPath, FName& OutName)
		{
			const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
			OutName = FName(*FPackageName::GetLongPackageAssetName(PackageName));
			UPackage* Package = CreatePackage(*PackageName);
			Package->FullyLoad();
			return Package;
		}

		bool Save(UObject* Asset)
		{
			UPackage* Package = Asset->GetOutermost();
			Package->MarkPackageDirty();
			FAssetRegistryModule::AssetCreated(Asset);
			const FString Filename = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
			FSavePackageArgs Args;
			Args.TopLevelFlags = RF_Public | RF_Standalone;
			Args.Error = GError;
			if (!UPackage::SavePackage(Package, Asset, *Filename, Args))
			{
				Error(TEXT("Save failed"));
				return false;
			}
			return true;
		}

		void BuildEnum(const FJsonRef& Spec)
		{
			FName Name;
			UPackage* Package = MakePackage(GetStr(Spec, TEXT("path")), Name);
			UUserDefinedEnum* Enum = Cast<UUserDefinedEnum>(FEnumEditorUtils::CreateUserDefinedEnum(Package, Name, RF_Public | RF_Standalone | RF_Transactional));
			const TArray<FString> Values = GetStrings(Spec, TEXT("values"));
			while (Enum->NumEnums() - 1 < Values.Num())
			{
				FEnumEditorUtils::AddNewEnumeratorForUserDefinedEnum(Enum);
			}
			for (int32 Index = 0; Index < Values.Num(); ++Index)
			{
				FEnumEditorUtils::SetEnumeratorDisplayName(Enum, Index, FText::FromString(Values[Index]));
			}
			Save(Enum);
		}

		void BuildStruct(const FJsonRef& Spec)
		{
			FName Name;
			UPackage* Package = MakePackage(GetStr(Spec, TEXT("path")), Name);
			UUserDefinedStruct* Struct = FStructureEditorUtils::CreateUserDefinedStruct(Package, Name, RF_Public | RF_Standalone | RF_Transactional);
			const FGuid Initial = FStructureEditorUtils::GetVarDesc(Struct)[0].VarGuid;
			for (const FJsonRef& Field : GetObjects(Spec, TEXT("fields")))
			{
				FEdGraphPinType Type;
				if (!ParseType(GetStr(Field, TEXT("type")), Type))
				{
					continue;
				}
				FStructureEditorUtils::AddVariable(Struct, Type);
				const FGuid Guid = FStructureEditorUtils::GetVarDesc(Struct).Last().VarGuid;
				FStructureEditorUtils::RenameVariable(Struct, Guid, GetStr(Field, TEXT("name")));
				const FString Default = GetStr(Field, TEXT("default"));
				if (!Default.IsEmpty())
				{
					FStructureEditorUtils::ChangeVariableDefaultValue(Struct, Guid, Default);
				}
			}
			FStructureEditorUtils::RemoveVariable(Struct, Initial);
			Save(Struct);
		}

		UK2Node_FunctionEntry* FindEntry(UEdGraph* Graph)
		{
			TArray<UK2Node_FunctionEntry*> Entries;
			Graph->GetNodesOfClass(Entries);
			return Entries.Num() ? Entries[0] : nullptr;
		}

		UK2Node_FunctionResult* FindResult(UEdGraph* Graph)
		{
			TArray<UK2Node_FunctionResult*> Results;
			Graph->GetNodesOfClass(Results);
			return Results.Num() ? Results[0] : nullptr;
		}

		void AddUserPins(UK2Node_EditablePinBase* Node, const TArray<FJsonRef>& Params, EEdGraphPinDirection Direction)
		{
			for (const FJsonRef& Param : Params)
			{
				FEdGraphPinType Type;
				if (Node && ParseType(GetStr(Param, TEXT("type")), Type))
				{
					Type.bIsReference = GetBool(Param, TEXT("ref"));
					Node->CreateUserDefinedPin(FName(*GetStr(Param, TEXT("name"))), Type, Direction, false);
				}
			}
		}

		UEdGraph* AddFunction(UBlueprint* BP, const FJsonRef& Spec)
		{
			const FName Name(*GetStr(Spec, TEXT("name")));
			UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(BP, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
			if (GetBool(Spec, TEXT("override")))
			{
				// Overrides take their signature from the parent class's function
				UFunction* ParentFunction = BP->ParentClass ? BP->ParentClass->FindFunctionByName(Name) : nullptr;
				if (!ParentFunction)
				{
					Error(FString::Printf(TEXT("No parent function %s to override"), *Name.ToString()));
					return Graph;
				}
				UClass* OverrideClass = FBlueprintEditorUtils::GetOverrideFunctionClass(BP, Name);
				FBlueprintEditorUtils::AddFunctionGraph<UClass>(BP, Graph, false, OverrideClass ? OverrideClass : ParentFunction->GetOwnerClass());
				if (UK2Node_FunctionEntry* OverrideEntry = FindEntry(Graph))
				{
					OverrideEntry->BreakAllNodeLinks();
				}
				return Graph;
			}
			FBlueprintEditorUtils::AddFunctionGraph<UClass>(BP, Graph, true, nullptr);
			UK2Node_FunctionEntry* Entry = FindEntry(Graph);
			if (!Entry)
			{
				Error(FString::Printf(TEXT("Function %s has no entry"), *Name.ToString()));
				return Graph;
			}
			Entry->BreakAllNodeLinks();
			if (GetBool(Spec, TEXT("pure")))
			{
				Entry->AddExtraFlags(FUNC_BlueprintPure);
			}
			if (GetBool(Spec, TEXT("const")))
			{
				Entry->AddExtraFlags(FUNC_Const);
			}
			AddUserPins(Entry, GetObjects(Spec, TEXT("inputs")), EGPD_Output);
			const TArray<FJsonRef> Outputs = GetObjects(Spec, TEXT("outputs"));
			if (Outputs.Num())
			{
				UK2Node_FunctionResult* Result = FindResult(Graph);
				if (!Result)
				{
					FGraphNodeCreator<UK2Node_FunctionResult> Creator(*Graph);
					Result = Creator.CreateNode();
					Result->FunctionReference = Entry->FunctionReference;
					Result->NodePosX = 1200;
					Creator.Finalize();
				}
				AddUserPins(Result, Outputs, EGPD_Input);
			}
			for (const FJsonRef& Local : GetObjects(Spec, TEXT("locals")))
			{
				FEdGraphPinType Type;
				if (ParseType(GetStr(Local, TEXT("type")), Type))
				{
					FBlueprintEditorUtils::AddLocalVariable(BP, Graph, FName(*GetStr(Local, TEXT("name"))), Type, GetStr(Local, TEXT("default")));
				}
			}
			for (FBPVariableDescription& Local : Entry->LocalVariables)
			{
				Local.PropertyFlags |= CPF_Edit | CPF_BlueprintVisible;
			}
			return Graph;
		}

		void AddDispatcher(UBlueprint* BP, const FJsonRef& Spec)
		{
			const FName Name(*GetStr(Spec, TEXT("name")));
			FEdGraphPinType DelegateType;
			DelegateType.PinCategory = UEdGraphSchema_K2::PC_MCDelegate;
			FBlueprintEditorUtils::AddMemberVariable(BP, Name, DelegateType);
			UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(BP, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
			Graph->bEditable = false;
			const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
			Schema->CreateDefaultNodesForGraph(*Graph);
			Schema->CreateFunctionGraphTerminators(*Graph, (UClass*)nullptr);
			Schema->AddExtraFunctionFlags(Graph, FUNC_BlueprintCallable | FUNC_BlueprintEvent | FUNC_Public);
			Schema->MarkFunctionEntryAsEditable(Graph, true);
			BP->DelegateSignatureGraphs.Add(Graph);
			AddUserPins(FindEntry(Graph), GetObjects(Spec, TEXT("params")), EGPD_Output);
		}

		void AddTimeline(UBlueprint* BP, const FJsonRef& Spec)
		{
			UTimelineTemplate* Timeline = FBlueprintEditorUtils::AddNewTimeline(BP, FName(*GetStr(Spec, TEXT("name"))));
			if (!Timeline)
			{
				Error(TEXT("Timeline creation failed"));
				return;
			}
			double Length = 1.0;
			Spec->TryGetNumberField(TEXT("length"), Length);
			Timeline->TimelineLength = (float)Length;
			Timeline->bAutoPlay = GetBool(Spec, TEXT("autoplay"));
			Timeline->bLoop = GetBool(Spec, TEXT("loop"));
			for (const FJsonRef& TrackSpec : GetObjects(Spec, TEXT("tracks")))
			{
				FTTFloatTrack Track;
				Track.SetTrackName(FName(*GetStr(TrackSpec, TEXT("name"))), Timeline);
				Track.CurveFloat = NewObject<UCurveFloat>(BP, NAME_None, RF_Public | RF_Transactional);
				const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
				if (TrackSpec->TryGetArrayField(TEXT("keys"), Keys))
				{
					for (const TSharedPtr<FJsonValue>& Key : *Keys)
					{
						const TArray<TSharedPtr<FJsonValue>>& Pair = Key->AsArray();
						Track.CurveFloat->FloatCurve.AddKey((float)Pair[0]->AsNumber(), (float)Pair[1]->AsNumber());
					}
				}
				const int32 Index = Timeline->FloatTracks.Add(Track);
				Timeline->AddDisplayTrack(FTTTrackId(FTTTrackBase::TT_FloatInterp, Index));
			}
		}

	// Text values imported onto properties by name
	void ImportProperties(UObject* Object, const TSharedPtr<FJsonObject>& Props)
	{
		if (!Object || !Props.IsValid())
		{
			return;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Props->Values)
		{
			FProperty* Property = FindFProperty<FProperty>(Object->GetClass(), *Pair.Key);
			if (!Property || !Property->ImportText_InContainer(*Pair.Value->AsString(), Object, Object, PPF_None))
			{
				Error(FString::Printf(TEXT("Could not set %s.%s to %s"), *Object->GetName(), *Pair.Key, *Pair.Value->AsString()));
			}
		}
	}

	TSharedPtr<FJsonObject> GetObjectField(const FJsonRef& Obj, const TCHAR* Key)
	{
		const TSharedPtr<FJsonObject>* Value = nullptr;
		return Obj->TryGetObjectField(Key, Value) ? *Value : nullptr;
	}

	// A component of a parent blueprint, searching up the class chain
	USCS_Node* FindInheritedNode(UBlueprint* BP, FName Name)
	{
		for (UClass* Class = BP->ParentClass; Class; Class = Class->GetSuperClass())
		{
			const UBlueprintGeneratedClass* BPClass = Cast<UBlueprintGeneratedClass>(Class);
			USCS_Node* Node = BPClass && BPClass->SimpleConstructionScript ? BPClass->SimpleConstructionScript->FindSCSNode(Name) : nullptr;
			if (Node)
			{
				return Node;
			}
		}
		return nullptr;
	}

	// A native component of the parent class, by its property name
	USceneComponent* FindNativeComponent(UBlueprint* BP, FName Name)
	{
		const FObjectProperty* Property = BP->ParentClass ? FindFProperty<FObjectProperty>(BP->ParentClass, Name) : nullptr;
		return Property ? Cast<USceneComponent>(Property->GetObjectPropertyValue_InContainer(BP->ParentClass->GetDefaultObject())) : nullptr;
	}

		UEdGraph* FindGraph(UBlueprint* BP, const FString& Name)
		{
			if (Name == TEXT("EventGraph"))
			{
				return FBlueprintEditorUtils::FindEventGraph(BP);
			}
			TArray<UEdGraph*> Graphs;
			BP->GetAllGraphs(Graphs);
			for (UEdGraph* Graph : Graphs)
			{
				if (Graph->GetName() == Name)
				{
					return Graph;
				}
			}
			return nullptr;
		}

		UClass* FindNodeClass(const FString& Name)
		{
			if (Name.Contains(TEXT(".")))
			{
				return LoadObject<UClass>(nullptr, *Name);
			}
			for (const TCHAR* Module : { TEXT("BlueprintGraph"), TEXT("UMGEditor"), TEXT("AIGraph"), TEXT("GameplayTasksEditor"), TEXT("GameplayAbilitiesEditor") })
			{
				if (UClass* Class = FindObject<UClass>(nullptr, *FString::Printf(TEXT("/Script/%s.%s"), Module, *Name)))
				{
					return Class;
				}
			}
			return FindFirstObject<UClass>(*Name, EFindFirstObjectOptions::None);
		}

		UEdGraphPin* FindPin(UEdGraphNode* Node, const FString& Name, EEdGraphPinDirection Direction)
		{
			// $out: the node's first visible data output, for pins named after a class (cast results)
			if (Name == TEXT("$out"))
			{
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin->Direction == EGPD_Output && !Pin->bHidden && Pin->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec)
					{
						return Pin;
					}
				}
			}
			for (UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin->Direction == Direction && Pin->PinName.ToString() == Name)
				{
					return Pin;
				}
			}
			for (UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin->Direction == Direction && Node->GetPinDisplayName(Pin).ToString() == Name)
				{
					return Pin;
				}
			}
			// Macro tunnels name their exec pins (Exec, Enter, ...): execute/then mean the first exec pin
			if (Name == TEXT("execute") || Name == TEXT("then"))
			{
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin->Direction == Direction && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
					{
						return Pin;
					}
				}
			}
			FString Available;
			for (UEdGraphPin* Pin : Node->Pins)
			{
				Available += FString::Printf(TEXT(" %s%s"), Pin->Direction == EGPD_Input ? TEXT(">") : TEXT("<"), *Pin->PinName.ToString());
			}
			Error(FString::Printf(TEXT("Pin '%s' (%s) not on %s. Pins:%s"), *Name, Direction == EGPD_Input ? TEXT("in") : TEXT("out"),
				*Node->GetNodeTitle(ENodeTitleType::ListView).ToString(), *Available));
			return nullptr;
		}

		UEdGraphNode* MakeNode(UBlueprint* BP, UEdGraph* Graph, const FJsonRef& Spec)
		{
			const FString ClassName = GetStr(Spec, TEXT("class"));
			UClass* NodeClass = FindNodeClass(ClassName);
			if (!NodeClass)
			{
				Error(FString::Printf(TEXT("Node class '%s' not found"), *ClassName));
				return nullptr;
			}
			UEdGraphNode* Node = NewObject<UEdGraphNode>(Graph, NodeClass, NAME_None, RF_Transactional);

			TMap<FString, FString> Props;
			const FJsonRef PropsObj = Spec->GetObjectField(TEXT("props"));
			if (PropsObj.IsValid())
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : PropsObj->Values)
				{
					Props.Add(Pair.Key, Pair.Value->AsString());
				}
			}
			// Local variable references need the variable's guid
			const FString LocalVar = GetStr(Spec, TEXT("localVar"));
			if (!LocalVar.IsEmpty())
			{
				const FGuid Guid = FBlueprintEditorUtils::FindLocalVariableGuidByName(BP, Graph, FName(*LocalVar));
				if (!Guid.IsValid())
				{
					Error(FString::Printf(TEXT("Local variable %s not found in %s"), *LocalVar, *Graph->GetName()));
				}
				Props.Add(TEXT("VariableReference"), FString::Printf(TEXT("(MemberName=\"%s\",MemberScope=\"%s\",MemberGuid=%s)"),
					*LocalVar, *Graph->GetName(), *Guid.ToString(EGuidFormats::Digits)));
			}
			for (const TPair<FString, FString>& Prop : Props)
			{
				FProperty* Property = FindFProperty<FProperty>(NodeClass, *Prop.Key);
				if (!Property)
				{
					Error(FString::Printf(TEXT("%s has no property %s"), *ClassName, *Prop.Key));
					continue;
				}
				if (!Property->ImportText_InContainer(*Prop.Value, Node, Node, PPF_None))
				{
					Error(FString::Printf(TEXT("%s.%s could not import '%s'"), *ClassName, *Prop.Key, *Prop.Value));
				}
			}

			const TArray<TSharedPtr<FJsonValue>>* Pos = nullptr;
			if (Spec->TryGetArrayField(TEXT("pos"), Pos) && Pos->Num() == 2)
			{
				Node->NodePosX = (int32)(*Pos)[0]->AsNumber();
				Node->NodePosY = (int32)(*Pos)[1]->AsNumber();
			}

			const FString EnumPath = GetStr(Spec, TEXT("enum"));
			if (UK2Node_SwitchEnum* SwitchEnum = Cast<UK2Node_SwitchEnum>(Node); SwitchEnum && !EnumPath.IsEmpty())
			{
				SwitchEnum->SetEnum(LoadObject<UEnum>(nullptr, *EnumPath));
			}

			Node->CreateNewGuid();

			const FJsonRef Bound = Spec->GetObjectField(TEXT("bound"));
			if (UK2Node_ComponentBoundEvent* BoundEvent = Cast<UK2Node_ComponentBoundEvent>(Node); BoundEvent && Bound.IsValid())
			{
				const FObjectProperty* ComponentProperty = FindFProperty<FObjectProperty>(BP->SkeletonGeneratedClass, *GetStr(Bound, TEXT("component")));
				const FMulticastDelegateProperty* DelegateProperty = ComponentProperty
					? FindFProperty<FMulticastDelegateProperty>(ComponentProperty->PropertyClass, *GetStr(Bound, TEXT("delegate"))) : nullptr;
				if (!DelegateProperty)
				{
					Error(TEXT("Bound event component or delegate not found"));
				}
				else
				{
					BoundEvent->InitializeComponentBoundEventParams(ComponentProperty, DelegateProperty);
				}
			}

			// Same order as the palette's node spawner
			Node->AllocateDefaultPins();
			Node->PostPlacedNewNode();
			Graph->AddNode(Node, false, false);

			if (UK2Node_EditablePinBase* Editable = Cast<UK2Node_EditablePinBase>(Node))
			{
				AddUserPins(Editable, GetObjects(Spec, TEXT("userPins")), Editable->IsA<UK2Node_FunctionResult>() ? EGPD_Input : EGPD_Output);
			}

			// Add Component nodes own a component template in the blueprint, as the palette's spawner makes them
			if (UK2Node_AddComponent* AddComponent = Cast<UK2Node_AddComponent>(Node))
			{
				if (UEdGraphPin* ReturnPin = AddComponent->GetReturnValuePin())
				{
					ReturnPin->PinType.PinSubCategoryObject = AddComponent->TemplateType;
				}
				AddComponent->MakeNewComponentTemplate();
				AddComponent->ReconstructNode();
				const FJsonRef TemplateProps = GetObjectField(Spec, TEXT("templateProps"));
				if (UActorComponent* Template = AddComponent->GetTemplateFromNode(); Template && TemplateProps.IsValid())
				{
					for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : TemplateProps->Values)
					{
						FProperty* Property = FindFProperty<FProperty>(Template->GetClass(), *Pair.Key);
						if (!Property || !Property->ImportText_InContainer(*Pair.Value->AsString(), Template, Template, PPF_None))
						{
							Error(FString::Printf(TEXT("Template property %s could not be set"), *Pair.Key));
						}
					}
				}
			}

			if (UK2Node_DynamicCast* CastNode = Cast<UK2Node_DynamicCast>(Node); CastNode && GetBool(Spec, TEXT("pureCast")))
			{
				CastNode->SetPurity(true);
			}

			const int32 AddPins = GetInt(Spec, TEXT("addpins"));
			for (int32 Index = 0; Index < AddPins; ++Index)
			{
				if (UK2Node_Switch* Switch = Cast<UK2Node_Switch>(Node))
				{
					Switch->AddPinToSwitchNode();
				}
				else if (IK2Node_AddPinInterface* AddPin = Cast<IK2Node_AddPinInterface>(Node))
				{
					AddPin->AddInputPin();
				}
				else
				{
					Error(FString::Printf(TEXT("%s can't add pins"), *ClassName));
					break;
				}
			}
			return Node;
		}

		void SetDefault(UEdGraphNode* Node, const FString& PinName, const FString& Value)
		{
			UEdGraphPin* Pin = FindPin(Node, PinName, EGPD_Input);
			if (!Pin)
			{
				return;
			}
			const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
			const FName Category = Pin->PinType.PinCategory;
			if (Category == UEdGraphSchema_K2::PC_Object || Category == UEdGraphSchema_K2::PC_Class
				|| Category == UEdGraphSchema_K2::PC_SoftObject || Category == UEdGraphSchema_K2::PC_SoftClass || Category == UEdGraphSchema_K2::PC_Interface)
			{
				UObject* Object = Value.IsEmpty() || Value == TEXT("None") ? nullptr : LoadObject<UObject>(nullptr, *Value);
				if (!Object && !Value.IsEmpty() && Value != TEXT("None"))
				{
					Error(FString::Printf(TEXT("Default object '%s' not found"), *Value));
				}
				Schema->TrySetDefaultObject(*Pin, Object);
			}
			else if (Category == UEdGraphSchema_K2::PC_Text)
			{
				Schema->TrySetDefaultText(*Pin, FText::FromString(Value));
			}
			else
			{
				Schema->TrySetDefaultValue(*Pin, Value);
			}
		}

		void Link(UEdGraphNode* From, const FString& FromPin, UEdGraphNode* To, const FString& ToPin)
		{
			UEdGraphPin* A = FindPin(From, FromPin, EGPD_Output);
			UEdGraphPin* B = FindPin(To, ToPin, EGPD_Input);
			if (A && B && !GetDefault<UEdGraphSchema_K2>()->TryCreateConnection(A, B))
			{
				Error(FString::Printf(TEXT("Link %s.%s -> %s.%s refused"), *From->GetNodeTitle(ENodeTitleType::ListView).ToString(), *FromPin,
					*To->GetNodeTitle(ENodeTitleType::ListView).ToString(), *ToPin));
			}
		}

		// Custom events first, so calls to them in any graph resolve against the skeleton class
		bool PrebuildEvents(UBlueprint* BP, const FJsonRef& Spec, TMap<FString, UEdGraphNode*>& OutNodes)
		{
			UEdGraph* Graph = FindGraph(BP, GetStr(Spec, TEXT("name")));
			bool bAny = false;
			for (const FJsonRef& Op : GetObjects(Spec, TEXT("ops")))
			{
				if (Graph && GetStr(Op, TEXT("op")) == TEXT("node") && GetStr(Op, TEXT("class")) == TEXT("K2Node_CustomEvent"))
				{
					if (UEdGraphNode* Node = MakeNode(BP, Graph, Op))
					{
						OutNodes.Add(GetStr(Op, TEXT("id")), Node);
						bAny = true;
					}
				}
			}
			return bAny;
		}

		void BuildGraph(UBlueprint* BP, const FJsonRef& Spec, TMap<FString, UEdGraphNode*> Nodes)
		{
			const FString GraphName = GetStr(Spec, TEXT("name"));
			UEdGraph* Graph = FindGraph(BP, GraphName);
			if (!Graph)
			{
				Error(FString::Printf(TEXT("Graph %s not found"), *GraphName));
				return;
			}
			if (UK2Node_FunctionEntry* Entry = FindEntry(Graph))
			{
				Nodes.Add(TEXT("entry"), Entry);
			}
			if (UK2Node_FunctionResult* Result = FindResult(Graph))
			{
				Nodes.Add(TEXT("result"), Result);
			}

			for (const FJsonRef& Op : GetObjects(Spec, TEXT("ops")))
			{
				const FString Kind = GetStr(Op, TEXT("op"));
				if (Kind == TEXT("node"))
				{
					if (Nodes.Contains(GetStr(Op, TEXT("id"))))
					{
						continue;
					}
					if (UEdGraphNode* Node = MakeNode(BP, Graph, Op))
					{
						Nodes.Add(GetStr(Op, TEXT("id")), Node);
					}
					continue;
				}
				UEdGraphNode* const* A = Nodes.Find(GetStr(Op, TEXT("a")));
				if (!A)
				{
					Error(FString::Printf(TEXT("Unknown node '%s'"), *GetStr(Op, TEXT("a"))));
					continue;
				}
				if (Kind == TEXT("link"))
				{
					UEdGraphNode* const* B = Nodes.Find(GetStr(Op, TEXT("b")));
					if (!B)
					{
						Error(FString::Printf(TEXT("Unknown node '%s'"), *GetStr(Op, TEXT("b"))));
						continue;
					}
					Link(*A, GetStr(Op, TEXT("ap")), *B, GetStr(Op, TEXT("bp")));
				}
				else if (Kind == TEXT("set"))
				{
					SetDefault(*A, GetStr(Op, TEXT("ap")), GetStr(Op, TEXT("value")));
				}
				else if (Kind == TEXT("reconstruct"))
				{
					(*A)->ReconstructNode();
				}
			}
		}

		// widgets: [{class, name, parent?}], first one without a parent becomes the root
		void BuildWidgetTree(UWidgetBlueprint* WidgetBP, const TArray<FJsonRef>& Widgets)
		{
			UWidgetTree* Tree = WidgetBP->WidgetTree;
			for (const FJsonRef& WidgetSpec : Widgets)
			{
				UClass* WidgetClass = LoadObject<UClass>(nullptr, *GetStr(WidgetSpec, TEXT("class")));
				if (!Tree || !WidgetClass)
				{
					Error(TEXT("Widget class or tree missing"));
					continue;
				}
				UWidget* Widget = Tree->ConstructWidget<UWidget>(WidgetClass, FName(*GetStr(WidgetSpec, TEXT("name"))));
				Widget->bIsVariable = GetBool(WidgetSpec, TEXT("variable"), true);
				const FString ParentName = GetStr(WidgetSpec, TEXT("parent"));
				if (ParentName.IsEmpty())
				{
					Tree->RootWidget = Widget;
				}
				else if (UPanelWidget* Parent = Cast<UPanelWidget>(Tree->FindWidget(FName(*ParentName))))
				{
					Parent->AddChild(Widget);
				}
				else
				{
					Error(FString::Printf(TEXT("Widget parent %s is not a panel"), *ParentName));
				}
			}
		}

		void BuildBlueprint(const FJsonRef& Spec)
		{
			FName Name;
			UPackage* Package = MakePackage(GetStr(Spec, TEXT("path")), Name);
			UClass* Parent = LoadObject<UClass>(nullptr, *GetStr(Spec, TEXT("parent"), TEXT("/Script/Engine.Actor")));
			if (!Parent)
			{
				Error(TEXT("Parent class not found"));
				return;
			}

			UBlueprint* BP = nullptr;
			const FString FactoryPath = GetStr(Spec, TEXT("factory"));
			const FString Type = GetStr(Spec, TEXT("type"), TEXT("normal"));
			if (!FactoryPath.IsEmpty())
			{
				UClass* FactoryClass = LoadObject<UClass>(nullptr, *FactoryPath);
				UFactory* Factory = FactoryClass ? NewObject<UFactory>(GetTransientPackage(), FactoryClass) : nullptr;
				if (FClassProperty* ParentProperty = Factory ? FindFProperty<FClassProperty>(FactoryClass, TEXT("ParentClass")) : nullptr)
				{
					ParentProperty->SetObjectPropertyValue_InContainer(Factory, Parent);
				}
				BP = Factory ? Cast<UBlueprint>(Factory->FactoryCreateNew(Factory->GetSupportedClass(), Package, Name, RF_Public | RF_Standalone | RF_Transactional, nullptr, GWarn)) : nullptr;
			}
			else
			{
				const EBlueprintType BPType = Type == TEXT("interface") ? BPTYPE_Interface
					: Type == TEXT("library") ? BPTYPE_FunctionLibrary : BPTYPE_Normal;
				BP = FKismetEditorUtilities::CreateBlueprint(BPType == BPTYPE_Interface ? UInterface::StaticClass() : Parent, Package, Name, BPType,
					UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
			}
			if (!BP)
			{
				Error(TEXT("Blueprint creation failed"));
				return;
			}

			if (UWidgetBlueprint* WidgetBP = Cast<UWidgetBlueprint>(BP))
			{
				BuildWidgetTree(WidgetBP, GetObjects(Spec, TEXT("widgets")));
			}

			// Drop the disabled placeholder events a new actor blueprint comes with
			if (UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(BP))
			{
				for (UEdGraphNode* Node : TArray<UEdGraphNode*>(EventGraph->Nodes))
				{
					if (Node->GetDesiredEnabledState() == ENodeEnabledState::Disabled)
					{
						FBlueprintEditorUtils::RemoveNode(BP, Node, true);
					}
				}
			}

			for (const FString& Interface : GetStrings(Spec, TEXT("interfaces")))
			{
				if (!FBlueprintEditorUtils::ImplementNewInterface(BP, FTopLevelAssetPath(Interface)))
				{
					Error(FString::Printf(TEXT("Could not implement %s"), *Interface));
				}
			}
			for (const FJsonRef& Var : GetObjects(Spec, TEXT("variables")))
			{
				FEdGraphPinType VarType;
				const FName VarName(*GetStr(Var, TEXT("name")));
				if (!ParseType(GetStr(Var, TEXT("type")), VarType) || !FBlueprintEditorUtils::AddMemberVariable(BP, VarName, VarType, GetStr(Var, TEXT("default"))))
				{
					Error(FString::Printf(TEXT("Variable %s failed"), *VarName.ToString()));
					continue;
				}
				if (GetBool(Var, TEXT("editable")))
				{
					FBlueprintEditorUtils::SetBlueprintOnlyEditableFlag(BP, VarName, false);
				}
				if (GetBool(Var, TEXT("exposeOnSpawn")))
				{
					FBlueprintEditorUtils::SetBlueprintOnlyEditableFlag(BP, VarName, false);
					FBlueprintEditorUtils::SetBlueprintVariableMetaData(BP, VarName, nullptr, FBlueprintMetadata::MD_ExposeOnSpawn, TEXT("true"));
				}
			}
			for (const FJsonRef& Component : GetObjects(Spec, TEXT("components")))
			{
				UClass* ComponentClass = LoadObject<UClass>(nullptr, *GetStr(Component, TEXT("class")));
				USimpleConstructionScript* SCS = BP->SimpleConstructionScript;
				if (!ComponentClass || !SCS)
				{
					Error(TEXT("Component class or construction script missing"));
					continue;
				}
				USCS_Node* SCSNode = SCS->CreateNode(ComponentClass, FName(*GetStr(Component, TEXT("name"))));
				const FString ParentName = GetStr(Component, TEXT("parent"));
				USCS_Node* ParentNode = ParentName.IsEmpty() ? nullptr : SCS->FindSCSNode(FName(*ParentName));
				if (ParentNode)
				{
					ParentNode->AddChildNode(SCSNode);
				}
				else
				{
					SCS->AddNode(SCSNode);
					// Attached to a component the parent class owns
					if (USCS_Node* InheritedParent = ParentName.IsEmpty() ? nullptr : FindInheritedNode(BP, FName(*ParentName)))
					{
						SCSNode->SetParent(InheritedParent);
					}
					else if (USceneComponent* NativeParent = ParentName.IsEmpty() ? nullptr : FindNativeComponent(BP, FName(*ParentName)))
					{
						SCSNode->SetParent(NativeParent);
					}
					else if (!ParentName.IsEmpty())
					{
						Error(FString::Printf(TEXT("Component parent %s not found"), *ParentName));
					}
				}
				ImportProperties(SCSNode->ComponentTemplate, GetObjectField(Component, TEXT("props")));
			}
			for (const FJsonRef& Dispatcher : GetObjects(Spec, TEXT("dispatchers")))
			{
				AddDispatcher(BP, Dispatcher);
			}
			for (const FJsonRef& Function : GetObjects(Spec, TEXT("functions")))
			{
				AddFunction(BP, Function);
			}
			for (const FJsonRef& Timeline : GetObjects(Spec, TEXT("timelines")))
			{
				AddTimeline(BP, Timeline);
			}

			// Compile the empty shell first so graphs can reference this blueprint's own members
			FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
			FKismetEditorUtilities::CompileBlueprint(BP, EBlueprintCompileOptions::SkipGarbageCollection);

			// Overrides of components inherited from parent blueprints
			for (const FJsonRef& Inherited : GetObjects(Spec, TEXT("inherited")))
			{
				USCS_Node* InheritedNode = FindInheritedNode(BP, FName(*GetStr(Inherited, TEXT("component"))));
				UInheritableComponentHandler* Handler = BP->GetInheritableComponentHandler(true);
				UActorComponent* Template = InheritedNode && Handler ? Handler->CreateOverridenComponentTemplate(FComponentKey(InheritedNode)) : nullptr;
				if (!Template)
				{
					Error(FString::Printf(TEXT("Could not override inherited component %s"), *GetStr(Inherited, TEXT("component"))));
					continue;
				}
				ImportProperties(Template, GetObjectField(Inherited, TEXT("props")));
			}

			const TArray<FJsonRef> Graphs = GetObjects(Spec, TEXT("graphs"));
			TArray<TMap<FString, UEdGraphNode*>> Prebuilt;
			bool bAnyEvents = false;
			for (const FJsonRef& Graph : Graphs)
			{
				bAnyEvents |= PrebuildEvents(BP, Graph, Prebuilt.AddDefaulted_GetRef());
			}
			if (bAnyEvents)
			{
				FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
			}
			for (int32 Index = 0; Index < Graphs.Num(); ++Index)
			{
				BuildGraph(BP, Graphs[Index], Prebuilt[Index]);
			}

			FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
			FCompilerResultsLog Results;
			Results.bSilentMode = true;
			FKismetEditorUtilities::CompileBlueprint(BP, EBlueprintCompileOptions::SkipGarbageCollection, &Results);
			for (const TSharedRef<FTokenizedMessage>& Message : Results.Messages)
			{
				if (Message->GetSeverity() == EMessageSeverity::Error)
				{
					Error(TEXT("Compile: ") + Message->ToText().ToString());
				}
				else if (Message->GetSeverity() == EMessageSeverity::Warning)
				{
					UE_LOG(LogBPRoundTripAuthor, Warning, TEXT("%s: compile: %s"), *CurrentAsset, *Message->ToText().ToString());
				}
			}

			// Class default overrides: inherited variables, or Component.Property on a native default subobject
			if (const TSharedPtr<FJsonObject> Defaults = GetObjectField(Spec, TEXT("defaults")))
			{
				UObject* CDO = BP->GeneratedClass ? BP->GeneratedClass->GetDefaultObject() : nullptr;
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Defaults->Values)
				{
					FString SubobjectName;
					FString PropertyName = Pair.Key;
					UObject* Target = CDO;
					if (Pair.Key.Split(TEXT("."), &SubobjectName, &PropertyName))
					{
						const FObjectProperty* ComponentProperty = CDO ? FindFProperty<FObjectProperty>(CDO->GetClass(), *SubobjectName) : nullptr;
						Target = ComponentProperty ? ComponentProperty->GetObjectPropertyValue_InContainer(CDO) : nullptr;
					}
					TSharedRef<FJsonObject> One = MakeShared<FJsonObject>();
					One->SetField(PropertyName, Pair.Value);
					if (!Target)
					{
						Error(FString::Printf(TEXT("No default object for %s"), *Pair.Key));
						continue;
					}
					Target->Modify();
					ImportProperties(Target, One);
				}
			}
			Save(BP);
		}

		void BuildAsset(const FJsonRef& Spec)
		{
			CurrentAsset = GetStr(Spec, TEXT("path"));
			const int32 ErrorsBefore = Errors;
			const FString Kind = GetStr(Spec, TEXT("kind"), TEXT("blueprint"));
			if (Kind == TEXT("enum"))
			{
				BuildEnum(Spec);
			}
			else if (Kind == TEXT("struct"))
			{
				BuildStruct(Spec);
			}
			else
			{
				BuildBlueprint(Spec);
			}
			UE_LOG(LogBPRoundTripAuthor, Display, TEXT("%s: %s"), *CurrentAsset, Errors == ErrorsBefore ? TEXT("OK") : TEXT("FAILED"));
		}

		FString CurrentAsset;
	};
}

UBPRoundTripAuthorCommandlet::UBPRoundTripAuthorCommandlet()
{
	IsClient = false;
	IsEditor = true;
	IsServer = false;
	LogToConsole = true;
}

int32 UBPRoundTripAuthorCommandlet::Main(const FString& Params)
{
	using namespace BPRoundTripAuthor;

	FString SpecDir, Only;
	FParse::Value(*Params, TEXT("Specs="), SpecDir);
	FParse::Value(*Params, TEXT("Only="), Only);
	if (SpecDir.IsEmpty())
	{
		UE_LOG(LogBPRoundTripAuthor, Error, TEXT("Usage: -run=BPRoundTripAuthor -Specs=<dir> [-Only=<asset name>]"));
		return 1;
	}

	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *FPaths::Combine(SpecDir, TEXT("*.json")), true, false);
	Files.Sort();

	// Assets in file order; each file lists its own assets in dependency order
	TArray<FJsonRef> Assets;
	for (const FString& File : Files)
	{
		FString Text;
		FFileHelper::LoadFileToString(Text, *FPaths::Combine(SpecDir, File));
		FJsonRef Root;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
		{
			UE_LOG(LogBPRoundTripAuthor, Error, TEXT("Bad JSON in %s"), *File);
			return 1;
		}
		for (const FJsonRef& Asset : GetObjects(Root, TEXT("assets")))
		{
			if (Only.IsEmpty() || GetStr(Asset, TEXT("path")).Contains(Only))
			{
				Assets.Add(Asset);
			}
		}
	}

	FAuthor Author;
	for (const FJsonRef& Asset : Assets)
	{
		Author.DeleteExisting(GetStr(Asset, TEXT("path")));
	}
	for (const FJsonRef& Asset : Assets)
	{
		Author.BuildAsset(Asset);
	}
	UE_LOG(LogBPRoundTripAuthor, Display, TEXT("Built %d asset(s), %d error(s)"), Assets.Num(), Author.Errors);
	return Author.Errors ? 1 : 0;
}
