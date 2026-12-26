using UnrealBuildTool;

public class HordeNav : ModuleRules
{
	public HordeNav(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "AIModule", "Core", "CoreUObject", "DeveloperSettings", "Engine", "NavigationSystem" });
	}
}
