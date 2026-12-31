# M5 plot, Core and sun test (GAME_SPEC M5): loose items last 24-48 real hours by quality and durability, and longer under a
# roof; an empty plot is lost after 3 days, and building on it resets the timer. Also the owner's M5 rulings: a plot's Core comes
# first and can be moved (only to a spot that fits; until then it stays put); explosives leave Anchor structures whole; a broken
# Core makes the base fall apart unless a new Core is built in time.
#   One client (SVNetCheckPlotSun.cpp) on a copy of Data/ with short times; the formulas and code paths are the shipped ones
#   (their exact numbers are covered by SolarVoid.Core.M5.PlotsDamageDecaySun):
#     server.json plot_expiry_days 0.05     -> an empty plot is lost after 60 s at time_scale 72
#     sun_damage.json hours 0.2 / 0.2 / 0.2 -> wood (scrap, full durability) lasts 0.4 h = 20 s in the open at time_scale 72
# Passes when: the client passes; a wall before the Core is refused; the Core move into the wall is refused and the move to a
# clear spot happens; the charge in the Anchor damages nothing; the broken Core starts the fall and the new Core stops it; the
# plot is lost one full timer after the last piece on it (the Core) was salvaged (not after the claim, so building reset the timer); the open pile crumbles at its survival time; the pile under the roof never crumbles in the run.
#   Scripts\RunPlotSunTest.ps1
param([switch]$KeepLogs)
. "$PSScriptRoot\Common.ps1"

