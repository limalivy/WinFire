[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet(
        'PrepareInstall',
        'CompleteInstall',
        'CompleteUserInstall',
        'LaunchUserBackend',
        'LaunchUserConfig',
        'QuietUninstall',
        'UninstallProgram',
        'UninstallUser',
        'RemoveUserData')]
    [string]$Action,

    [Parameter(Mandatory = $true)]
    [string]$InstallDir,

    [string]$UserDataDir,
    [string]$LocalDataDir,
    [string]$CurrentTsfDll,
    [string]$ResultFile,
    [switch]$Purge
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'
$script:taskRebootRequired = $false

$NativeSource = @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Text;

namespace WinFireInstaller
{
    public sealed class InteractiveUserContext
    {
        public string Sid { get; set; }
        public string UserName { get; set; }
        public string UserProfile { get; set; }
        public string AppData { get; set; }
        public string LocalAppData { get; set; }
        public int SessionId { get; set; }
    }

    public static class NativeMethods
    {
        private const uint PROCESS_QUERY_LIMITED_INFORMATION = 0x1000;
        private const uint TOKEN_DUPLICATE = 0x0002;
        private const uint TOKEN_QUERY = 0x0008;
        private const uint TOKEN_ADJUST_PRIVILEGES = 0x0020;
        private const uint MAXIMUM_ALLOWED = 0x02000000;
        private const uint SE_PRIVILEGE_ENABLED = 0x00000002;
        private const int ERROR_NOT_ALL_ASSIGNED = 1300;
        private const int SecurityImpersonation = 2;
        private const int TokenPrimary = 1;
        private const uint LOGON_WITH_PROFILE = 0x00000001;
        private const uint CREATE_UNICODE_ENVIRONMENT = 0x00000400;
        private const uint CREATE_NO_WINDOW = 0x08000000;
        private const uint STARTF_USESHOWWINDOW = 0x00000001;
        private const short SW_HIDE = 0;
        private const short SW_SHOWNORMAL = 1;
        private const uint INFINITE = 0xffffffff;

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct STARTUPINFO
        {
            public int cb;
            public string lpReserved;
            public string lpDesktop;
            public string lpTitle;
            public int dwX;
            public int dwY;
            public int dwXSize;
            public int dwYSize;
            public int dwXCountChars;
            public int dwYCountChars;
            public int dwFillAttribute;
            public uint dwFlags;
            public short wShowWindow;
            public short cbReserved2;
            public IntPtr lpReserved2;
            public IntPtr hStdInput;
            public IntPtr hStdOutput;
            public IntPtr hStdError;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct PROCESS_INFORMATION
        {
            public IntPtr hProcess;
            public IntPtr hThread;
            public uint dwProcessId;
            public uint dwThreadId;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct LUID
        {
            public uint LowPart;
            public int HighPart;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct TOKEN_PRIVILEGES
        {
            public uint PrivilegeCount;
            public LUID Luid;
            public uint Attributes;
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool MoveFileEx(
            string existingFileName,
            string newFileName,
            uint flags);

        public static int ScheduleDeleteOnReboot(string existingPath)
        {
            return MoveFileEx(existingPath, null, 4)
                ? 0
                : Marshal.GetLastWin32Error();
        }

        public static int ScheduleReplaceOnReboot(string existingPath, string destinationPath)
        {
            return MoveFileEx(existingPath, destinationPath, 5)
                ? 0
                : Marshal.GetLastWin32Error();
        }

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr OpenProcess(
            uint desiredAccess,
            [MarshalAs(UnmanagedType.Bool)] bool inheritHandle,
            int processId);

        [DllImport("kernel32.dll")]
        private static extern IntPtr GetCurrentProcess();

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool CloseHandle(IntPtr handle);

        [DllImport("advapi32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool OpenProcessToken(
            IntPtr processHandle,
            uint desiredAccess,
            out IntPtr tokenHandle);

        [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool LookupPrivilegeValue(
            string systemName,
            string name,
            out LUID luid);

        [DllImport("advapi32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool AdjustTokenPrivileges(
            IntPtr tokenHandle,
            [MarshalAs(UnmanagedType.Bool)] bool disableAllPrivileges,
            ref TOKEN_PRIVILEGES newState,
            uint bufferLength,
            IntPtr previousState,
            IntPtr returnLength);

        [DllImport("advapi32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool DuplicateTokenEx(
            IntPtr existingToken,
            uint desiredAccess,
            IntPtr tokenAttributes,
            int impersonationLevel,
            int tokenType,
            out IntPtr newToken);

        [DllImport("userenv.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool CreateEnvironmentBlock(
            out IntPtr environment,
            IntPtr token,
            [MarshalAs(UnmanagedType.Bool)] bool inherit);

        [DllImport("userenv.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool DestroyEnvironmentBlock(IntPtr environment);

        [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool CreateProcessWithTokenW(
            IntPtr token,
            uint logonFlags,
            string applicationName,
            StringBuilder commandLine,
            uint creationFlags,
            IntPtr environment,
            string currentDirectory,
            ref STARTUPINFO startupInfo,
            out PROCESS_INFORMATION processInformation);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetExitCodeProcess(IntPtr process, out uint exitCode);

        private static bool TryEnablePrivilege(string privilegeName)
        {
            IntPtr processToken;
            if (!OpenProcessToken(
                GetCurrentProcess(),
                TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES,
                out processToken))
            {
                throw new Win32Exception(
                    Marshal.GetLastWin32Error(),
                    "Could not open the installer process token.");
            }

            try
            {
                LUID luid;
                if (!LookupPrivilegeValue(null, privilegeName, out luid))
                {
                    throw new Win32Exception(
                        Marshal.GetLastWin32Error(),
                        "Could not resolve privilege " + privilegeName + ".");
                }

                TOKEN_PRIVILEGES state = new TOKEN_PRIVILEGES();
                state.PrivilegeCount = 1;
                state.Luid = luid;
                state.Attributes = SE_PRIVILEGE_ENABLED;
                if (!AdjustTokenPrivileges(
                    processToken,
                    false,
                    ref state,
                    0,
                    IntPtr.Zero,
                    IntPtr.Zero))
                {
                    throw new Win32Exception(
                        Marshal.GetLastWin32Error(),
                        "Could not enable privilege " + privilegeName + ".");
                }

                int error = Marshal.GetLastWin32Error();
                if (error == ERROR_NOT_ALL_ASSIGNED)
                {
                    return false;
                }
                if (error != 0)
                {
                    throw new Win32Exception(
                        error,
                        "Could not enable privilege " + privilegeName + ".");
                }
                return true;
            }
            finally
            {
                CloseHandle(processToken);
            }
        }

        private static IntPtr TryGetInteractiveExplorerToken(int sessionId)
        {
            foreach (Process explorer in Process.GetProcessesByName("explorer"))
            {
                try
                {
                    if (explorer.SessionId != sessionId)
                    {
                        continue;
                    }

                    IntPtr processHandle = OpenProcess(
                        PROCESS_QUERY_LIMITED_INFORMATION,
                        false,
                        explorer.Id);
                    if (processHandle == IntPtr.Zero)
                    {
                        continue;
                    }

                    try
                    {
                        IntPtr sourceToken;
                        if (!OpenProcessToken(
                            processHandle,
                            TOKEN_QUERY | TOKEN_DUPLICATE,
                            out sourceToken))
                        {
                            continue;
                        }

                        try
                        {
                            IntPtr primaryToken;
                            if (!DuplicateTokenEx(
                                sourceToken,
                                MAXIMUM_ALLOWED,
                                IntPtr.Zero,
                                SecurityImpersonation,
                                TokenPrimary,
                                out primaryToken))
                            {
                                continue;
                            }
                            return primaryToken;
                        }
                        finally
                        {
                            CloseHandle(sourceToken);
                        }
                    }
                    finally
                    {
                        CloseHandle(processHandle);
                    }
                }
                finally
                {
                    explorer.Dispose();
                }
            }

            return IntPtr.Zero;
        }

        private static IntPtr GetInteractiveExplorerToken(out int sessionId)
        {
            sessionId = Process.GetCurrentProcess().SessionId;
            IntPtr token = TryGetInteractiveExplorerToken(sessionId);
            if (token != IntPtr.Zero)
            {
                return token;
            }

            // Under over-the-shoulder UAC, Explorer belongs to another account.
            // Microsoft requires SeDebugPrivilege to open that process token.
            if (TryEnablePrivilege("SeDebugPrivilege"))
            {
                token = TryGetInteractiveExplorerToken(sessionId);
                if (token != IntPtr.Zero)
                {
                    return token;
                }
            }

            throw new InvalidOperationException(
                "No accessible Explorer token exists in installer session " + sessionId + ".");
        }

        private static Dictionary<string, string> ReadEnvironment(IntPtr token)
        {
            IntPtr environment;
            if (!CreateEnvironmentBlock(out environment, token, false))
            {
                throw new Win32Exception(Marshal.GetLastWin32Error(), "CreateEnvironmentBlock failed");
            }

            try
            {
                Dictionary<string, string> values =
                    new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                IntPtr cursor = environment;
                while (true)
                {
                    string entry = Marshal.PtrToStringUni(cursor);
                    if (String.IsNullOrEmpty(entry))
                    {
                        break;
                    }

                    int separator = entry.IndexOf('=');
                    if (separator > 0)
                    {
                        values[entry.Substring(0, separator)] = entry.Substring(separator + 1);
                    }
                    cursor = new IntPtr(cursor.ToInt64() + ((entry.Length + 1) * 2L));
                }
                return values;
            }
            finally
            {
                DestroyEnvironmentBlock(environment);
            }
        }

        private static string RequireEnvironment(
            Dictionary<string, string> values,
            string name,
            string fallback)
        {
            string value;
            if (values.TryGetValue(name, out value) && !String.IsNullOrWhiteSpace(value))
            {
                return value;
            }
            if (!String.IsNullOrWhiteSpace(fallback))
            {
                return fallback;
            }
            throw new InvalidOperationException("Interactive user environment is missing " + name + ".");
        }

        public static InteractiveUserContext GetInteractiveUserContext()
        {
            int sessionId;
            IntPtr token = GetInteractiveExplorerToken(out sessionId);
            try
            {
                using (WindowsIdentity identity = new WindowsIdentity(token))
                {
                    Dictionary<string, string> environment = ReadEnvironment(token);
                    string profile = RequireEnvironment(environment, "USERPROFILE", null);
                    return new InteractiveUserContext
                    {
                        Sid = identity.User.Value,
                        UserName = identity.Name,
                        UserProfile = profile,
                        AppData = RequireEnvironment(
                            environment,
                            "APPDATA",
                            System.IO.Path.Combine(profile, "AppData", "Roaming")),
                        LocalAppData = RequireEnvironment(
                            environment,
                            "LOCALAPPDATA",
                            System.IO.Path.Combine(profile, "AppData", "Local")),
                        SessionId = sessionId
                    };
                }
            }
            finally
            {
                CloseHandle(token);
            }
        }

        private static string QuoteArgument(string value)
        {
            if (value == null)
            {
                return "\"\"";
            }
            if (value.Length > 0 && value.IndexOfAny(new char[] { ' ', '\t', '\"' }) < 0)
            {
                return value;
            }

            StringBuilder quoted = new StringBuilder();
            quoted.Append('\"');
            int backslashes = 0;
            foreach (char character in value)
            {
                if (character == '\\')
                {
                    backslashes++;
                    continue;
                }
                if (character == '\"')
                {
                    quoted.Append('\\', (backslashes * 2) + 1);
                    quoted.Append('\"');
                    backslashes = 0;
                    continue;
                }
                quoted.Append('\\', backslashes);
                backslashes = 0;
                quoted.Append(character);
            }
            quoted.Append('\\', backslashes * 2);
            quoted.Append('\"');
            return quoted.ToString();
        }

        private static StringBuilder BuildCommandLine(string filePath, string[] arguments)
        {
            StringBuilder commandLine = new StringBuilder(QuoteArgument(filePath));
            if (arguments != null)
            {
                foreach (string argument in arguments)
                {
                    commandLine.Append(' ');
                    commandLine.Append(QuoteArgument(argument));
                }
            }
            return commandLine;
        }

        private static string BuildArgumentList(string[] arguments)
        {
            StringBuilder commandLine = new StringBuilder();
            if (arguments != null)
            {
                foreach (string argument in arguments)
                {
                    if (commandLine.Length > 0)
                    {
                        commandLine.Append(' ');
                    }
                    commandLine.Append(QuoteArgument(argument));
                }
            }
            return commandLine.ToString();
        }

        public static int RunNativeProcess(
            string filePath,
            string[] arguments,
            string workingDirectory)
        {
            ProcessStartInfo startInfo = new ProcessStartInfo();
            startInfo.FileName = filePath;
            startInfo.Arguments = BuildArgumentList(arguments);
            startInfo.WorkingDirectory = workingDirectory;
            startInfo.UseShellExecute = false;
            startInfo.CreateNoWindow = true;

            using (Process process = new Process())
            {
                process.StartInfo = startInfo;
                if (!process.Start())
                {
                    throw new InvalidOperationException("Native process did not start: " + filePath);
                }
                process.WaitForExit();
                return process.ExitCode;
            }
        }

        public static int RunAsInteractiveUser(
            string filePath,
            string[] arguments,
            string workingDirectory,
            bool waitForExit,
            bool showWindow)
        {
            if (!TryEnablePrivilege("SeImpersonatePrivilege"))
            {
                throw new InvalidOperationException(
                    "The elevated installer token lacks SeImpersonatePrivilege.");
            }

            int sessionId;
            IntPtr token = GetInteractiveExplorerToken(out sessionId);
            IntPtr environment = IntPtr.Zero;
            PROCESS_INFORMATION processInformation = new PROCESS_INFORMATION();
            try
            {
                if (!CreateEnvironmentBlock(out environment, token, false))
                {
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "CreateEnvironmentBlock failed");
                }

                STARTUPINFO startupInfo = new STARTUPINFO();
                startupInfo.cb = Marshal.SizeOf(typeof(STARTUPINFO));
                startupInfo.lpDesktop = "winsta0\\default";
                startupInfo.dwFlags = STARTF_USESHOWWINDOW;
                startupInfo.wShowWindow = showWindow ? SW_SHOWNORMAL : SW_HIDE;
                uint creationFlags = CREATE_UNICODE_ENVIRONMENT;
                if (!showWindow)
                {
                    creationFlags |= CREATE_NO_WINDOW;
                }

                StringBuilder commandLine = BuildCommandLine(filePath, arguments);
                if (!CreateProcessWithTokenW(
                    token,
                    LOGON_WITH_PROFILE,
                    filePath,
                    commandLine,
                    creationFlags,
                    environment,
                    workingDirectory,
                    ref startupInfo,
                    out processInformation))
                {
                    throw new Win32Exception(
                        Marshal.GetLastWin32Error(),
                        "Could not launch process in interactive user session " + sessionId + ".");
                }

                if (!waitForExit)
                {
                    return 0;
                }

                uint waitResult = WaitForSingleObject(processInformation.hProcess, INFINITE);
                if (waitResult != 0)
                {
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "Waiting for user process failed");
                }

                uint exitCode;
                if (!GetExitCodeProcess(processInformation.hProcess, out exitCode))
                {
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "GetExitCodeProcess failed");
                }
                return unchecked((int)exitCode);
            }
            finally
            {
                if (processInformation.hThread != IntPtr.Zero)
                {
                    CloseHandle(processInformation.hThread);
                }
                if (processInformation.hProcess != IntPtr.Zero)
                {
                    CloseHandle(processInformation.hProcess);
                }
                if (environment != IntPtr.Zero)
                {
                    DestroyEnvironmentBlock(environment);
                }
                CloseHandle(token);
            }
        }
    }
}
'@

if (-not ('WinFireInstaller.NativeMethods' -as [type])) {
    # NSIS extracts its native System.dll plugin beside this script and starts
    # Windows PowerShell with that directory as the working directory. The
    # .NET Framework compiler used by Add-Type otherwise mistakes the plugin
    # for its managed System.dll reference and fails with BadImageFormat.
    $taskOriginalPowerShellLocation = Get-Location
    $taskOriginalProcessDirectory = [Environment]::CurrentDirectory
    $taskFrameworkDirectory = [System.Runtime.InteropServices.RuntimeEnvironment]::GetRuntimeDirectory()
    try {
        Set-Location -LiteralPath $taskFrameworkDirectory
        [Environment]::CurrentDirectory = $taskFrameworkDirectory
        Add-Type -TypeDefinition $NativeSource
    }
    finally {
        [Environment]::CurrentDirectory = $taskOriginalProcessDirectory
        Set-Location -LiteralPath $taskOriginalPowerShellLocation.Path
    }
}

function Get-SafeDirectoryPath {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path,

        [Parameter(Mandatory = $true)]
        [string]$Description
    )

    if ([string]::IsNullOrWhiteSpace($Path)) {
        throw "$Description path is empty"
    }

    $taskFullPath = [System.IO.Path]::GetFullPath($Path).TrimEnd([char[]]@('\', '/'))
    $taskRootPath = [System.IO.Path]::GetPathRoot($taskFullPath).TrimEnd([char[]]@('\', '/'))
    if ([string]::IsNullOrWhiteSpace($taskFullPath) -or
        [string]::Equals($taskFullPath, $taskRootPath, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to operate on unsafe $Description path: $taskFullPath"
    }

    return $taskFullPath
}

function Get-SystemExecutable {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Name
    )

    $taskSystemDirectory = Join-Path -Path $env:WINDIR -ChildPath 'System32'
    if ([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess) {
        $taskSystemDirectory = Join-Path -Path $env:WINDIR -ChildPath 'Sysnative'
    }

    $taskExecutablePath = Join-Path -Path $taskSystemDirectory -ChildPath $Name
    if (-not (Test-Path -LiteralPath $taskExecutablePath -PathType Leaf)) {
        throw "System executable not found: $taskExecutablePath"
    }
    return $taskExecutablePath
}

function Invoke-NativeProcess {
    param(
        [Parameter(Mandatory = $true)]
        [string]$FilePath,

        [string[]]$ArgumentList = @()
    )

    # Windows PowerShell does not wait for GUI-subsystem executables such as
    # regsvr32 when invoked with &, so $LASTEXITCODE can be unset or stale.
    # Process.WaitForExit gives every native tool the real exit code.
    return [WinFireInstaller.NativeMethods]::RunNativeProcess(
        $FilePath,
        $ArgumentList,
        [Environment]::CurrentDirectory)
}

function Get-InteractiveUserContext {
    $taskContext = [WinFireInstaller.NativeMethods]::GetInteractiveUserContext()
    $taskContext.UserProfile = Get-SafeDirectoryPath -Path $taskContext.UserProfile -Description 'interactive-user profile'
    $taskContext.AppData = Get-SafeDirectoryPath -Path $taskContext.AppData -Description 'interactive-user roaming AppData'
    $taskContext.LocalAppData = Get-SafeDirectoryPath -Path $taskContext.LocalAppData -Description 'interactive-user local AppData'
    return $taskContext
}

function Write-WinFireMachineMetadata {
    param(
        [Parameter(Mandatory = $true)]
        [WinFireInstaller.InteractiveUserContext]$Context
    )

    $taskUserDataDirectory = Join-Path -Path $Context.AppData -ChildPath 'WinFire'
    $taskLocalDataDirectory = Join-Path -Path $Context.LocalAppData -ChildPath 'WinFire'
    $taskRegistryView = if ([Environment]::Is64BitOperatingSystem) {
        [Microsoft.Win32.RegistryView]::Registry64
    }
    else {
        [Microsoft.Win32.RegistryView]::Registry32
    }

    $taskBaseKey = $null
    $taskWinFireKey = $null
    try {
        $taskBaseKey = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
            [Microsoft.Win32.RegistryHive]::LocalMachine,
            $taskRegistryView)
        $taskWinFireKey = $taskBaseKey.CreateSubKey('Software\WinFire')
        if ($null -eq $taskWinFireKey) {
            throw 'Could not create HKLM\Software\WinFire'
        }
        $taskWinFireKey.SetValue('UserDataDir', $taskUserDataDirectory, [Microsoft.Win32.RegistryValueKind]::String)
        $taskWinFireKey.SetValue('LocalDataDir', $taskLocalDataDirectory, [Microsoft.Win32.RegistryValueKind]::String)
        $taskWinFireKey.SetValue('UserSid', $Context.Sid, [Microsoft.Win32.RegistryValueKind]::String)
    }
    finally {
        if ($null -ne $taskWinFireKey) {
            $taskWinFireKey.Dispose()
        }
        if ($null -ne $taskBaseKey) {
            $taskBaseKey.Dispose()
        }
    }

    Write-Output "Selected interactive user: $($Context.UserName) (session $($Context.SessionId))"
    Write-Output "User data: $taskUserDataDirectory"
}

function Get-WinFireMachineMetadataValue {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Name
    )

    $taskRegistryView = if ([Environment]::Is64BitOperatingSystem) {
        [Microsoft.Win32.RegistryView]::Registry64
    }
    else {
        [Microsoft.Win32.RegistryView]::Registry32
    }
    $taskBaseKey = $null
    $taskWinFireKey = $null
    try {
        $taskBaseKey = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
            [Microsoft.Win32.RegistryHive]::LocalMachine,
            $taskRegistryView)
        $taskWinFireKey = $taskBaseKey.OpenSubKey('Software\WinFire', $false)
        if ($null -eq $taskWinFireKey) {
            return ''
        }
        return [string]$taskWinFireKey.GetValue($Name, '')
    }
    finally {
        if ($null -ne $taskWinFireKey) {
            $taskWinFireKey.Dispose()
        }
        if ($null -ne $taskBaseKey) {
            $taskBaseKey.Dispose()
        }
    }
}

function Write-MaintenanceFailureResult {
    param(
        [string]$Path,

        [Parameter(Mandatory = $true)]
        [string]$Message
    )

    if ([string]::IsNullOrWhiteSpace($Path)) {
        return
    }

    try {
        $taskResultPath = [System.IO.Path]::GetFullPath($Path)
        $taskExpectedDirectory = [System.IO.Path]::GetFullPath(
            (Join-Path -Path $env:LOCALAPPDATA -ChildPath 'WinFire'))
        $taskResultDirectory = [System.IO.Path]::GetDirectoryName($taskResultPath)
        $taskResultFileName = [System.IO.Path]::GetFileName($taskResultPath)
        if (-not [string]::Equals(
            $taskResultDirectory,
            $taskExpectedDirectory,
            [System.StringComparison]::OrdinalIgnoreCase) -or
            $taskResultFileName -notmatch '^maintenance-result-[0-9a-f]{32}\.txt$') {
            return
        }

        [void][System.IO.Directory]::CreateDirectory($taskResultDirectory)
        [System.IO.File]::WriteAllText(
            $taskResultPath,
            $Message,
            [System.Text.UTF8Encoding]::new($false))
    }
    catch {
        # Diagnostics must never hide the original maintenance failure.
    }
}

function Invoke-InteractiveUserMaintenance {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory,

        [Parameter(Mandatory = $true)]
        [ValidateSet('CompleteUserInstall', 'UninstallUser')]
        [string]$UserAction,

        [string]$TsfDllName
    )

    $taskHelperPath = Join-Path -Path $ApplicationDirectory -ChildPath 'winfire-maintenance.ps1'
    if (-not (Test-Path -LiteralPath $taskHelperPath -PathType Leaf)) {
        throw "Installed user-maintenance helper not found: $taskHelperPath"
    }

    $taskPowerShellPath = Get-SystemExecutable -Name 'WindowsPowerShell\v1.0\powershell.exe'
    $taskArguments = @(
        '-NoLogo',
        '-NoProfile',
        '-NonInteractive',
        '-ExecutionPolicy',
        'Bypass',
        '-File',
        $taskHelperPath,
        '-Action',
        $UserAction,
        '-InstallDir',
        $ApplicationDirectory
    )
    if (-not [string]::IsNullOrWhiteSpace($TsfDllName)) {
        $taskArguments += @('-CurrentTsfDll', $TsfDllName)
    }

    $taskResultFile = ''
    $taskLocalDataDirectory = Get-WinFireMachineMetadataValue -Name 'LocalDataDir'
    if (-not [string]::IsNullOrWhiteSpace($taskLocalDataDirectory)) {
        $taskLocalDataDirectory = Get-SafeDirectoryPath -Path $taskLocalDataDirectory -Description 'interactive-user local-data directory'
        $taskResultFile = Join-Path -Path $taskLocalDataDirectory -ChildPath (
            'maintenance-result-' + [guid]::NewGuid().ToString('N') + '.txt')
        $taskArguments += @('-ResultFile', $taskResultFile)
    }

    try {
        $taskExitCode = [WinFireInstaller.NativeMethods]::RunAsInteractiveUser(
            $taskPowerShellPath,
            $taskArguments,
            $ApplicationDirectory,
            $true,
            $false)
        if ($taskExitCode -ne 0) {
            $taskFailureDetail = ''
            if (-not [string]::IsNullOrWhiteSpace($taskResultFile) -and
                (Test-Path -LiteralPath $taskResultFile -PathType Leaf)) {
                $taskFailureDetail = [System.IO.File]::ReadAllText($taskResultFile).Trim()
            }
            if (-not [string]::IsNullOrWhiteSpace($taskFailureDetail)) {
                throw "Interactive-user maintenance '$UserAction' failed (exit code $taskExitCode): $taskFailureDetail"
            }
            throw "Interactive-user maintenance '$UserAction' failed (exit code $taskExitCode)"
        }
    }
    finally {
        if (-not [string]::IsNullOrWhiteSpace($taskResultFile) -and
            (Test-Path -LiteralPath $taskResultFile -PathType Leaf)) {
            Remove-Item -LiteralPath $taskResultFile -Force -ErrorAction SilentlyContinue
        }
    }
    Write-Output "Interactive-user maintenance completed: $UserAction"
}

function Start-InstalledApplicationAsInteractiveUser {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory,

        [Parameter(Mandatory = $true)]
        [ValidateSet('fire_dictd.exe', 'fire_config.exe')]
        [string]$ExecutableName,

        [bool]$ShowWindow
    )

    $taskExecutablePath = Join-Path -Path $ApplicationDirectory -ChildPath $ExecutableName
    if (-not (Test-Path -LiteralPath $taskExecutablePath -PathType Leaf)) {
        throw "Installed executable not found: $taskExecutablePath"
    }
    $taskExitCode = [WinFireInstaller.NativeMethods]::RunAsInteractiveUser(
        $taskExecutablePath,
        @(),
        $ApplicationDirectory,
        $false,
        $ShowWindow)
    if ($taskExitCode -ne 0) {
        throw "Could not launch interactive-user process '$taskExecutablePath' (exit code $taskExitCode)"
    }
    Write-Output "Launched as interactive user: $taskExecutablePath"
}

function Set-CurrentUserStartupRegistration {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory
    )

    $taskRunKey = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey(
        'Software\Microsoft\Windows\CurrentVersion\Run')
    if ($null -eq $taskRunKey) {
        throw 'Could not open the current user Run registry key'
    }
    try {
        $taskBackendPath = Join-Path -Path $ApplicationDirectory -ChildPath 'fire_dictd.exe'
        $taskRunKey.SetValue(
            'WinFireDictd',
            ('"{0}"' -f $taskBackendPath),
            [Microsoft.Win32.RegistryValueKind]::String)
    }
    finally {
        $taskRunKey.Dispose()
    }
}

function Remove-CurrentUserStartupRegistration {
    $taskRunKey = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey(
        'Software\Microsoft\Windows\CurrentVersion\Run',
        $true)
    if ($null -eq $taskRunKey) {
        return
    }
    try {
        $taskRunKey.DeleteValue('WinFireDictd', $false)
    }
    finally {
        $taskRunKey.Dispose()
    }
}

function Stop-WinFireProcesses {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory
    )

    $taskApplicationDirectory = Get-SafeDirectoryPath -Path $ApplicationDirectory -Description 'install directory'
    foreach ($taskProcessName in @('fire_dictd', 'fire_config', 'tablebuilder')) {
        $taskExpectedProcessPath = [System.IO.Path]::GetFullPath(
            (Join-Path -Path $taskApplicationDirectory -ChildPath "$taskProcessName.exe"))
        $taskProcesses = @(Get-Process -Name $taskProcessName -ErrorAction SilentlyContinue)
        foreach ($taskProcess in $taskProcesses) {
            try {
                $taskProcessPath = [System.IO.Path]::GetFullPath($taskProcess.MainModule.FileName)
                if (-not [string]::Equals(
                    $taskProcessPath,
                    $taskExpectedProcessPath,
                    [System.StringComparison]::OrdinalIgnoreCase)) {
                    Write-Output "Skipped same-name process outside WinFire: $taskProcessPath (PID $($taskProcess.Id))"
                    continue
                }

                Stop-Process -Id $taskProcess.Id -Force -ErrorAction Stop
                Write-Output "Stopped $($taskProcess.ProcessName) (PID $($taskProcess.Id))"
            }
            catch {
                if (Get-Process -Id $taskProcess.Id -ErrorAction SilentlyContinue) {
                    Write-Warning "Could not stop $($taskProcess.ProcessName) (PID $($taskProcess.Id)): $($_.Exception.Message)"
                }
            }
        }
    }
}

function Clear-StalePendingOperations {
    $taskRegistryView = if ([Environment]::Is64BitOperatingSystem) {
        [Microsoft.Win32.RegistryView]::Registry64
    }
    else {
        [Microsoft.Win32.RegistryView]::Registry32
    }

    $taskBaseKey = $null
    $taskPfrKey = $null
    try {
        $taskBaseKey = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
            [Microsoft.Win32.RegistryHive]::LocalMachine,
            $taskRegistryView)
        $taskPfrKey = $taskBaseKey.OpenSubKey(
            'SYSTEM\CurrentControlSet\Control\Session Manager',
            $true)
        if ($null -eq $taskPfrKey) {
            return
        }

        $taskPfrValue = $taskPfrKey.GetValue(
            'PendingFileRenameOperations',
            $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if ($null -eq $taskPfrValue) {
            return
        }

        $taskPfrEntries = @([string[]]$taskPfrValue)
        $taskKeptEntries = New-Object 'System.Collections.Generic.List[string]'
        $taskRemovedEntries = 0
        for ($taskEntryIndex = 0; $taskEntryIndex -lt $taskPfrEntries.Count; $taskEntryIndex += 2) {
            $taskSourceEntry = $taskPfrEntries[$taskEntryIndex]
            $taskHasDestination = ($taskEntryIndex + 1) -lt $taskPfrEntries.Count
            $taskDestinationEntry = if ($taskHasDestination) {
                $taskPfrEntries[$taskEntryIndex + 1]
            }
            else {
                ''
            }

            if ($taskSourceEntry -match 'WinFire' -or $taskDestinationEntry -match 'WinFire') {
                $taskRemovedEntries += if ($taskHasDestination) { 2 } else { 1 }
                continue
            }

            $taskKeptEntries.Add($taskSourceEntry)
            if ($taskHasDestination) {
                $taskKeptEntries.Add($taskDestinationEntry)
            }
        }

        if ($taskRemovedEntries -eq 0) {
            return
        }

        if ($taskKeptEntries.Count -eq 0) {
            $taskPfrKey.DeleteValue('PendingFileRenameOperations', $false)
        }
        else {
            $taskPfrKey.SetValue(
                'PendingFileRenameOperations',
                $taskKeptEntries.ToArray(),
                [Microsoft.Win32.RegistryValueKind]::MultiString)
        }
        Write-Output "Removed $taskRemovedEntries stale WinFire pending-file entries"
    }
    finally {
        if ($null -ne $taskPfrKey) {
            $taskPfrKey.Dispose()
        }
        if ($null -ne $taskBaseKey) {
            $taskBaseKey.Dispose()
        }
    }
}

function Remove-FileOrDefer {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path
    )

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return
    }

    try {
        Remove-Item -LiteralPath $Path -Force -ErrorAction Stop
        Write-Output "Deleted: $Path"
        return
    }
    catch {
        $taskNativeError = [WinFireInstaller.NativeMethods]::ScheduleDeleteOnReboot($Path)
        if ($taskNativeError -ne 0) {
            throw "Could not delete or defer '$Path' (Win32 error $taskNativeError)"
        }
        $script:taskRebootRequired = $true
        Write-Output "Deferred until reboot: $Path"
    }
}

function Remove-DirectoryOrDefer {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path
    )

    if (-not (Test-Path -LiteralPath $Path -PathType Container)) {
        return
    }

    try {
        Remove-Item -LiteralPath $Path -Force -ErrorAction Stop
        Write-Output "Removed directory: $Path"
        return
    }
    catch {
        $taskNativeError = [WinFireInstaller.NativeMethods]::ScheduleDeleteOnReboot($Path)
        if ($taskNativeError -ne 0) {
            throw "Could not remove or defer directory '$Path' (Win32 error $taskNativeError)"
        }
        $script:taskRebootRequired = $true
        Write-Output "Deferred directory until reboot: $Path"
    }
}

function Remove-AbandonedPendingExecutables {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory
    )

    if (-not (Test-Path -LiteralPath $ApplicationDirectory -PathType Container)) {
        return
    }

    foreach ($taskPendingExecutable in @(
        Get-ChildItem -LiteralPath $ApplicationDirectory -Filter '*.pending-*.exe' -File -ErrorAction SilentlyContinue
    )) {
        Remove-FileOrDefer -Path $taskPendingExecutable.FullName
    }
    Remove-FileOrDefer -Path (Join-Path -Path $ApplicationDirectory -ChildPath '.winfire-reboot-required')
}

function Promote-StagedExecutable {
    param(
        [Parameter(Mandatory = $true)]
        [string]$StagedPath,

        [Parameter(Mandatory = $true)]
        [string]$DestinationPath
    )

    if (-not (Test-Path -LiteralPath $StagedPath -PathType Leaf)) {
        throw "Staged executable not found: $StagedPath"
    }

    if (-not (Test-Path -LiteralPath $DestinationPath -PathType Leaf)) {
        Move-Item -LiteralPath $StagedPath -Destination $DestinationPath -ErrorAction Stop
        Write-Output "Installed executable: $DestinationPath"
        return
    }

    try {
        Remove-Item -LiteralPath $DestinationPath -Force -ErrorAction Stop
        Move-Item -LiteralPath $StagedPath -Destination $DestinationPath -ErrorAction Stop
        Write-Output "Replaced executable: $DestinationPath"
        return
    }
    catch {
        if (-not (Test-Path -LiteralPath $StagedPath -PathType Leaf)) {
            throw "Executable replacement failed after removing destination: $DestinationPath"
        }

        # MOVEFILE_REPLACE_EXISTING | MOVEFILE_DELAY_UNTIL_REBOOT. Keeping the
        # new image under a versioned pending name lets installation continue
        # even if the running old EXE cannot release its image lock.
        $taskNativeError = [WinFireInstaller.NativeMethods]::ScheduleReplaceOnReboot(
            $StagedPath,
            $DestinationPath)
        if ($taskNativeError -ne 0) {
            throw "Could not schedule replacement '$DestinationPath' (Win32 error $taskNativeError)"
        }
        $script:taskRebootRequired = $true
        Write-Output "Executable replacement deferred until reboot: $DestinationPath"
    }
}

function Remove-OwnedDirectoryTree {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path
    )

