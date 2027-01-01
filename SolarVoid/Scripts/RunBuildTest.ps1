# M5 build test (GAME_SPEC M5): a five-storey building can be brought down, every player has the same blocking geometry,
# and it stays within budget.
#   Server + two clients, all with -SVBlockHashLog. Client A (netc0) builds a five-storey concrete tower in a zone with
#   generated buildings and brings it down with explosive charges placed through ordinary requests, then breaks the base of a
#   generated building; client B (netc1) follows A and watches (SVNetCheckBuild.cpp). A walks clear of each charge.
#   Last, the blast check (owner ruling M5): A sets a charge at its feet; around it the server puts a concrete wall, B and an Echo
#   and a person in the open, and an Echo behind the wall (sv.Admin.BlastSetup).
#   - blast check: A (who set it) and B are hurt, the open Echo and person are hurt, the Echo behind the wall is not.
# Passes when:
#   - both clients pass (tower built with >= 60 pieces, brought down, a generated building broken);
#   - the server and both clients logged the same blocking hash for every settled state the server logged (the server logs a
#     hash each time a zone with structures stays unchanged for 3 s; each client must log the same pieces/broken/hash);
#   - budget: the server's longest frame while structures changed is under 50 ms (GAME_SPEC 11.5 longest hitch; 30 Hz tick
#     is 33 ms average), each client's longest such frame under 50 ms, debris on a client never above building.json
#     client_max_debris, and each client's average download under 256 kbps.
#   Scripts\RunBuildTest.ps1
param([switch]$KeepLogs, [switch]$Profile)   # -Profile: the engine logs its stat tree for every frame over 50 ms
. "$PSScriptRoot\Common.ps1"

$AccountsDir = Join-Path $LogDir 'Build_Accounts'
$ZoneSave = Join-Path $LogDir 'Build_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Build_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'Build_Server.log'
$Building = Get-Content (Join-Path $ProjectDir 'Data\building.json') -Raw | ConvertFrom-Json
$MaxDebris = [int]$Building.collapse.client_max_debris

