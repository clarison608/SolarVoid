using UnrealBuildTool;

// Pure rules: timers, Exposure, growth, attributes, lives, seeds, loot rolls, data loading.
// No actors, no rendering, no Engine module (GAME_SPEC 11.1).
public class SolarVoidCore : ModuleRules
{
	public SolarVoidCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		// The test files each keep their own helpers in anonymous namespaces (same names): compile them apart.
		bUseUnity = false;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject" });
		PrivateDependencyModuleNames.AddRange(new string[] { "Json" });
	}
}
