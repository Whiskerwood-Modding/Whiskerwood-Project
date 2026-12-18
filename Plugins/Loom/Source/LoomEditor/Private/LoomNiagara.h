#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Templates/Function.h"

/**
 * A Niagara component's user parameters, which Loom writes as a struct whose fields come from
 * another asset: the user parameters of the system in the component's Asset. Everything Loom
 * knows of Niagara is here.
 */
namespace LoomNiagara
{
	/** The property whose fields come from another asset, by its name in the dump. */
	extern const TCHAR* const OverridesProperty;

	/** Whether an object is a Niagara component, which has user parameters. */
	bool IsComponent(const UObject* Object);

	/** The class of the assets whose fields a property can take, for a build to load them. */
	UClass* SystemClass();

	/**
	 * A property's type in the dump when its fields come from another asset, as
	 * fields:<the property that holds the asset>, or empty for any other property.
	 */
	FString FieldsType(const FProperty* Property);

	/**
	 * Adds each loaded system's user parameters to the dump's structs, as a struct at the system's
	 * path marked "asset", skipping those in packages a build makes itself.
	 */
	void DumpSystems(const TSharedRef<FJsonObject>& Structs, const TSet<FName>& Skip);

	/**
	 * Sets a component's user parameters from an op's fields, each a parameter's name and its
	 * value as text, as the Details panel's user parameters set them. A data interface's field is
	 * its class's path, with the fields of the object the component owns for it, which SetFields
	 * sets on that object. The component's Asset must already be set.
	 */
	bool SetOverrides(UObject* Component, const TArray<TSharedPtr<FJsonValue>>& Fields,
		TFunctionRef<bool(UObject* Object, const TSharedRef<FJsonObject>& Field, FString& OutError)> SetFields, FString& OutError);

	/**
	 * A component's user parameter overrides as loom.cooked writes them: an array of each
	 * parameter's name, type and value, a data interface's as its class and what Values says its
	 * object sets. Null when the object is no Niagara component or overrides nothing.
	 */
	TSharedPtr<FJsonValue> CookedOverrides(const UObject* Component, TFunctionRef<TSharedRef<FJsonObject>(const UObject* Object)> Values);
}
