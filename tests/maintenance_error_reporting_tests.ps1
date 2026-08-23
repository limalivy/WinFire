[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$taskTestDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$taskRepositoryRoot = Split-Path -Parent $taskTestDirectory
$taskMaintenancePath = Join-Path -Path $taskRepositoryRoot -ChildPath 'installer\winfire-maintenance.ps1'
$taskWindowsPowerShell = Join-Path -Path $env:SystemRoot -ChildPath (
    'System32\WindowsPowerShell\v1.0\powershell.exe')

$taskTemporaryParent = [System.IO.Path]::GetFullPath([System.IO.Path]::GetTempPath()).TrimEnd('\')
$taskTemporaryDirectory = Join-Path -Path $taskTemporaryParent -ChildPath (
    'winfire-maintenance-result-test-' + [guid]::NewGuid().ToString('N'))
$taskTemporaryDirectory = [System.IO.Path]::GetFullPath($taskTemporaryDirectory)
if (-not [string]::Equals(
    [System.IO.Path]::GetDirectoryName($taskTemporaryDirectory).TrimEnd('\'),
    $taskTemporaryParent,
    [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Unsafe temporary test directory: $taskTemporaryDirectory"
}

[void][System.IO.Directory]::CreateDirectory($taskTemporaryDirectory)
try {
    $taskInstallDirectory = Join-Path -Path $taskTemporaryDirectory -ChildPath 'install'
    $taskAppDataDirectory = Join-Path -Path $taskTemporaryDirectory -ChildPath 'roaming'
    $taskLocalAppDataDirectory = Join-Path -Path $taskTemporaryDirectory -ChildPath 'local'
    [void][System.IO.Directory]::CreateDirectory($taskInstallDirectory)
    [void][System.IO.Directory]::CreateDirectory($taskAppDataDirectory)
    [void][System.IO.Directory]::CreateDirectory($taskLocalAppDataDirectory)
    $taskResultFile = Join-Path -Path $taskLocalAppDataDirectory -ChildPath (
        'WinFire\maintenance-result-' + [guid]::NewGuid().ToString('N') + '.txt')

    $taskOriginalAppData = $env:APPDATA
    $taskOriginalLocalAppData = $env:LOCALAPPDATA
    try {
        $env:APPDATA = $taskAppDataDirectory
        $env:LOCALAPPDATA = $taskLocalAppDataDirectory
        $taskOutput = & $taskWindowsPowerShell @(
            '-NoLogo',
            '-NoProfile',
            '-NonInteractive',
            '-ExecutionPolicy', 'Bypass',
            '-File', $taskMaintenancePath,
            '-Action', 'CompleteUserInstall',
            '-InstallDir', $taskInstallDirectory,
            '-CurrentTsfDll', 'fire_tsf_0.1.68-rc1.dll',
            '-ResultFile', $taskResultFile) 2>&1
        $taskExitCode = $LASTEXITCODE
    }
    finally {
        $env:APPDATA = $taskOriginalAppData
        $env:LOCALAPPDATA = $taskOriginalLocalAppData
    }

    if ($taskExitCode -ne 1) {
        throw "Expected maintenance failure exit code 1, got ${taskExitCode}: $taskOutput"
    }
    if (-not (Test-Path -LiteralPath $taskResultFile -PathType Leaf)) {
        throw 'Maintenance failure result file was not created'
    }
    $taskFailureDetail = [System.IO.File]::ReadAllText($taskResultFile)
    if ($taskFailureDetail -notmatch 'Interactive-user TSF registration failed \(regsvr32 exit code [1-9][0-9]*\)') {
        throw "Maintenance failure detail was not preserved: $taskFailureDetail"
    }
}
finally {
    if (Test-Path -LiteralPath $taskTemporaryDirectory -PathType Container) {
        Remove-Item -LiteralPath $taskTemporaryDirectory -Recurse -Force -ErrorAction Stop
    }
}

Write-Output 'Maintenance error-reporting tests passed'
