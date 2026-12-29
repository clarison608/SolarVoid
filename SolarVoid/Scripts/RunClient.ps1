# Starts a game client in a window and connects it to a server.
#   Scripts\RunClient.ps1 [-Server 127.0.0.1] [-Index 0]
# Index places the window (0 = left, 1 = right) so two clients fit side by side.
param([string]$Server = '127.0.0.1', [int]$Index = 0, [string[]]$Extra = @())
. "$PSScriptRoot\Common.ps1"

$Port = Get-ServerPort
$Log = Join-Path $LogDir "Client$Index.log"
$ArgList = @($UProject, "$($Server):$Port", '-game', '-windowed', '-ResX=960', '-ResY=540', "-WinX=$(20 + 980 * $Index)", '-WinY=60', '-log', "-abslog=$Log") + $Extra
Start-Process -FilePath $Editor -ArgumentList $ArgList -PassThru
