using UnrealBuildTool;

public class ReuseHostTarget : TargetRules
{
	public ReuseHostTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("ReuseHost");
	}
}
