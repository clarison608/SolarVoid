using UnrealBuildTool;

// Character, stats, abilities, inventory. May depend on: Core (GAME_SPEC 11.1).
public class SolarVoidPlayer : ModuleRules
{
	public SolarVoidPlayer(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "InputCore", "EnhancedInput", "SolarVoidCore", "SolarVoidWorld" });
		// M7: Iris replication (docs/DECISIONS.md, M7.2).
		SetupIrisSupport(Target);
	}
}
