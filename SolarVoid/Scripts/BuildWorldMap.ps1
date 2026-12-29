# Creates /Game/Maps/L_World by running Scripts/BuildWorldMap.py in a headless editor. Close the editor first.
. "$PSScriptRoot\Common.ps1"

$Script = Join-Path $PSScriptRoot 'BuildWorldMap.py'
$Log = Join-Path $LogDir 'BuildWorldMap.log'
$ArgList = @($UProject, "-ExecutePythonScript=`"$Script`"", '-unattended', '-nullrhi', '-nosound', '-nosplash', "-abslog=$Log")
$Proc = Start-Process -FilePath $EditorCmd -ArgumentList $ArgList -NoNewWindow -PassThru -Wait
$Saved = Select-String -Path $Log -Pattern 'BuildWorldMap: saved' -Quiet
if (-not $Saved) { Write-Error "Map was not saved (exit $($Proc.ExitCode)). See $Log"; exit 1 }
Write-Host "Created $WorldMap"
