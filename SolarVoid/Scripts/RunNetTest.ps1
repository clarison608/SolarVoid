# Network test: one dedicated server and two clients.
# Each client walks in a circle and must see the OTHER client's character move (via the server).
# In the zone world (default) each client must also rebuild all zones with the server's layout hash.
# In the zone world each client must also see people, animals or Echoes replicated and moving (M2), and the
# server's life simulation must report no speed, water or level-change violations and every Echo traced to its origin.
# Pass = both clients log "SVNetCheck RESULT: PASS".
#   Scripts\RunNetTest.ps1              zone world, headless clients (-nullrhi), fastest
#   Scripts\RunNetTest.ps1 -Rendered    visible windows + a screenshot from each client
#   Scripts\RunNetTest.ps1 -Map Dev     the flat Milestone 0 map
#   Scripts\RunNetTest.ps1 -Collapse    both players start in a Town; client 0 has it collapse after a Fade;
#                                       both must die, respawn in a Fresh zone, and see the zone rebuilt
param([switch]$Rendered, [int]$Seconds = 0, [ValidateSet('World', 'Dev')][string]$Map = 'World', [switch]$Collapse)
if ($Seconds -le 0) { $Seconds = if ($Collapse) { 80 } else { 40 } }
. "$PSScriptRoot\Common.ps1"
$MapPath = if ($Map -eq 'World') { $WorldMap } else { $DevMap }
$ZoneCount = 0
$ServerExtra = @()
$ReadyPattern = 'SolarVoid server ready'
if ($Map -eq 'World') {
    $Profiles = Get-Content (Join-Path $ProjectDir 'Data\zone_profiles.json') -Raw | ConvertFrom-Json
    $ZoneCount = ($Profiles.region.rows | ForEach-Object { $_.Count } | Measure-Object -Sum).Sum
    # A fresh region each run, and both players start near the Anchor's centre so they are in sight of each other.
    $SpawnZone = if ($Collapse) { '1,2' } else { '2,2' }
    $ServerExtra = @('-SVZoneFresh', "-SVSpawnZone=$SpawnZone", "-SVZoneSave=$(Join-Path $LogDir 'NetTest_zones.json')", '-SVLifeStatsSeconds=10')
    $ReadyPattern = 'SolarVoid zones ready'
}

