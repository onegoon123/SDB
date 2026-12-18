using UnrealBuildTool;

public class SDBEditor : ModuleRules
{
    public SDBEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine" });
        PrivateDependencyModuleNames.AddRange(new[] { "SDB", "UnrealEd", "AnimGraph", "BlueprintGraph", "Kismet", "AnimGraphRuntime", "InputCore", "AnimationModifiers", "AnimationBlueprintLibrary", "AssetRegistry" });
    }
}
