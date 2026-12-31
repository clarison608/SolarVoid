# M6.3 arsenal test (GAME_SPEC 7.3, 7.4, 8). Server + one client (SVNetCheckArsenal.cpp) in zone (1, 2), outside the Anchor.
#   The client kills a Faint Echo with the bow, the pistol and the shotgun (each use wears the weapon), sees Firearms grow,
#   finds a worn-out pistol will not fire, then uses Blink, Brace, Pulse, Shove, Overclock and Farsight and checks each
#   does what GAME_SPEC 7.3 says, and searches a loot box to train Scavenging.
# Passes when: the client passes; the server logged a bow hit, a shotgun volley (several pellets on one target counted as
# one hit of their sum), a Blink and a Shove that pushed something.
#   Scripts\RunArsenalTest.ps1
. "$PSScriptRoot\Common.ps1"

$AccountsDir = Join-Path $LogDir 'Arsenal_Accounts'
$ZoneSave = Join-Path $LogDir 'Arsenal_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Arsenal_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'Arsenal_Server.log'
$ClientLog = Join-Path $LogDir 'Arsenal_Client0.log'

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
        '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckArsenal', '-SVNetCheckTimeout=900')
    $Client = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Client
    $Deadline = (Get-Date).AddMinutes(17)
    while (-not $Client.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    if (-not $Client.HasExited) { Stop-Process -Id $Client.Id -Force }
    $R = if (Test-Path $ClientLog) { Select-String -Path $ClientLog -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host "Client: $Text"
    if ($Text -notmatch 'PASS') { $Failures += 'client' }

    $Hits = @(Select-String -Path $ServerLog -Pattern 'SVHit: \S+ (\w+) ([\d.]+)')
    $Bow = @($Hits | Where-Object { $_.Matches[0].Groups[1].Value -eq 'bow' }).Count
    $Volleys = @($Hits | Where-Object { $V = [double]$_.Matches[0].Groups[2].Value; $_.Matches[0].Groups[1].Value -like 'firearm_*' -and $V -ge 18 -and ($V % 9) -eq 0 })
    $Blinks = @(Select-String -Path $ServerLog -Pattern 'SVBlink: \S+ moved ([\d.]+) m' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    $Shoves = @(Select-String -Path $ServerLog -Pattern 'SVShove: \S+ pushed ([1-9]\d*)')
    Write-Host ("Server: {0} bow hit(s); {1} shotgun volley(s) of several pellets (largest {2}); Blink moved {3} m; {4} Shove(s) that pushed something" -f $Bow, $Volleys.Count,
        ($Volleys | ForEach-Object { [double]$_.Matches[0].Groups[2].Value } | Measure-Object -Maximum).Maximum, ($Blinks -join ', '), $Shoves.Count)
    if ($Bow -lt 1) { $Failures += 'no bow hit on the server' }
    if ($Volleys.Count -lt 1) { $Failures += 'no shotgun volley counted as one hit' }
    if ($Blinks.Count -lt 1) { $Failures += 'no Blink on the server' }
    if ($Shoves.Count -lt 1) { $Failures += 'no Shove pushed anything' }
} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'ARSENAL TEST PASSED'; exit 0 }
Write-Host "ARSENAL TEST FAILED: $($Failures -join '; ')"; exit 1