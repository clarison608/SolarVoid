# M7.3 world service test (docs/DECISIONS.md, M7.3 owner rulings). A fresh SQLite world service, two region servers on it
# (A: the data's Region on the game port; B: -SVRegion=Borderland on the next port) and idle clients (no net check; they
# just join and stay). Checks, in order:
#   1. Region lock:   a second server for A's Region refuses to start.
#   2. Account lock:  an account playing on A is refused on B ("playing on another server"); once it leaves A, A releases
#                     the lock (after its last save is stored) and the account joins B.
#   3. Crash:         B is killed with a player on it. That account's lock lapses 45-60 s later (60 s lock, renewed every
#                     15 s), not sooner; then the account joins A.
#   4. Outage:        the service is stopped while a player is on A. The player stays; a new login is refused ("not
#                     answering"); writes queue. The service comes back on the same database: the queue is stored (the
#                     Region's documents get new revisions) and the new login joins.
# Processes started here are stopped at the end (and only those).
param([switch]$KeepLogs)
. "$PSScriptRoot\Common.ps1"
$ErrorActionPreference = 'Continue'

$Data = Get-Content (Join-Path $ProjectDir 'Data\server.json') -Raw | ConvertFrom-Json
$RegionA = (Get-Content (Join-Path $ProjectDir 'Data\zone_profiles.json') -Raw | ConvertFrom-Json).region.name
$RegionB = 'Borderland'
$PortA = [int]$Data.port
$PortB = $PortA + 1
$LockS = [double]$Data.world_service.lock_s
$RenewS = [double]$Data.world_service.renew_s
$Db = Join-Path $LogDir 'WorldTest_world.db'
Remove-Item "$Db*" -Force -ErrorAction SilentlyContinue
Remove-Item (Join-Path $LogDir 'WorldTest_*.log') -Force -ErrorAction SilentlyContinue
$Failures = @()
$script:Spawned = @()

function Start-RegionServer([string]$Name, [int]$Port, [string[]]$Extra, [switch]$NoWait) {
    $Log = Join-Path $LogDir "WorldTest_Server$Name.log"
    Remove-Item $Log -ErrorAction SilentlyContinue
    $A = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$Log",
        "-SVWorldService=127.0.0.1:$($script:Service.Port)", '-SVZoneFresh', '-SVSpawnZone=2,2') + $Extra
    $P = Start-Process -FilePath $EditorCmd -ArgumentList $A -PassThru -WindowStyle Hidden
    $script:Spawned += $P
    $S = [pscustomobject]@{ Name = $Name; Proc = $P; Log = $Log; Port = $Port }
    if ($NoWait) { return $S }
    $Deadline = (Get-Date).AddMinutes(5)
    while ((Get-Date) -lt $Deadline) {
        if ($P.HasExited) { throw "Server $Name exited while starting (code $($P.ExitCode)). See $Log" }
        if ((Test-Path $Log) -and (Select-String -Path $Log -Pattern 'SolarVoid zones ready' -Quiet)) { return $S }
        Start-Sleep -Seconds 2
    }
    throw "Server $Name did not start. See $Log"
}

function Start-Idle([string]$Account, $Server) {
    $Log = Join-Path $LogDir "WorldTest_Client_${Account}_$($Server.Name).log"
    Remove-Item $Log -ErrorAction SilentlyContinue
    $A = @($UProject, "127.0.0.1:$($Server.Port)?SVAccount=$Account", '-game', '-nullrhi', '-nosound', '-unattended', "-abslog=$Log")
    $P = Start-Process -FilePath $EditorCmd -ArgumentList $A -PassThru -WindowStyle Hidden
    $script:Spawned += $P
    return [pscustomobject]@{ Account = $Account; Proc = $P; Log = $Log; Server = $Server }
}

# Waits for the server to let the account in ('joined') or turn it away ('refused: <why>'); '' on timeout.
function Wait-Login($Client, [int]$Seconds = 180) {
    $Deadline = (Get-Date).AddSeconds($Seconds)
    $Log = $Client.Server.Log
    $Since = $script:LogMark[$Client.Server.Name]
    while ((Get-Date) -lt $Deadline) {
        $Lines = @(Get-Content $Log -ErrorAction SilentlyContinue | Select-Object -Skip $Since)
        foreach ($L in $Lines) {
            if ($L -match "Player joined: $($Client.Account) ") { return 'joined' }
            # "Refused <address>: <why>"; the why names the account, except the outage message (which names nobody).
            if ($L -match 'Refused [^ ]+: (.*)$') {
                $Why = $Matches[1]
                if ($Why -match "Account $([regex]::Escape($Client.Account)) " -or $Why -match 'not answering') { return "refused: $Why" }
            }
        }
        Start-Sleep -Seconds 2
    }
    return ''
}

