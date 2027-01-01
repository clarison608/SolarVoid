# M7.4 region border test (docs/DECISIONS.md, M7.4 owner ruling "our own ghosts"). A fresh world service and two Region
# servers side by side from Data/regions.json: A = Prototype (zones x 0-4, game port 7777) and B = Borderland (x 5-9,
# port 7778), each started with -SVRegion=<name>. Two clients (SVNetCheckBorder.cpp):
#   bord0 (cross) starts on A in zone (4, 2), sees B's zone (5, 2) as a ghost with B's layout hash, hits the nearest ghost
#         Echo (admin), walks east over the line onto the ghost ground until A hands it to B, wakes on B just past the line,
#         walks back west and wakes on A again;
#   bord1 (watch) stands on B at the same crossing and sees bord0 as a ghost on A's side, then as a player on B, then as a
#         ghost again.
# Passes when both clients pass and: both servers show the other's 5 border zones with matching layout hashes; both
# handoffs are logged (A to B, B to A) and the service passed the account's lock both ways; the ghost hit was sent by A and
# applied by B; no world-store conflict on either server.
# Processes started here are stopped at the end (and only those).
param([switch]$KeepLogs)
. "$PSScriptRoot\Common.ps1"
$ErrorActionPreference = 'Continue'

$Regions = Get-Content (Join-Path $ProjectDir 'Data\regions.json') -Raw | ConvertFrom-Json
$RA = $Regions.regions | Where-Object { $_.name -eq 'Prototype' }
$RB = $Regions.regions | Where-Object { $_.name -eq 'Borderland' }
$PortA = [int]($RA.game_address -split ':')[1]
$PortB = [int]($RB.game_address -split ':')[1]
$Db = Join-Path $LogDir 'Border_world.db'
Remove-Item "$Db*" -Force -ErrorAction SilentlyContinue
Remove-Item (Join-Path $LogDir 'Border_*.log') -Force -ErrorAction SilentlyContinue
$Failures = @()
$script:Spawned = @()

