# M6.6 survivor test (owner rulings in docs/DECISIONS.md). Server + one client (SVNetCheckSurvivor.cpp).
#   In the Anchor on a claimed plot the client talks (E) to a survivor carrying a knife: one ration is not enough for it,
#   two are; asked to join at alignment -500 the survivor refuses (and says "later" when asked again at once). At 1000 a
#   second survivor joins, is given a pistol and rounds for free, has Catalyst spent on health and damage, follows the
#   client, shoots a Faint dead, is sent home to the plot, and is dismissed. A third survivor gathers rations dropped
#   near them.
# Passes when: the client passes, and the server logged the refused and accepted trades, the refusal and the joining, the
# training, the recruit's kill, the trip home, the gathering and the dismissal.
#   Scripts\RunSurvivorTest.ps1
. "$PSScriptRoot\Common.ps1"

$AccountsDir = Join-Path $LogDir 'Survivor_Accounts'
$ZoneSave = Join-Path $LogDir 'Survivor_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Survivor_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'Survivor_Server.log'
$ClientLog = Join-Path $LogDir 'Survivor_Client0.log'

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
        '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckSurvivor', '-SVNetCheckTimeout=900')
    $Client = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Client
    $Deadline = (Get-Date).AddMinutes(17)
    while (-not $Client.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    if (-not $Client.HasExited) { Stop-Process -Id $Client.Id -Force }
    $R = if (Test-Path $ClientLog) { Select-String -Path $ClientLog -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host "Client: $Text"
    if ($Text -notmatch 'PASS') { $Failures += 'client' }

    $Checks = [ordered]@{
        'trade refused'   = 'SVSurvivors: .* trade refused'
        'trade accepted'  = 'SVSurvivors: .* traded: gave 2 ration, took 1 knife'
        'join refused'    = 'SVSurvivors: .* asked to join at alignment -500.* refused'
        'joined'          = 'SVSurvivors: .* asked to join at alignment 1000.* joined'
        'gift to recruit' = 'SVSurvivors: .* traded: gave 1 pistol, 24 pistol_ammo, took nothing .*own recruit'
        'trained'         = 'SVSurvivors: .* trained damage to 1'
        'recruit kill'    = 'SVSurvivors: .* recruit of .* killed a stage 1 Echo'
        'sent home'       = 'SVSurvivors: .* goes home to'
        'gathered'        = 'SVSurvivors: .* took [1-9]\d* item\(s\)'
        'dismissed'       = 'SVSurvivors: .* dismissed'
    }
    $Found = @()
    foreach ($Name in $Checks.Keys) {
        if (Select-String -Path $ServerLog -Pattern $Checks[$Name] -Quiet) { $Found += $Name } else { $Failures += "server log has no '$Name'" }
    }
    $Refused = @(Select-String -Path $ServerLog -Pattern 'SVRequestRefused')
    Write-Host ("Server: seen {0} of {1} [{2}]; {3} refused request(s)" -f $Found.Count, $Checks.Count, ($Found -join ', '), $Refused.Count)
    if ($Refused.Count -gt 2) { $Failures += "the server refused $($Refused.Count) requests" }
} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'SURVIVOR TEST PASSED'; exit 0 }
Write-Host "SURVIVOR TEST FAILED: $($Failures -join '; ')"; exit 1
