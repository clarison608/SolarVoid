using UnrealBuildTool;

// HUD and menus. Reads game state only; never changes it (GAME_SPEC 11.1).
public class SolarVoidUI : ModuleRules
{
	public SolarVoidUI(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "SolarVoidCore", "SolarVoidWorld", "SolarVoidPlayer" });
	}
}
