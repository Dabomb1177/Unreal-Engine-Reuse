using UnrealBuildTool;

public class AntiStuck : ModuleRules
{
	public AntiStuck(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "AIModule", "NavigationSystem" });
	}
}
