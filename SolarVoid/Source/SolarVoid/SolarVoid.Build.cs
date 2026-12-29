using UnrealBuildTool;

// Primary game module: ties the gameplay modules together (game mode with HUD). Keep logic out of here.
public class SolarVoid : ModuleRules
{
	public SolarVoid(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core", "CoreUObject", "Engine",
			"SolarVoidCore", "SolarVoidWorld", "SolarVoidCreatures", "SolarVoidPlayer", "SolarVoidBuild", "SolarVoidNet", "SolarVoidUI"
		});
	}
}
