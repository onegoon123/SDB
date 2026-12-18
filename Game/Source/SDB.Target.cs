using UnrealBuildTool;

public class SDBTarget : TargetRules
{
    public SDBTarget(TargetInfo Target) : base(Target)
    {
        Type = TargetType.Game;
        DefaultBuildSettings = System.Enum.TryParse("V8", out BuildSettingsVersion buildSettings)
            ? buildSettings : BuildSettingsVersion.V7;
        IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
        ExtraModuleNames.Add("SDB");
    }
}
