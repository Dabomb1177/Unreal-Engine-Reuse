using UnrealBuildTool;

public class CrowdBudget : ModuleRules
{
	public CrowdBudget(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "AIModule", "Core", "CoreUObject", "DeveloperSettings", "Engine" });
	}
}
