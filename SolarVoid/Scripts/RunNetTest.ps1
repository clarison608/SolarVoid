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
#   Scripts\RunNetTest.ps1 -Loop        M3: client 0 plays the core loop (kills with knife, rifle and running heavy melee, takes
#                                       the Catalyst, banks it), then 0 remaining / final death / granted character; client 1
#                                       logs out in a zone that then resets, logs in again and must die at login (GAME_SPEC 3.4)
#   Scripts\RunNetTest.ps1 -Pvp         M4: three clients in the Anchor follow GAME_SPEC 10.1 with real knife swings: A hits B
#                                       (no damage, flag), A cannot force the fight, B answers (no damage, PvP on), later hits
#                                       kill A, the death ends the flags, a third player C is never hurt or in a fight, and
#                                       C's own flag on B ends by time. The server log must show the same order.
#   Scripts\RunNetTest.ps1 -Cheat       M4: one cheating client sends malformed requests straight to the server (bank from afar,
#                                       items it does not carry, spoofed aim, fake invites, request floods, a 3x clock speed hack,
#                                       a local teleport, replayed bank transfers). Every one must be refused and change nothing.
#   Scripts\RunNetTest.ps1 -Players 8 -Lag 100 -Minutes 120
#                                       M4: 8 bot players (SVNetCheckBot.cpp) play for 120 minutes with 100 ms round trip
#                                       (-PktLag=50 each way); every bot must stay connected and playing to the end, and a 9th
#                                       player must be refused.
#   -ServerTrace                        M7: record the server's CPU timers to NetTest_Server.utrace for Unreal Insights. Server memory and CPU go to NetTest_Players.csv every minute.
# Every run uses fresh accounts (?SVAccount=netc0 / netc1) in Saved\Logs\Scripts\NetTest_Accounts.
param([switch]$Rendered, [int]$Seconds = 0, [ValidateSet('World', 'Dev')][string]$Map = 'World', [switch]$Collapse, [switch]$Loop, [switch]$Pvp, [switch]$Cheat, [int]$Players = 0, [int]$Lag = 0, [double]$Minutes = 0, [switch]$ServerTrace)
$Bots = $Players -gt 0
if ($Bots -and $Minutes -le 0) { $Minutes = 5 }
if ($Bots) { $Seconds = [int]($Minutes * 60) }
$LagArgs = if ($Lag -gt 0) { @("-PktLag=$([int]($Lag / 2))") } else { @() }
if ($Seconds -le 0) { $Seconds = if ($Collapse) { 80 } else { 40 } }
. "$PSScriptRoot\Common.ps1"
# A long run must not be frozen by Windows sleep (the second 2-hour soak lost 25 minutes to it). This only holds while this
# PowerShell process runs; the power settings are not changed. ES_CONTINUOUS | ES_SYSTEM_REQUIRED.
Add-Type -Namespace SolarVoid -Name Power -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint esFlags);' -ErrorAction SilentlyContinue
[void][SolarVoid.Power]::SetThreadExecutionState([uint32]"0x80000001")
$MapPath = if ($Map -eq 'World') { $WorldMap } else { $DevMap }
$ZoneCount = 0
$ServerExtra = @()
$ReadyPattern = 'SolarVoid server ready'
if ($Map -eq 'World') {
    $Profiles = Get-Content (Join-Path $ProjectDir 'Data\zone_profiles.json') -Raw | ConvertFrom-Json
    $ZoneCount = ($Profiles.region.rows | ForEach-Object { $_.Count } | Measure-Object -Sum).Sum
    # A fresh region each run, and both players start near the Anchor's centre so they are in sight of each other.
    # The core loop starts in a Town (people to turn into Echoes).
    $SpawnZone = if ($Collapse -or $Loop) { '1,2' } else { '2,2' }
    $ServerExtra = @('-SVZoneFresh', "-SVSpawnZone=$SpawnZone", "-SVZoneSave=$(Join-Path $LogDir 'NetTest_zones.json')", '-SVLifeStatsSeconds=10')
    $ReadyPattern = 'SolarVoid zones ready'
}

