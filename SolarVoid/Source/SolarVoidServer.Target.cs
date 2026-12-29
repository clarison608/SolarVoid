using UnrealBuildTool;
using System.Collections.Generic;

// Packaged dedicated server. NOT buildable with the launcher (installed) engine, which has no Server
// target support. Until the engine is built from source, run the server as
// "UnrealEditor.exe SolarVoid.uproject /Game/Maps/L_Dev -server" (see Scripts/RunServer.ps1 and CLAUDE.md).
public class SolarVoidServerTarget : TargetRules
{
	public SolarVoidServerTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Server;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
		ExtraModuleNames.Add("SolarVoid");
	}
}
