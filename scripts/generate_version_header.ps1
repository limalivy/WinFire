[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Version,

    [Parameter(Mandatory = $true)]
    [string]$OutputPath
)

$ErrorActionPreference = 'Stop'
$taskScriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path -Path $taskScriptDirectory -ChildPath 'version_helpers.ps1')

$taskVersionInfo = Get-WinFireVersionInfo -Version $Version
$taskHeaderText = @(
    '// 自动生成，请勿手改；版本号来自 VERSION / VERSION.default 或构建参数。'
    '#pragma once'
    "#define FIRE_VER_MAJOR $($taskVersionInfo.Major)"
    "#define FIRE_VER_MINOR $($taskVersionInfo.Minor)"
    "#define FIRE_VER_PATCH $($taskVersionInfo.Patch)"
    "#define FIRE_VER_RC $($taskVersionInfo.RcNumber)"
    "#define FIRE_VER_CLSID_CHANNEL $($taskVersionInfo.ClsidChannel)"
    "#define FIRE_VER_PROFILE_CHANNEL $($taskVersionInfo.ProfileChannel)"
    "#define FIRE_VER_STRING `"$($taskVersionInfo.Version)`""
) -join "`r`n"
$taskHeaderText += "`r`n"

$taskOutputPath = [System.IO.Path]::GetFullPath($OutputPath)
$taskOutputDirectory = [System.IO.Path]::GetDirectoryName($taskOutputPath)
if (-not (Test-Path -LiteralPath $taskOutputDirectory -PathType Container)) {
    throw "Version header output directory not found: $taskOutputDirectory"
}

$taskExistingText = if (Test-Path -LiteralPath $taskOutputPath -PathType Leaf) {
    [System.IO.File]::ReadAllText($taskOutputPath)
}
else {
    $null
}
if ($taskExistingText -ne $taskHeaderText) {
    $taskUtf8NoBom = [System.Text.UTF8Encoding]::new($false)
    [System.IO.File]::WriteAllText($taskOutputPath, $taskHeaderText, $taskUtf8NoBom)
}
