# RePaste — Product specification

Version 1.0 · Pre-implementation baseline

## 1. Scope and priorities

RePaste replaces the Windows clipboard and emoji panels with a fast, local-first input panel. The current development and validation target is Windows 11 x64. Windows 10 compatibility and testing are deferred until the owner explicitly reopens that scope. Normal operation requires no administrator rights. Responsiveness and smooth interaction take priority over resource consumption, which in turn takes priority over development convenience. Security and correctness are constraints, not optimization trade-offs.

The initial release covers clipboard history, pinned items, AI prompts, Secrets, recent usage, emoji, GIFs, kaomoji, symbols, search, backup/restore, customization and Windows integration. Dedicated cloud synchronization is deferred; unlike Windows, cross-device clipboard sync is not a RePaste v1 feature. Existing Windows clipboard settings remain unchanged.

## 2. Interaction model

Two main surfaces: Quick Panel for finding and using content; Management Window for creating/editing, categories, settings and backup. Quick Panel may expose shortcuts to management and lightweight actions such as pin/delete. Opening a full editor must not accidentally paste content. The executable embeds a multi-resolution RePaste icon (overlapping blue pages and white paste arrow), matching the tray identity. A single tray icon shows active/paused or unavailable monitoring status and a matching tooltip. Left-click toggles the Quick Panel; right-click uses a native Windows menu for Open RePaste, Manage AI Prompts, Settings, Pause/Resume monitoring, confirmed Clear unpinned history, and Exit.

Quick Panel opens near the target caret when available, otherwise near the pointer, clamped to the target monitor's usable area. It is absent from the taskbar, opens ready for typing, and selects the first eligible item. Click outside dismisses it except during owned menus/dialogs or authentication. Escape first clears a nonempty query, then closes; an active dialog/menu takes precedence. Dismissal does not change clipboard content. Preserve the original target and restore focus before pasting; cancel automatic paste if the target is stale or changed. Never paste into an unintended window. If automatic paste cannot be performed, offer copy/manual paste (explicit confirmation for Secrets).

Tabs: Clipboard, Pinned, AI Prompts, Secrets, Recent, Emoji, GIF, Kaomoji, Symbols. Users reorder or hide tabs, choose a default section, restore defaults and configure global shortcuts. Overflow adapts to width; active tab remains discoverable. Hidden tabs are excluded from normal navigation, and any global shortcut targeting a hidden tab must be disabled or reassigned explicitly. Changing tab order does not alter section-specific global shortcuts. Preferences survive restart and are backed up.

One contextual search control; typing searches the current section. Search All searches local non-secret content, without contacting online services; deduplicate results from filtered views. Switching tabs clears the query. Secrets search is separate and accessible only when authorized. Online search is confined to the selected media section. Search handles Unicode, Persian/Arabic letter variants, half-space and short queries. Text and titles, category names and attachment filenames are searchable where relevant; OCR is not required.

Keyboard behavior in the Quick Panel:

| Key | Action |
|---|---|
| Up / Down | Navigate list; directional grid navigation for media |
| Enter | Paste selected content or explicitly selected Secret field |
| Shift+Enter | Paste plain text, where applicable |
| Ctrl+Enter | Copy only |
| Ctrl+Tab / Ctrl+Shift+Tab | Next/previous visible section |
| Ctrl+Right / Ctrl+Left | Next/previous visible section |
| Ctrl+1–9 | Select section by current visible navigation order, including overflow |
| Alt+1–9 | Paste corresponding numbered eligible result; never bypass Secret field selection or authentication |
| Ctrl+F | Focus search |
| Ctrl+P | Pin/unpin applicable clipboard item |
| Ctrl+E / F2 | Edit / rename applicable item |
| Shift+F10 | Context menu |
| Tab / Shift+Tab | Focus navigation |
| Esc | Cancel/clear/dismiss as described above |

Shortcuts must not interfere with text editing, PIN entry, IME composition or normal Windows shortcuts. Use visible focus indicators, contextual hints and accessible names. Native text controls are preferred. Compact cards show meaningful previews, relevant metadata and pin state; additional actions use context menus. The panel is resizable. Use system typography, accent, light/dark/high-contrast appearance and restrained animations; honor accessibility and reduced-motion settings. English UI initially; localization-ready with correct Persian/RTL content, Unicode, keyboard and screen-reader support.

## 3. Local content

### Clipboard

Capture system clipboard changes event-driven, preserving supported text, HTML, image formats and RTF where feasible; an item can have several representations. Exclude file/folder copy operations from history while leaving normal Explorer and Ctrl+C/X/V behavior unchanged. Respect recognized private/no-history clipboard formats and excluded applications. Provide pause monitoring, deduplication, preview, pin/unpin, delete, clear unpinned history, text editing and plain-text paste. Persist history across restart. Configurable count and storage limits apply to unpinned history; pinned items survive ordinary clearing and eviction. Warn if protected items exhaust storage. Do not duplicate records for the Pinned view. Internal paste/copy operations must not cause duplicate capture or capture protected values.

