[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$taskTestDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$taskRepositoryRoot = Split-Path -Parent $taskTestDirectory
$taskDllMainPath = Join-Path -Path $taskRepositoryRoot -ChildPath 'windows\tsf\DllMain.cpp'
$taskDllMainSource = Get-Content -Raw -LiteralPath $taskDllMainPath

$taskRequiredPatterns = [ordered]@{
    'BOOL return contract' = 'typedef\s+BOOL\s*\(WINAPI\*\s*PTF_INSTALLLAYOUTORTIP\)'
    '0x-prefixed language ID' = 'wsprintfW\(langidStr,\s*L"0x%04x",\s*FIRE_LANGID\)'
    'terminating semicolon' = 'profileStr\s*\+\s*L";"'
    'failed API call propagation' = 'return\s+succeeded\s*\?\s*S_OK\s*:\s*E_FAIL'
    'user registration result propagation' = 'return\s+InstallLayoutOrTipForUser\(CLSID_FireTextService,\s*GUID_FireProfile,\s*0\)'
}
foreach ($taskContract in $taskRequiredPatterns.GetEnumerator()) {
    if ($taskDllMainSource -notmatch $taskContract.Value) {
        throw "InstallLayoutOrTip contract is missing: $($taskContract.Key)"
    }
}

Write-Output 'TSF user-registration contract tests passed'
