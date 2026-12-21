# WinFire Code Signing Policy

WinFire is applying for code signing through SignPath Foundation. The following attribution applies only to releases marked as signed in the [release notes](https://github.com/limalivy/WinFire/releases).

> Free code signing provided by [SignPath.io](https://signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

This document describes the code signing policy, team roles, signed artifacts, and privacy guarantees for **WinFire (微火五笔输入法)** (`https://github.com/limalivy/WinFire`).

---

## 1. Team Roles & Governance

All accounts with commit, review, release, or signing approval privileges are required to have Two-Factor Authentication (2FA) enabled.

| Role | GitHub Account(s) | Responsibility |
|------|-------------------|----------------|
| **Maintainer / Committer** | `@limalivy` | Develops and merges changes to the public repository (`main` branch). |
| **Reviewer / Approver** | `@limalivy` | Reviews release builds and approves official SignPath signing requests. |

---

## 2. Signing Scope & Trusted Build Pipeline

- **Build Environment**: Official release binaries are built exclusively from this public repository on GitHub-hosted runners (`windows-latest`) via GitHub Actions (`.github/workflows/build-installer.yml`).
- **Signed Artifacts**: Only first-party binaries compiled directly from WinFire's open-source repository are submitted for signing:
  1. `fire_tsf.dll` — TSF Text Input Processor DLL (installed as `fire_tsf_<version>.dll`).
  2. `fire_dictd.exe` — Local background dictionary and statistics service.
  3. `fire_config.exe` — Local Win32 settings and dictionary management utility.
  4. `tablebuilder.exe` — Local Wubi/Pinyin code-table-to-SQLite builder.
  5. `WinFire-Setup-v<version>.exe` — Single-file Inno Setup installer bundling the signed binaries above.
- **No Third-Party / Closed-Source Binaries**: WinFire does not sign third-party closed-source binaries or unrelated tools. All source code is open source under the [MIT License](LICENSE).

---

## 3. Privacy Policy

WinFire is a **100% offline, local-only** Windows Input Method Editor (IME):

- **No Network Communication**: WinFire does not establish any outbound or inbound network connections, does not perform telemetry, analytics, or crash reporting, and does not send keystrokes, typed text, dictionaries, or usage statistics to any server.
- **Local Data Only**: User configuration (`config.json`), compiled dictionary (`wb_py_dict.sqlite`), user dictionary (`user-dict.txt`), and optional local typing statistics (`statistics.sqlite`) are stored strictly on the user's local machine under `%APPDATA%\WinFire\` (with optional debug logs under `%LOCALAPPDATA%\WinFire\`).
- **User Control**: Users can inspect, export, or clear local statistics at any time via `fire_config.exe`, and may choose to delete all local user data during uninstallation.

---

## 4. Verifying Official Signatures

For a release marked as signed on [GitHub Releases](https://github.com/limalivy/WinFire/releases), follow these steps before installation.

1. Right-click `WinFire-Setup-v<version>.exe` (or any installed binary under `%ProgramFiles%\WinFire\`) and open **Properties**.
2. Open the **Digital Signatures** tab.
3. Confirm that a valid signature is present with signer **`SignPath Foundation`** and a valid timestamp.
