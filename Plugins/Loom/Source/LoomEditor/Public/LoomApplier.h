#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraphPin.h"

class UBlueprint;
class UUserDefinedEnum;
class UUserDefinedStruct;
class UEdGraph;
class UEdGraphNode;
class UEdGraphPin;
class UK2Node_CreateDelegate;
class UK2Node_FunctionResult;

/**
 * Applies one ops.json document to a Blueprint, an enum or a struct. Stops at the first op that
 * fails, and records every op's outcome, the compiler's messages and a text export of each graph in
 * a JSON report.
 */
class LOOMEDITOR_API FLoomApplier
{
public:
	/**
	 * Applies Doc, which builds one Blueprint, starting with a "blueprint" op, or makes one enum or
	 * struct, with an "enum" or "struct" op, and returns whether every op succeeded and a Blueprint
	 * compiled cleanly.
	 */
	bool Apply(const TSharedRef<FJsonObject>& Doc);

	/**
	 * What the Blueprint, enum or struct is built from, saved with it as the package's "LoomBuild"
	 * metadata, so a later build can tell it is unchanged. Empty saves no record.
	 */
	FString BuildRecord;

	/** The build record a saved Blueprint, enum or struct carries, or empty when it has none. */
	static FString ReadBuildRecord(const UObject* Asset);

	/**
	 * Takes an asset's build record off, so the next build takes it as changed and builds it from
	 * its source. Converting uses it to build what it has just taken as loom's.
	 */
	static void ClearBuildRecord(UObject* Asset);

	/**
	 * The asset a package path names, whether it is on disk or only in memory. Deleting a .uasset
	 * while the editor has it open leaves the object loaded, and making another of that name then
	 * fails, so whatever builds one has to find the object as well as the file.
	 */
	static UObject* FindAsset(const FString& PackagePath);

	/**
	 * Makes an asset loom didn't make loom's, as if built from Source with Record, and saves it:
	 * one Convert to Loom wrote a source for. A build then leaves it as it is until the source
	 * changes, and rebuilds it from the source from then on.
	 */
	static bool Adopt(UObject* Asset, const FString& Source, const FString& Record, FString& OutError);

	/** The report of the last Apply. */
	TSharedRef<FJsonObject> GetReport() const { return Report; }

private:
	bool ApplyOp(const TSharedRef<FJsonObject>& Op, FString& OutError);

	bool OpBlueprint(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpEnum(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpStruct(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpImplement(const TSharedRef<FJsonObject>& Op, FString& OutError);
	/** A property of the Blueprint asset itself, as the Class Settings panel sets it. */
	bool OpSetting(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpVariable(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpDispatcher(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpComponent(const TSharedRef<FJsonObject>& Op, FString& OutError);
	/** Hangs a new node under a component the class inherits, by its name, and adds it. */
	bool HangUnderInherited(class USimpleConstructionScript* Construction, class USCS_Node* Node, FName ParentName);
	/** Sets a member's tooltip and category from the op's "description" and "category". */
	void Describe(FName Member, const TSharedRef<FJsonObject>& Op);
	bool OpWidget(const TSharedRef<FJsonObject>& Op, FString& OutError);
	/** The root canvas, made with nothing placed on it, unless it is made already. */
	bool OpCanvas(FString& OutError);
	/** Makes the widget tree's root canvas, which has no root yet, as the first widget placed on it does. */
	void MakeRootCanvas(class UWidgetBlueprint* WidgetBlueprint);
	/** A widget animation: its movie scene's fields, then a possessable, a track and its sections for each track op. */
	bool OpAnimation(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpWidgetBinding(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpFunction(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpNode(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpLink(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpDefault(const TSharedRef<FJsonObject>& Op, FString& OutError);
	bool OpCompile(FString& OutError);
	/** The name of a widget Blueprint's root canvas, made for the first widget placed on it. */
	FString RootCanvasName;
	/** Whether the Blueprint's class lacks a variable it declares, or one's Expose on Spawn, until compiled. */
	bool HasUncompiledVariables() const;
	bool OpClassDefault(const TSharedRef<FJsonObject>& Op, FString& OutError);
	/** The component a class default's path starts at, as the class inherits it: a native
	 *  ancestor's, its default object's subobject, or a Blueprint ancestor's, the override of it
	 *  the class's inheritable component handler keeps, made when there is none yet. */
	class UActorComponent* InheritedComponent(UObject* Defaults, const class FObjectProperty* Held, FString& OutError);
	bool OpSave(FString& OutError);
	static bool SaveAsset(UObject* Asset, FString& OutFile, FString& OutError);

	UK2Node_FunctionResult* MakeResultNode(UEdGraph* Graph, FString& OutError);
	/** The event graph, a function's graph, or the graph of a function of an implemented interface. */
	UEdGraph* FindGraph(const FString& Name) const;
	/** The graph made for a function of an interface the Blueprint implements. */
	UEdGraph* FindInterfaceGraph(const FString& Name) const;
	UEdGraphPin* FindPin(const FString& Ref, FString& OutError) const;
	void ExportGraphs();

	UBlueprint* Blueprint = nullptr;
	/** The enum a document that makes one made. */
	UUserDefinedEnum* Enum = nullptr;
	/** The struct a document that makes one made. */
	UUserDefinedStruct* Struct = nullptr;
	bool bCompiledClean = false;
	TMap<FString, UEdGraphNode*> Nodes;
	/** Each function's outputs, which every result node in its graph carries. */
	TMap<UEdGraph*, TArray<TPair<FName, FEdGraphPinType>>> ReturnPins;
	/** The result node made with each function that has outputs, until a "result" op takes it. */
	TMap<UEdGraph*, UK2Node_FunctionResult*> UnclaimedResults;
	/** Function graphs that override an event, whose result nodes take their outputs from it. */
	TSet<UEdGraph*> OverrideGraphs;
	/** The graphs of implemented interfaces' functions that a "function" op has filled. */
	TSet<UEdGraph*> FilledInterfaceGraphs;
	/** The settings the ops set, kept in the package's metadata so the next build can put back
	 *  the ones its source no longer sets. */
	TArray<FString> Settings;
	/** The editor's default scene root, when the ops name it as a component of their own. */
	class USCS_Node* KeptDefaultRoot = nullptr;
	/** Each Create Event and the function it is given once its links are made. */
	TArray<TPair<UK2Node_CreateDelegate*, FName>> PendingDelegates;
	/** Whether a link or a pin default has been set with its "Blueprint modified" mark deferred, so
	 *  OpCompile marks the Blueprint once for all of them, not once per link and per default. Each
	 *  mark copies the whole asset for the Content Browser, so marking per op spends gigabytes on a
	 *  large Blueprint. */
	bool bLinksUnmarked = false;
	TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
};
