# Shared paths for the Solar Void scripts. Dot-source it: . "$PSScriptRoot\Common.ps1"
# Override the engine location with the UE_ROOT environment variable.

$ErrorActionPreference = 'Stop'

$ProjectDir  = Split-Path -Parent $PSScriptRoot
$UProject    = Join-Path $ProjectDir 'SolarVoid.uproject'
$EngineRoot  = if ($env:UE_ROOT) { $env:UE_ROOT } else { 'D:\Epic Games\UE_5.8' }
$BuildBat    = Join-Path $EngineRoot 'Engine\Build\BatchFiles\Build.bat'
$Editor      = Join-Path $EngineRoot 'Engine\Binaries\Win64\UnrealEditor.exe'
$EditorCmd   = Join-Path $EngineRoot 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$DevMap      = '/Game/Maps/L_Dev'
$WorldMap    = '/Game/Maps/L_World'
$LogDir      = Join-Path $ProjectDir 'Saved\Logs\Scripts'

foreach ($Path in @($BuildBat, $Editor, $EditorCmd)) {
    if (-not (Test-Path $Path)) { throw "Unreal Engine file not found: $Path (set UE_ROOT)" }
}
New-Item -ItemType Directory -Force $LogDir | Out-Null

function Get-ServerPort {
    $Server = Get-Content (Join-Path $ProjectDir 'Data\server.json') -Raw | ConvertFrom-Json
    return [int]$Server.port
}
