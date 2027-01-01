using UnrealBuildTool;

// M7.3: the SQLite world service (a commandlet: -run=SVWorldService). Game servers talk to it over HTTP from SolarVoidNet;
// nothing in the game depends on this module. PostgreSQL later replaces FSVWorldDb behind the same HTTP API.
public class SolarVoidService : ModuleRules
{
	public SolarVoidService(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "SolarVoidCore" });
		PrivateDependencyModuleNames.AddRange(new string[] { "SQLiteCore", "HTTPServer", "Json" });
	}
}