### Recent

A view of recently used RePaste content (not all externally copied content); reference original local items where applicable and omit deleted entries. May include recent prompts, clipboard items and local character selections; no Secrets or secret usage records. Online media may become unavailable and must not be presented as a permanent offline library.

### AI Prompts

Each prompt has a title, text, one category, optional independent file/image attachments, favorite state and creation/update metadata. Manage hierarchical categories (create, rename, move, delete) and prompts (create, edit, delete, duplicate, move, search); no tags or template engine initially. Category deletion must not silently destroy prompts. Save a clipboard item as a prompt where applicable. Attachments are managed copies, not references to original files; deleting an original must not break a prompt. Support attachment selection, preview/open where safe, copying and drag/drop import. Enter pastes prompt text; attachment transfer is explicit and separate unless a target demonstrably supports combined transfer. No AI service API or automatic submission. Clearing clipboard history never deletes prompts. The approved AI Prompts UI uses a two-column manager (search/category/favorites list and editor), fixed Save/Cancel actions, and compact Quick Panel cards with category and favorite filters. Attachments are ordered, displayed as numbered square tiles with lightweight raster-image thumbnails in management and file icons otherwise; reordering stays in the draft until Save. The manager uses the same theme-aware background as the Quick Panel, a scrollbar gutter for the editor, and an always-visible attachment section outside the scrolling text fields. No new preview dependencies or plaintext staging. The owner deferred two-stage text-then-attachments insertion implementation; retain the existing single-stage prompt text paste and separate attachment copy for this UI-only work. A proposed five-file addition limit is not yet approved; existing persisted records and limits remain unchanged.

## 4. Secrets and data protection

Independent vault with its own categories. A general record supports title, category, optional username, secret value, optional URL and notes. Use for passwords, tokens, keys, connection strings and secure notes. Support CRUD, search and explicit field copy/paste. Mask secret values by default, including in Open mode; reveal explicitly and remask on leaving the section. Neither titles nor values appear in global search, Recent, notifications or logs. No automatic paste after authentication. Secrets uses the existing Quick Panel with an isolated authenticated list; detailed editing and access policy are shown only on request. Save as secret is available for eligible clipboard text and asks for a name with a suggested title based on content type/length, never a plaintext password fragment. Confirmation or Enter saves to the encrypted vault. The original clipboard history item is not automatically deleted. Protected backup/restore operations request local authentication in Settings.

Exactly three access modes:
- Windows Hello: available only on supported and configured devices; native authentication with no silent fallback.
- PIN: independent RePaste PIN, not the Windows sign-in PIN; secure verifier/key protection and rate-limited failed attempts.
- Open: no additional RePaste authentication; clearly explain that anyone with access to the signed-in account can access the vault.

Protected modes unlock on entry/request, with configurable inactivity auto-lock (default 60 seconds); lock manually, on Windows lock, sleep and process exit. Changing or weakening a protected mode requires current authentication. A recovery password is the approved recovery mechanism; it must be configured before enabling a protected mode. Recovery must not bypass cryptographic protection or silently switch to Open. If recovery fails, deny access. Windows Hello availability on the current target and credential/key protection must be validated before promising availability. Do not describe an app-level Hello/PIN gate as cryptographic binding unless implemented and verified.

Encrypt persisted user content in all modes, including clipboard, prompts, attachments, vault, user metadata and search indexes/journals that could expose content. Protect local keys using appropriate Windows user-bound mechanisms; define actual threat model, PIN resistance to offline guessing, recovery and migration in Phase 0. Ordinary non-sensitive application preferences need not contain user content. No plaintext temporary files or diagnostic output containing protected data. Use authenticated encryption and established implementations, not custom crypto. Secrets must remain isolated from the general index and decrypted only as needed. Avoid unbounded decrypted caches.

Use Windows clipboard exclusion mechanisms and internal capture suppression when transferring a Secret. Offer configurable automatic clipboard clearing only if the original secret clipboard sequence/content still matches; never overwrite newer content. Warn that other applications may read the system clipboard and that same-account malware is not necessarily prevented by app authentication. Excluded applications and private clipboard markers reduce, but cannot eliminate, unintended capture of secrets copied elsewhere. No telemetry or transmission of local content to providers.

## 5. Emoji, GIF, kaomoji and symbols

Windows Emoji is the built-in/default source. The user can select one supported online emoji collection and one supported online GIF provider from curated lists. No package installation, custom providers, offline GIF library, plugin system or user-defined packs. Kaomoji and symbols use simple internal data. Both use compact character grids with the same selection appearance as Emoji; Kaomoji tiles are wider to accommodate multi-character expressions. Provide categories where supported, search and recent usage. Emoji Enter inserts Unicode; Copy as Image preserves the selected artwork when supported. GIFs have animated previews and copy/paste via formats supported by the target; do not promise universal animated paste. Display failures locally and allow return to Windows Emoji. Online content loads on demand, uses a bounded temporary cache only as provider terms allow, and animates only while visible. No background downloads at startup. Provider list, licensing, attribution, credentials and terms must be verified before integration; no embedded shared confidential API keys or mandatory paid backend.