function Mark([string]$Name, $Server) { $script:LogMark[$Name] = @(Get-Content $Server.Log -ErrorAction SilentlyContinue).Count }
function Stop-Proc($P) { if ($P -and -not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue; $P.WaitForExit(15000) | Out-Null } }
function Probe-Lock([string]$Account) {
    # Asks the service for the account's lock as a probe "server", and gives it straight back if granted.
    $Name = [uri]::EscapeDataString("account/$Account")
    try {
        Invoke-RestMethod -Method Post -Uri "$($script:Service.Url)/v1/lock?name=$Name&server=probe" -Body '{}' -ContentType 'application/json' -TimeoutSec 10 | Out-Null
        Invoke-RestMethod -Method Post -Uri "$($script:Service.Url)/v1/unlock?name=$Name&server=probe" -Body '{}' -ContentType 'application/json' -TimeoutSec 10 | Out-Null
        return $true
    } catch { return $false }
}
$script:LogMark = @{}

try {
    $script:Service = Start-WorldService $Db (Join-Path $LogDir 'WorldTest_Service.log')
    $script:Spawned += $script:Service.Proc
    Write-Host "World service on port $($script:Service.Port)."
    $A = Start-RegionServer 'A' $PortA @()
    $B = Start-RegionServer 'B' $PortB @("-SVRegion=$RegionB")
    Write-Host "Servers: A ($RegionA, port $PortA), B ($RegionB, port $PortB)."

    # ---- 1. Region lock ----
    $A2 = Start-RegionServer 'A2' ($PortA + 2) @() -NoWait
    $A2Exited = $A2.Proc.WaitForExit(240000)
    $A2Refused = Select-String -Path $A2.Log -Pattern "Region $RegionA is run by (\S+)" -ErrorAction SilentlyContinue | Select-Object -First 1
    Write-Host "1. Second server for $($RegionA): $(if ($A2Refused) { "refused to start ($($A2Refused.Matches[0].Value)), exit code $($A2.Proc.ExitCode)" } else { 'NOT refused' })"
    if (-not $A2Exited -or -not $A2Refused) { $Failures += 'a second server for the same Region started'; Stop-Proc $A2.Proc }

    # ---- 2. Account lock and release ----
    Mark 'A' $A; Mark 'B' $B
    $L1 = Start-Idle 'wsl' $A
    $R = Wait-Login $L1
    Write-Host "2. wsl on A: $R"
    if ($R -ne 'joined') { $Failures += "wsl could not join A ($R)" }
    Mark 'B' $B
    $L2 = Start-Idle 'wsl' $B
    $R = Wait-Login $L2
    Write-Host "   wsl on B while on A: $R"
    if ($R -notmatch 'refused: .*playing on another server') { $Failures += "wsl was not refused on B while on A ($R)" }
    Stop-Proc $L2.Proc
    $Left = Get-Date
    Stop-Proc $L1.Proc
    # A releases once the body is gone and the last save is stored (housekeeping each second, renew every renew_s).
    $Released = $null
    while (((Get-Date) - $Left).TotalSeconds -lt $RenewS + 45) { if (Probe-Lock 'wsl') { $Released = ((Get-Date) - $Left).TotalSeconds; break }; Start-Sleep -Seconds 1 }
    Write-Host ("   A released wsl's lock {0} after the player left" -f $(if ($Released -ne $null) { "{0:N0} s" -f $Released } else { 'NOT' }))
    if ($Released -eq $null) { $Failures += "A did not release wsl's lock" }
    Mark 'B' $B
    $L3 = Start-Idle 'wsl' $B
    $R = Wait-Login $L3
    Write-Host "   wsl on B after leaving A: $R"
    if ($R -ne 'joined') { $Failures += "wsl could not join B after leaving A ($R)" }
    Stop-Proc $L3.Proc

    # ---- 3. Crash: the lock lapses after lock_s ----
    Mark 'B' $B
    $K1 = Start-Idle 'wsk' $B
    $R = Wait-Login $K1
    Write-Host "3. wsk on B: $R"
    if ($R -ne 'joined') { $Failures += "wsk could not join B ($R)" }
    Start-Sleep -Seconds 5
    $Killed = Get-Date
    Stop-Proc $B.Proc
    Stop-Proc $K1.Proc
    $Lapsed = $null
    while (((Get-Date) - $Killed).TotalSeconds -lt $LockS + 30) { if (Probe-Lock 'wsk') { $Lapsed = ((Get-Date) - $Killed).TotalSeconds; break }; Start-Sleep -Seconds 1 }
    Write-Host ("   after B was killed, wsk's lock lapsed {0}" -f $(if ($Lapsed -ne $null) { "{0:N0} s later (expected {1:N0}-{2:N0} s)" -f $Lapsed, ($LockS - $RenewS), $LockS } else { 'NEVER' }))
    if ($Lapsed -eq $null -or $Lapsed -lt $LockS - $RenewS - 3 -or $Lapsed -gt $LockS + 5) { $Failures += "wsk's lock lapsed at $Lapsed s (expected $($LockS - $RenewS)-$LockS)" }
    Mark 'A' $A
    $K2 = Start-Idle 'wsk' $A
    $R = Wait-Login $K2
    Write-Host "   wsk on A after B's crash: $R"
    if ($R -ne 'joined') { $Failures += "wsk could not join A after B crashed ($R)" }
    Stop-Proc $K2.Proc

    # ---- 4. Outage ----
    Mark 'A' $A
    $O1 = Start-Idle 'wso' $A
    $R = Wait-Login $O1
    Write-Host "4. wso on A: $R"
    if ($R -ne 'joined') { $Failures += "wso could not join A ($R)" }
    $Before = Get-WorldStatus $script:Service "region/$RegionA"
    $RevBefore = @{}; foreach ($P in $Before.scope.PSObject.Properties) { $RevBefore[$P.Name] = [int]$P.Value }
    Stop-WorldService $script:Service
    Write-Host "   world service stopped"
    Start-Sleep -Seconds ([int]$Data.save_interval_seconds + 10)   # at least one autosave while it is away
    Mark 'A' $A
    $O2 = Start-Idle 'wsn' $A
    $R = Wait-Login $O2 120
    Write-Host "   new login wsn during the outage: $R"
    if ($R -notmatch 'refused: .*not answering') { $Failures += "a new login during the outage was not refused ($R)" }
    Stop-Proc $O2.Proc
    $StillOn = -not (Select-String -Path $A.Log -Pattern 'Player left: wso' -Quiet) -and -not $O1.Proc.HasExited
    $Queued = Select-String -Path $A.Log -Pattern 'SVWorldService: no answer storing' -Quiet
    Write-Host "   wso still playing: $StillOn; writes queued: $Queued"
    if (-not $StillOn) { $Failures += 'wso was dropped during the outage' }
    if (-not $Queued) { $Failures += 'no write was queued during the outage' }
    $script:Service = Start-WorldService $Db (Join-Path $LogDir 'WorldTest_Service2.log') $script:Service.Port
    $script:Spawned += $script:Service.Proc
    $Back = $false
    $Deadline = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $Deadline -and -not $Back) { $Back = Select-String -Path $A.Log -Pattern 'the world service answers again' -Quiet; Start-Sleep -Seconds 2 }
    Start-Sleep -Seconds 5
    $After = Get-WorldStatus $script:Service "region/$RegionA"
    $Newer = @($After.scope.PSObject.Properties | Where-Object { $RevBefore.ContainsKey($_.Name) -and [int]$_.Value -gt $RevBefore[$_.Name] } | ForEach-Object { $_.Name })
    Write-Host "   service back: A noticed: $Back; Region documents stored since: $($Newer -join ', ')"
    if (-not $Back) { $Failures += 'A did not notice the service was back' }
    if ($Newer.Count -eq 0) { $Failures += 'no queued Region write was stored after the outage' }
    Mark 'A' $A
    $O3 = Start-Idle 'wsn' $A
    $R = Wait-Login $O3
    Write-Host "   new login wsn after the outage: $R"
    if ($R -ne 'joined') { $Failures += "wsn could not join after the outage ($R)" }
    Stop-Proc $O3.Proc
    Stop-Proc $O1.Proc

    $Conflicts = @(Select-String -Path (Join-Path $LogDir 'WorldTest_Server*.log') -Pattern 'SVWorldConflict' -ErrorAction SilentlyContinue)
    Write-Host "Write conflicts in the server logs: $($Conflicts.Count)"
    if ($Conflicts.Count -gt 0) { $Failures += "write conflicts: $($Conflicts[0].Line)" }
    Stop-Proc $A.Proc
    Stop-WorldService $script:Service
} catch {
    $Failures += "script error: $_"
} finally {
    foreach ($P in $script:Spawned) { if ($P -and -not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'WORLD SERVICE TEST PASSED'; exit 0 }
Write-Host "WORLD SERVICE TEST FAILED: $($Failures -join '; ')"; exit 1
