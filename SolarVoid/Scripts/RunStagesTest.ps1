# M6.1 Echo stages test (GAME_SPEC 5.1, 6.3, 8.1). Server + one client (SVNetCheckStages.cpp), outside the Anchor.
#   Life checks first (no Apex about yet): in (0, 2), with the spare-life drop forced to certain (sv.Echo.LifeDropChance 1), the
#   client kills a Brute with the heavy rifle and takes one life, then at 99 lives is refused one (it stays in the drop). Then in
#   (1, 2) it asks for an escaped Brute, Warden and Apex (sv.Life.MakeEcho) and checks each arrives as its own, larger body, and
#   leaves for (0, 4) for 180 s while the fed Apex, with nothing to hunt, goes for buildings.# Passes when: the client passes; the server made stages 4, 5 and 6; the Apex chose a building (raze_targets) and Echoes hit
# buildings (SVBuildHit ... echo); two lives dropped, exactly one gained and one refused.
#   Scripts\RunStagesTest.ps1
. "$PSScriptRoot\Common.ps1"

$AccountsDir = Join-Path $LogDir 'Stages_Accounts'
$ZoneSave = Join-Path $LogDir 'Stages_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Stages_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'Stages_Server.log'
$ClientLog = Join-Path $LogDir 'Stages_Client0.log'

try {
    Remove-Item $ServerLog, $ClientLog -ErrorAction SilentlyContinue
    $ServerArgs = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog",
        "-SVAccountsDir=`"$AccountsDir`"", "-SVZoneSave=`"$ZoneSave`"", '-SVZoneFresh', '-SVSpawnZone=1,2', '-SVLifeStatsSeconds=15', '-LogCmds="LogSolarVoidBuild Verbose"')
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
        '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckStages', '-SVNetCheckTimeout=800')
    $Client = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Client
    $Deadline = (Get-Date).AddMinutes(14)
    while (-not $Client.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    if (-not $Client.HasExited) { Stop-Process -Id $Client.Id -Force }
    $R = if (Test-Path $ClientLog) { Select-String -Path $ClientLog -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host "Client: $Text"
    if ($Text -notmatch 'PASS') { $Failures += 'client' }

    $Made = @(Select-String -Path $ServerLog -Pattern 'SVLife make: .* now stage (\d) \((\w+)\) escaped=1' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    Write-Host "Server made escaped Echoes of stage(s): $($Made -join ', ')"
    foreach ($S in '4', '5', '6') { if ($Made -notcontains $S) { $Failures += "no stage $S Echo was made" } }

    $Stats = Select-String -Path $ServerLog -Pattern 'structure_hits=(\d+) sim_structure_hits=(\d+) boss_caps_held=(\d+) commanded=(\d+) raze_targets=(\d+)' | Select-Object -Last 1
    $Raze = if ($Stats) { [int]$Stats.Matches[0].Groups[5].Value } else { 0 }
    $EchoBuildHits = @(Select-String -Path $ServerLog -Pattern 'SVBuildHit: cell \S+ in \S+ \S+ echo ([\d.]+) ->')
    $Biggest = ($EchoBuildHits | ForEach-Object { [double]$_.Matches[0].Groups[1].Value } | Measure-Object -Maximum).Maximum
    Write-Host ("Apex decisions to go for a building: {0}; Echo hits on generated buildings: {1} (largest {2}); structure hits by bodies: {3}" -f $Raze, $EchoBuildHits.Count, $Biggest, $(if ($Stats) { $Stats.Matches[0].Groups[1].Value } else { '?' }))
    if ($Raze -lt 1) { $Failures += 'the Apex never went for a building' }
    if ($EchoBuildHits.Count -lt 1) { $Failures += 'no Echo hit a building' }

    $Dropped = @(Select-String -Path $ServerLog -Pattern 'SVLifeDrop: ').Count
    $Gained = @(Select-String -Path $ServerLog -Pattern 'SVLifeGained: ').Count
    $Refused = @(Select-String -Path $ServerLog -Pattern 'SVLifeTaken: \S+ left a spare life').Count
    Write-Host "Spare lives dropped: $Dropped; gained: $Gained; refused at the maximum: $Refused"
    if ($Dropped -lt 2) { $Failures += "expected 2 spare-life drops, saw $Dropped" }
    if ($Gained -ne 1) { $Failures += "expected exactly 1 life gained, saw $Gained" }
    if ($Refused -lt 1) { $Failures += 'no spare life was refused at 99 lives' }
} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'STAGES TEST PASSED'; exit 0 }
Write-Host "STAGES TEST FAILED: $($Failures -join '; ')"; exit 1