    $taskOwnedPath = Get-SafeDirectoryPath -Path $Path -Description 'owned directory'
    if (-not (Test-Path -LiteralPath $taskOwnedPath -PathType Container)) {
        return
    }

    try {
        Remove-Item -LiteralPath $taskOwnedPath -Recurse -Force -ErrorAction Stop
        Write-Output "Removed directory tree: $taskOwnedPath"
        return
    }
    catch {
        Write-Output "Directory contains locked files; scheduling remaining entries: $taskOwnedPath"
    }

    $taskRemainingFiles = @(
        Get-ChildItem -LiteralPath $taskOwnedPath -Recurse -File -ErrorAction SilentlyContinue |
            Sort-Object -Property { $_.FullName.Length } -Descending
    )
    foreach ($taskRemainingFile in $taskRemainingFiles) {
        Remove-FileOrDefer -Path $taskRemainingFile.FullName
    }

    $taskRemainingDirectories = @(
        Get-ChildItem -LiteralPath $taskOwnedPath -Recurse -Directory -ErrorAction SilentlyContinue |
            Sort-Object -Property { $_.FullName.Length } -Descending
    )
    foreach ($taskRemainingDirectory in $taskRemainingDirectories) {
        Remove-DirectoryOrDefer -Path $taskRemainingDirectory.FullName
    }
    Remove-DirectoryOrDefer -Path $taskOwnedPath
}

function Invoke-TsfUnregister {
    param(
        [Parameter(Mandatory = $true)]
        [string]$DllPath
    )

    if (-not (Test-Path -LiteralPath $DllPath -PathType Leaf)) {
        return
    }

    $taskRegsvr32Path = Get-SystemExecutable -Name 'regsvr32.exe'
    $taskExitCode = Invoke-NativeProcess -FilePath $taskRegsvr32Path -ArgumentList @('/s', '/u', $DllPath)
    if ($taskExitCode -eq 0) {
        Write-Output "Unregistered: $DllPath"
        return
    }

    $taskRundll32Path = Get-SystemExecutable -Name 'rundll32.exe'
    $taskFallbackArgument = "$DllPath,DllUnregisterServer"
    $taskFallbackExitCode = Invoke-NativeProcess -FilePath $taskRundll32Path -ArgumentList @($taskFallbackArgument)
    if ($taskFallbackExitCode -ne 0) {
        Write-Warning "Could not unregister '$DllPath' (regsvr32=$taskExitCode, rundll32=$taskFallbackExitCode)"
    }
}

function Invoke-TsfRegister {
    param(
        [Parameter(Mandatory = $true)]
        [string]$DllPath
    )

    $taskRegsvr32Path = Get-SystemExecutable -Name 'regsvr32.exe'
    $taskExitCode = Invoke-NativeProcess -FilePath $taskRegsvr32Path -ArgumentList @('/s', $DllPath)
    if ($taskExitCode -ne 0) {
        throw "TSF registration failed for '$DllPath' (regsvr32 exit code $taskExitCode)"
    }
    Write-Output "regsvr32 completed for: $DllPath"
}

function Get-TsfRegistrationIdentity {
    param(
        [Parameter(Mandatory = $true)]
        [string]$TsfDllName
    )

    $taskVersionMatch = [regex]::Match(
        $TsfDllName,
        '^fire_tsf_(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-rc([1-9][0-9]*))?\.dll$')
    if (-not $taskVersionMatch.Success) {
        throw "Cannot derive TSF registration identity from: $TsfDllName"
    }

    $taskVersionParts = @(
        [int]$taskVersionMatch.Groups[1].Value,
        [int]$taskVersionMatch.Groups[2].Value,
        [int]$taskVersionMatch.Groups[3].Value
    )
    foreach ($taskVersionPart in $taskVersionParts) {
        if ($taskVersionPart -gt 255) {
            throw "TSF version component is out of GUID byte range: $TsfDllName"
        }
    }

    $taskRcNumber = if ($taskVersionMatch.Groups[4].Success) {
        [int]$taskVersionMatch.Groups[4].Value
    }
    else {
        0
    }
    if ($taskRcNumber -gt 127) {
        throw "TSF release candidate number is out of GUID range: $TsfDllName"
    }

    $taskVersionSuffix = '{0:X2}{1:X2}{2:X2}' -f $taskVersionParts[0], $taskVersionParts[1], $taskVersionParts[2]
    $taskClsidChannel = if ($taskRcNumber -ne 0) { 0x80 -bor $taskRcNumber } else { 0x3B }
    $taskProfileChannel = if ($taskRcNumber -ne 0) { 0x80 -bor $taskRcNumber } else { 0x2A }
    return [PSCustomObject]@{
        Clsid = ('{{8E9F0B21-3C4D-4E5A-9B7C-1F2A{0:X2}{1}}}' -f $taskClsidChannel, $taskVersionSuffix)
        Profile = ('{{A1B2C3D4-E5F6-4A7B-8C9D-0E1F{0:X2}{1}}}' -f $taskProfileChannel, $taskVersionSuffix)
    }
}

function Assert-TsfRegistered {
    param(
        [Parameter(Mandatory = $true)]
        [string]$DllPath,

        [Parameter(Mandatory = $true)]
        [string]$TsfDllName
    )

    $taskIdentity = Get-TsfRegistrationIdentity -TsfDllName $TsfDllName
    $taskComPath = "Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Classes\CLSID\$($taskIdentity.Clsid)\InprocServer32"
    if (-not (Test-Path -LiteralPath $taskComPath)) {
        throw "TSF COM registration is missing: $($taskIdentity.Clsid)"
    }

    $taskComKey = Get-Item -LiteralPath $taskComPath -ErrorAction Stop
    try {
        $taskRegisteredDllPath = [string]$taskComKey.GetValue('')
    }
    finally {
        $taskComKey.Close()
    }
    $taskExpectedDllPath = [System.IO.Path]::GetFullPath($DllPath)
    if (-not [string]::Equals(
        $taskRegisteredDllPath,
        $taskExpectedDllPath,
        [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "TSF COM path mismatch: expected '$taskExpectedDllPath', found '$taskRegisteredDllPath'"
    }

    $taskProfilePath = "Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\CTF\TIP\$($taskIdentity.Clsid)\LanguageProfile\0x00000804\$($taskIdentity.Profile)"
    if (-not (Test-Path -LiteralPath $taskProfilePath)) {
        throw "TSF language profile registration is missing: $($taskIdentity.Profile)"
    }

    Write-Output "Verified TSF registration: $($taskIdentity.Clsid)"
}

function Assert-CurrentUserTsfRegistered {
    param(
        [Parameter(Mandatory = $true)]
        [string]$TsfDllName
    )

    $taskIdentity = Get-TsfRegistrationIdentity -TsfDllName $TsfDllName
    $taskUserProfileBase = 'Registry::HKEY_CURRENT_USER\Control Panel\International\User Profile'
    if (Test-Path -LiteralPath $taskUserProfileBase) {
        foreach ($taskLanguageKey in @(Get-ChildItem -LiteralPath $taskUserProfileBase -ErrorAction SilentlyContinue)) {
            $taskRegistryKey = Get-Item -LiteralPath $taskLanguageKey.PSPath -ErrorAction SilentlyContinue
            if ($null -eq $taskRegistryKey) {
                continue
            }
            foreach ($taskValueName in @($taskRegistryKey.Property)) {
                if ($taskValueName -like "*$($taskIdentity.Clsid)$($taskIdentity.Profile)*") {
                    Write-Output "Verified interactive-user TSF profile: $taskValueName"
                    return
                }
            }
        }
    }
    throw "Interactive-user TSF profile is missing: $($taskIdentity.Profile)"
}

function Invoke-CurrentUserTsfInstall {
    param(
        [Parameter(Mandatory = $true)]
        [string]$DllPath,

        [Parameter(Mandatory = $true)]
        [string]$TsfDllName
    )

    $taskRegsvr32Path = Get-SystemExecutable -Name 'regsvr32.exe'
    $taskExitCode = Invoke-NativeProcess -FilePath $taskRegsvr32Path -ArgumentList @(
        '/s', '/n', '/i:user', $DllPath)
    if ($taskExitCode -ne 0) {
        throw "Interactive-user TSF registration failed (regsvr32 exit code $taskExitCode)"
    }
    Assert-CurrentUserTsfRegistered -TsfDllName $TsfDllName
}

function Invoke-CurrentUserTsfUninstall {
    param(
        [string]$DllPath
    )

    if (-not [string]::IsNullOrWhiteSpace($DllPath) -and
        (Test-Path -LiteralPath $DllPath -PathType Leaf)) {
        $taskRegsvr32Path = Get-SystemExecutable -Name 'regsvr32.exe'
        $taskExitCode = Invoke-NativeProcess -FilePath $taskRegsvr32Path -ArgumentList @(
            '/s', '/u', '/n', '/i:user', $DllPath)
        if ($taskExitCode -ne 0) {
            Write-Warning "Interactive-user TSF DllInstall cleanup returned $taskExitCode"
        }
    }
    Clear-WinFireCurrentUserRegistrationResidue
}

function Write-DefaultConfigIfMissing {
    param(
        [Parameter(Mandatory = $true)]
        [string]$TemplatePath,

        [Parameter(Mandatory = $true)]
        [string]$DestinationDirectory,

        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory
    )

    $taskConfigPath = Join-Path -Path $DestinationDirectory -ChildPath 'config.json'
    if (Test-Path -LiteralPath $taskConfigPath -PathType Leaf) {
        Write-Output "Preserved existing config: $taskConfigPath"
        return
    }

    if (-not (Test-Path -LiteralPath $TemplatePath -PathType Leaf)) {
        throw "Default configuration template not found: $TemplatePath"
    }

    $taskUtf8NoBom = [System.Text.UTF8Encoding]::new($false)
    $taskConfigText = [System.IO.File]::ReadAllText($TemplatePath, $taskUtf8NoBom)
    $taskJsonApplicationDirectory = $ApplicationDirectory.Replace('\', '\\')
    $taskConfigText = $taskConfigText.Replace('{APP}', $taskJsonApplicationDirectory)
    [System.IO.File]::WriteAllText($taskConfigPath, $taskConfigText, $taskUtf8NoBom)
    Write-Output "Created default config: $taskConfigPath"
}

function Build-DictionaryIfMissing {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory,

        [Parameter(Mandatory = $true)]
        [string]$DestinationDirectory
    )

    $taskDictionaryPath = Join-Path -Path $DestinationDirectory -ChildPath 'wb_py_dict.sqlite'
    if (Test-Path -LiteralPath $taskDictionaryPath -PathType Leaf) {
        Write-Output "Preserved existing dictionary: $taskDictionaryPath"
        return
    }

    $taskTableBuilderPath = Join-Path -Path $ApplicationDirectory -ChildPath 'tablebuilder.exe'
    $taskWubiTablePath = Join-Path -Path $ApplicationDirectory -ChildPath 'tables\wb_table.txt'
    $taskPinyinTablePath = Join-Path -Path $ApplicationDirectory -ChildPath 'tables\py_table.txt'
    foreach ($taskRequiredPath in @($taskTableBuilderPath, $taskWubiTablePath, $taskPinyinTablePath)) {
        if (-not (Test-Path -LiteralPath $taskRequiredPath -PathType Leaf)) {
            throw "Dictionary build input not found: $taskRequiredPath"
        }
    }

    $taskTemporaryDictionaryPath = "$taskDictionaryPath.installing-$PID"
    if (Test-Path -LiteralPath $taskTemporaryDictionaryPath) {
        Remove-Item -LiteralPath $taskTemporaryDictionaryPath -Force -ErrorAction Stop
    }

    try {
        $taskExitCode = Invoke-NativeProcess -FilePath $taskTableBuilderPath -ArgumentList @(
            '--create-dict', $taskWubiTablePath, 'wb_dict', $taskTemporaryDictionaryPath)
        if ($taskExitCode -ne 0) {
            throw "wb_dict creation failed (exit code $taskExitCode)"
        }

        $taskExitCode = Invoke-NativeProcess -FilePath $taskTableBuilderPath -ArgumentList @(
            '--create-dict', $taskPinyinTablePath, 'py_dict', $taskTemporaryDictionaryPath)
        if ($taskExitCode -ne 0) {
            throw "py_dict creation failed (exit code $taskExitCode)"
        }

        $taskExitCode = Invoke-NativeProcess -FilePath $taskTableBuilderPath -ArgumentList @(
            '--combine-dict', $taskTemporaryDictionaryPath)
        if ($taskExitCode -ne 0) {
            throw "dictionary combine failed (exit code $taskExitCode)"
        }

        $taskDictionarySize = (Get-Item -LiteralPath $taskTemporaryDictionaryPath -ErrorAction Stop).Length
        if ($taskDictionarySize -lt 5MB) {
            throw "generated dictionary is too small: $taskDictionarySize bytes"
        }

        Move-Item -LiteralPath $taskTemporaryDictionaryPath -Destination $taskDictionaryPath -ErrorAction Stop
        Write-Output "Created dictionary: $taskDictionaryPath ($taskDictionarySize bytes)"
    }
    finally {
        if (Test-Path -LiteralPath $taskTemporaryDictionaryPath) {
            Remove-Item -LiteralPath $taskTemporaryDictionaryPath -Force -ErrorAction SilentlyContinue
        }
    }
}

function Remove-RegistryChildrenByPrefix {
    param(
        [Parameter(Mandatory = $true)]
        [string]$BasePath
    )

    if (-not (Test-Path -LiteralPath $BasePath)) {
        return
    }

    foreach ($taskRegistryChild in @(Get-ChildItem -LiteralPath $BasePath -ErrorAction SilentlyContinue)) {
        if ($taskRegistryChild.PSChildName -like '{8E9F0B21-3C4D-4E5A-9B7C-1F2A*') {
            Remove-Item -LiteralPath $taskRegistryChild.PSPath -Recurse -Force -ErrorAction Stop
            Write-Output "Removed registration: $($taskRegistryChild.PSPath)"
        }
    }
}

function Clear-WinFireCurrentUserRegistrationResidue {
    Remove-RegistryChildrenByPrefix -BasePath 'Registry::HKEY_CURRENT_USER\SOFTWARE\Microsoft\CTF\TIP'

    $taskSortOrderBase = 'Registry::HKEY_CURRENT_USER\Software\Microsoft\CTF\SortOrder\AssemblyItem'
    if (Test-Path -LiteralPath $taskSortOrderBase) {
        foreach ($taskLanguageKey in @(Get-ChildItem -LiteralPath $taskSortOrderBase -ErrorAction SilentlyContinue)) {
            foreach ($taskProfileKey in @(Get-ChildItem -LiteralPath $taskLanguageKey.PSPath -ErrorAction SilentlyContinue)) {
                foreach ($taskEntryKey in @(Get-ChildItem -LiteralPath $taskProfileKey.PSPath -ErrorAction SilentlyContinue)) {
                    $taskEntry = Get-ItemProperty -LiteralPath $taskEntryKey.PSPath -ErrorAction SilentlyContinue
                    $taskClsidProperty = if ($null -ne $taskEntry) {
                        $taskEntry.PSObject.Properties['CLSID']
                    }
                    else {
                        $null
                    }
                    if ($null -ne $taskClsidProperty -and
                        $taskClsidProperty.Value -match '8E9F0B21-3C4D-4E5A-9B7C-1F2A') {
                        Remove-Item -LiteralPath $taskEntryKey.PSPath -Force -ErrorAction Stop
                        Write-Output "Removed SortOrder entry: $($taskEntryKey.PSPath)"
                    }
                }
            }
        }
    }

    $taskUserProfileBase = 'Registry::HKEY_CURRENT_USER\Control Panel\International\User Profile'
    if (Test-Path -LiteralPath $taskUserProfileBase) {
        foreach ($taskLanguageKey in @(Get-ChildItem -LiteralPath $taskUserProfileBase -ErrorAction SilentlyContinue)) {
            $taskRegistryKey = Get-Item -LiteralPath $taskLanguageKey.PSPath -ErrorAction SilentlyContinue
            if ($null -eq $taskRegistryKey) {
                continue
            }
            foreach ($taskValueName in @($taskRegistryKey.Property)) {
                if ($taskValueName -match '8E9F0B21-3C4D-4E5A-9B7C-1F2A') {
                    Remove-ItemProperty -LiteralPath $taskLanguageKey.PSPath -Name $taskValueName -Force -ErrorAction Stop
                    Write-Output "Removed user-profile input method: $taskValueName"
                }
            }
        }
    }
}

function Clear-WinFireRegistrationResidue {
    foreach ($taskRegistryBase in @(
        'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Classes\CLSID',
        'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Classes\Wow6432Node\CLSID',
        'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\CTF\TIP'
    )) {
        Remove-RegistryChildrenByPrefix -BasePath $taskRegistryBase
    }
    Clear-WinFireCurrentUserRegistrationResidue
}

function Remove-LegacyInnoFiles {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory
    )

    if (-not (Test-Path -LiteralPath $ApplicationDirectory -PathType Container)) {
        return
    }

    foreach ($taskLegacyFile in @(Get-ChildItem -LiteralPath $ApplicationDirectory -File -ErrorAction SilentlyContinue)) {
        if ($taskLegacyFile.Name -match '^unins\d{3}\.(exe|dat|msg)$') {
            Remove-FileOrDefer -Path $taskLegacyFile.FullName
        }
    }
}

function Remove-KnownProgramFiles {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory
    )

    if (-not (Test-Path -LiteralPath $ApplicationDirectory -PathType Container)) {
        return
    }

    # uninstall.exe, the installed maintenance helper, and machine metadata are
    # the retry anchor. NSIS removes them only after every fallible cleanup
    # action (including optional user-data removal) has succeeded.
    foreach ($taskFileName in @('fire_dictd.exe', 'fire_config.exe', 'tablebuilder.exe', '.winfire-reboot-required')) {
        Remove-FileOrDefer -Path (Join-Path -Path $ApplicationDirectory -ChildPath $taskFileName)
    }

    foreach ($taskTsfFile in @(
        Get-ChildItem -LiteralPath $ApplicationDirectory -Filter 'fire_tsf*.dll' -File -ErrorAction SilentlyContinue
    )) {
        Remove-FileOrDefer -Path $taskTsfFile.FullName
    }

    Remove-AbandonedPendingExecutables -ApplicationDirectory $ApplicationDirectory
    Remove-LegacyInnoFiles -ApplicationDirectory $ApplicationDirectory

    $taskTablesDirectory = Join-Path -Path $ApplicationDirectory -ChildPath 'tables'
    Remove-OwnedDirectoryTree -Path $taskTablesDirectory
}

function Invoke-QuietUninstall {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory,

        [switch]$DeleteUserData
    )

