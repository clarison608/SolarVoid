# M6.5 vehicle test (GAME_SPEC 8, owner rulings in docs/DECISIONS.md). Server + one client (SVNetCheckVehicle.cpp).
#   A car is put in front of the client, which gets in (E), drives it more than 20 m (fuel used) and turns, brakes, finds an
#   empty tank goes nowhere, gets out, pours in a 20 L fuel can, fits a plate, repairs the car, runs into a Faint, takes a
#   stage 2 Echo's hit in the car (the car takes it, not the driver), is thrown out when a big hit wrecks it, then flies
#   the drone (launch, fly, land into the hands), flies it out of range (it comes down out there), has it shot down, and
#   the server reloads its vehicles from the save (the wreck is back, still wrecked); last, at a gas station, an empty can
#   is filled with a hand pump and fuel pumped into an empty motorbike.
# Passes when: the client passes; the server logged the seat changes, at least three finished vehicle jobs, the wreck, the
# drone landing out of range and shot down, and the reload; and refused no honest drive moves (a few are allowed for lag).#   Scripts\RunVehicleTest.ps1
. "$PSScriptRoot\Common.ps1"

$AccountsDir = Join-Path $LogDir 'Vehicle_Accounts'
$ZoneSave = Join-Path $LogDir 'Vehicle_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Vehicle_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'Vehicle_Server.log'
$ClientLog = Join-Path $LogDir 'Vehicle_Client0.log'

try {
    Remove-Item $ServerLog, $ClientLog -ErrorAction SilentlyContinue
    $ServerArgs = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog",
        "-SVAccountsDir=`"$AccountsDir`"", "-SVZoneSave=`"$ZoneSave`"", '-SVZoneFresh', '-SVSpawnZone=1,2', '-SVLifeStatsSeconds=15')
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
        '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckVehicle', '-SVNetCheckTimeout=900')
    $Client = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Client
    $Deadline = (Get-Date).AddMinutes(17)
    while (-not $Client.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    if (-not $Client.HasExited) { Stop-Process -Id $Client.Id -Force }
    $R = if (Test-Path $ClientLog) { Select-String -Path $ClientLog -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host "Client: $Text"
    if ($Text -notmatch 'PASS') { $Failures += 'client' }

    $Seats = @(Select-String -Path $ServerLog -Pattern 'SVVehicleSeat: ')
    $Jobs = @(Select-String -Path $ServerLog -Pattern 'SVVehicleJob: \S+ (poured|fitted|repaired|pumped|filled|took).*' | ForEach-Object { $_.Matches[0].Value })
    $Wrecked = @(Select-String -Path $ServerLog -Pattern 'SVVehicleWrecked')
    $Rams = @(Select-String -Path $ServerLog -Pattern 'SVVehicleRam')
    $Refused = @(Select-String -Path $ServerLog -Pattern 'SVVehicleRefused')
    $Range = @(Select-String -Path $ServerLog -Pattern 'SVDrone: .*landed.*range')
    $Shot = @(Select-String -Path $ServerLog -Pattern 'SVDrone: .*shot down')
    $Reload = @(Select-String -Path $ServerLog -Pattern 'SVVehicles: reloaded from the save: [1-9]')
    $Placed = @(Select-String -Path $ServerLog -Pattern 'SVVehicles: zone .* gen \d+: [1-9]\d* vehicle')
    Write-Host ("Server: {0} seat change(s); {1} job(s) [{2}]; {3} wreck(s); {4} ram(s); {5} refused move(s); drone out of range {6}, shot down {7}; reload {8}; zones with vehicles {9}" -f `
        $Seats.Count, $Jobs.Count, ($Jobs -join '; '), $Wrecked.Count, $Rams.Count, $Refused.Count, $Range.Count, $Shot.Count, $Reload.Count, $Placed.Count)
    if ($Seats.Count -lt 3) { $Failures += 'fewer than three seat changes on the server' }
    if (-not ($Jobs -match 'filled a fuel can')) { $Failures += 'no fuel can filled at a gas station' }
    if (-not ($Jobs -match 'pumped')) { $Failures += 'no fuel pumped at a gas station' }
    if ($Jobs.Count -lt 3) { $Failures += 'fewer than three finished vehicle jobs on the server' }
    if ($Rams.Count -lt 1) { $Failures += 'no ram on the server' }
    if ($Wrecked.Count -lt 1) { $Failures += 'no wreck on the server' }
    if ($Range.Count -lt 1) { $Failures += 'no drone landing out of range on the server' }
    if ($Shot.Count -lt 1) { $Failures += 'no drone shot down on the server' }
    if ($Reload.Count -lt 1) { $Failures += 'no vehicle reload on the server' }
    if ($Placed.Count -lt 1) { $Failures += 'no zone got vehicles on its spots' }
    if ($Refused.Count -gt 5) { $Failures += "the server refused $($Refused.Count) drive moves" }} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'VEHICLE TEST PASSED'; exit 0 }
Write-Host "VEHICLE TEST FAILED: $($Failures -join '; ')"; exit 1