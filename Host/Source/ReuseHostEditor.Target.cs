using UnrealBuildTool;

public class ReuseHostEditorTarget : TargetRules
{
	public ReuseHostEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("ReuseHost");
	}
}
