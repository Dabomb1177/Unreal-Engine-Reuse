using UnrealBuildTool;

public class MapDoctor : ModuleRules
{
	public MapDoctor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "DeveloperSettings", "Engine" });
		PrivateDependencyModuleNames.AddRange(new[] { "AIModule", "Json", "NavigationSystem" });
	}
}
