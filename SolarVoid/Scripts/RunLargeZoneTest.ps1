# M6.7 large zone test (owner rulings in docs/DECISIONS.md). Server + one client on a copy of the data with 1,000 m zones
# (SVNetCheckLargeZone.cpp):
#   every zone's layout matches the server's hash but only zones near the player have shapes; a teleport to the far side of
#   the Region builds the zone there at once and the player stands on it; the zone left behind drops its shapes; at a
#   border crossing the player walks into the neighbouring zone without falling.
# Passes when: the client passes; the server generated all 25 zones, built one urgently and dropped one; no minute on the
# server or the client had a zone-swap frame over 50 ms (GAME_SPEC 11.5; urgent builds are loading pauses and are not
# counted); every client layout matched.
#   Scripts\RunLargeZoneTest.ps1 [-Profile]   (-Profile: the engine dumps its stat tree for every frame over 50 ms into both logs)
param([switch]$Profile)
. "$PSScriptRoot\Common.ps1"
$ProfileArgs = if ($Profile) { @('-ExecCmds="t.HitchFrameTimeThreshold 50,stat dumphitches"') } else { @() }

$DataDir = Join-Path $LogDir 'LargeZone_Data'
$AccountsDir = Join-Path $LogDir 'LargeZone_Accounts'
$ZoneSave = Join-Path $LogDir 'LargeZone_zones.json'
Remove-Item $DataDir, $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'LargeZone_zones_*') -Force -ErrorAction SilentlyContinue
Copy-Item (Join-Path $ProjectDir 'Data') $DataDir -Recurse
$ServerJson = Join-Path $DataDir 'server.json'
$Text = [IO.File]::ReadAllText($ServerJson)
if ($Text -notmatch '"zone_size_m": 256\.0') { throw "server.json has no zone_size_m of 256.0 to replace" }
[IO.File]::WriteAllText($ServerJson, ($Text -replace '"zone_size_m": 256\.0', '"zone_size_m": 1000.0'))

$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'LargeZone_Server.log'
$ClientLog = Join-Path $LogDir 'LargeZone_Client0.log'