$Port = Get-ServerPort
$ServerLog = Join-Path $LogDir 'NetTest_Server.log'
$AccountsDir = Join-Path $LogDir 'NetTest_Accounts'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
$ServerArgs = @($UProject, $MapPath, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog", "-SVAccountsDir=$AccountsDir") + $ServerExtra + $LagArgs
# M7: -ServerTrace records the server's CPU timers to Saved/Logs/Scripts/NetTest_Server.utrace (Unreal Insights).
# The engine will not overwrite an existing trace file (it then records nothing), so remove the last one first.
if ($ServerTrace) { Remove-Item (Join-Path $LogDir 'NetTest_Server.utrace') -ErrorAction SilentlyContinue; $ServerArgs += @('-trace=cpu,frame', "-tracefile=$(Join-Path $LogDir 'NetTest_Server.utrace')", '-statnamedevents') }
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

function Start-Client([int]$I, [string[]]$Extra, [string]$LogName) {
    $Log = Join-Path $LogDir $LogName
    Remove-Item $Log -ErrorAction SilentlyContinue
    $Remotes = if ($Loop -or $Pvp -or $Cheat -or $Bots) { 0 } else { 1 }
    $Common = @($UProject, "127.0.0.1:$($Port)?SVAccount=netc$I", '-game', '-SVNetCheck', "-SVNetCheckRemotes=$Remotes", "-SVNetCheckSeconds=$Seconds", "-SVNetCheckZones=$ZoneCount", '-nosound', '-unattended', "-abslog=$Log") + $Extra
    if ($Map -eq 'World' -and -not $Loop -and -not $Pvp -and -not $Cheat -and -not $Bots) { $Common += @('-SVNetCheckLife=3') }
    $Common += $LagArgs
    if ($Rendered) {
        $ClientArgs = $Common + @('-windowed', '-ResX=960', '-ResY=540', "-WinX=$(20 + 980 * $I)", '-WinY=60', '-SVNetCheckShot')
        $Exe = $Editor
    } else {
        $ClientArgs = $Common + @('-nullrhi')
        $Exe = $EditorCmd
    }
    return [pscustomobject]@{ Index = $I; Log = $Log; Proc = (Start-Process -FilePath $Exe -ArgumentList $ClientArgs -PassThru -WindowStyle $(if ($Rendered) { 'Normal' } else { 'Hidden' })) }
}

$Clients = @()
$ClientIndexes = if ($Pvp) { 0, 1, 2 } elseif ($Cheat) { @(0) } elseif ($Bots) { 0..($Players - 1) } else { 0, 1 }
foreach ($I in $ClientIndexes) {
    $Extra = @()
    if ($Cheat) { $Extra += @('-SVNetCheckCheat', '-SVNetCheckTimeout=240') }
    if ($Bots) { $Extra += @("-SVNetCheckBot=$I", "-SVNetCheckTimeout=$([int]($Minutes * 60 + 600))") }
    if ($Pvp) { $Extra += @("-SVNetCheckPvp=$(@('A', 'B', 'C')[$I])", '-SVNetCheckTimeout=300') }
    if ($Collapse) {
        $Extra += @('-SVNetCheckExpectRespawn')
        if ($I -eq 0) { $Extra += @('-SVNetCheckCollapseAt=10') }
    }
    if ($Loop) { $Extra += if ($I -eq 0) { @('-SVNetCheckLoop', '-SVNetCheckTimeout=420') } else { @('-SVNetCheckLogoutReset', '-SVNetCheckTimeout=120') } }
    $Clients += Start-Client $I $Extra "NetTest_Client$I.log"
}

if ($Loop) {
    # Client 1 leaves zone (3, 2) before it collapses; once it has collapsed, the same account logs in again.
    $Deadline = (Get-Date).AddMinutes(4)
    while (-not $Clients[1].Proc.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 1 }
    while (-not (Select-String -Path $ServerLog -Pattern 'SVZone \(3, 2\) collapsed' -Quiet) -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 1 }
    Write-Host 'Zone (3, 2) collapsed after client 1 logged out; logging in again.'
    $Clients += Start-Client 1 @('-SVNetCheckExpectLoginDeath', '-SVNetCheckTimeout=180') 'NetTest_Client1_Relogin.log'
}

$Extra9 = $null
# The "server full" check needs the server full: only with as many bots as server.json max_players.
$MaxPlayers = (Get-Content (Join-Path $ProjectDir 'Data\server.json') -Raw | ConvertFrom-Json).max_players
$CheckFull = $Bots -and $Players -ge $MaxPlayers
if ($CheckFull) {
    # Once every bot is in, a 9th player must be turned away.
    $Deadline = (Get-Date).AddMinutes(5)
    while (@(Select-String -Path $ServerLog -Pattern 'Player joined' -ErrorAction SilentlyContinue).Count -lt $Players -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    $Extra9 = Start-Client $Players @('-SVNetCheckTimeout=60') "NetTest_Client$($Players)_Refused.log"
    Write-Host "All $Players bots joined; a 9th player tries to join."
}

# Wait for the clients to finish (they quit themselves after the check). Bots: sample the server every minute.
$Csv = Join-Path $LogDir 'NetTest_Players.csv'
if ($Bots) { 'minute,server_mb,server_cpu_s,clients_running,server_commit_mb,client_commit_mb_max,client_commit_mb_total' | Set-Content $Csv }
$Started = Get-Date
$NextSample = $Started
$Deadline = (Get-Date).AddMinutes($(if ($Bots) { $Minutes + 12 } elseif ($Loop -or $Pvp -or $Cheat) { 9 } else { 6 }))
while (@($Clients | Where-Object { -not $_.Proc.HasExited }).Count -gt 0) {
    if ((Get-Date) -gt $Deadline) { Write-Warning "Clients timed out."; break }
    if ($Bots -and (Get-Date) -ge $NextSample) {
        $NextSample = $NextSample.AddMinutes(1)
        $ServerProc.Refresh()
        $Running = @($Clients | Where-Object { -not $_.Proc.HasExited }).Count
        # M7: committed memory too (this PC's page file is small: committed memory, not RAM, is what runs out).
        $Commits = @($Clients | Where-Object { -not $_.Proc.HasExited } | ForEach-Object { $_.Proc.Refresh(); $_.Proc.PrivateMemorySize64 / 1MB })
        '{0},{1},{2},{3},{4},{5},{6}' -f [int]((Get-Date) - $Started).TotalMinutes, [int]($ServerProc.WorkingSet64 / 1MB), [int]$ServerProc.TotalProcessorTime.TotalSeconds, $Running,
            [int]($ServerProc.PrivateMemorySize64 / 1MB), [int](($Commits | Measure-Object -Maximum).Maximum), [int](($Commits | Measure-Object -Sum).Sum) | Add-Content $Csv
        if ($ServerProc.HasExited) { Write-Warning 'The server exited during the run.'; break }
    }
    Start-Sleep -Seconds 2
}
if ($Extra9 -and -not $Extra9.Proc.HasExited) { Stop-Process -Id $Extra9.Proc.Id -Force }

$AllPassed = $true
foreach ($C in $Clients) {
    if (-not $C.Proc.HasExited) { Stop-Process -Id $C.Proc.Id -Force }
    $Result = if (Test-Path $C.Log) { Select-String -Path $C.Log -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Line = if ($Result) { $Result.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host ("Client {0} ({1}): {2}" -f $C.Index, (Split-Path $C.Log -Leaf), $Line)
    if ($Line -notmatch 'RESULT: PASS') { $AllPassed = $false }
}

$Joined = @(Select-String -Path $ServerLog -Pattern 'Player joined' -ErrorAction SilentlyContinue).Count
Write-Host "Server saw $Joined player join(s)."
if ($Map -eq 'World') {
    $Built = @(Select-String -Path $ServerLog -Pattern 'SVZone built' -ErrorAction SilentlyContinue).Count
    $Spawned = Select-String -Path $ServerLog -Pattern 'SVSpawn: .* in zone' -ErrorAction SilentlyContinue | ForEach-Object { $_.Line -replace '^.*SVSpawn', 'SVSpawn' }
    Write-Host "Server built $Built zone(s)."
    $Spawned | ForEach-Object { Write-Host "  $_" }
    if ($Collapse) {
        $Deaths = @(Select-String -Path $ServerLog -Pattern 'SVCollapseDeath' -ErrorAction SilentlyContinue)
        $Collapsed = @(Select-String -Path $ServerLog -Pattern 'SVZone \(1, 2\) collapsed' -ErrorAction SilentlyContinue).Count
        $Rebuilt = @(Select-String -Path $ServerLog -Pattern 'SVZone built \(1, 2\) town gen 2' -ErrorAction SilentlyContinue).Count
        $Deaths | ForEach-Object { Write-Host ("  " + ($_.Line -replace '^.*SVCollapseDeath', 'SVCollapseDeath')) }
        Write-Host "Zone (1,2): collapsed $Collapsed time(s), rebuilt as generation 2: $Rebuilt; collapse deaths: $($Deaths.Count)"
        # After the collapse each player must come back in another zone at once (not wait out the Void in the same one).
        $Respawns = @($Spawned | Where-Object { $_ -match ' respawned ' })
        $Elsewhere = @($Respawns | Where-Object { $_ -notmatch 'in zone \(1, 2\)' }).Count
        Write-Host "Respawns outside the collapsed zone: $Elsewhere of $($Respawns.Count)"
        if ($Deaths.Count -lt 2 -or $Collapsed -lt 1 -or $Rebuilt -lt 1 -or $Elsewhere -lt 2) { $AllPassed = $false }
    }
    # M3: respawns only in Fresh zones, never Catalyst in loot, loot boxes rolled. M5: no ready-made Bank (owner ruling);
    # the runs that bank build one (sv.Admin.Place ... bank), and must show it built.
    $RespawnBad = @(Select-String -Path $ServerLog -Pattern 'SVRespawnViolation' -ErrorAction SilentlyContinue).Count
    $LootBad = @(Select-String -Path $ServerLog -Pattern 'SVLootViolation' -ErrorAction SilentlyContinue).Count
    $Banks = @(Select-String -Path $ServerLog -Pattern 'SVBank: built' -ErrorAction SilentlyContinue).Count
    $AutoBanks = @(Select-String -Path $ServerLog -Pattern 'SVBank: Bank placed' -ErrorAction SilentlyContinue).Count
    $NeedBank = $Loop -or $Cheat -or $Bots
    $LootZones = @(Select-String -Path $ServerLog -Pattern 'SVLoot: zone .* rolled' -ErrorAction SilentlyContinue).Count
    $Deaths = @(Select-String -Path $ServerLog -Pattern 'SVDeath: ' -ErrorAction SilentlyContinue) | ForEach-Object { $_.Line -replace '^.*SVDeath', 'SVDeath' }
    Write-Host "M3: loot rolled in $LootZones zone(s); bank(s) built: $Banks; ready-made banks: $AutoBanks; respawn violations: $RespawnBad; Catalyst-in-loot violations: $LootBad"
    $Deaths | ForEach-Object { Write-Host "  $_" }
    if ($RespawnBad -gt 0 -or $LootBad -gt 0 -or ($NeedBank -and $Banks -lt 1) -or $AutoBanks -gt 0 -or $LootZones -lt 1) { $AllPassed = $false }
    if ($Loop) {
        $LoginDeath = @(Select-String -Path $ServerLog -Pattern 'SVDeath: netc1.* login death' -ErrorAction SilentlyContinue).Count
        $Final = @(Select-String -Path $ServerLog -Pattern 'SVDeath: netc0.*FINAL' -ErrorAction SilentlyContinue).Count
        $Banked = Select-String -Path $ServerLog -Pattern 'SVBank: netc0/\S+ deposit catalyst moved [1-9].*' -ErrorAction SilentlyContinue | Select-Object -Last 1
        Write-Host "Loop: login death for netc1: $LoginDeath; final death for netc0: $Final; $(if ($Banked) { $Banked.Matches[0].Value } else { 'no bank deposit' })"
        if ($LoginDeath -lt 1 -or $Final -lt 1 -or -not $Banked) { $AllPassed = $false }
    }
    if ($Pvp) {
        # The server's own record of every player-on-player hit, in order (GAME_SPEC 10.1).
        $Hits = @(Select-String -Path $ServerLog -Pattern 'SVPvpHit: (\S+) -> (\S+) (\w+) anchor=(\d)' -ErrorAction SilentlyContinue | ForEach-Object {
            [pscustomobject]@{ From = $_.Matches[0].Groups[1].Value.Split('/')[0]; To = $_.Matches[0].Groups[2].Value.Split('/')[0]; Outcome = $_.Matches[0].Groups[3].Value; Anchor = $_.Matches[0].Groups[4].Value } })
        $Problems = @()
        $FirstAB = $Hits | Where-Object { $_.From -eq 'netc0' -and $_.To -eq 'netc1' } | Select-Object -First 1
        if (-not $FirstAB -or $FirstAB.Outcome -ne 'flagged' -or $FirstAB.Anchor -ne '1') { $Problems += "A's first hit on B was not a no-damage flag in the Anchor ($($FirstAB.Outcome))" }
        $Start = [array]::FindIndex([object[]]$Hits, [Predicate[object]]{ param($h) $h.Outcome -eq 'combat_started' })
        if ($Start -lt 0) { $Problems += 'no fight ever started' }
        else {
            $Starter = $Hits[$Start]
            if ($Starter.From -ne 'netc1' -or $Starter.To -ne 'netc0') { $Problems += "the fight was started by $($Starter.From) on $($Starter.To), not by B answering A" }
            $Before = @($Hits[0..([Math]::Max(0, $Start - 1))] | Where-Object { $_.Outcome -eq 'damage' -and $Start -gt 0 })
            if ($Before.Count -gt 0) { $Problems += "$($Before.Count) damaging hit(s) before the fight started" }
            $ForceTries = @($Hits[0..$Start] | Where-Object { $_.From -eq 'netc0' -and $_.To -eq 'netc1' }).Count
            if ($ForceTries -lt 2) { $Problems += "A tried to force the fight only $ForceTries time(s)" }
            $Later = @($Hits | Select-Object -Skip ($Start + 1) | Where-Object { $_.From -eq 'netc1' -and $_.To -eq 'netc0' -and $_.Outcome -eq 'damage' }).Count
            if ($Later -lt 1) { $Problems += 'no later hit by B on A did damage' }
        }
        $ThirdHurt = @($Hits | Where-Object { ($_.From -eq 'netc2' -or $_.To -eq 'netc2') -and $_.Outcome -in 'damage', 'combat_started' }).Count
        if ($ThirdHurt -gt 0) { $Problems += "the third player C took part in $ThirdHurt damaging hit(s)" }
        $AC = @($Hits | Where-Object { $_.From -eq 'netc0' -and $_.To -eq 'netc2' -and $_.Outcome -eq 'flagged' }).Count
        if ($AC -lt 1) { $Problems += 'A never hit C' }
        $KillA = Select-String -Path $ServerLog -Pattern 'SVDeath: netc0/.*Killed by netc1' -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $KillA) { $Problems += 'A was not killed by B' }
        $DeathEnds = Select-String -Path $ServerLog -Pattern 'SVPvp: netc0/\S+ died; \d+ flag\(s\) ended' -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $DeathEnds) { $Problems += 'A''s death did not end the flags' }
        $TimeEnds = Select-String -Path $ServerLog -Pattern 'SVPvp: flag netc2/\S+ -> netc1/\S+ ended \(time\)' -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $TimeEnds) { $Problems += 'C''s flag on B did not end by time' }
        $SelfDefence = Select-String -Path $ServerLog -Pattern 'SVPlayerKill: netc1/\S+ killed netc0/\S+: killed a player in self-defence' -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $SelfDefence) { $Problems += 'B''s kill of A (who shot first) was not counted as self-defence' }
        $Counts = $Hits | Group-Object Outcome | ForEach-Object { "$($_.Name)=$($_.Count)" }
        Write-Host "PvP: $($Hits.Count) player hit(s): $($Counts -join ', ')"
        if ($Problems.Count -gt 0) { Write-Host "PvP problems: $($Problems -join '; ')"; $AllPassed = $false } else { Write-Host 'PvP order matches GAME_SPEC 10.1' }
    }
    if ($CheckFull) {
        $Full = Select-String -Path $ServerLog -Pattern 'Refused .*: Server full.*' -ErrorAction SilentlyContinue | Select-Object -First 1
        Write-Host "9th player: $(if ($Full) { $Full.Matches[0].Value } else { 'NOT refused' })"
        if (-not $Full) { $AllPassed = $false }
    }
    if ($Bots) {
        $Honest = @(Select-String -Path $ServerLog -Pattern 'SVRequestRefused: (\S+) (.*)$' -ErrorAction SilentlyContinue | ForEach-Object { $_.Matches[0].Groups[2].Value -replace '\d+(\.\d+)?', '#' })
        $MoveRefused = @(Select-String -Path $ServerLog -Pattern 'SVMoveRefused' -ErrorAction SilentlyContinue).Count
        Write-Host "Refused requests from the honest bots: $($Honest.Count); movement-clock detections: $MoveRefused"
        $Honest | Group-Object | Sort-Object Count -Descending | ForEach-Object { Write-Host ("  {0,5} x {1}" -f $_.Count, $_.Name) }
        $Deaths = @(Select-String -Path $ServerLog -Pattern 'SVDeath: ' -ErrorAction SilentlyContinue).Count
        $Left = @(Select-String -Path $ServerLog -Pattern 'Player left|SVLogout' -ErrorAction SilentlyContinue).Count
        $Hits = @(Select-String -Path $ServerLog -Pattern 'SVPvpHit: ' -ErrorAction SilentlyContinue).Count
        $Groups = @(Select-String -Path $ServerLog -Pattern 'SVGroup: .*: ok' -ErrorAction SilentlyContinue).Count
        $Markers = @(Select-String -Path $ServerLog -Pattern 'SVMarker' -ErrorAction SilentlyContinue).Count
        $Banked = @(Select-String -Path $ServerLog -Pattern 'SVBank: .* deposit catalyst moved [1-9]' -ErrorAction SilentlyContinue).Count
        $Collapses = @(Select-String -Path $ServerLog -Pattern 'SVZone \(\d+, \d+\) collapsed' -ErrorAction SilentlyContinue).Count
        Write-Host "Server: $Deaths death(s), $Collapses zone collapse(s), $Hits player hit(s), $Groups group action(s), $Markers marker line(s), $Banked Catalyst deposit(s), $Left leave line(s)"
        # Every death must be followed by a respawn within a minute (the bots press Space at once).
        $DeadSince = @{}; $LongestDead = 0.0; $LongestWho = ''
        foreach ($M in (Select-String -Path $ServerLog -Pattern '^\[(\d{4})\.(\d\d)\.(\d\d)-(\d\d)\.(\d\d)\.(\d\d):(\d{3})\].*(SVDeath|SVSpawn): (\S+) .*?(died|collapse death|respawned)' -ErrorAction SilentlyContinue)) {
            $G = $M.Matches[0].Groups
            $At = [datetime]::new([int]$G[1].Value, [int]$G[2].Value, [int]$G[3].Value, [int]$G[4].Value, [int]$G[5].Value, [int]$G[6].Value, [int]$G[7].Value)
            if ($G[10].Value -eq 'respawned') {
                if ($DeadSince.ContainsKey($G[9].Value)) { $S = ($At - $DeadSince[$G[9].Value]).TotalSeconds; if ($S -gt $LongestDead) { $LongestDead = $S; $LongestWho = $G[9].Value }; $DeadSince.Remove($G[9].Value) }
            } else { $DeadSince[$G[9].Value] = $At }
        }
        Write-Host ("Longest time dead before respawning: {0:N0} s ({1}); still dead at the end: {2}" -f $LongestDead, $LongestWho, $DeadSince.Count)
        if ($LongestDead -gt 60) { Write-Host 'A bot stayed dead for more than 60 s'; $AllPassed = $false }
        $Rows = @(Import-Csv $Csv)
        if ($Rows.Count -gt 0 -and $Rows[0].PSObject.Properties['client_commit_mb_max']) { Write-Host ("Committed memory: server max {0} MB; one client max {1} MB; all clients max {2} MB" -f ($Rows | ForEach-Object { [int]$_.server_commit_mb } | Measure-Object -Maximum).Maximum, ($Rows | ForEach-Object { [int]$_.client_commit_mb_max } | Measure-Object -Maximum).Maximum, ($Rows | ForEach-Object { [int]$_.client_commit_mb_total } | Measure-Object -Maximum).Maximum) }
        if ($Rows.Count -gt 0) { Write-Host "Server memory: first $($Rows[0].server_mb) MB, max $(($Rows | ForEach-Object { [double]$_.server_mb } | Measure-Object -Maximum).Maximum) MB, last $($Rows[-1].server_mb) MB over $($Rows.Count) sample(s); CPU $($Rows[-1].server_cpu_s) s" }
        $Clients | ForEach-Object { Select-String -Path $_.Log -Pattern 'SVBot: .*' -ErrorAction SilentlyContinue | Select-Object -Last 1 } | ForEach-Object { Write-Host "  $($_.Matches[0].Value)" }
        # M7 load (GAME_SPEC 11.5): the server's minute lines once every bot has joined (the first minute is left out).
        $Load = @(Select-String -Path $ServerLog -Pattern 'SVLoad \(minute\) players=(\d+) tick_hz=([\d.]+) frame_ms_avg=([\d.]+) game_ms_avg=([\d.]+) game_ms_p99=([\d.]+) game_ms_max=([\d.]+) out_kbps_avg=([\d.]+) out_kbps_max=([\d.]+) in_kbps_avg=([\d.]+) net_actors=(\d+) mem_mb=(\d+)' |
            ForEach-Object { ,$_.Matches[0].Groups } | Where-Object { [int]$_[1].Value -ge $Players } | Select-Object -Skip 1)
        if ($Load.Count -gt 0) {
            $Avg = { param($I) ($Load | ForEach-Object { [double]$_[$I].Value } | Measure-Object -Average).Average }
            $Max = { param($I) ($Load | ForEach-Object { [double]$_[$I].Value } | Measure-Object -Maximum).Maximum }
            $BotIn = @($Clients | ForEach-Object { Select-String -Path $_.Log -Pattern 'SVBot: .* in_kbps=([\d.]+)' -ErrorAction SilentlyContinue | Select-Object -Skip 1 } | ForEach-Object { [double]$_.Matches[0].Groups[1].Value })
            $Line = "SVLoadSummary players={0} minutes={1} tick_hz={2:N1} game_ms_avg={3:N2} game_ms_p99={4:N2} game_ms_max={5:N2} out_kbps_avg={6:N1} out_kbps_max={7:N1} client_in_kbps_avg={8:N1} client_in_kbps_max={9:N1} net_actors_max={10} mem_mb_max={11}" -f `
                $Players, $Load.Count, (& $Avg 2), (& $Avg 4), (& $Max 5), (& $Max 6), (& $Avg 7), (& $Max 8), ($BotIn | Measure-Object -Average).Average, ($BotIn | Measure-Object -Maximum).Maximum, (& $Max 10), (& $Max 11)
            Write-Host $Line
            Add-Content -Path (Join-Path $LogDir 'LoadSummary.txt') -Value ("{0:yyyy-MM-dd HH:mm} lag={1} {2}" -f (Get-Date), $Lag, $Line)
        }
    }
    if ($Cheat) {
        # Each kind of cheat must show up as a refusal on the server, and no cheat may move anything.
        $Refused = @(Select-String -Path $ServerLog -Pattern 'SVRequestRefused: netc0/\S+ (.*)$' -ErrorAction SilentlyContinue | ForEach-Object { $_.Matches[0].Groups[1].Value })
        $Expect = [ordered]@{
            'bank from afar' = 'used a bank from too far away'; 'object from afar' = 'from too far away'; 'not a usable object' = 'which is not a box, body or bank'
            'equip not carried' = 'tried to equip rifle, which it does not carry'; 'use not carried' = 'tried to use rifle, which it does not carry'
            'unknown item' = 'tried to use no_such_item'; 'unusable item' = 'tried to use knife, which cannot be used'
            'ability slot' = 'used ability slot 5'; 'ability choice' = 'chose ability 9'; 'rank up' = 'ranked up ability slot 3'
            'spoofed aim' = 'claimed an aim origin'; 'no direction' = 'attacked in no direction'; 'spoofed marker' = 'claimed a marker origin'
            'invite self' = 'invited a player out of reach'; 'malformed group' = 'sent a malformed group request'; 'bad bank op' = 'sent a malformed bank transfer'
            'flood' = 'is sending requests too fast'; 'bank replay' = 'repeated a bank transfer'
        }
        $Missing = @($Expect.Keys | Where-Object { $Want = $Expect[$_]; -not ($Refused | Where-Object { $_.Contains($Want) }) })
        $NoOne = @(Select-String -Path $ServerLog -Pattern 'SVGroup: netc0/\S+ ESVGroupOp::(Invite|Kick) nobody_by_this_name: no such player online' -ErrorAction SilentlyContinue).Count
        if ($NoOne -lt 2) { $Missing += 'invite/kick of a player who does not exist' }
        $Speed = @(Select-String -Path $ServerLog -Pattern 'SVMoveRefused: netc0/' -ErrorAction SilentlyContinue).Count
        if ($Speed -lt 1) { $Missing += 'speed hack never detected' }
        $Moved = @(Select-String -Path $ServerLog -Pattern 'SVBank: netc0/\S+ (deposit|withdraw) catalyst moved (\d+)' -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Matches[0].Groups[1].Value) $($_.Matches[0].Groups[2].Value)" })
        Write-Host "Cheat: $($Refused.Count) refused request(s), $Speed speed-hack detection line(s); bank transfers that went through: $($Moved -join ', ')"
        $Refused | Group-Object { $_ -replace '\d+(\.\d+)?', '#' } | ForEach-Object { Write-Host ("  {0,3} x {1}" -f $_.Count, $_.Name) }
        if (($Moved -join ',') -ne 'deposit 3,withdraw 3,withdraw 0') { $Missing += "bank moves were [$($Moved -join ', ')], expected only the honest deposit 3, withdraw 3, withdraw 0" }
        if ($Missing.Count -gt 0) { Write-Host "Cheats not refused: $($Missing -join '; ')"; $AllPassed = $false } else { Write-Host 'Every cheat was refused' }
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

if ($AllPassed -and $Joined -ge $(if ($Cheat) { 1 } elseif ($Bots) { $Players } else { 2 })) { Write-Host 'NET TEST PASSED'; exit 0 }
# (-Loop: three joins - client 1 logs in twice.)
Write-Host 'NET TEST FAILED'; exit 1
