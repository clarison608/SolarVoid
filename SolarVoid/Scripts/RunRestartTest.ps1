# M4 restart test (GAME_SPEC 11.2, 11.4): a server restart keeps timers, inventories, banks, alignment, groups and PvP flags.
# M5: and built structures (the Bank A builds in the Anchor; "build" snapshot lines: pieces, broken cells, plots).
#   Run 1 (fresh region): A (netc0) and B (netc1) set up state: carried items, a bank deposit, alignment, a group and a PvP
#          flag in the Anchor. A asks for a clean shutdown (sv.Admin.Shutdown: save, snapshot, exit).
#   Run 2: everything must be back (checked on the clients and by comparing the server's snapshots). A changes its carried
#          items and alignment; after the next autosave the server is KILLED (Stop-Process -Force), clients still connected.
#   Run 3: the autosaved changes must be back, with everything else; every save file must still be valid JSON.
# Zone timers are compared exactly (they are UTC times); a PvP flag's time may only run down while both players are online.
# Runs on a copy of Data/ where the PvP flag lasts 1000 s (it is 50 s at the development time scale and would end mid-test).
#   Scripts\RunRestartTest.ps1
#   -WorldService: M7.3, the same three runs with every save in the SQLite world service (a fresh database) instead of files:
#                  the database must hold the accounts and the Region's documents, and no save file may be written.
param([switch]$KeepLogs, [switch]$WorldService)
. "$PSScriptRoot\Common.ps1"

$TestData = Join-Path $ProjectDir 'Saved\RestartData'
Remove-Item $TestData -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item (Join-Path $ProjectDir 'Data') $TestData -Recurse
$ServerJsonPath = Join-Path $TestData 'server.json'
$ServerJson = Get-Content $ServerJsonPath -Raw | ConvertFrom-Json
$ServerJson.pvp_flag_seconds = 72000.0
$ServerJson | ConvertTo-Json -Depth 10 | Set-Content -Path $ServerJsonPath -Encoding utf8
$DataArg = "-SVDataDir=`"$TestData`""

$AccountsDir = Join-Path $LogDir 'Restart_Accounts'
$ZoneSave = Join-Path $LogDir 'Restart_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Restart_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$Service = $null
$ServiceArg = @()
if ($WorldService) {
    $WorldDb = Join-Path $LogDir 'Restart_world.db'
    Remove-Item "$WorldDb*" -Force -ErrorAction SilentlyContinue
    $Service = Start-WorldService $WorldDb (Join-Path $LogDir 'Restart_Service.log')
    $script:Spawned += $Service.Proc
    $ServiceArg = @("-SVWorldService=127.0.0.1:$($Service.Port)")
    Write-Host "World service on port $($Service.Port): $WorldDb"
}

function Start-Server([int]$Run, [switch]$Fresh) {
    $Log = Join-Path $LogDir "Restart_Server$Run.log"
    Remove-Item $Log -ErrorAction SilentlyContinue
    $ServerArgs = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$Log", $DataArg,
        "-SVAccountsDir=`"$AccountsDir`"", "-SVZoneSave=`"$ZoneSave`"", '-SVSpawnZone=2,2', '-SVLifeStatsSeconds=30', '-LogCmds="LogSolarVoidPlayer Verbose"')
    if ($Fresh) { $ServerArgs += '-SVZoneFresh' }
    $ServerArgs += $ServiceArg
    $Proc = Start-Process -FilePath $EditorCmd -ArgumentList $ServerArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Proc
    $Deadline = (Get-Date).AddMinutes(4)
    while (-not ((Test-Path $Log) -and (Select-String -Path $Log -Pattern 'SolarVoid zones ready' -Quiet))) {
        if ($Proc.HasExited) { throw "Server run $Run exited early (code $($Proc.ExitCode)). See $Log" }
        if ((Get-Date) -gt $Deadline) { Stop-Process -Id $Proc.Id -Force; throw "Server run $Run did not start. See $Log" }
        Start-Sleep -Seconds 2
    }
    Write-Host "Server run $Run ready (pid $($Proc.Id))."
    return [pscustomobject]@{ Proc = $Proc; Log = $Log }
}

