using UnrealBuildTool;

// Pure rules: timers, Exposure, growth, attributes, lives, seeds, loot rolls, data loading.
// No actors, no rendering, no Engine module (GAME_SPEC 11.1).
public class SolarVoidCore : ModuleRules
{
	public SolarVoidCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject" });
		PrivateDependencyModuleNames.AddRange(new string[] { "Json" });
	}
}