    $taskInstalledUninstaller = Join-Path -Path $ApplicationDirectory -ChildPath 'uninstall.exe'
    if (-not (Test-Path -LiteralPath $taskInstalledUninstaller -PathType Leaf)) {
        throw "Installed uninstaller not found: $taskInstalledUninstaller"
    }

    # NSIS normally launches a temporary child and returns before that child
    # finishes, losing its exit code. Make the temporary copy explicitly and
    # run it in-place with _?= so automation receives the real 0/1/3010 result.
    $taskTemporaryDirectory = Join-Path -Path ([System.IO.Path]::GetTempPath()) -ChildPath (
        'WinFire-Uninstall-{0}' -f [guid]::NewGuid().ToString('N'))
    $taskTemporaryUninstaller = Join-Path -Path $taskTemporaryDirectory -ChildPath 'uninstall.exe'
    New-Item -ItemType Directory -Path $taskTemporaryDirectory -ErrorAction Stop | Out-Null
    try {
        Copy-Item -LiteralPath $taskInstalledUninstaller -Destination $taskTemporaryUninstaller -ErrorAction Stop
        # NSIS requires the unquoted _?= argument to be last; it consumes the
        # remainder of the command line, including spaces in the install path.
        $taskUninstallerArgumentText = if ($DeleteUserData.IsPresent) {
            "/S /PURGE=1 _?=$ApplicationDirectory"
        }
        else {
            "/S _?=$ApplicationDirectory"
        }
        $taskStartInfo = New-Object System.Diagnostics.ProcessStartInfo
        $taskStartInfo.FileName = $taskTemporaryUninstaller
        $taskStartInfo.Arguments = $taskUninstallerArgumentText
        $taskStartInfo.WorkingDirectory = $taskTemporaryDirectory
        $taskStartInfo.UseShellExecute = $true
        $taskUninstallerProcess = [System.Diagnostics.Process]::Start($taskStartInfo)
        if ($null -eq $taskUninstallerProcess) {
            throw 'Quiet uninstaller process did not start'
        }
        try {
            $taskUninstallerProcess.WaitForExit()
            return $taskUninstallerProcess.ExitCode
        }
        finally {
            $taskUninstallerProcess.Dispose()
        }
    }
    finally {
        Remove-Item -LiteralPath $taskTemporaryDirectory -Recurse -Force -ErrorAction SilentlyContinue
    }
}

