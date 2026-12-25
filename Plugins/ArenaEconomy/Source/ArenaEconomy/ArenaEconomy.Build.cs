using UnrealBuildTool;

public class ArenaEconomy : ModuleRules
{
	public ArenaEconomy(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "CoreOnline", "Engine" });
	}
}
