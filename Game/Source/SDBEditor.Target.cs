using UnrealBuildTool;

public class SDBEditorTarget : TargetRules
{
    public SDBEditorTarget(TargetInfo Target) : base(Target)
    {
        Type = TargetType.Editor;
        DefaultBuildSettings = System.Enum.TryParse("V8", out BuildSettingsVersion buildSettings)
            ? buildSettings : BuildSettingsVersion.V7;
        IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
        ExtraModuleNames.Add("SDB");
        ExtraModuleNames.Add("SDBEditor");
    }
}
