# M6.8 art and audio hookups test (GAME_SPEC 12, 13, 13.1). Server + one client (SVNetCheckCues.cpp) in zone (1, 2).
#   The client hears a stage 3 Echo by its own sound (with a subtitle saying where), gets the server's gunshot and hit cues
#   with a muzzle flash, hears a blast and the rubble that falls (with dust), runs a car's engine loop, and hears the
#   ambient sound dull in a Fade.
# The client runs with its audio device on but muted (au.MuteAudio 1), so real playback is checked without noise;
# -NoSound runs it like the other tests (cues are still counted).
# Passes when: the client passes, and no cue the server sent was missing from visuals.json.
#   Scripts\RunCueTest.ps1 [-NoSound]
param([switch]$NoSound)
. "$PSScriptRoot\Common.ps1"

$AccountsDir = Join-Path $LogDir 'Cue_Accounts'
$ZoneSave = Join-Path $LogDir 'Cue_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Cue_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'Cue_Server.log'
$ClientLog = Join-Path $LogDir 'Cue_Client0.log'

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
    $Sound = if ($NoSound) { @('-nosound') } else { @('-ExecCmds="au.MuteAudio 1"') }
    $ClientArgs = @($UProject, "127.0.0.1:$($Port)?SVAccount=netc0", '-game', '-nullrhi') + $Sound + @('-unattended', "-abslog=$ClientLog",
        '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckCues', '-SVNetCheckTimeout=600')
    $Client = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Client
    $Deadline = (Get-Date).AddMinutes(11)
    while (-not $Client.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    if (-not $Client.HasExited) { Stop-Process -Id $Client.Id -Force }
    $R = if (Test-Path $ClientLog) { Select-String -Path $ClientLog -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host "Client: $Text"
    if ($Text -notmatch 'PASS') { $Failures += 'client' }
    $Summary = Select-String -Path $ClientLog -Pattern 'SVCueSummary: (.*)' | Select-Object -Last 1
    if ($Summary) { Write-Host "Client: $($Summary.Matches[0].Groups[1].Value)" }

    $Missing = @(Select-String -Path $ServerLog, $ClientLog -Pattern "SVCue: no cue '([^']+)'" | ForEach-Object { $_.Matches[0].Groups[1].Value } | Sort-Object -Unique)
    if ($Missing.Count -gt 0) { $Failures += "cue(s) missing from visuals.json: $($Missing -join ', ')" }
    $Bad = @(Select-String -Path $ClientLog -Pattern 'SVCue: (sound|effect) .*cannot load' | Select-Object -First 3)
    if ($Bad.Count -gt 0) { $Failures += "asset(s) that do not load: $(($Bad | ForEach-Object { $_.Line }) -join ' | ')" }
} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'CUE TEST PASSED'; exit 0 }
Write-Host "CUE TEST FAILED: $($Failures -join '; ')"; exit 1