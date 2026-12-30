# Soak test (GAME_SPEC 11.5, Milestone 1): a dedicated server and two idle clients for an hour while zones
# collapse and rebuild over and over. Runs on a copy of Data/ with a faster time scale so zones swap often.
# Pass = no process exits early, every rebuild matches on the clients, memory does not keep growing, and (M2) the
# life simulation never breaks its speed, water or level-change audits and every Echo traces back to its origin.
#   Scripts\RunSoak.ps1                       60 minutes at time scale 720 (a Town lives 2 minutes)
#   Scripts\RunSoak.ps1 -Minutes 10 -TimeScale 1440
param([int]$Minutes = 60, [double]$TimeScale = 720)
. "$PSScriptRoot\Common.ps1"

# Soak data: identical to Data/ except the time scale.
$SoakData = Join-Path $ProjectDir 'Saved\SoakData'
Remove-Item $SoakData -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item (Join-Path $ProjectDir 'Data') $SoakData -Recurse
$ServerJsonPath = Join-Path $SoakData 'server.json'
$ServerJson = Get-Content $ServerJsonPath -Raw | ConvertFrom-Json
$ServerJson.time_scale = $TimeScale
$ServerJson | ConvertTo-Json -Depth 10 | Set-Content -Path $ServerJsonPath -Encoding utf8
# M3: idle soak players must not starve of Stability at this time scale (they would die every few seconds).
$PlayerJsonPath = Join-Path $SoakData 'player.json'
$PlayerJson = Get-Content $PlayerJsonPath -Raw | ConvertFrom-Json
$PlayerJson.survival.stability_minutes_to_empty_scaled = 100000000
$PlayerJson | ConvertTo-Json -Depth 10 | Set-Content -Path $PlayerJsonPath -Encoding utf8
$AccountsDir = Join-Path $LogDir 'Soak_Accounts'
Remove-Item $AccountsDir -Recurse -Force -ErrorAction SilentlyContinue

