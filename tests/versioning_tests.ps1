[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$taskTestDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$taskRepositoryRoot = Split-Path -Parent $taskTestDirectory
. (Join-Path -Path $taskRepositoryRoot -ChildPath 'scripts\version_helpers.ps1')

$taskStable = Get-WinFireVersionInfo -Version '0.1.1'
$taskRc1 = Get-WinFireVersionInfo -Version '0.1.1-rc1'
$taskRc127 = Get-WinFireVersionInfo -Version '255.255.255-rc127'

if ($taskStable.FileVersion -ne '0.1.1.0' -or
    $taskStable.ClsidChannel -ne 0x3B -or
    $taskStable.ProfileChannel -ne 0x2A) {
    throw 'Stable version mapping mismatch'
}
if ($taskRc1.FileVersion -ne '0.1.1.1' -or
    $taskRc1.ClsidChannel -ne 0x81 -or
    $taskRc1.ProfileChannel -ne 0x81) {
    throw 'rc1 version mapping mismatch'
}
if ($taskRc127.FileVersion -ne '255.255.255.127' -or
    $taskRc127.ClsidChannel -ne 0xFF) {
    throw 'rc127 version mapping mismatch'
}

foreach ($taskInvalidVersion in @(
    '0.1.1-rc0',
    '0.1.1-rc128',
    '0.1.1-beta1',
    '00.1.1',
    '0.01.1',
    '0.1.01',
    '0.1.1-rc01',
    '０.1.1',
    '0.1',
    '256.0.0'
)) {
    $taskRejected = $false
    try {
        Get-WinFireVersionInfo -Version $taskInvalidVersion | Out-Null
    }
    catch {
        $taskRejected = $true
    }
    if (-not $taskRejected) {
        throw "Invalid version was accepted: $taskInvalidVersion"
    }
}

$taskMaintenancePath = Join-Path -Path $taskRepositoryRoot -ChildPath 'installer\winfire-maintenance.ps1'
$taskMaintenanceTokens = $null
$taskMaintenanceErrors = $null
$taskMaintenanceAst = [System.Management.Automation.Language.Parser]::ParseFile(
    $taskMaintenancePath,
    [ref]$taskMaintenanceTokens,
    [ref]$taskMaintenanceErrors)
if ($taskMaintenanceErrors.Count -ne 0) {
    throw "Maintenance script has parse errors: $($taskMaintenanceErrors[0].Message)"
}
$taskIdentityFunctionAst = $taskMaintenanceAst.Find(
    {
        param($taskNode)
        $taskNode -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
            $taskNode.Name -eq 'Get-TsfRegistrationIdentity'
    },
    $true)
if ($null -eq $taskIdentityFunctionAst) {
    throw 'Get-TsfRegistrationIdentity was not found in the maintenance script'
}
. ([scriptblock]::Create($taskIdentityFunctionAst.Extent.Text))
$taskStableIdentity = Get-TsfRegistrationIdentity -TsfDllName 'fire_tsf_0.1.1.dll'
$taskRcIdentity = Get-TsfRegistrationIdentity -TsfDllName 'fire_tsf_0.1.1-rc1.dll'
if ($taskStableIdentity.Clsid -ne '{8E9F0B21-3C4D-4E5A-9B7C-1F2A3B000101}' -or
    $taskStableIdentity.Profile -ne '{A1B2C3D4-E5F6-4A7B-8C9D-0E1F2A000101}') {
    throw 'Stable TSF identity mapping mismatch'
}
if ($taskRcIdentity.Clsid -ne '{8E9F0B21-3C4D-4E5A-9B7C-1F2A81000101}' -or
    $taskRcIdentity.Profile -ne '{A1B2C3D4-E5F6-4A7B-8C9D-0E1F81000101}') {
    throw 'RC TSF identity mapping mismatch'
}
foreach ($taskInvalidDllName in @('fire_tsf_0.01.1.dll', 'fire_tsf_0.1.1-rc01.dll')) {
    $taskRejected = $false
    try {
        Get-TsfRegistrationIdentity -TsfDllName $taskInvalidDllName | Out-Null
    }
    catch {
        $taskRejected = $true
    }
    if (-not $taskRejected) {
        throw "Invalid TSF DLL name was accepted: $taskInvalidDllName"
    }
}

$taskTemporaryFile = New-TemporaryFile
try {
    $taskGeneratorPath = Join-Path -Path $taskRepositoryRoot -ChildPath 'scripts\generate_version_header.ps1'
    & $taskGeneratorPath -Version '0.1.1-rc1' -OutputPath $taskTemporaryFile.FullName
    $taskHeader = Get-Content -LiteralPath $taskTemporaryFile.FullName -Raw
    foreach ($taskExpectedLine in @(
        '#define FIRE_VER_MAJOR 0',
        '#define FIRE_VER_MINOR 1',
        '#define FIRE_VER_PATCH 1',
        '#define FIRE_VER_RC 1',
        '#define FIRE_VER_CLSID_CHANNEL 129',
        '#define FIRE_VER_PROFILE_CHANNEL 129',
        '#define FIRE_VER_STRING "0.1.1-rc1"'
    )) {
        if (-not $taskHeader.Contains($taskExpectedLine)) {
            throw "Generated header is missing: $taskExpectedLine"
        }
    }
}
finally {
    Remove-Item -LiteralPath $taskTemporaryFile.FullName -Force -ErrorAction Stop
}

Write-Output 'Version parsing and header generation tests passed'
