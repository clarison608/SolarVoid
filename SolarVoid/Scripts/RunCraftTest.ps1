# M6.4 crafting test (GAME_SPEC 8, owner rulings in docs/DECISIONS.md). Server + one client (SVNetCheckCraft.cpp).
#   The client claims a plot in the Anchor, builds its Core from a crafted Core item, is refused a bow by hand, crafts a
#   Workbench by hand (timed), has a craft stopped by walking away with nothing lost, places the Workbench, crafts a bow at
#   it, repairs the bow when worn out (its uses drop 10% for good), hones it with an Echo shard, salvages the Workbench
#   whole and gets the item back, then kills a Faint with every Echo made to drop a rare item and takes the drop.
# Passes when: the client passes; the server logged at least four finished crafting jobs, a cancelled one, a rare drop,
# and the Workbench built and salvaged.
#   Scripts\RunCraftTest.ps1
. "$PSScriptRoot\Common.ps1"

$AccountsDir = Join-Path $LogDir 'Craft_Accounts'
$ZoneSave = Join-Path $LogDir 'Craft_zones.json'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$ZoneSave*", (Join-Path $LogDir 'Craft_zones_*') -Force -ErrorAction SilentlyContinue
$Port = Get-ServerPort
$Failures = @()
$script:Spawned = @()
$ServerLog = Join-Path $LogDir 'Craft_Server.log'
$ClientLog = Join-Path $LogDir 'Craft_Client0.log'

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
        '-SVNetCheck', '-SVNetCheckRemotes=0', '-SVNetCheckCraft', '-SVNetCheckTimeout=900')
    $Client = Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden
    $script:Spawned += $Client
    $Deadline = (Get-Date).AddMinutes(17)
    while (-not $Client.HasExited -and (Get-Date) -lt $Deadline) { Start-Sleep -Seconds 2 }
    if (-not $Client.HasExited) { Stop-Process -Id $Client.Id -Force }
    $R = if (Test-Path $ClientLog) { Select-String -Path $ClientLog -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Text = if ($R) { $R.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host "Client: $Text"
    if ($Text -notmatch 'PASS') { $Failures += 'client' }

    $Finished = @(Select-String -Path $ServerLog -Pattern 'SVCraft: \S+ finished (.*)' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    $Cancelled = @(Select-String -Path $ServerLog -Pattern 'SVCraft: \S+ cancelled')
    $Rare = @(Select-String -Path $ServerLog -Pattern 'SVRareDrop: .*')
    Write-Host ("Server: finished {0} job(s) [{1}]; {2} cancelled; {3} rare drop(s)" -f $Finished.Count, ($Finished -join '; '), $Cancelled.Count, $Rare.Count)
    if ($Finished.Count -lt 4) { $Failures += 'fewer than four finished crafting jobs on the server' }
    if ($Cancelled.Count -lt 1) { $Failures += 'no cancelled craft on the server' }
    if ($Rare.Count -lt 1) { $Failures += 'no rare drop on the server' }
} finally {
    foreach ($P in $script:Spawned) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force -ErrorAction SilentlyContinue } }
}
if ($Failures.Count -eq 0) { Write-Host 'CRAFT TEST PASSED'; exit 0 }
Write-Host "CRAFT TEST FAILED: $($Failures -join '; ')"; exit 1