function Complete-Install {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory,

        [Parameter(Mandatory = $true)]
        [string]$TsfDllName
    )

    if ([System.IO.Path]::GetFileName($TsfDllName) -ne $TsfDllName -or
        $TsfDllName -notmatch '^fire_tsf_(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)(?:-rc[1-9][0-9]*)?\.dll$') {
        throw "Invalid current TSF DLL name: $TsfDllName"
    }

    $taskApplicationDirectory = Get-SafeDirectoryPath -Path $ApplicationDirectory -Description 'install directory'

    $taskVersionText = $TsfDllName.Substring(
        'fire_tsf_'.Length,
        $TsfDllName.Length - 'fire_tsf_'.Length - '.dll'.Length)
    foreach ($taskExecutableName in @('fire_config', 'fire_dictd', 'tablebuilder')) {
        $taskStagedExecutable = Join-Path -Path $taskApplicationDirectory -ChildPath "$taskExecutableName.pending-$taskVersionText.exe"
        $taskDestinationExecutable = Join-Path -Path $taskApplicationDirectory -ChildPath "$taskExecutableName.exe"
        Promote-StagedExecutable -StagedPath $taskStagedExecutable -DestinationPath $taskDestinationExecutable
    }

    $taskRequiredFiles = @(
        (Join-Path -Path $taskApplicationDirectory -ChildPath $TsfDllName),
        (Join-Path -Path $taskApplicationDirectory -ChildPath 'fire_config.exe'),
        (Join-Path -Path $taskApplicationDirectory -ChildPath 'fire_dictd.exe'),
        (Join-Path -Path $taskApplicationDirectory -ChildPath 'tablebuilder.exe'),
        (Join-Path -Path $taskApplicationDirectory -ChildPath 'winfire-maintenance.ps1'),
        (Join-Path -Path $taskApplicationDirectory -ChildPath 'config.default.json'),
        (Join-Path -Path $taskApplicationDirectory -ChildPath 'tables\wb_table.txt'),
        (Join-Path -Path $taskApplicationDirectory -ChildPath 'tables\wb_98_table.txt'),
        (Join-Path -Path $taskApplicationDirectory -ChildPath 'tables\py_table.txt')
    )
    foreach ($taskRequiredFile in $taskRequiredFiles) {
        if (-not (Test-Path -LiteralPath $taskRequiredFile -PathType Leaf)) {
            throw "Required installed file is missing: $taskRequiredFile"
        }
    }

    $taskIcaclsPath = Get-SystemExecutable -Name 'icacls.exe'
    $taskAclExitCode = Invoke-NativeProcess -FilePath $taskIcaclsPath -ArgumentList @(
        $taskApplicationDirectory,
        '/grant',
        '*S-1-15-2-1:(OI)(CI)(RX)',
        '/T',
        '/C',
        '/Q')
    if ($taskAclExitCode -ne 0) {
        Write-Warning "AppContainer ACL command returned exit code $taskAclExitCode"
    }

    # Resolve the desktop user before doing any per-user work. Under an
    # over-the-shoulder UAC prompt this is intentionally not the elevated
    # administrator account that owns the installer process.
    $taskInteractiveUser = Get-InteractiveUserContext
    Write-WinFireMachineMetadata -Context $taskInteractiveUser

    $taskCurrentTsfPath = Join-Path -Path $taskApplicationDirectory -ChildPath $TsfDllName
    foreach ($taskInstalledTsf in @(
        Get-ChildItem -LiteralPath $taskApplicationDirectory -Filter 'fire_tsf*.dll' -File -ErrorAction SilentlyContinue
    )) {
        if ([string]::Equals(
            $taskInstalledTsf.FullName,
            $taskCurrentTsfPath,
            [System.StringComparison]::OrdinalIgnoreCase)) {
            continue
        }
        try {
            Invoke-TsfUnregister -DllPath $taskInstalledTsf.FullName
            Remove-FileOrDefer -Path $taskInstalledTsf.FullName
        }
        catch {
            Write-Warning "Old TSF cleanup failed for '$($taskInstalledTsf.FullName)': $($_.Exception.Message)"
        }
    }

    Remove-LegacyInnoFiles -ApplicationDirectory $taskApplicationDirectory

    # Register last: an old DLL's DllUnregisterServer treats every other
    # version as stale, so unregistering an old DLL after the new one would
    # remove the newly registered profile.
    Invoke-TsfRegister -DllPath $taskCurrentTsfPath
    Assert-TsfRegistered -DllPath $taskCurrentTsfPath -TsfDllName $TsfDllName

    # Config/dictionary initialization, HKCU startup, and the user-level TSF
    # profile all run with the desktop Explorer token (medium integrity).
    Invoke-InteractiveUserMaintenance -ApplicationDirectory $taskApplicationDirectory -UserAction 'CompleteUserInstall' -TsfDllName $TsfDllName
}

