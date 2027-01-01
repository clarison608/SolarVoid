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

# M7.3 world service (the SolarVoidService commandlet). Returns { Proc, Port, Url } once it answers.
function Start-WorldService([string]$Db, [string]$Log, [int]$Port = 0) {
    if ($Port -le 0) { $Port = [int](Get-Content (Join-Path $ProjectDir 'Data\server.json') -Raw | ConvertFrom-Json).world_service.port }
    Remove-Item $Log -ErrorAction SilentlyContinue
    $ServiceArgs = @($UProject, '-run=SVWorldService', "-SVWorldDb=`"$Db`"", "-SVWorldPort=$Port", '-unattended', '-nullrhi', '-nosound', "-abslog=`"$Log`"")
    $P = Start-Process -FilePath $EditorCmd -ArgumentList $ServiceArgs -PassThru -WindowStyle Hidden
    $Deadline = (Get-Date).AddMinutes(4)
    while ((Get-Date) -lt $Deadline) {
        if ($P.HasExited) { throw "The world service exited while starting. See $Log" }
        if ((Test-Path $Log) -and (Select-String -Path $Log -Pattern 'SVWorldService ready' -Quiet)) {
            return [pscustomobject]@{ Proc = $P; Port = $Port; Url = "http://127.0.0.1:$Port"; Log = $Log; Db = $Db }
        }
        Start-Sleep -Seconds 1
    }
    Stop-Process -Id $P.Id -Force
    throw "The world service did not start. See $Log"
}

# Asks the service to stop (it finishes the request first); kills it only if it does not exit.
function Stop-WorldService($Service) {
    if (-not $Service -or $Service.Proc.HasExited) { return }
    try { Invoke-RestMethod -Method Post -Uri "$($Service.Url)/v1/shutdown" -Body '{}' -ContentType 'application/json' -TimeoutSec 10 | Out-Null } catch { }
    if (-not $Service.Proc.WaitForExit(30000)) { Stop-Process -Id $Service.Proc.Id -Force }
}

# Document counts, lock count, and the keys and revisions in one scope (e.g. 'accounts' or 'region/Prototype').
function Get-WorldStatus($Service, [string]$Scope = '') {
    $Q = if ($Scope) { "?scope=$([uri]::EscapeDataString($Scope))" } else { '' }
    return Invoke-RestMethod -Uri "$($Service.Url)/v1/status$Q" -TimeoutSec 10
}
