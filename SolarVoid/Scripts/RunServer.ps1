# Starts a dedicated server (the editor binary in -server mode; the launcher engine cannot build a Server target).
# The port comes from Data/server.json. Ctrl+C or close the window to stop it.
#   Scripts\RunServer.ps1 [-Map /Game/Maps/L_World] [-Background] [-Extra '-SVZoneFresh']
param([string]$Map = '', [switch]$Background, [string[]]$Extra = @())
. "$PSScriptRoot\Common.ps1"
if (-not $Map) { $Map = $WorldMap }

$Port = Get-ServerPort
$Log = Join-Path $LogDir 'Server.log'
$ArgList = @($UProject, $Map, '-server', "-port=$Port", '-log', '-unattended', '-nosound', "-abslog=$Log") + $Extra
Write-Host "Dedicated server on port $Port, map $Map. Log: $Log"
if ($Background) {
    Start-Process -FilePath $EditorCmd -ArgumentList $ArgList -PassThru
} else {
    & $EditorCmd @ArgList
}
