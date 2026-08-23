[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$taskTestDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$taskRepositoryRoot = Split-Path -Parent $taskTestDirectory
$taskMaintenancePath = Join-Path -Path $taskRepositoryRoot -ChildPath 'installer\winfire-maintenance.ps1'

$taskTokens = $null
$taskParseErrors = $null
$taskMaintenanceAst = [System.Management.Automation.Language.Parser]::ParseFile(
    $taskMaintenancePath,
    [ref]$taskTokens,
    [ref]$taskParseErrors)
if ($taskParseErrors.Count -ne 0) {
    throw "Maintenance script has parse errors: $($taskParseErrors[0].Message)"
}

$taskNativeSourceAssignment = $taskMaintenanceAst.Find(
    {
        param($taskNode)
        $taskNode -is [System.Management.Automation.Language.AssignmentStatementAst] -and
            $taskNode.Left -is [System.Management.Automation.Language.VariableExpressionAst] -and
            $taskNode.Left.VariablePath.UserPath -eq 'NativeSource'
    },
    $true)
if ($null -eq $taskNativeSourceAssignment -or
    $taskNativeSourceAssignment.Right.Expression -isnot [System.Management.Automation.Language.StringConstantExpressionAst]) {
    throw 'Could not find the native source in the maintenance script'
}

$taskNativeSource = $taskNativeSourceAssignment.Right.Expression.Value
if ($taskNativeSource -notmatch 'ScheduleDeleteOnReboot\s*\(string existingPath\)') {
    throw 'Native deferred-delete wrapper is missing'
}
$taskMaintenanceSource = Get-Content -Raw -LiteralPath $taskMaintenancePath
if ($taskMaintenanceSource -match 'NativeMethods\]::MoveFileEx\([^\r\n]*\$null') {
    throw 'PowerShell must not pass $null through a managed string parameter to MoveFileEx'
}

if (-not ('WinFireInstaller.NativeMethods' -as [type])) {
    Add-Type -TypeDefinition $taskNativeSource
}
$taskMissingPath = Join-Path -Path ([System.IO.Path]::GetTempPath()) -ChildPath (
    'winfire-missing-' + [guid]::NewGuid().ToString('N') + '.tmp')
if (Test-Path -LiteralPath $taskMissingPath) {
    throw "Unexpected test-path collision: $taskMissingPath"
}

$taskNativeError = [WinFireInstaller.NativeMethods]::ScheduleDeleteOnReboot($taskMissingPath)
if ($taskNativeError -eq 0) {
    throw 'Scheduling deletion unexpectedly succeeded for a missing source'
}
if ($taskNativeError -eq 3) {
    throw 'Deferred deletion still passed an empty destination instead of a native NULL pointer'
}

Write-Output 'Maintenance deferred-delete tests passed'
