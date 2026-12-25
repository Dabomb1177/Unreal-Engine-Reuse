using UnrealBuildTool;

public class PlaytestBots : ModuleRules
{
	public PlaytestBots(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "AIModule", "DeveloperSettings", "EnhancedInput" });
	}
}
