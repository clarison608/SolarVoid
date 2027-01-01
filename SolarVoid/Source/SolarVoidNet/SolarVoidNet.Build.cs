using UnrealBuildTool;

// Sessions, persistence, validation. May depend on: all gameplay modules (GAME_SPEC 11.1).
public class SolarVoidNet : ModuleRules
{
	public SolarVoidNet(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		// Each net check keeps its helpers in its own anonymous namespace, so the files must not be merged into unity blobs.
		bUseUnity = false;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core", "CoreUObject", "Engine",
			"SolarVoidCore", "SolarVoidWorld", "SolarVoidCreatures", "SolarVoidPlayer", "SolarVoidBuild"
		});

		PrivateDependencyModuleNames.AddRange(new string[] { "Json", "HTTP", "HTTPServer" });
		// M7: Iris replication (docs/DECISIONS.md, M7.2).
		SetupIrisSupport(Target);
	}
}