function Start-RegionServer([string]$Region, [int]$Port, [string]$SpawnZone) {
    $Log = Join-Path $LogDir "Border_Server$Region.log"
    $A = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$Log",
        "-SVWorldService=127.0.0.1:$($script:Service.Port)", '-SVZoneFresh', "-SVSpawnZone=$SpawnZone", "-SVRegion=$Region")
    $P = Start-Process -FilePath $EditorCmd -ArgumentList $A -PassThru -WindowStyle Hidden
    $script:Spawned += $P
    return [pscustomobject]@{ Name = $Region; Proc = $P; Log = $Log; Port = $Port }
}
function Wait-Ready($S) {
    $Deadline = (Get-Date).AddMinutes(5)
    while ((Get-Date) -lt $Deadline) {
        if ($S.Proc.HasExited) { throw "Server $($S.Name) exited while starting (code $($S.Proc.ExitCode)). See $($S.Log)" }
        if ((Test-Path $S.Log) -and (Select-String -Path $S.Log -Pattern 'SolarVoid zones ready' -Quiet)) { return }
        Start-Sleep -Seconds 2
    }
    throw "Server $($S.Name) did not start. See $($S.Log)"
}
function Start-Check([string]$Account, [int]$Port, [string]$Role) {
    $Log = Join-Path $LogDir "Border_Client_$Account.log"
    $A = @($UProject, "127.0.0.1:$($Port)?SVAccount=$Account", '-game', '-nullrhi', '-nosound', '-unattended', "-abslog=$Log",
        '-SVNetCheck', '-SVNetCheckRemotes=0', "-SVNetCheckBorder=$Role", "-SVNetCheckBorderPortB=$PortB", '-SVNetCheckTimeout=600')
    $P = Start-Process -FilePath $EditorCmd -ArgumentList $A -PassThru -WindowStyle Hidden
    $script:Spawned += $P
    return [pscustomobject]@{ Account = $Account; Proc = $P; Log = $Log }
}
function Result($C) {
    $R = if (Test-Path $C.Log) { Select-String -Path $C.Log -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    if ($R) { return $R.Matches[0].Value } else { return 'SVNetCheck RESULT: FAIL - no result in log' }
}
function Count($Log, $Pattern) { return @(Select-String -Path $Log -Pattern $Pattern -ErrorAction SilentlyContinue).Count }

try {
    $script:Service = Start-WorldService $Db (Join-Path $LogDir 'Border_Service.log')
    $script:Spawned += $script:Service.Proc
    $A = Start-RegionServer 'Prototype' $PortA '4,2'
    $B = Start-RegionServer 'Borderland' $PortB '5,2'
    Wait-Ready $A; Wait-Ready $B
    Write-Host "Servers ready: A Prototype (port $PortA), B Borderland (port $PortB); world service on $($script:Service.Port)."

    $Watch = Start-Check 'bord1' $PortB 'watch'
    Start-Sleep -Seconds 20
    $Cross = Start-Check 'bord0' $PortA 'cross'
    $Deadline = (Get-Date).AddMinutes(12)
    while ((Get-Date) -lt $Deadline -and -not ($Cross.Proc.HasExited -and $Watch.Proc.HasExited)) { Start-Sleep -Seconds 2 }
    foreach ($C in @($Cross, $Watch)) { if (-not $C.Proc.HasExited) { Stop-Process -Id $C.Proc.Id -Force -ErrorAction SilentlyContinue } }
    Start-Sleep -Seconds 3

    $RC = Result $Cross; $RW = Result $Watch
    Write-Host "Crosser (bord0): $RC"
    Write-Host "Watcher (bord1): $RW"
    if ($RC -notmatch 'PASS') { $Failures += 'crosser' }
    if ($RW -notmatch 'PASS') { $Failures += 'watcher' }

    foreach ($S in @($A, $B)) {
        $Match = Count $S.Log 'SVGhostZone built .* MATCH'
        $Mismatch = Count $S.Log 'SVGhostZone .* layout hash .* the owner has'
        $First = Count $S.Log 'SVBorder: first snapshot from'
        $Conflicts = Count $S.Log 'SVWorldConflict'
        $Stats = Select-String -Path $S.Log -Pattern 'SVBorder stats: .*' | Select-Object -Last 1
        Write-Host ("{0}: link {1}, ghost zones matching {2}, mismatched {3}, conflicts {4}; {5}" -f $S.Name, $(if ($First) { 'up' } else { 'DOWN' }), $Match, $Mismatch, $Conflicts,
            $(if ($Stats) { $Stats.Matches[0].Value } else { 'no stats line' }))
        if ($First -lt 1) { $Failures += "$($S.Name) never heard its neighbour" }
        if ($Match -lt 5) { $Failures += "$($S.Name) built $Match matching ghost zones (want 5)" }
        if ($Mismatch -gt 0) { $Failures += "$($S.Name) had $Mismatch ghost layout mismatches" }
        if ($Conflicts -gt 0) { $Failures += "$($S.Name) logged $Conflicts world-store conflicts" }
    }
    $AB = Select-String -Path $A.Log -Pattern 'SVHandoff: bord0\S* passed to Borderland; client sent to .*' | Select-Object -First 1
    $BA = Select-String -Path $B.Log -Pattern 'SVHandoff: bord0\S* passed to Prototype; client sent to .*' | Select-Object -First 1
    Write-Host "Handoff A to B: $(if ($AB) { $AB.Matches[0].Value } else { 'NONE' })"
    Write-Host "Handoff B to A: $(if ($BA) { $BA.Matches[0].Value } else { 'NONE' })"
    if (-not $AB) { $Failures += 'no handoff from A to B' }
    if (-not $BA) { $Failures += 'no handoff from B to A' }
    $Gave = Count $script:Service.Log 'SVWorldLock: gave account/bord0'
    Write-Host "World service passed bord0's lock $Gave time(s)."
    if ($Gave -lt 2) { $Failures += "the service passed bord0's lock $Gave time(s) (want 2)" }
    $Sent = Select-String -Path $A.Log -Pattern 'SVBorderHit sent: .*' | Select-Object -First 1
    $Applied = Select-String -Path $B.Log -Pattern 'SVBorderHit applied: .*' | Select-Object -First 1
    Write-Host "Ghost hit: A $(if ($Sent) { $Sent.Matches[0].Value } else { 'sent NONE' }); B $(if ($Applied) { $Applied.Matches[0].Value } else { 'applied NONE' })"
    if (-not $Sent -or -not $Applied) { $Failures += 'the ghost hit was not sent by A and applied by B' }
}
catch {
    $Failures += "error: $_"
}
finally {
    foreach ($P in $script:Spawned) { if ($P -and -not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}

if ($Failures.Count -eq 0) { Write-Host 'RunBorderTest: PASSED'; exit 0 }
Write-Host "RunBorderTest: FAILED ($($Failures -join '; '))"
exit 1
