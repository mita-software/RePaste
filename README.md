# RePaste

A native, keyboard-first Windows clipboard and AI prompt manager with a protected Secrets vault and an integrated emoji, GIF, kaomoji and symbol picker.

Current development and validation target: Windows 11 x64. Windows 10 is deferred and is not a current test or compatibility requirement. Responsiveness comes first; low resource usage comes second.

- [Product specification](docs/SPECIFICATION.md)
- [Implementation plan](docs/IMPLEMENTATION_PLAN.md)
- [AI agent instructions](AGENTS.md)

## Phase 0 prototype

Development preview. Captures new Unicode text, HTML, RTF, PNG and DIB clipboard representations after startup; history and pins persist in a user-bound DPAPI-encrypted file under %LOCALAPPDATA%\\RePaste\\history.dpapi. Background saves replace the previous encrypted file only after a complete write. If loading fails, preserve that file and use session-only history. DPAPI does not protect against other processes running as the same Windows user. Skips file copies, known private markers, denied history/cloud policy flags and internal copies. Limits: 200 items, 256 KiB per text, 8 MiB per rich representation, 16 MiB per item, 32 MiB total payload. Oldest unpinned entries are evicted; new entries are skipped if pinned content fills the budget. Pause before copying sensitive data; unmarked sensitive text can be captured. The native comparison build does not implement Secrets. Tray > Clipboard settings configures unpinned count/storage limits, thumbnails and excluded executable names (e.g. notepad.exe). Preferences are DPAPI-encrypted in HKCU. Exclusions use the clipboard-owner process, not guaranteed original source; unknown owners are skipped when exclusions exist. Age retention and source display are excluded from scope.

Build prerequisites: Visual Studio 2022 with Desktop development with C++, Windows SDK, CMake 3.25+ and Git. From a terminal in the repository:

    cmake --preset windows-x64
    cmake --build --preset release
    ctest --preset release

Run `build/windows-x64/Release/RePaste.exe`. Open via Ctrl+Alt+V or tray, type to filter, navigate with arrows, Enter to paste original representations into the editor, Shift+Enter for plain text (on Shift release), or Ctrl+Enter to copy. Image-only entries have no plain text action. The DPI-scaled, resizable panel uses multiline previews and fits the caret monitor's work area. The last manual size is retained for the session. Image thumbnails decode lazily on a worker (PNG and common uncompressed DIB layouts); unsupported images retain type labels. HTML/RTF is not rendered. Target applications decide which representation to consume. Existing RHP1 encrypted history migrates on the next save; older previews cannot read RHP2. Open from the target editor with the hotkey. Ctrl+P pins/unpins, Ctrl+Tab switches Clipboard/Pinned, Delete removes the selected item when the list has focus. Tray menu pauses monitoring or clears unpinned items. Esc clears/closes. Title-bar Close hides the native panel; use the tray menu to exit. Test only in a disposable editor: pasting replaces system clipboard contents. The tray menu offers experimental Win+V replacement for the current session (ordinary registration first, otherwise a narrowly scoped low-level hook). Off by default; Ctrl+Alt+V remains available. Win+. and Win+; are unchanged. The prototype uses the VS generator to avoid a separate Ninja/MSVC environment bootstrap.

For desktop testing without build tools, a maintainer may run the `Phase 0 preview` workflow on `main` with explicit public-preview approval and a new numeric version. It builds and tests, then publishes `RePaste-Setup-x64.exe` and `SHA256SUMS.txt` to the corresponding preview release. Existing tags are not overwritten. The installer is unsigned and is not a production release. CI compiles the installer but does not upload routine artifacts or cache.

### Building the WinUI frontend locally

The supported build uses Visual Studio 2022 (v143), Desktop C++ and the C++ Windows application/WinUI build tools, with a compatible Windows SDK and NuGet restore. From the repository root:

    powershell -NoProfile -File scripts/build-winui.ps1

An **experimental, opt-in** compatibility path is provided for the owner's VS 18 Build Tools installation with desktop v145 and Windows SDK 10.0.28000.0, without installing the Windows Store C++ toolset:

    powershell -NoProfile -File scripts/build-winui.ps1 -Mode Compatibility -Clean

The compatibility script detects the installed SDK (or accepts `-SdkVersion 10.0.28000.0`). It restores packages and uses isolated output under `build/winui-compat/`; the executable is `build/winui-compat/bin/RePaste.exe`. Omit `-Clean` for incremental development. The standard executable remains `build/winui/RePaste.exe`. Exit any running RePaste from its tray before rebuilding or launching.

In VS Code, use **Tasks: Run Build Task** (Ctrl+Shift+B) for the standard build, or **Tasks: Run Task** and select **RePaste: build WinUI (compatibility)**. Select the matching Run and Debug configuration and press F5 (requires the Microsoft C/C++ extension for debugging). The compatibility clean task is also available. No system execution-policy changes are required; use a trusted script in accordance with your local PowerShell policy.

The compatibility target uses internal XAML targets and explicit generated objects for the pinned Windows App SDK. It is not a Microsoft-supported replacement for the WinUI toolset. The previous manual workaround built and launched on the owner's machine, but this packaged clean/incremental workflow still needs local Windows verification. Do not use it for CI or release packaging. After a successful clean build, remove only the earlier experimental `RePaste.Local.targets`, `build-evaluated.xml` and `winui/stdafx.h` if they are your own untracked files; they are not inputs to this script. Revalidate the compatibility target whenever the toolset or SDK packages change.

