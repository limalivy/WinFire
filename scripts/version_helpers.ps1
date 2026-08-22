function Get-WinFireVersionInfo {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)]
        [string]$Version
    )

    $taskVersionText = $Version.Trim()
    $taskVersionMatch = [regex]::Match(
        $taskVersionText,
        '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-rc([1-9][0-9]*))?$')
    if (-not $taskVersionMatch.Success) {
        throw "Invalid version '$taskVersionText' (expected MAJOR.MINOR.PATCH or MAJOR.MINOR.PATCH-rcN with ASCII digits and no leading zeros)"
    }

    $taskVersionParts = @(
        [int64]$taskVersionMatch.Groups[1].Value,
        [int64]$taskVersionMatch.Groups[2].Value,
        [int64]$taskVersionMatch.Groups[3].Value
    )
    foreach ($taskVersionPart in $taskVersionParts) {
        if ($taskVersionPart -gt 255) {
            throw "Invalid version '$taskVersionText': every numeric component must be <= 255"
        }
    }

    $taskRcNumber = if ($taskVersionMatch.Groups[4].Success) {
        [int64]$taskVersionMatch.Groups[4].Value
    }
    else {
        0
    }
    if ($taskRcNumber -gt 127) {
        throw "Invalid version '$taskVersionText': rcN must be between rc1 and rc127"
    }

    $taskIsPrerelease = $taskRcNumber -ne 0
    return [PSCustomObject]@{
        Version = $taskVersionText
        Major = [int]$taskVersionParts[0]
        Minor = [int]$taskVersionParts[1]
        Patch = [int]$taskVersionParts[2]
        RcNumber = [int]$taskRcNumber
        IsPrerelease = $taskIsPrerelease
        FileVersion = '{0}.{1}.{2}.{3}' -f @(
            $taskVersionParts[0],
            $taskVersionParts[1],
            $taskVersionParts[2],
            $taskRcNumber)
        ClsidChannel = if ($taskIsPrerelease) { 0x80 -bor [int]$taskRcNumber } else { 0x3B }
        ProfileChannel = if ($taskIsPrerelease) { 0x80 -bor [int]$taskRcNumber } else { 0x2A }
    }
}