function Complete-UserInstall {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ApplicationDirectory,

        [Parameter(Mandatory = $true)]
        [string]$TsfDllName
    )

    $taskApplicationDirectory = Get-SafeDirectoryPath -Path $ApplicationDirectory -Description 'install directory'
    $taskDestinationDirectory = Get-SafeDirectoryPath -Path (Join-Path -Path $env:APPDATA -ChildPath 'WinFire') -Description 'user-data directory'
    if (-not (Test-Path -LiteralPath $taskDestinationDirectory -PathType Container)) {
        New-Item -ItemType Directory -Path $taskDestinationDirectory -ErrorAction Stop | Out-Null
    }

    $taskTemplatePath = Join-Path -Path $taskApplicationDirectory -ChildPath 'config.default.json'
    try {
        Write-DefaultConfigIfMissing -TemplatePath $taskTemplatePath -DestinationDirectory $taskDestinationDirectory -ApplicationDirectory $taskApplicationDirectory
    }
    catch {
        Write-Warning "Default configuration was not created: $($_.Exception.Message)"
    }

    try {
        Build-DictionaryIfMissing -ApplicationDirectory $taskApplicationDirectory -DestinationDirectory $taskDestinationDirectory
    }
    catch {
        Write-Warning "Dictionary was not created; it can be rebuilt from the configuration tool: $($_.Exception.Message)"
    }

    $taskCurrentTsfPath = Join-Path -Path $taskApplicationDirectory -ChildPath $TsfDllName
    Invoke-CurrentUserTsfInstall -DllPath $taskCurrentTsfPath -TsfDllName $TsfDllName
    Set-CurrentUserStartupRegistration -ApplicationDirectory $taskApplicationDirectory
}

