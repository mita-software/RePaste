# RePaste

A native, keyboard-first Windows clipboard and AI prompt manager with a protected Secrets vault and an integrated emoji, GIF, kaomoji and symbol picker.

Current development and validation target: Windows 11 x64. Windows 10 is deferred and is not a current test or compatibility requirement. Responsiveness comes first; low resource usage comes second.

- [Product specification](docs/SPECIFICATION.md)
- [Implementation plan](docs/IMPLEMENTATION_PLAN.md)
- [AI agent instructions](AGENTS.md)

## Phase 0 prototype

Development-only. No real clipboard contents are captured, logged or persisted; the listener only counts change notifications. The panel displays synthetic samples. No secrets, reserved-key hooks, installer or production storage yet.

Build prerequisites: Visual Studio 2022 with Desktop development with C++, Windows SDK, CMake 3.25+ and Git. From a terminal in the repository:

    cmake --preset windows-x64
    cmake --build --preset release
    ctest --preset release

Run `build/windows-x64/Release/RePaste.exe`. Open via Ctrl+Alt+V or tray, type to filter, navigate with arrows, Enter (release the key) to attempt sample paste or Ctrl+Enter to copy. Use the hotkey from the target editor for automatic paste; tray-opened panels support copy/manual paste only. Reopen the panel to see the last automatic paste diagnostic. Esc clears/closes. Use the tray menu to exit. Test only in a disposable editor: pasting replaces system clipboard contents. Reserved Windows shortcuts remain untouched. The prototype uses the VS generator to avoid a separate Ninja/MSVC environment bootstrap.

For desktop testing without build tools, a maintainer may run the `Phase 0 preview` workflow on `main` with explicit public-preview approval. It rebuilds and tests before publishing `RePaste.exe` and `SHA256SUMS.txt` to the `v0.0.2-preview` pre-release. Existing preview tags are not overwritten. The binary is unsigned and is not an installer or a production release. GitHub CI uses standard Windows runners without uploaded artifacts or cache.
