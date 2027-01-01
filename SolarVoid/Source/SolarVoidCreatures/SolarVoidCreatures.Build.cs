using UnrealBuildTool;

// Echo actors, AI, Echo records, travel logic, turning. May depend on: Core, World (GAME_SPEC 11.1).
public class SolarVoidCreatures : ModuleRules
{
	public SolarVoidCreatures(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "SolarVoidCore", "SolarVoidWorld" });
		PrivateDependencyModuleNames.AddRange(new string[] { "AIModule", "Json" });
		// M7: Iris replication (docs/DECISIONS.md, M7.2).
		SetupIrisSupport(Target);
	}
}
