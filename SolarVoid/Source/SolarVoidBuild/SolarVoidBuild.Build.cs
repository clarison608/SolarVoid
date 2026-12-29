using UnrealBuildTool;

// Building, support graph, destruction. May depend on: Core, World (GAME_SPEC 11.1).
public class SolarVoidBuild : ModuleRules
{
	public SolarVoidBuild(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "SolarVoidCore", "SolarVoidWorld" });
	}
}
