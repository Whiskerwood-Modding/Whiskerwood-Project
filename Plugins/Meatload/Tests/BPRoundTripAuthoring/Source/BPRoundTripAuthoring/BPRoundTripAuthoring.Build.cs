using UnrealBuildTool;

public class BPRoundTripAuthoring : ModuleRules
{
	public BPRoundTripAuthoring(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core", "CoreUObject", "Engine", "UnrealEd", "BlueprintGraph", "Kismet", "Json", "AssetRegistry", "UMG", "UMGEditor"
		});
	}
}
