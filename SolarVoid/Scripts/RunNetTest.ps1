# Milestone 0 network test: one dedicated server and two clients.
# Each client walks in a circle and must see the OTHER client's character move (via the server).
# Pass = both clients log "SVNetCheck RESULT: PASS".
#   Scripts\RunNetTest.ps1            headless clients (-nullrhi), fastest
#   Scripts\RunNetTest.ps1 -Rendered  visible windows + a screenshot from each client
param([switch]$Rendered, [int]$Seconds = 40)
. "$PSScriptRoot\Common.ps1"

$Port = Get-ServerPort
$ServerLog = Join-Path $LogDir 'NetTest_Server.log'
$ServerArgs = @($UProject, $DevMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', "-abslog=$ServerLog")
Remove-Item $ServerLog -ErrorAction SilentlyContinue
$ServerProc = Start-Process -FilePath $EditorCmd -ArgumentList $ServerArgs -PassThru -WindowStyle Hidden

# Wait for the server to finish loading the map.
$Deadline = (Get-Date).AddMinutes(4)
while (-not ((Test-Path $ServerLog) -and (Select-String -Path $ServerLog -Pattern 'SolarVoid server ready' -Quiet))) {
    if ($ServerProc.HasExited) { Write-Error "Server exited early (code $($ServerProc.ExitCode)). See $ServerLog"; exit 1 }
    if ((Get-Date) -gt $Deadline) { Stop-Process -Id $ServerProc.Id -Force; Write-Error "Server did not start. See $ServerLog"; exit 1 }
    Start-Sleep -Seconds 2
}
Write-Host "Server ready on port $Port (pid $($ServerProc.Id))."

$Clients = @()
foreach ($I in 0, 1) {
    $Log = Join-Path $LogDir "NetTest_Client$I.log"
    Remove-Item $Log -ErrorAction SilentlyContinue
    $Common = @($UProject, "127.0.0.1:$Port", '-game', '-SVNetCheck', '-SVNetCheckRemotes=1', "-SVNetCheckSeconds=$Seconds", '-nosound', '-unattended', "-abslog=$Log")
    if ($Rendered) {
        $ClientArgs = $Common + @('-windowed', '-ResX=960', '-ResY=540', "-WinX=$(20 + 980 * $I)", '-WinY=60', '-SVNetCheckShot')
        $Exe = $Editor
    } else {
        $ClientArgs = $Common + @('-nullrhi')
        $Exe = $EditorCmd
    }
    $Clients += [pscustomobject]@{ Index = $I; Log = $Log; Proc = (Start-Process -FilePath $Exe -ArgumentList $ClientArgs -PassThru -WindowStyle $(if ($Rendered) { 'Normal' } else { 'Hidden' })) }
}

# Wait for both clients to finish (they quit themselves after the check).
$Deadline = (Get-Date).AddMinutes(6)
while (($Clients | Where-Object { -not $_.Proc.HasExited }).Count -gt 0) {
    if ((Get-Date) -gt $Deadline) { Write-Warning "Clients timed out."; break }
    Start-Sleep -Seconds 2
}

$AllPassed = $true
foreach ($C in $Clients) {
    if (-not $C.Proc.HasExited) { Stop-Process -Id $C.Proc.Id -Force }
    $Result = if (Test-Path $C.Log) { Select-String -Path $C.Log -Pattern 'SVNetCheck RESULT: .*' | Select-Object -Last 1 } else { $null }
    $Line = if ($Result) { $Result.Matches[0].Value } else { 'SVNetCheck RESULT: FAIL - no result in log' }
    Write-Host ("Client {0}: {1}" -f $C.Index, $Line)
    if ($Line -notmatch 'RESULT: PASS') { $AllPassed = $false }
}

$Joined = (Select-String -Path $ServerLog -Pattern 'Player joined' -ErrorAction SilentlyContinue).Count
Write-Host "Server saw $Joined player join(s)."
if (-not $ServerProc.HasExited) { Stop-Process -Id $ServerProc.Id -Force }

if ($Rendered) {
    $Shots = Get-ChildItem (Join-Path $ProjectDir 'Saved\Screenshots') -Recurse -Filter 'SVNetCheck_*.png' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 2
    foreach ($S in $Shots) { Write-Host "Screenshot: $($S.FullName)" }
}

if ($AllPassed -and $Joined -ge 2) { Write-Host 'NET TEST PASSED'; exit 0 }
Write-Host 'NET TEST FAILED'; exit 1
