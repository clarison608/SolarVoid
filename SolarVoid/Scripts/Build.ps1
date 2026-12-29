# Builds the editor target (game code for editor, -game clients and the editor-hosted dedicated server).
# The editor must be closed: Live Coding cannot add modules or change headers safely.
#   Scripts\Build.ps1 [-Configuration Development|DebugGame]
param([string]$Configuration = 'Development')
. "$PSScriptRoot\Common.ps1"

& $BuildBat SolarVoidEditor Win64 $Configuration "-Project=$UProject" -WaitMutex -NoHotReloadFromIDE
if ($LASTEXITCODE -ne 0) { Write-Error "Build failed (exit $LASTEXITCODE)"; exit $LASTEXITCODE }
Write-Host "Build succeeded."
