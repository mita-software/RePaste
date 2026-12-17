# Implementation plan

Status: initial execution sequence approved for starting Phase 0; subsequent phase gates remain subject to owner review. Product requirements are in [SPECIFICATION.md](SPECIFICATION.md). Review gates with the owner before expanding scope or making irreversible technical choices.

## Phase 0 — Technical and UX validation

Start with the smallest useful native x64 prototype and a reproducible local/CI build. Candidate stack: modern C++ (C++23 where supported by MSVC), Win32, native text controls, Direct2D/DirectWrite/WIC as needed, SQLite + FTS5, CMake + Ninja. Validate choices rather than treating the candidate as an immutable requirement. Avoid creating an application framework. Use a single user process, a lightweight UI/message loop and minimal event-driven workers. No external runtime installation.

Validate on real Windows 11 desktops (CI Windows Server is insufficient). Windows 10 testing and compatibility work are deferred and must not block the current phase. Validate: reserved hotkeys and safe coexistence; target focus, paste and clipboard formats/exclusion; tray lifecycle, DPI, input/IME and a minimal keyboard-first panel; responsiveness and resource baselines; Windows Hello API availability, secure PIN/recovery/key design, encryption of search indexes and attachments, and portable authenticated backups. Test a representative 100k-item search workload including Persian and short queries. Identify a viable online provider credential/license model without paid backend or shared confidential keys embedded in binaries. Document any blocker and present alternatives. Do not ship security prototype shortcuts or weaken required protection to reach a benchmark.

Set up a pinned supported standard Windows runner image, CMake presets, a local build command and a minimal `ci.yml` for build/tests. Add exact prerequisites and commands to README once verified. No paid resources or routine Actions storage. Phase 0 gate: working prototype, measured results, OS compatibility evidence, security design and unresolved constraints reviewed by owner. Record concise architecture decisions only when validated.

## Subsequent phases (proposed, not yet started)

| Phase | Deliverable / exit criterion |
|---|---|
| 1 | Core clipboard capture/persistence/search, Quick Panel, tray/hotkeys, safe paste, pinned view. Relevant desktop tests pass. |
| 2 | Management UI, configurable navigation, recent view, prompt categories/attachments. Keyboard workflows and RTL validated. |
| 3 | Secrets vault, Hello/PIN/Open, recovery, lock lifecycle and private transfer; verify threat model and no leakage. |
| 4 | Emoji, GIF, kaomoji and symbols with approved online sources; offline and network failure cannot block local UI. |
| 5 | Encrypted portable selective backup/restore, merge/replace, installer/upgrade/uninstall. Verify recovery on another user/device and corrupt archive handling. |
| 6 | Regression, accessibility, compatibility, security and performance acceptance; free CI release workflow builds/tests/packages and publishes only approved releases. |

Use focused tests for deduplication, retention, search, backup integrity/migration, auth state, clipboard privacy and target validation. Review real desktop behavior manually where automation cannot reliably measure it. No artificial test-count targets or speculative refactoring. Select installer (Inno Setup candidate, NSIS alternative) after verifying licensing, per-user installation and CI availability. Initially x64 only. Keep `ci.yml` and `release.yml` as the two principal workflows; no release workflow needed until packaging exists.

## Progress / handoff

- Current phase: Phase 0, first native prototype slice; gate remains open.
- Added: CMake/MSVC x64 Release configuration, standard Windows CI, synthetic sample search tests, native tray/panel, ordinary Ctrl+Alt+V hotkey, clipboard event counter and sample-only copy/paste attempt.
- Deliberate limits: no real clipboard capture or storage, no reserved key hook, no secret handling. Native controls and VS generator first; Direct2D and Ninja only if justified by measurements. Input/focus safety, IME and DPI behavior require desktop validation.
- Build/tests: Windows Server 2022 x64 Release CI passed configure, build and CTest on commit `8833edc79793097f8783633998720851d40032d2` ([run 49952334265](https://github.com/mita-software/RePaste/actions/runs/49952334265)). Initial build failed on a missing `commctrl.h` include; fixed. No quantified performance measurements completed.
- Preview delivery: manual `release.yml` workflow configured for explicit maintainer approval, build/test, and public pre-release publication; first public pre-release `v0.0.1-preview` verified present with executable and SHA256 file. No artifact uploads or cache. Owner confirmed the v0.0.2-preview paste correction. Next preview: v0.0.3-preview, pending owner dispatch.
- Manual desktop report (owner, v0.0.1-preview; OS/build/hardware unspecified): 11 of 12 checks passed (startup, hotkey, subjective responsiveness, search, navigation, copy only, Escape, focus, outside dismissal, clipboard event counter, exit). Automatic paste failed: Enter copied the selected item and displayed the manual Ctrl+V fallback instead of inserting it. No general compatibility claim yet.
- Paste correction: owner requested reverting the speculative timer/key-release changes. Restored the v0.0.1 source and changed only the paste path: request foreground activation before hiding, synchronize cross-thread activation via WM_NULL with a bounded timeout (no fixed delay), verify destination and clipboard, then send Ctrl+V. Distinguish fallback reasons. The observed notification establishes that the earlier code exited before SendInput, but the exact failing condition was not recorded. Owner confirmed the corrected Paste behavior.
- Added initial real clipboard workflow as a Phase 0 integration slice: bounded session-only Unicode text, deduplication, search, pinned filter, pin/unpin, deletion, pause, clear unpinned and standard privacy/file exclusions. No new test infrastructure. Existing paste path retained. Clipboard delayed rendering may block the UI; encrypted persistence, rich formats, app exclusions and remaining Phase 0 risks still open. CI passed for session-history commit bd05ad5 ([run 50004873287](https://github.com/mita-software/RePaste/actions/runs/50004873287)); owner deferred its desktop test to the next combined preview.
- Added DPAPI user-bound encrypted history snapshots, validated bounded decoding, atomic ciphertext replacement, background coalesced saves, and opt-in session-only Win+V replacement with ordinary registration or dedicated-thread narrow keyboard hook. No new test infrastructure. DPAPI snapshots are a provisional bounded text store, not the final SQLite/FTS5 solution or a portable backup. Same-user processes can decrypt DPAPI; RAM remains plaintext while in use. Clipboard delayed rendering and snapshot serialization can still stall UI briefly. Win+V interaction and hook/shell behavior need Windows 11 confirmation; no claim of successful interception yet.
- Next: combined v0.0.4-preview desktop check (history, pins, restart, direct paste and Win+V), then rich clipboard formats and remaining core work. CI pending for this commit; Phase 0 gate remains open.
