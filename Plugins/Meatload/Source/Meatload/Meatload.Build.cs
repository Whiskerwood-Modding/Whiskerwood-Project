using UnrealBuildTool;

public class Meatload : ModuleRules
{
	public Meatload(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine",
				"Json",
			});

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"AssetRegistry",
				"AssetTools",
				"BlueprintGraph",
				"ContentBrowser",
				"GeometryCore",
				"MeshConversion",
				"MeshConversionEngineTypes",
				"MeshDescription",
				"RenderCore",
				"SkeletalMeshDescription",
				"StaticMeshDescription",
				"Kismet",
				"Projects",
				"Slate",
				"SlateCore",
				"ToolMenus",
				"UMG",
				"UMGEditor",
				"UnrealEd",
			});
	}
}
