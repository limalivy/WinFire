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
$taskAddTypeStatement = $taskMaintenanceAst.Find(
    {
        param($taskNode)
        $taskNode -is [System.Management.Automation.Language.IfStatementAst] -and
            $taskNode.Extent.Text.Contains('WinFireInstaller.NativeMethods') -and
            $taskNode.Extent.Text.Contains('Add-Type')
    },
    $true)
if ($null -eq $taskNativeSourceAssignment -or $null -eq $taskAddTypeStatement) {
    throw 'Could not find the native source compiler statements in the maintenance script'
}

$taskNsisPluginCandidates = @(
    (Join-Path -Path $env:LOCALAPPDATA -ChildPath 'Programs\NSIS\Plugins\x86-unicode\System.dll'),
    (Join-Path -Path $env:LOCALAPPDATA -ChildPath 'Programs\NSIS\Plugins\x86-ansi\System.dll'),
    (Join-Path -Path ${env:ProgramFiles(x86)} -ChildPath 'NSIS\Plugins\x86-unicode\System.dll'),
    (Join-Path -Path ${env:ProgramFiles(x86)} -ChildPath 'NSIS\Plugins\x86-ansi\System.dll'),
    (Join-Path -Path $env:ProgramFiles -ChildPath 'NSIS\Plugins\x86-unicode\System.dll'),
    (Join-Path -Path $env:ProgramFiles -ChildPath 'NSIS\Plugins\x86-ansi\System.dll')
)
$taskNsisSystemPlugin = $taskNsisPluginCandidates |
    Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
    Select-Object -First 1
if ([string]::IsNullOrWhiteSpace($taskNsisSystemPlugin)) {
    throw 'NSIS System.dll was not found; install NSIS 3 before running this test'
}

$taskTemporaryParent = [System.IO.Path]::GetFullPath([System.IO.Path]::GetTempPath()).TrimEnd('\')
$taskTemporaryDirectory = Join-Path -Path $taskTemporaryParent -ChildPath (
    'winfire-add-type-test-' + [guid]::NewGuid().ToString('N'))
$taskTemporaryDirectory = [System.IO.Path]::GetFullPath($taskTemporaryDirectory)
if (-not [string]::Equals(
    [System.IO.Path]::GetDirectoryName($taskTemporaryDirectory).TrimEnd('\'),
    $taskTemporaryParent,
    [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Unsafe temporary test directory: $taskTemporaryDirectory"
}

[void][System.IO.Directory]::CreateDirectory($taskTemporaryDirectory)
try {
    Copy-Item -LiteralPath $taskNsisSystemPlugin -Destination (
        Join-Path -Path $taskTemporaryDirectory -ChildPath 'System.dll') -ErrorAction Stop

    $taskChildScriptPath = Join-Path -Path $taskTemporaryDirectory -ChildPath 'compile-native-source.ps1'
    $taskChildScript = @"
[CmdletBinding()]
param([Parameter(Mandatory = `$true)][string]`$CollisionDirectory)
`$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath `$CollisionDirectory
[Environment]::CurrentDirectory = `$CollisionDirectory
$($taskNativeSourceAssignment.Extent.Text)
$($taskAddTypeStatement.Extent.Text)
"@
    [System.IO.File]::WriteAllText($taskChildScriptPath, $taskChildScript)

    $taskWindowsPowerShell = Join-Path -Path $env:SystemRoot -ChildPath (
        'System32\WindowsPowerShell\v1.0\powershell.exe')
    $taskPowerShellArguments = @(
        '-NoLogo',
        '-NoProfile',
        '-NonInteractive',
        '-ExecutionPolicy', 'Bypass',
        '-File', $taskChildScriptPath,
        '-CollisionDirectory', $taskTemporaryDirectory)
    $taskChildOutput = & $taskWindowsPowerShell @taskPowerShellArguments 2>&1
    $taskChildExitCode = $LASTEXITCODE
    if ($taskChildExitCode -ne 0) {
        throw "Native Add-Type failed beside NSIS System.dll (exit $taskChildExitCode): $taskChildOutput"
    }
}
finally {
    if (Test-Path -LiteralPath $taskTemporaryDirectory -PathType Container) {
        Remove-Item -LiteralPath $taskTemporaryDirectory -Recurse -Force -ErrorAction Stop
    }
}

Write-Output 'Maintenance Add-Type collision test passed'
