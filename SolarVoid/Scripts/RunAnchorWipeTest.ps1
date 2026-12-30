# M5 Anchor wipe test (GAME_SPEC M5): Echoes can wipe out an Anchor, banked items survive it, and chest contents end up on
# the ground.
#   Server + two clients (SVNetCheckAnchorWipe.cpp). A (netc0) claims a plot; a closed ring of chests with a Bank in it is built
#   around B (netc1); A fills the chests, banks Catalyst at that Bank through ordinary requests, B is killed inside the ring (its
#   body is food), A turns people in the next zone into Echoes, fires a rifle by the ring and leaves. Hungry Echoes come for the
#   noise and the body, cannot reach it, and break the furniture.
# Runs on a copy of Data/ where Anchor structures take full damage instead of building.json anchor_damage_multiplier (10%), so the
# wipe takes minutes rather than an hour; everything else is the shipped data.
# Passes when: both clients pass; the server log shows chests broken by Echoes ("echo", no player), each with its contents left
# on the ground (SVChestDropped ... destroyed, then SVLoose piles), and A's banked Catalyst is the same before and after
# (server snapshots wipe_before / wipe_after).
#   Scripts\RunAnchorWipeTest.ps1
param([switch]$KeepLogs)
. "$PSScriptRoot\Common.ps1"

$TestData = Join-Path $ProjectDir 'Saved\WipeData'
Remove-Item $TestData -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item (Join-Path $ProjectDir 'Data') $TestData -Recurse
$BuildingPath = Join-Path $TestData 'building.json'
$BuildingJson = Get-Content $BuildingPath -Raw | ConvertFrom-Json
$BuildingJson.anchor_damage_multiplier = 1.0
$BuildingJson | ConvertTo-Json -Depth 20 | Set-Content -Path $BuildingPath -Encoding utf8
$DataArg = "-SVDataDir=`"$TestData`""

$AccountsDir = Join-Path $LogDir 'Wipe_Accounts'
$ZoneSave = Join-Path $LogDir 'Wipe_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Wipe_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'Wipe_Server.log'

try {
    Remove-Item $ServerLog -ErrorAction SilentlyContinue
    $ServerArgs = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog", $DataArg,
        "-SVAccountsDir=`"$AccountsDir`"", "-SVZoneSave=`"$ZoneSave`"", '-SVZoneFresh', '-SVSpawnZone=2,2', '-SVLifeStatsSeconds=30', '-LogCmds="LogSolarVoidBuild Log"')
    $Server = Start-Process -FilePath $EditorCmd -ArgumentList $ServerArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Server
    $Deadline = (Get-Date).AddMinutes(4)
    while (-not ((Test-Path $ServerLog) -and (Select-String -Path $ServerLog -Pattern 'SolarVoid zones ready' -Quiet))) {
        if ($Server.HasExited) { throw "Server exited early (code $($Server.ExitCode)). See $ServerLog" }
        if ((Get-Date) -gt $Deadline) { throw "Server did not start. See $ServerLog" }
        Start-Sleep -Seconds 2
    }
    Write-Host "Server ready (pid $($Server.Id))."

    $Clients = foreach ($I in 0, 1) {
        $Role = if ($I -eq 0) { 'A' } else { 'B' }
        $Log = Join-Path $LogDir "Wipe_Client$I.log"
        Remove-Item $Log -ErrorAction SilentlyContinue
        $ClientArgs = @($UProject, "127.0.0.1:$($Port)?SVAccount=netc$I", '-game', '-nullrhi', '-nosound', '-unattended', "-abslog=$Log", $DataArg,
            '-SVNetCheck', '-SVNetCheckRemotes=0', "-SVNetCheckAnchorWipe=$Role", '-SVNetCheckTimeout=900')
        $P = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
        $script:Spawned += $P
        [pscustomobject]@{ Index = $I; Log = $Log; Proc = $P }
    }
    $Deadline = (Get-Date).AddMinutes(16)
    while (@($Clients | Where-Object { -not $_.Proc.HasExited }).Count -gt 0 -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    foreach ($C in $Clients) {
        if (-not $C.Proc.HasExited) { Stop-Process -Id $C.Proc.Id -Force }
        $R = if (Test-Path $C.Log) { Select-String -Path $C.Log -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
        $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
        Write-Host "Client $($C.Index): $Text"
        if ($Text -notmatch 'PASS') { $Failures += "client $($C.Index)" }
    }

    # ---- Echoes broke the furniture; chest contents are on the ground ----
    $ByEcho = @(Select-String -Path $ServerLog -Pattern 'SVBuildBroken: #(\d+) (\w+) in \(2, 2\) broken by echo')
    $Chests = @($ByEcho | Where-Object { $_.Matches[0].Groups[2].Value -eq 'chest' })
    $Banks = @($ByEcho | Where-Object { $_.Matches[0].Groups[2].Value -eq 'bank' })
    $Dropped = @(Select-String -Path $ServerLog -Pattern 'SVChestDropped: chest #(\d+) in \(2, 2\) \(destroyed\) left (\d+) stack')
    $Loose = @(Select-String -Path $ServerLog -Pattern 'SVLoose: \d+ stack\(s\) dropped')
    Write-Host "Echoes broke $($Chests.Count) chest(s) and $($Banks.Count) Bank(s) in the Anchor; $($Dropped.Count) chest(s) left their contents on the ground ($($Loose.Count) loose pile event(s))"
    $Hits = Select-String -Path $ServerLog -Pattern 'echo_hits=(\d+)' | Select-Object -Last 1
    if ($Chests.Count -lt 1) { $Failures += 'no chest was broken by Echoes' }
    $BrokenIds = @($Chests | ForEach-Object { $_.Matches[0].Groups[1].Value })
    $DroppedIds = @($Dropped | ForEach-Object { $_.Matches[0].Groups[1].Value })
    $NotDropped = @($BrokenIds | Where-Object { $DroppedIds -notcontains $_ })
    if ($NotDropped.Count -gt 0) { $Failures += "chest(s) $($NotDropped -join ', ') broke without leaving their contents" }
    if ($Loose.Count -lt 1) { $Failures += 'no loose pile was dropped' }

    # ---- Banked items survive ----
    function Get-Bank([string]$Tag) {
        $L = Select-String -Path $ServerLog -Pattern "SVSnap: $Tag char netc0/\S+ .*bank=\[(.*)\]" | Select-Object -Last 1
        if ($L) { $L.Matches[0].Groups[1].Value } else { $null }
    }
    $Before = Get-Bank 'wipe_before'
    $After = Get-Bank 'wipe_after'
    Write-Host "A's bank before the wipe: [$Before]; after: [$After]"
    if ($null -eq $Before -or $null -eq $After) { $Failures += 'missing bank snapshot' }
    elseif ($Before -ne $After -or $Before -notmatch 'catalyst') { $Failures += "A's bank changed or holds no Catalyst: [$Before] -> [$After]" }
} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'ANCHOR WIPE TEST PASSED'; exit 0 }
Write-Host "ANCHOR WIPE TEST FAILED: $($Failures -join '; ')"; exit 1
