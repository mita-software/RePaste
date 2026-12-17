# RePaste

A native, keyboard-first Windows clipboard and AI prompt manager with a protected Secrets vault and an integrated emoji, GIF, kaomoji and symbol picker.

Current development and validation target: Windows 11 x64. Windows 10 is deferred and is not a current test or compatibility requirement. Responsiveness comes first; low resource usage comes second.

- [Product specification](docs/SPECIFICATION.md)
- [Implementation plan](docs/IMPLEMENTATION_PLAN.md)
- [AI agent instructions](AGENTS.md)

## Phase 0 prototype

Development preview. Captures new Unicode text, HTML, RTF, PNG and DIB clipboard representations after startup; history and pins persist in a user-bound DPAPI-encrypted file under %LOCALAPPDATA%\\RePaste\\history.dpapi. Background saves replace the previous encrypted file only after a complete write. If loading fails, preserve that file and use session-only history. DPAPI does not protect against other processes running as the same Windows user. Skips file copies, known private markers, denied history/cloud policy flags and internal copies. Limits: 200 items, 256 KiB per text, 8 MiB per rich representation, 16 MiB per item, 32 MiB total payload. Oldest unpinned entries are evicted; new entries are skipped if pinned content fills the budget. Pause before copying sensitive data; unmarked sensitive text can be captured. Secrets and installer are not implemented yet. Tray > Clipboard settings configures unpinned count/storage limits, thumbnails and excluded executable names (e.g. notepad.exe). Preferences are DPAPI-encrypted in HKCU. Exclusions use the clipboard-owner process, not guaranteed original source; unknown owners are skipped when exclusions exist. Age retention and source display remain pending.

Build prerequisites: Visual Studio 2022 with Desktop development with C++, Windows SDK, CMake 3.25+ and Git. From a terminal in the repository:

    cmake --preset windows-x64
    cmake --build --preset release
    ctest --preset release

Run `build/windows-x64/Release/RePaste.exe`. Open via Ctrl+Alt+V or tray, type to filter, navigate with arrows, Enter to paste original representations into the editor, Shift+Enter for plain text (on Shift release), or Ctrl+Enter to copy. Image-only entries have no plain text action. The DPI-scaled, resizable panel uses multiline previews and fits the caret monitor's work area. The last manual size is retained for the session. Image thumbnails decode lazily on a worker (PNG and common uncompressed DIB layouts); unsupported images retain type labels. HTML/RTF is not rendered. Target applications decide which representation to consume. Existing RHP1 encrypted history migrates on the next save; older previews cannot read RHP2. Open from the target editor with the hotkey. Ctrl+P pins/unpins, Ctrl+Tab switches Clipboard/Pinned, Delete removes the selected item when the list has focus. Tray menu pauses monitoring or clears unpinned items. Esc clears/closes. Title-bar Close hides the native panel; use the tray menu to exit. Test only in a disposable editor: pasting replaces system clipboard contents. The tray menu offers experimental Win+V replacement for the current session (ordinary registration first, otherwise a narrowly scoped low-level hook). Off by default; Ctrl+Alt+V remains available. Win+. and Win+; are unchanged. The prototype uses the VS generator to avoid a separate Ninja/MSVC environment bootstrap.

For desktop testing without build tools, a maintainer may run the `Phase 0 preview` workflow on `main` with explicit public-preview approval. It rebuilds and tests before publishing `RePaste.exe` and `SHA256SUMS.txt` to the `v0.0.14-preview` pre-release. Existing preview tags are not overwritten. The binary is unsigned and is not an installer or a production release. GitHub CI uses standard Windows runners without uploaded artifacts or cache.

### WinUI frontend

Extract all of RePaste-WinUI.zip, exit the native RePaste from the tray, then launch RePastePreview.exe. The two executables use one shared core, history/preferences and single-instance mutex; only one may run. The WinUI panel opens with Ctrl+Alt+V, or optional Win+V via tray. It has live history, persistent pins, copy/paste, delete, search, system/light/dark theme (session only), and a selected-image preview. The native settings dialog remains available in the tray. Close hides the panel; Exit terminates the app. This integration is pending Windows desktop confirmation. Native Win32 remains available for comparison.

WinUI Management adds text prompt creation/edit/duplicate/delete, category paths, favorites, search, and Save as prompt for clipboard text. The AI Prompts tab pastes or copies text through the existing core. Prompts and category paths use a separate DPAPI-encrypted file (1000 prompts/categories, 32 MiB encoded content); clearing clipboard history does not affect prompts. Category deletion preserves prompts in the parent category. Add multiple copied files/images in Management and Save. Copy selected file transfers one virtual file into compatible applications while RePaste remains running, without temporary plaintext files. Limits: 8 MiB/file, 16 files/prompt. PRP1/PRP2 migrate on next save; older previews cannot read PRP3. Selected raster image preview and drag/drop import are supported. Drag-out remains pending. Recent tracks successful clipboard transfers (including manual-paste fallback) for clipboard items, prompts and local characters via encrypted reference-only history. Emoji uses a starter Unicode catalog rendered by Windows fonts; Kaomoji and Symbols are internal searchable catalogs. Full emoji coverage, grid/category UI, online sources and GIF remain pending. RHP3 stores stable clipboard IDs; older previews cannot read RHP3. Settings remain in the native tray dialog.

The WinUI Secrets preview supports PIN/Open access, recovery password, record editing, private field copy and automatic locking. Windows Hello and direct secret paste are pending. Use synthetic test values only; desktop security validation is pending.