$taskInstallDirectory = Get-SafeDirectoryPath -Path $InstallDir -Description 'install directory'

try {
    switch ($Action) {
        'PrepareInstall' {
            Clear-StalePendingOperations
            Stop-WinFireProcesses -ApplicationDirectory $taskInstallDirectory
            Remove-AbandonedPendingExecutables -ApplicationDirectory $taskInstallDirectory
        }

        'CompleteInstall' {
            if ([string]::IsNullOrWhiteSpace($CurrentTsfDll)) {
                throw 'CurrentTsfDll is required for CompleteInstall'
            }
            Complete-Install -ApplicationDirectory $taskInstallDirectory -TsfDllName $CurrentTsfDll
        }

        'CompleteUserInstall' {
            if ([string]::IsNullOrWhiteSpace($CurrentTsfDll)) {
                throw 'CurrentTsfDll is required for CompleteUserInstall'
            }
            Complete-UserInstall -ApplicationDirectory $taskInstallDirectory -TsfDllName $CurrentTsfDll
        }

        'LaunchUserBackend' {
            Start-InstalledApplicationAsInteractiveUser -ApplicationDirectory $taskInstallDirectory -ExecutableName 'fire_dictd.exe' -ShowWindow $false
        }

        'LaunchUserConfig' {
            Start-InstalledApplicationAsInteractiveUser -ApplicationDirectory $taskInstallDirectory -ExecutableName 'fire_config.exe' -ShowWindow $true
        }

        'QuietUninstall' {
            $taskQuietUninstallParameters = @{
                ApplicationDirectory = $taskInstallDirectory
                DeleteUserData = $Purge.IsPresent
            }
            $taskQuietUninstallExitCode = Invoke-QuietUninstall @taskQuietUninstallParameters
            if ($taskQuietUninstallExitCode -eq 3010) {
                $script:taskRebootRequired = $true
            }
            elseif ($taskQuietUninstallExitCode -ne 0) {
                throw "Quiet uninstaller failed (exit code $taskQuietUninstallExitCode)"
            }
        }

        'UninstallProgram' {
            Clear-StalePendingOperations
            Stop-WinFireProcesses -ApplicationDirectory $taskInstallDirectory
            $taskStoredUserSid = Get-WinFireMachineMetadataValue -Name 'UserSid'
            if (-not [string]::IsNullOrWhiteSpace($taskStoredUserSid)) {
                $taskInteractiveUser = Get-InteractiveUserContext
                if (-not [string]::Equals(
                    $taskStoredUserSid,
                    $taskInteractiveUser.Sid,
                    [System.StringComparison]::OrdinalIgnoreCase)) {
                    throw "WinFire belongs to user SID $taskStoredUserSid, but the active desktop user is $($taskInteractiveUser.Sid)"
                }
            }
            $taskInstalledTsfFiles = @(
                Get-ChildItem -LiteralPath $taskInstallDirectory -Filter 'fire_tsf*.dll' -File -ErrorAction SilentlyContinue
            )
            $taskUserTsf = $taskInstalledTsfFiles |
                Sort-Object -Property LastWriteTimeUtc -Descending |
                Select-Object -First 1
            Invoke-InteractiveUserMaintenance -ApplicationDirectory $taskInstallDirectory -UserAction 'UninstallUser' -TsfDllName $(
                if ($null -ne $taskUserTsf) { $taskUserTsf.Name } else { '' })
            foreach ($taskInstalledTsf in $taskInstalledTsfFiles) {
                Invoke-TsfUnregister -DllPath $taskInstalledTsf.FullName
            }
            Clear-WinFireRegistrationResidue
            Remove-KnownProgramFiles -ApplicationDirectory $taskInstallDirectory
        }

        'UninstallUser' {
            Remove-CurrentUserStartupRegistration
            $taskCurrentTsfPath = if ([string]::IsNullOrWhiteSpace($CurrentTsfDll)) {
                ''
            }
            else {
                Join-Path -Path $taskInstallDirectory -ChildPath $CurrentTsfDll
            }
            Invoke-CurrentUserTsfUninstall -DllPath $taskCurrentTsfPath
        }

        'RemoveUserData' {
            if ([string]::IsNullOrWhiteSpace($UserDataDir) -or
                [string]::IsNullOrWhiteSpace($LocalDataDir)) {
                throw 'UserDataDir and LocalDataDir are required for RemoveUserData'
            }
            Stop-WinFireProcesses -ApplicationDirectory $taskInstallDirectory
            Remove-OwnedDirectoryTree -Path $UserDataDir
            Remove-OwnedDirectoryTree -Path $LocalDataDir
        }
    }
}
catch {
    $taskFailureDetail = $_.Exception.Message
    if (-not [string]::IsNullOrWhiteSpace($_.ScriptStackTrace)) {
        $taskFailureDetail += "`r`n$($_.ScriptStackTrace)"
    }
    Write-MaintenanceFailureResult -Path $ResultFile -Message $taskFailureDetail
    Write-Output "WinFire maintenance action '$Action' failed: $($_.Exception.Message)"
    exit 1
}

if ($script:taskRebootRequired) {
    exit 3010
}
exit 0
