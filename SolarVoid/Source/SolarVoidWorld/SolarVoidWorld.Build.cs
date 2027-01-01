using UnrealBuildTool;

// Zones, generation, borders, streaming. May depend on: Core (GAME_SPEC 11.1).
public class SolarVoidWorld : ModuleRules
{
	public SolarVoidWorld(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "SolarVoidCore" });
		PrivateDependencyModuleNames.AddRange(new string[] { "ProceduralMeshComponent", "Json", "AudioExtensions" });
		// M7: Iris replication (docs/DECISIONS.md, M7.2).
		SetupIrisSupport(Target);
	}
}
