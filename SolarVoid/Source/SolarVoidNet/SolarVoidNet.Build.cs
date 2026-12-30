using UnrealBuildTool;

// Sessions, persistence, validation. May depend on: all gameplay modules (GAME_SPEC 11.1).
public class SolarVoidNet : ModuleRules
{
	public SolarVoidNet(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core", "CoreUObject", "Engine",
			"SolarVoidCore", "SolarVoidWorld", "SolarVoidCreatures", "SolarVoidPlayer", "SolarVoidBuild"
		});

		PrivateDependencyModuleNames.AddRange(new string[] { "Json" });
	}
}
