using UnrealBuildTool;

// Building, support graph, destruction. May depend on: Core, World (GAME_SPEC 11.1).
public class SolarVoidBuild : ModuleRules
{
	public SolarVoidBuild(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "NetCore", "SolarVoidCore", "SolarVoidWorld" });
		PrivateDependencyModuleNames.AddRange(new string[] { "Json" });
		// M7: Iris replication (docs/DECISIONS.md, M7.2).
		SetupIrisSupport(Target);
	}
}
