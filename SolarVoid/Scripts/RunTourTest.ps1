# M6.2 zone tour (GAME_SPEC 3.2, 11.5). Server + one client (SVNetCheckTour.cpp). The client visits City (1, 1), Rural (2, 1) and
# (4, 3), Military (4, 4) and Industrial (3, 4); at each it waits for the zone's world, checks its type and features, and stays 10 s.
# Then, from (2, 1), it collapses the City (the densest zone: most rubble) and waits for the rebuild.
# Passes when: the client passes, no rebuild mismatched, and no frame with a zone swap and no GC went over 50 ms (GAME_SPEC 11.5).
# Frames that also collected garbage are reported apart (the editor binary collects far more than a cooked build; KNOWN_ISSUES).
#   Scripts\RunTourTest.ps1
. "$PSScriptRoot\Common.ps1"

$AccountsDir = Join-Path $LogDir 'Tour_Accounts'
$ZoneSave = Join-Path $LogDir 'Tour_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Tour_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'Tour_Server.log'
$ClientLog = Join-Path $LogDir 'Tour_Client0.log'

try {
    Remove-Item $ServerLog, $ClientLog -ErrorAction SilentlyContinue
    $ServerArgs = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog",
        "-SVAccountsDir=`"$AccountsDir`"", "-SVZoneSave=`"$ZoneSave`"", '-SVZoneFresh', '-SVSpawnZone=2,2', '-SVLifeStatsSeconds=15')
    $Server = Start-Process -FilePath $EditorCmd -ArgumentList $ServerArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Server
    $Deadline = (Get-Date).AddMinutes(4)
    while (-not ((Test-Path $ServerLog) -and (Select-String -Path $ServerLog -Pattern 'SolarVoid zones ready' -Quiet))) {
        if ($Server.HasExited) { throw "Server exited early (code $($Server.ExitCode)). See $ServerLog" }
        if ((Get-Date) -gt $Deadline) { throw "Server did not start. See $ServerLog" }
        Start-Sleep -Seconds 2
    }
    Write-Host "Server ready (pid $($Server.Id))."
    $ClientArgs = @($UProject, "127.0.0.1:$($Port)?SVAccount=netc0", '-game', '-nullrhi', '-nosound', '-unattended', "-abslog=$ClientLog",
        '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckTour', '-SVNetCheckTimeout=600')
    $Client = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Client
    $Deadline = (Get-Date).AddMinutes(12)
    while (-not $Client.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    if (-not $Client.HasExited) { Stop-Process -Id $Client.Id -Force }
    $R = if (Test-Path $ClientLog) { Select-String -Path $ClientLog -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host "Client: $Text"
    if ($Text -notmatch 'PASS') { $Failures += 'client' }
    Select-String -Path $ClientLog -Pattern 'SVNetCheck tour: (.*)' | ForEach-Object { Write-Host "  $($_.Matches[0].Groups[1].Value)" }

    function Get-Max([string[]]$Lines, [string]$Field) {
        $Values = @($Lines | Where-Object { $_ -match "$Field=([\d.]+)" } | ForEach-Object { [double]($_ -replace ".*$Field=([\d.]+).*", '$1') })
        if ($Values.Count -eq 0) { return $null }
        return ($Values | Measure-Object -Maximum).Maximum
    }
    $ClientSoak = @(Select-String -Path $ClientLog -Pattern 'SVClientSoak (.*)' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    $ServerSoak = @(Select-String -Path $ServerLog -Pattern 'SVSoak (.*)' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    $Mismatch = @(Select-String -Path $ClientLog -Pattern 'SVZone client built.* MISMATCH \(').Count
    Write-Host ("Client: {0} zone builds, longest swap frame {1} ms, without GC {2} ms, longest GC {3} ms; rebuild mismatches {4}" -f (Get-Max $ClientSoak 'zone_builds'),
        (Get-Max $ClientSoak 'longest_swap_frame_ms'), (Get-Max $ClientSoak 'longest_swap_frame_nogc_ms'), (Get-Max $ClientSoak 'longest_gc_ms'), $Mismatch)
    Write-Host ("Server: longest frame {0} ms, longest generation {1} ms, longest build step {2} ms, longest swap frame without GC {3} ms" -f (Get-Max $ServerSoak 'longest_frame_ms'),
        (Get-Max $ServerSoak 'longest_generation_ms'), (Get-Max $ServerSoak 'longest_build_ms'), (Get-Max $ServerSoak 'longest_swap_frame_nogc_ms'))
    Select-String -Path $ClientLog, $ServerLog -Pattern 'SVZone (client )?built \(1, 1\) .*' | ForEach-Object { Write-Host "  City: $($_.Matches[0].Value)" }
    Select-String -Path $ClientLog, $ServerLog -Pattern 'SVHitch.*' | ForEach-Object { Write-Host "  $(Split-Path $_.Path -Leaf): $($_.Matches[0].Value)" }
    if ($Mismatch -gt 0) { $Failures += 'a client rebuild did not match the server' }
    # Every frame over 50 ms with a swap or a GC logs SVHitch (the per-minute soak lines above miss the last part-minute).
    $SwapHitches = @(Select-String -Path $ClientLog, $ServerLog -Pattern 'SVHitch frame ([\d.]+) ms: zone swap yes .*garbage collection no')
    if ($SwapHitches.Count -gt 0) { $Failures += "$($SwapHitches.Count) zone swap frame(s) without GC over 50 ms" }
} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'TOUR TEST PASSED'; exit 0 }
Write-Host "TOUR TEST FAILED: $($Failures -join '; ')"; exit 1