try {
    Remove-Item $ServerLog, $ClientLog -ErrorAction SilentlyContinue
    $ServerArgs = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog",
        "-SVDataDir=`"$DataDir`"", "-SVAccountsDir=`"$AccountsDir`"", "-SVZoneSave=`"$ZoneSave`"", '-SVZoneFresh', '-SVSpawnZone=1,1') + $ProfileArgs
    $Server = Start-Process -FilePath $EditorCmd -ArgumentList $ServerArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Server
    $Deadline = (Get-Date).AddMinutes(5)
    while (-not ((Test-Path $ServerLog) -and (Select-String -Path $ServerLog -Pattern 'SolarVoid zones ready' -Quiet))) {
        if ($Server.HasExited) { throw "Server exited early (code $($Server.ExitCode)). See $ServerLog" }
        if ((Get-Date) -gt $Deadline) { throw "Server did not start. See $ServerLog" }
        Start-Sleep -Seconds 2
    }
    Write-Host "Server ready (pid $($Server.Id))."
    $ClientArgs = @($UProject, "127.0.0.1:$($Port)?SVAccount=netc0", '-game', '-nullrhi', '-nosound', '-unattended', "-abslog=$ClientLog",
        "-SVDataDir=`"$DataDir`"", '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckLargeZone', '-SVNetCheckTimeout=400') + $ProfileArgs
    $Client = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Client
    $Deadline = (Get-Date).AddMinutes(9)
    while (-not $Client.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    if (-not $Client.HasExited) { Stop-Process -Id $Client.Id -Force }
    # The server drops the zone left behind after its own delay, and writes a minute line after the client's moves.
    $SoakBefore = @(Select-String -Path $ServerLog -Pattern 'SVSoak ' -ErrorAction SilentlyContinue).Count
    $Deadline = (Get-Date).AddSeconds(75)
    while ((Get-Date) -lt $Deadline -and -not ((Select-String -Path $ServerLog -Pattern 'SVStream dropped' -Quiet) -and
            @(Select-String -Path $ServerLog -Pattern 'SVSoak ').Count -gt $SoakBefore)) { Start-Sleep -Seconds 2 }
    $R = if (Test-Path $ClientLog) { Select-String -Path $ClientLog -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host "Client: $Text"
    if ($Text -notmatch 'PASS') { $Failures += 'client' }

    $Built = @(Select-String -Path $ServerLog -Pattern 'SVZone built \(' -ErrorAction SilentlyContinue).Count
    $Urgent = @(Select-String -Path $ServerLog -Pattern 'SVStream urgent build' -ErrorAction SilentlyContinue)
    $Dropped = @(Select-String -Path $ServerLog -Pattern 'SVStream dropped' -ErrorAction SilentlyContinue).Count
    if ($Built -lt 25) { $Failures += "server generated $Built of 25 zones" }
    if ($Urgent.Count -lt 1) { $Failures += 'no urgent build on the server' }
    if ($Dropped -lt 1) { $Failures += 'the server dropped no zone' }

    function Get-Max($Log, $Pattern, $Key) {
        $Max = 0.0
        foreach ($L in @(Select-String -Path $Log -Pattern $Pattern -ErrorAction SilentlyContinue)) {
            if ($L.Line -match "$Key=([\d.]+)") { $Max = [Math]::Max($Max, [double]$Matches[1]) }
        }
        return $Max
    }
    $ServerSwap = Get-Max $ServerLog 'SVSoak ' 'longest_swap_frame_nogc_ms'
    $ServerMem = Get-Max $ServerLog 'SVSoak ' 'mem_mb'
    $ServerShown = Get-Max $ServerLog 'SVSoak ' 'shown'
    $ClientSwap = Get-Max $ClientLog 'SVClientSoak ' 'longest_swap_frame_nogc_ms'
    $ClientMem = Get-Max $ClientLog 'SVClientSoak ' 'mem_mb'
    $ClientShown = Get-Max $ClientLog 'SVClientSoak ' 'shown'
    $Match = @(Select-String -Path $ClientLog -Pattern 'SVZone client built.* MATCH \(' -CaseSensitive -ErrorAction SilentlyContinue).Count
    $Mismatch = @(Select-String -Path $ClientLog -Pattern 'SVZone client built.* MISMATCH \(' -CaseSensitive -ErrorAction SilentlyContinue).Count
    $Slow = 0.0
    foreach ($L in @(Select-String -Path $ServerLog, $ClientLog -Pattern "SVSlowStep .* took ([\d.]+) ms" -ErrorAction SilentlyContinue)) {
        $Slow = [Math]::Max($Slow, [double]$L.Matches[0].Groups[1].Value)
    }
    if ($ServerSwap -ge 50.0) { $Failures += "server zone-swap frame $ServerSwap ms" }
    if ($ClientSwap -ge 50.0) { $Failures += "client zone-swap frame $ClientSwap ms" }
    if ($Match -lt 25 -or $Mismatch -gt 0) { $Failures += "client layouts: $Match matched, $Mismatch mismatched" }
    $UrgentMs = ($Urgent | ForEach-Object { if ($_.Line -match ': ([\d.]+) ms') { $Matches[1] } }) -join ', '
    Write-Host ("Server: {0} zones generated, urgent builds {1} ({2} ms), dropped {3}; most zones with shapes {4}; longest swap frame {5} ms; memory up to {6} MB" -f $Built, $Urgent.Count, $UrgentMs, $Dropped, $ServerShown, $ServerSwap, $ServerMem)
    Write-Host ("Client: layouts {0} matched, {1} mismatched; most zones with shapes {2}; longest swap frame {3} ms; memory up to {4} MB; slowest build step seen {5} ms (urgent builds included)" -f $Match, $Mismatch, $ClientShown, $ClientSwap, $ClientMem, $Slow)
}
catch {
    $Failures += $_.Exception.Message
}
finally {
    foreach ($P in $script:Spawned) { if ($P -and -not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}

if ($Failures.Count -gt 0) {
    Write-Host "LARGE ZONE TEST FAILED: $($Failures -join '; ')"
    exit 1
}
Write-Host 'LARGE ZONE TEST PASSED'
exit 0