function Start-Client([int]$I, [string]$Role, [int]$Run) {
    $Log = Join-Path $LogDir "Restart_Run$($Run)_Client$I.log"
    Remove-Item $Log -ErrorAction SilentlyContinue
    $ClientArgs = @($UProject, "127.0.0.1:$($Port)?SVAccount=netc$I", '-game', '-nullrhi', '-nosound', '-unattended', "-abslog=$Log", $DataArg,
        '-SVNetCheck', '-SVNetCheckRemotes=0', "-SVNetCheckRestart=$Role", '-SVNetCheckTimeout=600')
    $Proc = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Proc
    return [pscustomobject]@{ Index = $I; Log = $Log; Proc = $Proc }
}

function Get-Result($Client) {
    $R = if (Test-Path $Client.Log) { Select-String -Path $Client.Log -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
}

function Get-Snapshot([string]$Log, [string]$Tag) {
    $Map = [ordered]@{}
    Select-String -Path $Log -Pattern "SVSnap: $Tag (\w+) (\S+)\s*(.*)$" -ErrorAction SilentlyContinue | ForEach-Object {
        $M = $_.Matches[0]
        $Map["$($M.Groups[1].Value) $($M.Groups[2].Value)"] = $M.Groups[3].Value
    }
    return $Map
}

# Compares two snapshots. Characters and groups must match exactly; zones exactly (the clock-driven state may only move forward) unless the zone moved on to a later
# generation in between (only if its saved collapse time had passed); flags: same pair and fight state, and the time left may
# only have gone down, by at most $MaxFlagDrop seconds.
function Compare-Snapshots($Before, $After, [string]$What, [double]$MaxFlagDrop, [string[]]$Skip = @()) {
    $Problems = @()
    $Utc = [int64](($After.Keys | Where-Object { $_ -like 'time *' } | ForEach-Object { $_ -replace '^time utc=', '' }) | Select-Object -First 1)
    $Zones = 0
    foreach ($Key in $Before.Keys) {
        if ($Key -like 'time *' -or $Skip -contains $Key) { continue }
        $B = $Before[$Key]
        if (-not $After.Contains($Key)) { $Problems += "$Key missing after the restart"; continue }
        $A = $After[$Key]
        if ($Key -like 'zone *') {
            $Zones += 1
            $BG = if ($B -match 'gen=(\d+)') { [int]$Matches[1] } else { -1 }
            $AG = if ($A -match 'gen=(\d+)') { [int]$Matches[1] } else { -1 }
            $BC = if ($B -match 'collapse=(\d+)') { [int64]$Matches[1] } else { 0 }
            if ($AG -eq $BG) {
                # The state follows the clock, so it may move on (short-lived types such as Military pass Settled while the
                # server is down); everything else, the saved timers included, must be exactly the same.
                $Order = 'Fresh', 'Settled', 'Overrun', 'Critical', 'Fade', 'Void', 'Rebuilding'
                $BS = if ($B -match 'state=(\w+)') { [array]::IndexOf($Order, $Matches[1]) } else { -1 }
                $AS = if ($A -match 'state=(\w+)') { [array]::IndexOf($Order, $Matches[1]) } else { -1 }
                if (($A -replace 'state=\w+', '') -ne ($B -replace 'state=\w+', '') -or $AS -lt $BS) { $Problems += "$Key changed: '$B' -> '$A'" }
            }
            elseif ($AG -lt $BG -or $BC -gt $Utc) { $Problems += "$Key went from gen $BG to $AG before its collapse time" }
        } elseif ($Key -like 'flag *') {
            $BL = [double]($B -replace '^.*left=', ''); $AL = [double]($A -replace '^.*left=', '')
            if (($B -replace 'left=.*', '') -ne ($A -replace 'left=.*', '')) { $Problems += "$Key changed: '$B' -> '$A'" }
            elseif ($AL -gt $BL + 0.5 -or $AL -lt $BL - $MaxFlagDrop) { $Problems += "$Key time left went from $BL s to $AL s" }
        } elseif ($A -ne $B) { $Problems += "$Key changed:`n      before: $B`n      after:  $A" }
    }
    $Flags = @($Before.Keys | Where-Object { $_ -like 'flag *' }).Count
    $Chars = @($Before.Keys | Where-Object { $_ -like 'char *' }).Count
    Write-Host ("{0}: compared {1} zone(s), {2} character(s), {3} flag(s), {4} group(s): {5}" -f $What, $Zones, $Chars, $Flags,
        @($Before.Keys | Where-Object { $_ -like 'group *' }).Count, $(if ($Problems.Count) { "$($Problems.Count) problem(s)" } else { 'identical' }))
    $Problems | ForEach-Object { Write-Host "    $_" }
    if ($Zones -lt 20 -or $Chars -lt 2 -or $Flags -lt 1) { $Problems += "$What compared too little ($Zones zones, $Chars characters, $Flags flags)" }
    return $Problems
}

function Test-SaveFiles([string]$When) {
    if ($WorldService) {
        # Everything must be in the database, and nothing on disk.
        $Files = @(Get-ChildItem $AccountsDir -Filter *.json -Recurse -ErrorAction SilentlyContinue) + @(Get-Item $ZoneSave -ErrorAction SilentlyContinue) +
            @(Get-ChildItem $LogDir -Filter 'Restart_zones_*.json' -ErrorAction SilentlyContinue)
        $Status = Get-WorldStatus $Service 'accounts'
        $RegionName = (Get-Content (Join-Path $TestData 'zone_profiles.json') -Raw | ConvertFrom-Json).region.name
        $Region = Get-WorldStatus $Service "region/$RegionName"
        $AccountDocs = @($Status.scope.PSObject.Properties).Count
        $RegionDocs = @($Region.scope.PSObject.Properties | ForEach-Object { "$($_.Name) r$($_.Value)" })
        Write-Host "$When : world service holds $AccountDocs account(s) and $($RegionDocs.Count) Region document(s) [$($RegionDocs -join ', ')]; $($Files.Count) save file(s) on disk"
        $P = @()
        if ($AccountDocs -lt 2 -or $RegionDocs.Count -lt 3) { $P += "$When : too little in the world service ($AccountDocs accounts, $($RegionDocs.Count) Region documents)" }
        if ($Files.Count -gt 0) { $P += "$When : $($Files.Count) save file(s) written to disk with the world service on" }
        return $P
    }
    $Files = @(Get-ChildItem $AccountsDir -Filter *.json -Recurse) + @(Get-Item $ZoneSave -ErrorAction SilentlyContinue) +
        @(Get-ChildItem $LogDir -Filter 'Restart_zones_*.json' -ErrorAction SilentlyContinue)
    $Bad = @($Files | Where-Object { try { Get-Content $_.FullName -Raw | ConvertFrom-Json | Out-Null; $false } catch { $true } })
    $Aside = @(Get-ChildItem $AccountsDir, $LogDir -Filter '*.bad-*' -Recurse -ErrorAction SilentlyContinue | Where-Object { $_.Name -like '*Restart*' -or $_.FullName -like "$AccountsDir*" })
    Write-Host "$When : $($Files.Count) save file(s), $($Bad.Count) unreadable, $($Aside.Count) moved aside"
    if ($Bad.Count -gt 0 -or $Aside.Count -gt 0 -or $Files.Count -lt 3) { return @("$When : save files bad ($($Bad.Count) unreadable, $($Aside.Count) moved aside, $($Files.Count) found)") }
    return @()
}

try {
# ---- Run 1: set up, then a clean shutdown ----
$S1 = Start-Server 1 -Fresh
$C = @((Start-Client 0 'setup' 1), (Start-Client 1 'setup' 1))
$Deadline = (Get-Date).AddMinutes(6)
while (-not $S1.Proc.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
foreach ($X in $C) { if (-not $X.Proc.WaitForExit(30000)) { Stop-Process -Id $X.Proc.Id -Force } ; $R = Get-Result $X; Write-Host "Run 1 client $($X.Index): $R"; if ($R -notmatch 'PASS') { $Failures += "run 1 client $($X.Index)" } }
if (-not $S1.Proc.HasExited) { Stop-Process -Id $S1.Proc.Id -Force; $Failures += 'run 1 server did not shut down' }
$Clean = Select-String -Path $S1.Log -Pattern 'SVShutdown: .*' | Select-Object -Last 1
Write-Host "Run 1 server: $(if ($Clean) { $Clean.Matches[0].Value } else { 'no clean shutdown line' }) (exit code $($S1.Proc.ExitCode))"
if (-not $Clean) { $Failures += 'no clean shutdown' }
$Failures += Test-SaveFiles 'After the clean shutdown'
$Shutdown = Get-Snapshot $S1.Log 'shutdown'
# M5: the Bank A built in the Anchor is a saved structure; it must be in the snapshot (and so compared after each restart).
$BuildKeys = @($Shutdown.Keys | Where-Object { $_ -like 'build *' })
$BankSaved = @($BuildKeys | Where-Object { $Shutdown[$_] -match 'bank#' }).Count
Write-Host "Structures in the snapshot: $($BuildKeys.Count) zone(s); Banks: $BankSaved"
if ($BankSaved -lt 1) { $Failures += 'the built Bank is not in the saved structures' }

# ---- Run 2: verify, change, autosave, then a forced kill ----
$S2 = Start-Server 2
$C = @((Start-Client 0 'verify' 2), (Start-Client 1 'verify' 2))
$Deadline = (Get-Date).AddMinutes(4)
while (-not ((Test-Path $C[0].Log) -and (Select-String -Path $C[0].Log -Pattern 'changes made, waiting' -Quiet))) {
    if ((Get-Date) -gt $Deadline -or $C[0].Proc.HasExited) { break }
    Start-Sleep -Seconds 1
}
$AfterClean = Get-Snapshot $S2.Log 'after_clean'
$Failures += Compare-Snapshots $Shutdown $AfterClean 'Clean restart' 30
$Changed = Select-String -Path $C[0].Log -Pattern 'changes made, waiting.*' -ErrorAction SilentlyContinue | Select-Object -Last 1
if (-not $Changed) { $Failures += 'run 2: A never made its changes'; Write-Host "Run 2 client 0: $(Get-Result $C[0])" }
else {
    # Kill only after an autosave that came after the changes: what the autosave wrote must come back.
    $Seen = @(Select-String -Path $S2.Log -Pattern 'SVAutosave' -ErrorAction SilentlyContinue).Count
    $Deadline = (Get-Date).AddSeconds(90)
    while (@(Select-String -Path $S2.Log -Pattern 'SVAutosave' -ErrorAction SilentlyContinue).Count -le $Seen -and (Get-Date) -lt $Deadline) { Start-Sleep -Milliseconds 500 }
    $Pause = Get-Random -Minimum 2 -Maximum 12
    Start-Sleep -Seconds $Pause
    Write-Host "Run 2: A changed its state ($($Changed.Line -replace '^.*waiting for the server to be killed: ', '')); autosaved; killing the server $Pause s later."
}
Stop-Process -Id $S2.Proc.Id -Force
Start-Sleep -Seconds 2
foreach ($X in $C) { if (-not $X.Proc.HasExited) { Stop-Process -Id $X.Proc.Id -Force } }
$Failures += Test-SaveFiles 'After the forced kill'

# ---- Run 3: the autosaved state must be back ----
$S3 = Start-Server 3
$C = @((Start-Client 0 'final' 3), (Start-Client 1 'final' 3))
$Deadline = (Get-Date).AddMinutes(4)
while (@($C | Where-Object { -not $_.Proc.HasExited }).Count -gt 0 -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
foreach ($X in $C) { if (-not $X.Proc.HasExited) { Stop-Process -Id $X.Proc.Id -Force }; $R = Get-Result $X; Write-Host "Run 3 client $($X.Index): $R"; if ($R -notmatch 'PASS') { $Failures += "run 3 client $($X.Index)" } }
$AfterKill = Get-Snapshot $S3.Log 'after_kill'
# A's own line changed on purpose (carried Catalyst and alignment); the client checks it. Everything else must be as in run 2.
$KeyA = @($AfterClean.Keys | Where-Object { $_ -like 'char netc0/*' })
$Failures += Compare-Snapshots $AfterClean $AfterKill 'Forced kill' 120 $KeyA
foreach ($K in $KeyA) { Write-Host "  A before the kill: $($AfterClean[$K])"; Write-Host "  A after the kill:  $($AfterKill[$K])" }
if (-not $S3.Proc.HasExited) { Stop-Process -Id $S3.Proc.Id -Force }
if ($WorldService) {
    $Conflicts = @(Select-String -Path (Join-Path $LogDir 'Restart_Server*.log') -Pattern 'SVWorldConflict|SVWorldService: .*(will not start|stops)' -ErrorAction SilentlyContinue)
    if ($Conflicts.Count -gt 0) { $Failures += "world service conflicts: $($Conflicts[0].Line)" }
    Write-Host "World service conflicts in the server logs: $($Conflicts.Count)"
    Stop-WorldService $Service
}

} finally {
    # Whatever happened, stop only the processes this script started.
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'RESTART TEST PASSED'; exit 0 }
Write-Host "RESTART TEST FAILED: $($Failures -join '; ')"; exit 1