### Preparing the release payload

After a successful WinUI build, run:

    powershell -NoProfile -File scripts/stage-release.ps1 -Mode Standard

The local experimental build can be staged for desktop testing with `-Mode Compatibility`. The output is `build/release-stage/standard/` or `build/release-stage/compatibility/` respectively. It contains RePaste.exe and the runtime files, excludes known developer-only build artifacts and the former RePastePreview.exe, and prints the original/staged file counts and sizes. The original build and its debug symbols are unchanged. The standard stage is the input to the preview installer. Do not prune SDK runtime files until clean Windows 11 validation establishes that they are unnecessary. The legacy Win32 comparison build is retained for tests but no longer included in future preview packages.

If startup was enabled using the old executable name, open Settings in the renamed executable and enable/save Start with Windows again; the existing startup registry value uses the executable path.

### Building the installer

Inno Setup 6.3+ or 7 is needed only on the packaging machine. See https://jrsoftware.org/inno-setup/purchase for commercial-license guidance before production use; no purchase or automatic installation is performed by the script. After building WinUI, run:

    powershell -NoProfile -File scripts/build-installer.ps1 -Mode Standard

For a local experimental compatibility test installer use `-Mode Compatibility` instead. The script stages the existing build, invokes ISCC.exe (or use `-CompilerPath`), and writes `build/installer/standard/RePaste-Setup-x64.exe` or `build/installer/compatibility/RePaste-Setup-x64.exe`, plus SHA256SUMS.txt. Use `-Version 0.0.19` to specify the version. Official previews use the standard build only. The installer requires Windows 11 x64, installs per-user to `%LOCALAPPDATA%/Programs/RePaste`, creates a Start menu shortcut and offers desktop/startup options. Exit RePaste from its tray before installing, upgrading or uninstalling. Uninstall preserves local data by default; interactive opt-in removes known local data files and RePaste settings, not external backups, public artwork cache or Windows Hello provider keys. A silent uninstall retains user data. Clean-desktop install/upgrade/uninstall validation remains required.

### WinUI frontend

Install the development preview or run RePaste.exe from a complete staged WinUI directory after exiting any running RePaste from the tray. The two executables use one shared core, history/preferences and single-instance mutex; only one may run. The WinUI panel opens with Ctrl+Alt+V, or optional Win+V via tray. It has live history, persistent pins, copy/paste, delete, search, system/light/dark theme (session only), and a selected-image preview. The native settings dialog remains available in the tray. Close hides the panel; Exit terminates the app. This integration is pending Windows desktop confirmation. Native Win32 remains available for comparison.

WinUI Management adds text prompt creation/edit/duplicate/delete, category paths, favorites, search, and Save as prompt for clipboard text. The AI Prompts tab pastes or copies text through the existing core. Prompts and category paths use a separate DPAPI-encrypted file (1000 prompts/categories, 32 MiB encoded content); clearing clipboard history does not affect prompts. Category deletion preserves prompts in the parent category. Add multiple copied files/images in Management and Save. Copy selected file transfers one virtual file into compatible applications while RePaste remains running, without temporary plaintext files. Limits: 8 MiB/file, 16 files/prompt. PRP1/PRP2 migrate on next save; older previews cannot read PRP3. Selected raster image preview and drag/drop import are supported. Outbound drag/drop is deferred. Recent tracks successful clipboard transfers (including manual-paste fallback) for clipboard items, prompts and local characters via encrypted reference-only history. Emoji uses a starter Unicode catalog rendered by Windows fonts; Kaomoji and Symbols are internal searchable catalogs. Full emoji coverage, grid/category UI, online sources and GIF remain pending. RHP3 stores stable clipboard IDs; older previews cannot read RHP3. Settings remain in the native tray dialog.

The WinUI Secrets preview supports PIN/Open access, recovery password, record editing, private field copy and automatic locking. Windows Hello uses a device-local Passport KSP key with mandatory fresh gesture checks; direct secret paste is available. Hello requires Windows configuration and successful device-specific enrollment self-test. Desktop validation is pending; use synthetic values only. Use synthetic test values only; desktop security validation is pending.

Online media: Windows Emoji is the default. Optional Twemoji artwork (Twitter and contributors, CC BY 4.0, https://github.com/jdecked/twemoji) loads via Load preview, then Copy as image; retain attribution when reusing artwork. GIF searches Wikimedia Commons (public domain/CC0 only), explicitly loads the selected preview and transfers original GIF plus first-frame PNG; animated paste depends on target. Source and license opens the provider page. Queries entered in GIF search are sent to Commons only on explicit search. No disk media cache or shared API keys. Desktop validation pending.

WinUI Settings is available in Management or the tray. Theme, emoji source, section order/visibility, ordinary default section and optional Win+V replacement persist. Ctrl+Tab and Ctrl+1–9 follow visible order. Clipboard preferences retain the existing encrypted registry format. Secrets remains a separate explicit entry. Win32 retains its existing dialog.

Settings now includes optional Windows emoji hotkey replacement, Ctrl+Alt+letter shortcuts for AI Prompts and Secrets, and start with Windows. Startup uses the current executable path; re-enable after moving the preview. Search All queries local canonical content only, including hidden sections; Secrets and online GIF/artwork are excluded. Desktop validation pending.
