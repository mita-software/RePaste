# Implementation plan

Status: initial execution sequence approved for starting Phase 0; subsequent phase gates remain subject to owner review. Product requirements are in [SPECIFICATION.md](SPECIFICATION.md). Review gates with the owner before expanding scope or making irreversible technical choices.

## Phase 0 — Technical and UX validation

Start with the smallest useful native x64 prototype and a reproducible local/CI build. Candidate stack: modern C++ (C++23 where supported by MSVC), Win32, native text controls, Direct2D/DirectWrite/WIC as needed, SQLite + FTS5, CMake + Ninja. Validate choices rather than treating the candidate as an immutable requirement. Avoid creating an application framework. Use a single user process, a lightweight UI/message loop and minimal event-driven workers. No external runtime installation.

Validate on real Windows 10 22H2 and Windows 11 desktops (CI Windows Server is insufficient): reserved hotkeys and safe coexistence; target focus, paste and clipboard formats/exclusion; tray lifecycle, DPI, input/IME and a minimal keyboard-first panel; responsiveness and resource baselines; Windows Hello API availability, secure PIN/recovery/key design, encryption of search indexes and attachments, and portable authenticated backups. Test a representative 100k-item search workload including Persian and short queries. Identify a viable online provider credential/license model without paid backend or shared confidential keys embedded in binaries. Document any blocker and present alternatives. Do not ship security prototype shortcuts or weaken required protection to reach a benchmark.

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

- Current phase: pre-implementation; Phase 0 next.
- Completed: initial repository documentation, product specification and agent instructions. No code or workflows implemented.
- Build/tests: not run; no application exists yet.
- Open validation: Phase 0 gate above, especially Windows 10 Hello, reserved hotkeys, encrypted indexing, PIN/recovery and provider credentials/licensing.
- Next action: begin Phase 0 with a minimal prototype and build configuration. Update this section at work-package completion with actual commit/build/test evidence and next action.