try {
    Remove-Item $ServerLog -ErrorAction SilentlyContinue
    $ServerArgs = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog",
        "-SVAccountsDir=`"$AccountsDir`"", "-SVZoneSave=`"$ZoneSave`"", '-SVZoneFresh', '-SVSpawnZone=2,2', '-SVBlockHashLog', '-LogCmds="LogSolarVoidBuild Log"')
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
        $Log = Join-Path $LogDir "Build_Client$I.log"
        Remove-Item $Log -ErrorAction SilentlyContinue
        $ClientArgs = @($UProject, "127.0.0.1:$($Port)?SVAccount=netc$I", '-game', '-nullrhi', '-nosound', '-unattended', "-abslog=$Log",
            '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckBuild', '-SVNetCheckTimeout=600', '-SVBlockHashLog') + $(if ($Profile) { @('-ExecCmds="t.HitchFrameTimeThreshold 50,stat dumphitches"') } else { @() })
        $P = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
        $script:Spawned += $P
        [pscustomobject]@{ Index = $I; Log = $Log; Proc = $P }
    }
    $Deadline = (Get-Date).AddMinutes(12)
    while (@($Clients | Where-Object { -not $_.Proc.HasExited }).Count -gt 0 -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    foreach ($C in $Clients) {
        if (-not $C.Proc.HasExited) { Stop-Process -Id $C.Proc.Id -Force }
        $R = if (Test-Path $C.Log) { Select-String -Path $C.Log -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
        $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
        Write-Host "Client $($C.Index): $Text"
        if ($Text -notmatch 'PASS') { $Failures += "client $($C.Index)" }
    }

    # ---- Blocking geometry: every settled state the server logged must be logged the same by each client ----
    function Get-Hashes([string]$Log) {
        $Map = @{}
        Select-String -Path $Log -Pattern 'SVBlockHash: \S+ zone (\S+) pieces=(\d+) broken=(\d+) shapes=(\d+) hash=(\w+)' -ErrorAction SilentlyContinue | ForEach-Object {
            $M = $_.Matches[0]
            $Map["$($M.Groups[1].Value) pieces=$($M.Groups[2].Value) broken=$($M.Groups[3].Value)"] = "shapes=$($M.Groups[4].Value) hash=$($M.Groups[5].Value)"
        }
        return $Map
    }
    $ServerHashes = Get-Hashes $ServerLog
    Write-Host "Server logged $($ServerHashes.Count) settled state(s):"
    $ServerHashes.Keys | Sort-Object | ForEach-Object { Write-Host "    $_ $($ServerHashes[$_])" }
    if ($ServerHashes.Count -lt 3) { $Failures += "server logged only $($ServerHashes.Count) settled state(s) (tower standing, down, building broken expected)" }
    foreach ($C in $Clients) {
        $ClientHashes = Get-Hashes $C.Log
        $Same = 0; $Missing = 0; $Different = @()
        foreach ($K in $ServerHashes.Keys) {
            if (-not $ClientHashes.ContainsKey($K)) { $Missing += 1 }
            elseif ($ClientHashes[$K] -eq $ServerHashes[$K]) { $Same += 1 }
            else { $Different += "$K server $($ServerHashes[$K]) client $($ClientHashes[$K])" }
        }
        # The final state of each zone must be there; intermediate states may be skipped by a client that settled later.
        $Final = @{}
        foreach ($K in $ServerHashes.Keys) { $Final[($K -split ' ')[0]] = $K }
        $LastServer = Select-String -Path $ServerLog -Pattern 'SVBlockHash: \S+ zone (\S+) pieces=(\d+) broken=(\d+)' | ForEach-Object { $_.Matches[0] } |
            Group-Object { $_.Groups[1].Value } | ForEach-Object { $L = $_.Group[-1]; "$($L.Groups[1].Value) pieces=$($L.Groups[2].Value) broken=$($L.Groups[3].Value)" }
        $FinalMissing = @($LastServer | Where-Object { $ClientHashes[$_] -ne $ServerHashes[$_] })
        Write-Host ("Client {0}: {1} state(s) identical to the server, {2} different, {3} not seen; final state of {4} zone(s): {5}" -f $C.Index, $Same, $Different.Count, $Missing,
            @($LastServer).Count, $(if ($FinalMissing.Count) { "$($FinalMissing.Count) NOT matching" } else { 'all match' }))
        $Different | ForEach-Object { Write-Host "    DIFFERENT: $_" }
        if ($Different.Count -gt 0) { $Failures += "client $($C.Index) has different blocking geometry" }
        if ($FinalMissing.Count -gt 0) { $Failures += "client $($C.Index) final blocking geometry differs or is missing: $($FinalMissing -join ', ')" }
        if ($Same -lt 2) { $Failures += "client $($C.Index) matched only $Same state(s)" }
    }

    # ---- Budget ----
    $Frame = Select-String -Path $ServerLog -Pattern 'SVBuildFrame: server longest frame while structures changed ([\d.]+) ms' | Select-Object -Last 1
    $ServerFrame = if ($Frame) { [double]$Frame.Matches[0].Groups[1].Value } else { -1 }
    Write-Host "Server: longest frame while structures changed: $ServerFrame ms"
    if ($ServerFrame -lt 0 -or $ServerFrame -ge 50) { $Failures += "server longest frame while structures changed $ServerFrame ms (budget 50)" }
    foreach ($C in $Clients) {
        $B = Select-String -Path $C.Log -Pattern 'SVBuildBudget: client \S+ avg_kbps=([\d.]+) peak_kbps=([\d.]+) max_debris=(\d+) longest_change_frame_ms=([\d.]+)' | Select-Object -Last 1
        if (-not $B) { $Failures += "client $($C.Index) logged no budget line"; continue }
        $G = $B.Matches[0].Groups
        Write-Host "Client $($C.Index): average download $($G[1].Value) kbps (peak $($G[2].Value)), most debris at once $($G[3].Value) (cap $MaxDebris), longest frame while structures changed $($G[4].Value) ms"
        if ([double]$G[1].Value -ge 256) { $Failures += "client $($C.Index) average download $($G[1].Value) kbps (budget 256)" }
        if ([int]$G[3].Value -gt $MaxDebris) { $Failures += "client $($C.Index) showed $($G[3].Value) debris chunks (cap $MaxDebris)" }
        if ([double]$G[4].Value -ge 50) { $Failures += "client $($C.Index) longest frame while structures changed $($G[4].Value) ms (budget 50)" }
        if ([int]$G[3].Value -le 0) { $Failures += "client $($C.Index) never showed debris" }
    }
    $Charges = @(Select-String -Path $ServerLog -Pattern 'SVCharge: ').Count
    $Broken = @(Select-String -Path $ServerLog -Pattern 'SVBuildBroken: ').Count
    Write-Host "Server: $Charges charge(s) set, $Broken piece(s) broken outright (the rest fell)"
    if ($Charges -lt 1) { $Failures += 'no charge was set through a request' }

    # ---- Blast check: every living thing in reach is hurt, the setter too; walls give cover ----
    $Setup = Select-String -Path $ServerLog -Pattern 'SVBlastSetup: (.*)' | Select-Object -Last 1
    if (-not $Setup) { $Failures += 'no blast setup' }
    else {
        $SetupText = $Setup.Matches[0].Groups[1].Value
        Write-Host "Blast setup: $SetupText"
        $Ids = @{}
        foreach ($Label in 'open Echo', 'open person', 'covered Echo') {
            if ($SetupText -match ([regex]::Escape($Label) + ': (?:Echo|person) (\d+)')) { $Ids[$Label] = $Matches[1] } else { $Failures += "blast setup has no $Label" }
        }
        $Bodies = @(Select-String -Path $ServerLog -Pattern 'SVBlastBody: (.*)' | ForEach-Object { $_.Matches[0].Groups[1].Value })
        $Bodies | Select-Object -Last 8 | ForEach-Object { Write-Host "    $_" }
        function Test-Took([string]$Who) { return @($Bodies | Where-Object { $_ -match ('^' + [regex]::Escape($Who) + '(?:/\S+)? at [\d.]+ m took') }).Count -gt 0 }
        if (-not (Test-Took 'netc0')) { $Failures += 'the blast did not hurt the player who set it' }
        if (-not (Test-Took 'netc1')) { $Failures += 'the blast did not hurt the other player' }
        if ($Ids['open Echo'] -and -not (Test-Took "life $($Ids['open Echo'])")) { $Failures += 'the blast did not hurt the Echo in the open' }
        if ($Ids['open person'] -and -not (Test-Took "life $($Ids['open person'])")) { $Failures += 'the blast did not hurt the person in the open' }
        if ($Ids['covered Echo']) {
            if (Test-Took "life $($Ids['covered Echo'])") { $Failures += 'the blast hurt the Echo behind the wall' }
            elseif (-not (@($Bodies | Where-Object { $_ -match ('^life ' + $Ids['covered Echo'] + ' .*behind cover') }).Count)) { $Failures += 'the Echo behind the wall was not in the blast (no cover line)' }
        }
    }
} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'BUILD TEST PASSED'; exit 0 }
Write-Host "BUILD TEST FAILED: $($Failures -join '; ')"; exit 1