$TestData = Join-Path $ProjectDir 'Saved\PlotSunData'
Remove-Item $TestData -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item (Join-Path $ProjectDir 'Data') $TestData -Recurse
$ServerPath = Join-Path $TestData 'server.json'
$ServerJson = Get-Content $ServerPath -Raw | ConvertFrom-Json
$ServerJson.plot_expiry_days = 0.05
$ServerJson | ConvertTo-Json -Depth 20 | Set-Content -Path $ServerPath -Encoding utf8
$SunPath = Join-Path $TestData 'sun_damage.json'
$SunJson = Get-Content $SunPath -Raw | ConvertFrom-Json
$SunJson.base_hours = 0.2; $SunJson.tier_hours = 0.2; $SunJson.durability_hours = 0.2
$SunJson | ConvertTo-Json -Depth 20 | Set-Content -Path $SunPath -Encoding utf8
$DataArg = "-SVDataDir=`"$TestData`""
$Scale = [double]$ServerJson.time_scale
$Expiry = 0.05 * 86400.0 / $Scale
$Survival = (0.2 + 0.2) * 3600.0 / $Scale      # wood: scrap tier (0), full durability
$Check = [double]$SunJson.check_interval_s

$AccountsDir = Join-Path $LogDir 'PlotSun_Accounts'
$ZoneSave = Join-Path $LogDir 'PlotSun_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'PlotSun_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'PlotSun_Server.log'
$ClientLog = Join-Path $LogDir 'PlotSun_Client0.log'

function Get-Time($Line) {
    if ($Line -match '^\[(\d{4})\.(\d\d)\.(\d\d)-(\d\d)\.(\d\d)\.(\d\d):(\d{3})\]') {
        return (Get-Date -Year $Matches[1] -Month $Matches[2] -Day $Matches[3] -Hour $Matches[4] -Minute $Matches[5] -Second $Matches[6] -Millisecond $Matches[7])
    }
    return $null
}
function Get-XY([string]$Text) {
    if ($Text -match 'X=([-\d.]+), Y=([-\d.]+)') { return @([double]$Matches[1], [double]$Matches[2]) }
    return $null
}

try {
    Remove-Item $ServerLog, $ClientLog -ErrorAction SilentlyContinue
    $ServerArgs = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog", $DataArg,
        "-SVAccountsDir=`"$AccountsDir`"", "-SVZoneSave=`"$ZoneSave`"", '-SVZoneFresh', '-SVSpawnZone=2,2', '-LogCmds="LogSolarVoidBuild Log"')
    $Server = Start-Process -FilePath $EditorCmd -ArgumentList $ServerArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Server
    $Deadline = (Get-Date).AddMinutes(4)
    while (-not ((Test-Path $ServerLog) -and (Select-String -Path $ServerLog -Pattern 'SolarVoid zones ready' -Quiet))) {
        if ($Server.HasExited) { throw "Server exited early (code $($Server.ExitCode)). See $ServerLog" }
        if ((Get-Date) -gt $Deadline) { throw "Server did not start. See $ServerLog" }
        Start-Sleep -Seconds 2
    }
    Write-Host "Server ready (pid $($Server.Id)). Plot timer $Expiry s, open-air wood survival $Survival s (checked every $Check s)."
    $ClientArgs = @($UProject, "127.0.0.1:$($Port)?SVAccount=netc0", '-game', '-nullrhi', '-nosound', '-unattended', "-abslog=$ClientLog", $DataArg,
        '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckPlotSun', '-SVNetCheckTimeout=600')
    $Client = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Client
    if (-not $Client.WaitForExit(660000)) { Stop-Process -Id $Client.Id -Force }
    $R = Select-String -Path $ClientLog -Pattern 'SVNetCheck RESULT: .*' -ErrorAction SilentlyContinue | Select-Object -Last 1
    $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host "Client: $Text"
    if ($Text -notmatch 'PASS') { $Failures += 'client' }

    # ---- Plot: lost one full timer after the salvage, not after the claim ----
    $Claim = Select-String -Path $ServerLog -Pattern 'SVPlot: \S+ claimed plot (\d+) in \(2, 2\)' | Select-Object -First 1
    $Salvage = Select-String -Path $ServerLog -Pattern 'SVBuildSalvage: \S+ took #\d+ core in \(2, 2\)' | Select-Object -Last 1
    $Lost = Select-String -Path $ServerLog -Pattern 'SVPlot: plot (\d+) in \(2, 2\) expired' | Select-Object -First 1
    if (-not ($Claim -and $Salvage -and $Lost)) { $Failures += "plot lines missing (claim $([bool]$Claim), salvage $([bool]$Salvage), lost $([bool]$Lost))" }
    else {
        $SinceClaim = ((Get-Time $Lost.Line) - (Get-Time $Claim.Line)).TotalSeconds
        $SinceSalvage = ((Get-Time $Lost.Line) - (Get-Time $Salvage.Line)).TotalSeconds
        Write-Host ("Plot: lost {0:N1} s after the claim and {1:N1} s after the salvage (timer {2:N0} s)" -f $SinceClaim, $SinceSalvage, $Expiry)
        if ($SinceSalvage -lt $Expiry - 2 -or $SinceSalvage -gt $Expiry + 5) { $Failures += "plot lost $SinceSalvage s after the salvage (expected $Expiry)" }
        if ($SinceClaim -lt $Expiry + 10) { $Failures += "plot lost only $SinceClaim s after the claim: building did not reset the timer" }
    }

    # ---- Core and explosives in the Anchor (owner rulings M5) ----
    $Checks = [ordered]@{
        'a wall before the Core is refused'           = 'SVBuildRefused: \S+ wood_wall: Build a Core on this plot first'
        'the Core is built by request'                = 'SVBuildPlace: \S+ placed core #\d+ in \(2, 2\)'
        'the move into the wall is refused'           = 'SVCoreMoveRefused: \S+: .*the Core stays where it was'
        'the move to a clear spot happens'            = 'SVCoreMoved: \S+ moved Core #\d+'
        'the charge in the Anchor hurts no structure' = 'SVExplode: \S+ at .*: 0 structure part\(s\) hit, [1-9]\d* in an Anchor untouched'
        'the broken Core starts the fall'             = 'SVCore: Core #\d+ of plot \d+ in \(2, 2\) broke: the base of \S+ falls apart'
        'a new Core stops the fall'                   = 'SVCore: new Core #\d+ on plot \d+ in \(2, 2\): the base of \S+ stops falling apart'
    }
    foreach ($K in $Checks.Keys) {
        $Hit = Select-String -Path $ServerLog -Pattern $Checks[$K] | Select-Object -First 1
        Write-Host ("Core: {0}: {1}" -f $K, $(if ($Hit) { 'yes' } else { 'NO' }))
        if (-not $Hit) { $Failures += $K }
    }
    if (Select-String -Path $ServerLog -Pattern 'fell apart after its Core broke' -Quiet) { $Failures += 'the plot fell apart although a new Core was built' }

    # ---- Sun: the open pile crumbles at its survival time; the roofed pile never does ----
    $Piles = Select-String -Path $ServerLog -Pattern 'SVSunPiles: roofed (V\(.*?\)) open (V\(.*?\))' | Select-Object -Last 1
    if (-not $Piles) { $Failures += 'no piles were dropped' }
    else {
        $Roofed = Get-XY $Piles.Matches[0].Groups[1].Value
        $Open = Get-XY $Piles.Matches[0].Groups[2].Value
        $Crumbles = @(Select-String -Path $ServerLog -Pattern 'SVLoose: (\d+) wood at (V\(.*?\)) crumbled in the sun after ([\d.]+) s')
        $AtOpen = @(); $AtRoofed = @()
        foreach ($C in $Crumbles) {
            $P = Get-XY $C.Matches[0].Groups[2].Value
            $S = [double]$C.Matches[0].Groups[3].Value
            if ([Math]::Abs($P[0] - $Open[0]) -lt 150 -and [Math]::Abs($P[1] - $Open[1]) -lt 150) { $AtOpen += $S }
            if ([Math]::Abs($P[0] - $Roofed[0]) -lt 150 -and [Math]::Abs($P[1] - $Roofed[1]) -lt 150) { $AtRoofed += $S }
        }
        $Run = ((Get-Time (Select-String -Path $ServerLog -Pattern '^\[\d{4}\.' | Select-Object -Last 1).Line) - (Get-Time $Piles.Line)).TotalSeconds
        Write-Host ("Sun: open pile crumbled after {0} s (survival {1:N0} s); roofed pile crumbles: {2} in {3:N0} s of the run" -f ($AtOpen -join ', '), $Survival, $AtRoofed.Count, $Run)
        if ($AtOpen.Count -ne 1 -or $AtOpen[0] -lt $Survival - 0.5 -or $AtOpen[0] -gt $Survival + $Check + 1) { $Failures += "open pile crumbled at [$($AtOpen -join ', ')] s, expected about $Survival s" }
        if ($AtRoofed.Count -gt 0) { $Failures += 'the pile under the roof crumbled' }
        if ($Run -lt 3 * $Survival) { $Failures += "the run after the drop was only $Run s" }
    }
} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'PLOT AND SUN TEST PASSED'; exit 0 }
Write-Host "PLOT AND SUN TEST FAILED: $($Failures -join '; ')"; exit 1
