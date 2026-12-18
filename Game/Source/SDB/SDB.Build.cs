using UnrealBuildTool;

public class SDB : ModuleRules
{
    public SDB(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore", "EnhancedInput", "AnimGraphRuntime", "AnimationCore", "Mover", "ChaosVehicles" });
        PrivateDependencyModuleNames.AddRange(new[] { "MetaHumanCharacterPalette", "MetaHumanCrowd", "AIModule", "Chaos", "NavigationSystem", "Niagara", "PhysicsCore", "Slate", "SlateCore", "Json", "MovieScene", "LevelSequence" });

        PrivateDependencyModuleNames.AddRange(new[] { "MovieSceneTracks", "MoviePlayer", "RenderCore", "RHI" });

        // UE 5.9 moved Cascade particle types from Engine into a runtime plugin.
        if (Target.Version.MajorVersion > 5 || (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion >= 9))
        {
            PublicDependencyModuleNames.Add("CascadeRuntime");
        }

        if (Target.Platform == UnrealTargetPlatform.Win64)
        {
            PrivateDependencyModuleNames.Add("ApplicationCore");
            PublicSystemLibraries.AddRange(new[] { "hid.lib", "user32.lib" });
        }
    }
}
