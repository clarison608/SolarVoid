# Runs the automation tests headless and reports pass/fail per test.
#   Scripts\RunTests.ps1 [-Filter SolarVoid]      (e.g. -Filter SolarVoid.Core)
param([string]$Filter = 'SolarVoid')
. "$PSScriptRoot\Common.ps1"

$Log = Join-Path $LogDir 'Tests.log'
$Report = Join-Path $LogDir 'TestReport'
Remove-Item $Log -ErrorAction SilentlyContinue
Remove-Item $Report -Recurse -ErrorAction SilentlyContinue

# Do not add -NoShaderCompile: the headless editor then crashes on its first frame ("Null assigned to TNotNull").
$ArgList = @(
    $UProject,
    "`"-ExecCmds=Automation RunTests $Filter`"",
    '"-TestExit=Automation Test Queue Empty"',
    "-ReportExportPath=$Report",
    '-unattended', '-nullrhi', '-nosound', '-nosplash',
    "-abslog=$Log"
)
$Proc = Start-Process -FilePath $EditorCmd -ArgumentList $ArgList -NoNewWindow -PassThru -Wait

$Index = Join-Path $Report 'index.json'
if (-not (Test-Path $Index)) {
    Write-Error "No test report written (editor exit $($Proc.ExitCode)). See $Log"
    exit 1
}
# The report is UTF-8 with a BOM.
$Json = [System.IO.File]::ReadAllText($Index) | ConvertFrom-Json
$Failed = 0
foreach ($Test in $Json.tests) {
    $State = $Test.state
    if ($State -ne 'Success') { $Failed++ }
    Write-Host ("{0,-8} {1}" -f $State, $Test.fullTestPath)
    foreach ($Entry in $Test.entries) {
        if ($Entry.event.type -eq 'Error') { Write-Host "         ERROR: $($Entry.event.message)" }
    }
}
Write-Host ("{0} tests, {1} passed, {2} failed. Log: {3}" -f $Json.tests.Count, ($Json.tests.Count - $Failed), $Failed, $Log)
if ($Json.tests.Count -eq 0) { Write-Error "No tests matched '$Filter'"; exit 1 }
exit $(if ($Failed -gt 0) { 1 } else { 0 })