## 6. Backup and restore

One versioned portable backup format, full or selective (history, pinned items, prompts/attachments, Secrets, settings). Support manual backups to a chosen filesystem location, including synced folders. Require independently password-encrypted, authenticated backups of user content, including Secrets; no device-bound-only keys. Restore on another computer re-encrypts locally. Provide a single restore operation. Show which sections will be restored and obtain explicit confirmation before changing existing data. Do not offer separate restore modes or implement backup conflict resolution. Validate archive contents and integrity before changing live data, reject unsafe paths and excessive extraction, and preserve existing data on failure. Do not back up caches, authentication sessions or device-bound keys. Revalidate vault authentication policy on the destination without silently weakening it. Restoring a selective backup must not erase unrelated sections. Clear and uninstall operations must not delete backups by default.

## 7. Windows integration

Replacement and coexistence modes; separately enable replacement of Win+V and Win+. / Win+; (emoji aliases where applicable). Global shortcuts for prompts/Secrets are user-configurable; do not reserve Win+Shift+V or unrelated Windows shortcuts. Use ordinary hotkey registration when possible; intercept reserved combinations only if the prototype proves reliable. Report conflicts and provide alternative shortcuts without altering system policy. Releasing hooks on exit must restore Windows behavior. Keep existing Windows history/settings intact. No shell replacement, driver, injection, system file modification, mandatory elevation or Windows service.

Use system clipboard, target tracking and native event notifications; no polling. Handle tray recreation after Explorer restart, session locking, suspend/resume, per-monitor DPI, multi-monitor placement, theme changes and focus restrictions. Provide optional per-user start with Windows. Test normal and elevated targets; never claim universal automated paste. Preserve Ctrl+C/X/V and ordinary file transfer.

## 8. Performance acceptance targets

Proposed initial budgets, to be calibrated against measured Release x64 builds on documented Windows 11 reference hardware, not claimed achievements:

| Metric | Target |
|---|---|
| Warm hotkey to usable Quick Panel | p95 <= 50 ms |
| Keyboard navigation response | p95 <= 16 ms |
| Local search, representative supported history and prompt capacity | p95 <= 50 ms to initial results |
| Idle private working set | 10–25 MiB target range |
| Idle CPU | Near zero, no unnecessary periodic wakeups |
| Scrolling | Smooth at 60 Hz minimum; adapt to higher refresh rates where feasible |

Measure cold startup separately, and check capture/paste responsiveness, large history, image decoding, memory growth and online/offline isolation. Only keep latency-critical components warm; use bounded cache, virtualized lists, background I/O, cancellable searches and lazy media decoding. No network, crypto of unrelated data, backup or database work may stall interactive UI. Document actual results and deviations; revising a budget requires owner approval.

## 9. Distribution and exclusions

The primary executable is RePaste.exe (WinUI); distribution uses a separate release staging directory that excludes build/debug artifacts while preserving required self-contained runtime and license files. Per-user installer, optional startup and shortcuts, upgrade preserving user data and explicit optional data removal on uninstall. User data separate from executable files. No separately installed runtime or database for normal execution. Build and test using standard free GitHub-hosted Windows runners on the public repository, publish installer/checksums through GitHub Releases after approval. No larger runners, paid workflows, routine Actions artifact uploads or Actions cache. Local build remains supported. Code signing deferred until stable distribution review; unsigned builds may trigger SmartScreen. Inno Setup is the development installer tool; review its commercial-license guidance before production use. Installation uses a dedicated per-user program directory, the existing instance mutex to require graceful tray exit, and optional desktop/startup tasks. Silent uninstall always preserves data. Explicit local data removal deletes known data files and RePaste settings, not unrelated files, external backups, public artwork cache or Windows Hello provider keys. No automatic updater, portable edition, ARM64 build, dedicated cloud sync, OCR, prompt variables, password generator, browser extension, custom theme engine, or direct AI integration in the initial scope. No license selected yet; public visibility does not grant redistribution rights.

## 10. Owner-approved scope exclusions

Removed: scheduled backups, clipboard source application display, age-based retention, and prompt last-use metadata. Deferred until explicit owner approval: Windows history import, outbound attachment drag/drop, online GIF Recent entries, dedicated touch and virtual desktop support, internal shortcut customization, 100,000-item search benchmark, and SQLite/FTS5 migration. These are not current delivery requirements. Alt+1–9 paste remains in scope. Existing security, accessibility, global shortcut configuration and responsiveness requirements remain unchanged.