$Port = Get-ServerPort
$ServerLog = Join-Path $LogDir 'NetTest_Server.log'
$ServerArgs = @($UProject, $MapPath, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog") + $ServerExtra
Remove-Item $ServerLog -ErrorAction SilentlyContinue
$ServerProc = Start-Process -FilePath $EditorCmd -ArgumentList $ServerArgs -PassThru -WindowStyle Hidden

# Wait for the server to finish loading the map.
$Deadline = (Get-Date).AddMinutes(4)
while (-not ((Test-Path $ServerLog) -and (Select-String -Path $ServerLog -Pattern $ReadyPattern -Quiet))) {
    if ($ServerProc.HasExited) { Write-Error "Server exited early (code $($ServerProc.ExitCode)). See $ServerLog"; exit 1 }
    if ((Get-Date) -gt $Deadline) { Stop-Process -Id $ServerProc.Id -Force; Write-Error "Server did not start. See $ServerLog"; exit 1 }
    Start-Sleep -Seconds 2
}
Write-Host "Server ready on port $Port (pid $($ServerProc.Id))."

$Clients = @()
foreach ($I in 0, 1) {
    $Log = Join-Path $LogDir "NetTest_Client$I.log"
    Remove-Item $Log -ErrorAction SilentlyContinue
    $Common = @($UProject, "127.0.0.1:$Port", '-game', '-SVNetCheck', '-SVNetCheckRemotes=1', "-SVNetCheckSeconds=$Seconds", "-SVNetCheckZones=$ZoneCount", '-nosound', '-unattended', "-abslog=$Log")
    if ($Map -eq 'World') { $Common += @('-SVNetCheckLife=3') }
    if ($Collapse) {
        $Common += @('-SVNetCheckExpectRespawn')
        if ($I -eq 0) { $Common += @('-SVNetCheckCollapseAt=10') }
    }
    if ($Rendered) {
        $ClientArgs = $Common + @('-windowed', '-ResX=960', '-ResY=540', "-WinX=$(20 + 980 * $I)", '-WinY=60', '-SVNetCheckShot')
        $Exe = $Editor
    } else {
        $ClientArgs = $Common + @('-nullrhi')
        $Exe = $EditorCmd
    }
    $Clients += [pscustomobject]@{ Index = $I; Log = $Log; Proc = (Start-Process -FilePath $Exe -ArgumentList $ClientArgs -PassThru -WindowStyle $(if ($Rendered) { 'Normal' } else { 'Hidden' })) }
}

# Wait for both clients to finish (they quit themselves after the check).
$Deadline = (Get-Date).AddMinutes(6)
while (@($Clients | Where-Object { -not $_.Proc.HasExited }).Count -gt 0) {
    if ((Get-Date) -gt $Deadline) { Write-Warning "Clients timed out."; break }
    Start-Sleep -Seconds 2
}

$AllPassed = $true
foreach ($C in $Clients) {
    if (-not $C.Proc.HasExited) { Stop-Process -Id $C.Proc.Id -Force }
    $Result = if (Test-Path $C.Log) { Select-String -Path $C.Log -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Line = if ($Result) { $Result.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host ("Client {0}: {1}" -f $C.Index, $Line)
    if ($Line -notmatch 'RESULT: PASS') { $AllPassed = $false }
}

$Joined = @(Select-String -Path $ServerLog -Pattern 'Player joined' -ErrorAction SilentlyContinue).Count
Write-Host "Server saw $Joined player join(s)."
if ($Map -eq 'World') {
    $Built = @(Select-String -Path $ServerLog -Pattern 'SVZone built' -ErrorAction SilentlyContinue).Count
    $Spawned = Select-String -Path $ServerLog -Pattern 'Spawned .* in zone' -ErrorAction SilentlyContinue | ForEach-Object { $_.Line -replace '^.*Spawned', 'Spawned' }
    Write-Host "Server built $Built zone(s)."
    $Spawned | ForEach-Object { Write-Host "  $_" }
    if ($Collapse) {
        $Deaths = @(Select-String -Path $ServerLog -Pattern 'SVCollapseDeath' -ErrorAction SilentlyContinue)
        $Collapsed = @(Select-String -Path $ServerLog -Pattern 'SVZone \(1, 2\) collapsed' -ErrorAction SilentlyContinue).Count
        $Rebuilt = @(Select-String -Path $ServerLog -Pattern 'SVZone built \(1, 2\) town gen 2' -ErrorAction SilentlyContinue).Count
        $Deaths | ForEach-Object { Write-Host ("  " + ($_.Line -replace '^.*SVCollapseDeath', 'SVCollapseDeath')) }
        Write-Host "Zone (1,2): collapsed $Collapsed time(s), rebuilt as generation 2: $Rebuilt; collapse deaths: $($Deaths.Count)"
        # After the collapse each player must come back in another zone at once (not wait out the Void in the same one).
        $Respawns = @($Spawned | Select-Object -Skip 2)
        $Elsewhere = @($Respawns | Where-Object { $_ -notmatch 'in zone \(1, 2\)' }).Count
        Write-Host "Respawns outside the collapsed zone: $Elsewhere of $($Respawns.Count)"
        if ($Deaths.Count -lt 2 -or $Collapsed -lt 1 -or $Rebuilt -lt 1 -or $Elsewhere -lt 2) { $AllPassed = $false }
    }
    # Life simulation (M2): the last SVLife line from the server.
    $Life = Select-String -Path $ServerLog -Pattern 'SVLife people=.*' -ErrorAction SilentlyContinue | Select-Object -Last 1
    if ($Life) {
        $L = $Life.Matches[0].Value
        Write-Host "Server $L"
        $Field = { param($Name) if ($L -match "\b$Name=(\S+)") { $Matches[1] } else { '?' } }
        $Bad = @()
        foreach ($Name in 'level_violations', 'speed_violations', 'actor_speed_violations', 'water_violations') {
            if ((& $Field $Name) -ne '0') { $Bad += "$Name=$(& $Field $Name)" }
        }
        if ((& $Field 'origins') -ne 'ok') { $Bad += "origins=$(& $Field 'origins')" }
        if ([int](& $Field 'promotions') -lt 1) { $Bad += 'no record ever became an actor' }
        if ($Bad.Count -gt 0) { Write-Host "Life simulation problems: $($Bad -join ', ')"; $AllPassed = $false }
    } else {
        Write-Host 'Server never logged an SVLife line.'
        $AllPassed = $false
    }
    foreach ($C in $Clients) {
        $Match = @(Select-String -Path $C.Log -Pattern 'SVZone client built.* MATCH \(' -CaseSensitive -ErrorAction SilentlyContinue).Count
        $Mismatch = @(Select-String -Path $C.Log -Pattern 'SVZone client built.* MISMATCH \(' -CaseSensitive -ErrorAction SilentlyContinue).Count
        Write-Host ("Client {0}: {1} zone(s) rebuilt with matching hash, {2} mismatched" -f $C.Index, $Match, $Mismatch)
        if ($Mismatch -gt 0) { $AllPassed = $false }
    }
}
if (-not $ServerProc.HasExited) { Stop-Process -Id $ServerProc.Id -Force }

if ($Rendered) {
    $Shots = Get-ChildItem (Join-Path $ProjectDir 'Saved\Screenshots') -Recurse -Filter 'SVNetCheck_*.png' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 2
    foreach ($S in $Shots) { Write-Host "Screenshot: $($S.FullName)" }
}

if ($AllPassed -and $Joined -ge 2) { Write-Host 'NET TEST PASSED'; exit 0 }
Write-Host 'NET TEST FAILED'; exit 1