$Port = Get-ServerPort
$ServerLog = Join-Path $LogDir 'Soak_Server.log'
$Csv = Join-Path $LogDir 'Soak_Memory.csv'
Remove-Item $ServerLog, $Csv -ErrorAction SilentlyContinue
$DataArg = "-SVDataDir=`"$SoakData`""
$ServerArgs = @($UProject, $WorldMap, '-server', "-port=$Port", '-unattended', '-nosound', '-nullrhi', $DataArg, '-SVZoneFresh', '-SVAutoRespawn', "-SVAccountsDir=`"$AccountsDir`"",
    "-SVZoneSave=`"$(Join-Path $LogDir 'Soak_zones.json')`"", "-abslog=$ServerLog")
$Server = Start-Process -FilePath $EditorCmd -ArgumentList $ServerArgs -PassThru -WindowStyle Hidden

$Deadline = (Get-Date).AddMinutes(4)
while (-not ((Test-Path $ServerLog) -and (Select-String -Path $ServerLog -Pattern 'SolarVoid zones ready' -Quiet))) {
    if ($Server.HasExited) { Write-Error "Server exited early (code $($Server.ExitCode)). See $ServerLog"; exit 1 }
    if ((Get-Date) -gt $Deadline) { Stop-Process -Id $Server.Id -Force; Write-Error "Server did not start. See $ServerLog"; exit 1 }
    Start-Sleep -Seconds 2
}
Write-Host "Server ready (pid $($Server.Id)); soaking for $Minutes minute(s) at time scale $TimeScale."

$Clients = @()
foreach ($I in 0, 1) {
    $Log = Join-Path $LogDir "Soak_Client$I.log"
    Remove-Item $Log -ErrorAction SilentlyContinue
    $ClientArgs = @($UProject, "127.0.0.1:$($Port)?SVAccount=soak$I", '-game', '-nullrhi', '-nosound', '-unattended', $DataArg, "-abslog=$Log")
    $Clients += [pscustomobject]@{ Index = $I; Log = $Log; Proc = (Start-Process -FilePath $EditorCmd -ArgumentList $ClientArgs -PassThru -WindowStyle Hidden) }
}

'minute,server_mb,client0_mb,client1_mb' | Set-Content -Path $Csv
$Crashed = @()
$End = (Get-Date).AddMinutes($Minutes)
$Minute = 0
while ((Get-Date) -lt $End) {
    Start-Sleep -Seconds 60
    $Minute++
    $Row = @($Minute)
    foreach ($P in @($Server) + @($Clients | ForEach-Object { $_.Proc })) {
        $P.Refresh()
        $Row += if ($P.HasExited) { 'exited' } else { [math]::Round($P.WorkingSet64 / 1MB, 1) }
    }
    ($Row -join ',') | Add-Content -Path $Csv
    Write-Host ("minute {0}: server {1} MB, clients {2} / {3} MB" -f $Row[0], $Row[1], $Row[2], $Row[3])
    if ($Row -contains 'exited') { $Crashed += "minute $Minute"; break }
}

# Stop only the processes this script started.
foreach ($P in @($Server) + @($Clients | ForEach-Object { $_.Proc })) { if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force } }

# Results.
$Rows = Import-Csv $Csv
$Soak = Select-String -Path $ServerLog -Pattern 'SVSoak (.*)' | ForEach-Object { $_.Matches[0].Groups[1].Value }
$Last = $Soak | Select-Object -Last 1
$Builds = @(Select-String -Path $ServerLog -Pattern 'SVZone built').Count
$Collapses = @(Select-String -Path $ServerLog -Pattern 'SVZone .* collapsed').Count
$Deaths = @(Select-String -Path $ServerLog -Pattern 'SVCollapseDeath').Count
$Dead = @(Select-String -Path $ServerLog -Pattern 'became a (grey|black) zone').Count
$MaxFrame = ($Soak | ForEach-Object { [double]($_ -replace '.*longest_frame_ms=([\d.]+).*', '$1') } | Measure-Object -Maximum).Maximum
$MaxGen = ($Soak | ForEach-Object { [double]($_ -replace '.*longest_generation_ms=([\d.]+).*', '$1') } | Measure-Object -Maximum).Maximum
$MaxBuild = ($Soak | ForEach-Object { [double]($_ -replace '.*longest_build_ms=([\d.]+).*', '$1') } | Measure-Object -Maximum).Maximum
$Mismatch = 0
$Matched = 0
foreach ($C in $Clients) {
    $Mismatch += @(Select-String -Path $C.Log -Pattern 'SVZone client built.* MISMATCH \(' -CaseSensitive -ErrorAction SilentlyContinue).Count
    $Matched += @(Select-String -Path $C.Log -Pattern 'SVZone client built.* MATCH \(' -CaseSensitive -ErrorAction SilentlyContinue).Count
}

# Memory trend: average of the last 10 minutes against minutes 6-15 (after start-up has settled).
function Get-Growth([string]$Column) {
    $Values = $Rows | Where-Object { $_.$Column -ne 'exited' } | ForEach-Object { [pscustomobject]@{ M = [int]$_.minute; V = [double]$_.$Column } }
    $Early = @($Values | Where-Object { $_.M -ge 6 -and $_.M -le 15 } | ForEach-Object V)
    $Late = @($Values | Select-Object -Last 10 | ForEach-Object V)
    if ($Early.Count -eq 0 -or $Late.Count -eq 0) { return $null }
    $E = ($Early | Measure-Object -Average).Average
    $L = ($Late | Measure-Object -Average).Average
    return [pscustomobject]@{ Early = [math]::Round($E, 1); Late = [math]::Round($L, 1); Percent = [math]::Round(100 * ($L - $E) / $E, 1) }
}

Write-Host ''
Write-Host "Zone builds: $Builds, collapses: $Collapses, collapse deaths: $Deaths, fallback dead zones: $Dead"
Write-Host "Client rebuilds matching the server: $Matched, mismatched: $Mismatch"
Write-Host "Longest server frame: $MaxFrame ms; longest generation: $MaxGen ms (budget 10000); longest single build step: $MaxBuild ms"
Write-Host "Last server stats: $Last"

# GAME_SPEC 11.5: longest hitch during a zone swap under 50 ms. Frames that also ran a garbage collection are shown apart,
# because the editor binary (used as server and client until a source-built engine exists) collects far more objects than a cooked build.
function Get-Max([string[]]$Lines, [string]$Field) {
    $Values = @($Lines | Where-Object { $_ -match "$Field=([\d.]+)" } | ForEach-Object { [double]($_ -replace ".*$Field=([\d.]+).*", '$1') })
    if ($Values.Count -eq 0) { return 'n/a' }
    return ($Values | Measure-Object -Maximum).Maximum
}
$ClientSoak = @()
foreach ($C in $Clients) { $ClientSoak += @(Select-String -Path $C.Log -Pattern 'SVClientSoak (.*)' -ErrorAction SilentlyContinue | ForEach-Object { $_.Matches[0].Groups[1].Value }) }
foreach ($Side in @(@{ Name = 'Server'; Lines = $Soak }, @{ Name = 'Clients'; Lines = $ClientSoak })) {
    Write-Host ("{0}: longest swap frame {1} ms, without GC {2} ms; longest GC {3} ms" -f $Side.Name,
        (Get-Max $Side.Lines 'longest_swap_frame_ms'), (Get-Max $Side.Lines 'longest_swap_frame_nogc_ms'), (Get-Max $Side.Lines 'longest_gc_ms'))
}
$Hitches = @(Select-String -Path (@($ServerLog) + @($Clients | ForEach-Object { $_.Log })) -Pattern 'SVHitch' -ErrorAction SilentlyContinue).Count
Write-Host "Frames over 50 ms with a zone swap or GC (SVHitch lines, server + clients): $Hitches"
$Pass = $Crashed.Count -eq 0 -and $Mismatch -eq 0 -and $Collapses -gt 0

# Life simulation (M2): every per-minute SVLife line must be clean.
$LifeLines = @(Select-String -Path $ServerLog -Pattern 'SVLife people=.*' -ErrorAction SilentlyContinue | ForEach-Object { $_.Matches[0].Value })
if ($LifeLines.Count -eq 0) { Write-Host 'Server never logged an SVLife line.'; $Pass = $false }
else {
    $LifeBad = @($LifeLines | Where-Object { $_ -notmatch 'origins=ok' -or $_ -match '(level_violations|speed_violations|actor_speed_violations|water_violations)=[1-9]' })
    $Echoes = @($LifeLines | ForEach-Object { [int]($_ -replace '.*echoes=(\d+).*', '$1') } | Measure-Object -Maximum).Maximum
    $LongestLife = ($LifeLines | ForEach-Object { [double]($_ -replace '.*longest_tick_ms=([\d.]+).*', '$1') } | Measure-Object -Maximum).Maximum
    Write-Host "Life: most Echoes at once $Echoes; longest life simulation tick $LongestLife ms; minutes with a problem: $($LifeBad.Count) of $($LifeLines.Count)"
    Write-Host "Last life stats: $($LifeLines[-1])"
    if ($LifeBad.Count -gt 0) { Write-Host "First problem: $($LifeBad[0])"; $Pass = $false }
}
foreach ($Col in 'server_mb', 'client0_mb', 'client1_mb') {
    $G = Get-Growth $Col
    if ($G) {
        Write-Host ("Memory {0}: {1} MB early -> {2} MB late ({3}%)" -f $Col, $G.Early, $G.Late, $G.Percent)
        if ($G.Percent -gt 10) { $Pass = $false }
    }
}
if ($Crashed.Count -gt 0) { Write-Host "A process exited early ($($Crashed -join ', '))." }
Write-Host "Memory samples: $Csv"
if ($Pass) { Write-Host 'SOAK PASSED'; exit 0 }
Write-Host 'SOAK FAILED'; exit 1
