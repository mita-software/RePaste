#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <iterator>
#include <utility>
#include <cstring>
#include <string>
#include <vector>
#include "search.hpp"
#include "history_store.hpp"
#include "winv_hook.hpp"

namespace {
constexpr UINT tray_message = WM_APP + 1, storage_message = WM_APP + 2, winv_message = WM_APP + 3;
constexpr int hotkey_id = 1, search_id = 2, list_id = 3, winv_id = 4;
constexpr UINT open_id = 101, exit_id = 102, pause_id = 103, clear_id = 104, replace_id = 105;
constexpr int clipboard_id = 5, pinned_id = 6;
using repaste::Item;
using repaste::max_items;
using repaste::max_item_bytes;
using repaste::max_history_bytes;
repaste::HistoryStore store;
repaste::WinVHook winv_hook;
bool persistent{}, save_error{}, winv_registered{}, winv_enabled{};
std::vector<Item> history;
uint64_t next_id = 1;
size_t history_bytes{};
bool paused{}, pinned_view{}, session_locked{};
DWORD last_sequence{};
UINT exclude_format{}, history_format{}, cloud_format{}, private_format{}, file_group_a{}, file_group_w{};
HWND panel{}, search{}, list{}, status{}, clipboard_tab{}, pinned_tab{}, target{}, target_focus{};
DWORD target_thread{}, target_pid{};
UINT taskbar_created{};
bool registered{}, listening{}, session_registered{}, hotkey_registered{}, ime_active{};
std::vector<size_t> visible;
NOTIFYICONDATAW tray{};

bool down(int key) { return (GetKeyState(key) & 0x8000) != 0; }

void notify(const wchar_t* message) {
    if (!registered) return;
    NOTIFYICONDATAW n = tray;
    n.uFlags = NIF_INFO;
    lstrcpynW(n.szInfoTitle, L"RePaste", ARRAYSIZE(n.szInfoTitle));
    lstrcpynW(n.szInfo, message, ARRAYSIZE(n.szInfo));
    n.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void disable_winv() {
    if (winv_registered) UnregisterHotKey(panel, winv_id);
    else winv_hook.stop();
    winv_registered = winv_enabled = false;
}
void toggle_winv() {
    if (winv_enabled) { disable_winv(); return; }
    winv_registered = RegisterHotKey(panel, winv_id, MOD_WIN | MOD_NOREPEAT, 'V') != FALSE;
    winv_enabled = winv_registered || winv_hook.start(panel, winv_message);
    if (!winv_enabled) notify(L"Win+V unavailable. Ctrl+Alt+V still works.");
}
void save_history() {
    if (persistent) store.queue(history);
}
void add_tray() {
    tray = {};
    tray.cbSize = sizeof(tray);
    tray.hWnd = panel;
    tray.uID = 1;
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray.uCallbackMessage = tray_message;
    tray.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpynW(tray.szTip, paused ? L"RePaste - paused (Ctrl+Alt+V)" : L"RePaste - Clipboard (Ctrl+Alt+V)", ARRAYSIZE(tray.szTip));
    registered = Shell_NotifyIconW(NIM_ADD, &tray) != FALSE;
}

std::wstring query() {
    const int len = GetWindowTextLengthW(search);
    std::wstring value(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(search, value.data(), len + 1);
    value.resize(static_cast<size_t>(copied));
    return value;
}

uint64_t selected_id() {
    const auto index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= visible.size()) return 0;
    return history[visible[static_cast<size_t>(index)]].id;
}
void update_status() {
    if (!status) return;
    std::wstring text = paused ? L"Monitoring paused" : L"Monitoring active";
    text += L" | " + std::to_wstring(history.size()) + L" items";
    text += !persistent ? L" (session only)\n" : save_error ? L" (save failed)\n" : L" (local encrypted)\n";
    text += visible.empty() ? L"No items. Copy text or change search."
                           : L"Enter: paste | Ctrl+Enter: copy | Ctrl+P: pin";
    SetWindowTextW(status, text.c_str());
}
void refresh(uint64_t preferred = 0) {
    if (!list || !search) return;
    const auto q = query();
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    visible.clear();
    int selection = 0;
    for (size_t i = 0; i < history.size(); ++i) {
        const auto& item = history[i];
        if ((pinned_view && !item.pinned) || !repaste::matches(item.text, q)) continue;
        std::wstring label = item.pinned ? L"[Pinned] " : L"";
        const size_t count = std::min(item.text.size(), size_t{160});
        label.append(item.text, 0, count);
        for (auto& c : label) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        if (item.text.size() > count) label += L"\u2026";
        const auto result = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        if (result >= 0) {
            if (item.id == preferred) selection = static_cast<int>(visible.size());
            visible.push_back(i);
        }
    }
    if (!visible.empty()) SendMessageW(list, LB_SETCURSEL, selection, 0);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    SendMessageW(clipboard_tab, BM_SETCHECK, !pinned_view, 0);
    SendMessageW(pinned_tab, BM_SETCHECK, pinned_view, 0);
    update_status();
}
void erase_item(size_t index) {
    auto& text = history[index].text;
    history_bytes -= text.size() * sizeof(wchar_t);
    if (!text.empty()) SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t));
    history.erase(history.begin() + static_cast<std::ptrdiff_t>(index));
}
void clear_history(bool all) {
    visible.clear();
    for (size_t i = history.size(); i > 0; --i)
        if (all || !history[i - 1].pinned) erase_item(i - 1);
    if (!all) save_history();
    if (IsWindowVisible(panel)) refresh();
}
void set_view(bool pinned) {
    pinned_view = pinned;
    SetWindowTextW(search, L"");
    refresh();
    SetFocus(search);
}
void pin_selection() {
    const auto index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= visible.size()) return;
    auto& item = history[visible[static_cast<size_t>(index)]];
    item.pinned = !item.pinned;
    save_history();
    refresh(item.id);
}
void delete_selection() {
    const auto index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= visible.size()) return;
    erase_item(visible[static_cast<size_t>(index)]);
    save_history();
    refresh();
}
// Present but unreadable policy values are conservatively excluded.
bool denies_capture(UINT format) {
    if (!IsClipboardFormatAvailable(format)) return false;
    const HANDLE handle = GetClipboardData(format);
    if (!handle || GlobalSize(handle) < sizeof(DWORD)) return true;
    const auto* value = static_cast<const DWORD*>(GlobalLock(handle));
    if (!value) return true;
    const bool deny = *value != 1;
    GlobalUnlock(handle);
    return deny;
}
void record_text(std::wstring text) {
    const auto preferred = IsWindowVisible(panel) ? selected_id() : 0;
    auto found = std::find_if(history.begin(), history.end(), [&](const Item& item) { return item.text == text; });
    if (found != history.end()) {
        std::rotate(history.begin(), found, found + 1);
        if (!text.empty()) SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t));
    } else {
        const size_t bytes = text.size() * sizeof(wchar_t);
        size_t pinned_count = 0, pinned_bytes = 0;
        for (const auto& item : history) if (item.pinned) {
            ++pinned_count; pinned_bytes += item.text.size() * sizeof(wchar_t);
        }
        if (pinned_count >= max_items || pinned_bytes + bytes > max_history_bytes) {
            if (!text.empty()) SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t));
            notify(L"Pinned items fill the history limit.");
            return;
        }
        while (history.size() >= max_items || history_bytes + bytes > max_history_bytes) {
            const auto evict = std::find_if(history.rbegin(), history.rend(), [](const Item& item) { return !item.pinned; });
            if (evict == history.rend()) {
                if (!text.empty()) SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t));
                return;
            }
            erase_item(static_cast<size_t>(std::distance(history.begin(), evict.base()) - 1));
        }
        history.insert(history.begin(), Item{next_id++, std::move(text), false});
        history_bytes += bytes;
    }
    save_history();
    if (IsWindowVisible(panel)) refresh(preferred);
    else visible.clear();
}
void capture_clipboard() {
    if (paused || session_locked || !exclude_format || !history_format || !cloud_format ||
        !private_format || !file_group_a || !file_group_w) return;
    const DWORD sequence = GetClipboardSequenceNumber();
    if (sequence == last_sequence || GetClipboardOwner() == panel) return;
    if (!OpenClipboard(panel)) return;
    std::wstring text;
    if (GetClipboardOwner() != panel &&
        !IsClipboardFormatAvailable(CF_HDROP) &&
        !IsClipboardFormatAvailable(file_group_a) && !IsClipboardFormatAvailable(file_group_w) &&
        !IsClipboardFormatAvailable(exclude_format) && !IsClipboardFormatAvailable(private_format) &&
        !denies_capture(history_format) && !denies_capture(cloud_format) &&
        IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        const HANDLE handle = GetClipboardData(CF_UNICODETEXT);
        const size_t bytes = handle ? GlobalSize(handle) : 0;
        if (bytes >= sizeof(wchar_t) && bytes <= max_item_bytes + sizeof(wchar_t)) {
            const auto* data = static_cast<const wchar_t*>(GlobalLock(handle));
            if (data) {
                const auto* end = std::wmemchr(data, L'\0', bytes / sizeof(wchar_t));
                if (end && end != data && static_cast<size_t>(end - data) * sizeof(wchar_t) <= max_item_bytes)
                    text.assign(data, end);
                GlobalUnlock(handle);
            }
        }
    }
    last_sequence = GetClipboardSequenceNumber();
    CloseClipboard();
    if (!text.empty()) record_text(std::move(text));
}

void hide() {
    ShowWindow(panel, SW_HIDE);
    if (list) SendMessageW(list, LB_RESETCONTENT, 0, 0);
    visible.clear();
    target = target_focus = nullptr;
    target_thread = target_pid = 0;
}

void show() {
    if (session_locked) return;
    if (IsWindowVisible(panel)) { hide(); return; }
    target = GetForegroundWindow();
    target_focus = nullptr;
    target_pid = 0;
    target_thread = target ? GetWindowThreadProcessId(target, &target_pid) : 0;
    POINT pos{};
    GetCursorPos(&pos);
    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    if (target_thread && GetGUIThreadInfo(target_thread, &gui)) {
        target_focus = gui.hwndFocus;
        if (gui.hwndCaret) {
            POINT caret{gui.rcCaret.left, gui.rcCaret.bottom};
            if (ClientToScreen(gui.hwndCaret, &caret)) pos = caret;
        }
    }
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    RECT rect{};
    GetWindowRect(panel, &rect);
    int width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (GetMonitorInfoW(MonitorFromPoint(pos, MONITOR_DEFAULTTONEAREST), &monitor)) {
        const auto& work = monitor.rcWork;
        width = std::min(width, static_cast<int>(work.right - work.left));
        height = std::min(height, static_cast<int>(work.bottom - work.top));
        pos.x = std::clamp(pos.x, work.left, work.right - width);
        pos.y = std::clamp(pos.y, work.top, work.bottom - height);
    }
    SetWindowTextW(search, L"");
    refresh();
    update_status();
    SetWindowPos(panel, HWND_TOPMOST, pos.x, pos.y, width, height, SWP_NOACTIVATE);
    ShowWindow(panel, SW_SHOW);
    SetForegroundWindow(panel);
    SetFocus(search);
}

bool copy_text(const wchar_t* value) {
    const size_t bytes = (wcslen(value) + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return false;
    void* data = GlobalLock(mem);
    if (!data) { GlobalFree(mem); return false; }
    std::memcpy(data, value, bytes);
    GlobalUnlock(mem);
    if (!OpenClipboard(panel)) { GlobalFree(mem); return false; }
    const bool ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem);
    CloseClipboard();
    if (!ok) GlobalFree(mem);
    return ok;
}

void use_selection(bool copy_only) {
    const auto index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= visible.size()) return;
    const HWND old_target = target, old_focus = target_focus;
    const DWORD old_thread = target_thread, old_pid = target_pid;
    const bool was_foreground = GetForegroundWindow() == panel;
    if (!copy_text(history[visible[static_cast<size_t>(index)]].text.c_str())) {
        notify(L"Clipboard unavailable. Try again.");
        return;
    }
    if (copy_only) { hide(); return; }
    const DWORD sequence = GetClipboardSequenceNumber();
    DWORD pid{};
    if (!was_foreground || GetForegroundWindow() != panel ||
        !old_target || !old_focus || old_target == panel ||
        !IsWindow(old_target) || !IsWindow(old_focus) ||
        GetWindowThreadProcessId(old_target, &pid) != old_thread || pid != old_pid) {
        hide();
        notify(L"Original paste target unavailable. Text copied.");
        return;
    }
    // Request activation while our panel still owns the foreground.
    // Cross-thread activation is asynchronous; WM_NULL synchronizes it
    // without a fixed sleep. The timeout only bounds an unresponsive target.
    // https://devblogs.microsoft.com/oldnewthing/20161118-00/?p=94745
    const BOOL activated = SetForegroundWindow(old_target);
    if (IsWindowVisible(panel)) hide();
    DWORD_PTR ignored{};
    if (!activated ||
        !SendMessageTimeoutW(old_target, WM_NULL, 0, 0,
                             SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 150, &ignored)) {
        notify(L"Could not activate original window. Text copied.");
        return;
    }
    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    if (GetForegroundWindow() != old_target ||
        GetWindowThreadProcessId(old_target, &pid) != old_thread || pid != old_pid ||
        !GetGUIThreadInfo(old_thread, &gui) || gui.hwndFocus != old_focus) {
        notify(L"Original focus not restored. Text copied.");
        return;
    }
    if (GetClipboardSequenceNumber() != sequence || GetClipboardOwner() != panel) {
        notify(L"Clipboard changed. Automatic paste canceled.");
        return;
    }
    for (int key : {VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN}) {
        if (GetAsyncKeyState(key) & 0x8000) {
            notify(L"Modifier key still held. Text copied.");
            return;
        }
    }
    if (GetForegroundWindow() != old_target) {
        notify(L"Destination changed. Automatic paste canceled.");
        return;
    }
    INPUT input[4]{};
    for (auto& event : input) event.type = INPUT_KEYBOARD;
    input[0].ki.wVk = VK_CONTROL;
    input[1].ki.wVk = 'V';
    input[2].ki.wVk = 'V'; input[2].ki.dwFlags = KEYEVENTF_KEYUP;
    input[3].ki.wVk = VK_CONTROL; input[3].ki.dwFlags = KEYEVENTF_KEYUP;
    if (SendInput(ARRAYSIZE(input), input, sizeof(INPUT)) != ARRAYSIZE(input))
        notify(L"Automatic paste not confirmed. Text remains on clipboard.");
}

void navigate(int delta) {
    if (visible.empty()) return;
    const auto current = SendMessageW(list, LB_GETCURSEL, 0, 0);
    const int next = std::clamp(static_cast<int>(current) + delta, 0, static_cast<int>(visible.size()) - 1);
    SendMessageW(list, LB_SETCURSEL, next, 0);
}

void layout() {
    RECT r{};
    GetClientRect(panel, &r);
    const int dpi = static_cast<int>(GetDpiForWindow(panel));
    const auto s = [dpi](int n) { return MulDiv(n, dpi, 96); };
    const int width = std::max(1, static_cast<int>(r.right) - s(24));
    MoveWindow(clipboard_tab, s(12), s(8), s(105), s(25), TRUE);
    MoveWindow(pinned_tab, s(125), s(8), s(90), s(25), TRUE);
    MoveWindow(search, s(12), s(40), width, s(26), TRUE);
    MoveWindow(list, s(12), s(74), width, std::max(1, static_cast<int>(r.bottom) - s(133)), TRUE);
    MoveWindow(status, s(12), std::max(s(46), static_cast<int>(r.bottom) - s(52)), width, s(44), TRUE);
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (taskbar_created && msg == taskbar_created) { add_tray(); return 0; }
    switch (msg) {
    case WM_CREATE: {
        panel = hwnd;
        clipboard_tab = CreateWindowW(L"BUTTON", L"Clipboard", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(clipboard_id)), nullptr, nullptr);
        pinned_tab = CreateWindowW(L"BUTTON", L"Pinned", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(pinned_id)), nullptr, nullptr);
        search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(search_id)), nullptr, nullptr);
        list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(list_id)), nullptr, nullptr);
        status = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
        if (!search || !list || !status || !clipboard_tab || !pinned_tab) return -1;
        for (HWND child : {search, list, status, clipboard_tab, pinned_tab})
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        SendMessageW(search, EM_SETLIMITTEXT, 256, 0);
        SendMessageW(search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search clipboard..."));
        refresh();
        update_status();
        return 0;
    }
    case WM_SIZE: layout(); return 0;
    case WM_DPICHANGED: {
        const auto* r = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right-r->left, r->bottom-r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout(); return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize = {300, 250};
        return 0;
    }
    case WM_HOTKEY: if (wp == hotkey_id || (wp == winv_id && winv_enabled)) show(); return 0;
    case winv_message: if (winv_enabled) show(); return 0;
    case storage_message:
        if (!wp && !save_error) notify(L"History could not be saved. Previous encrypted file preserved.");
        save_error = !wp;
        update_status();
        return 0;
    case WM_CLIPBOARDUPDATE: capture_clipboard(); return 0;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK) { session_locked = true; hide(); }
        if (wp == WTS_SESSION_UNLOCK) { last_sequence = GetClipboardSequenceNumber(); session_locked = false; }
        return 0;
    case WM_POWERBROADCAST: if (wp == PBT_APMSUSPEND) hide(); return TRUE;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE && IsWindowVisible(hwnd)) hide(); return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == clipboard_id && HIWORD(wp) == BN_CLICKED) set_view(false);
        if (LOWORD(wp) == pinned_id && HIWORD(wp) == BN_CLICKED) set_view(true);
        if (LOWORD(wp) == search_id && HIWORD(wp) == EN_CHANGE) refresh();
        if (LOWORD(wp) == list_id && HIWORD(wp) == LBN_DBLCLK) use_selection(false);
        return 0;
    case tray_message:
        if (lp == WM_LBUTTONUP) show();
        if (lp == WM_RBUTTONUP) {
            POINT p{}; GetCursorPos(&p);
            HMENU menu = CreatePopupMenu();
            if (menu) {
                AppendMenuW(menu, MF_STRING, open_id, L"Open RePaste");
                AppendMenuW(menu, MF_STRING, pause_id, paused ? L"Resume monitoring" : L"Pause monitoring");
                AppendMenuW(menu, MF_STRING, clear_id, L"Clear unpinned history");
                AppendMenuW(menu, MF_STRING | (winv_enabled ? MF_CHECKED : MF_UNCHECKED), replace_id, L"Replace Win+V (this session)");
                AppendMenuW(menu, MF_STRING, exit_id, L"Exit");
                SetForegroundWindow(hwnd);
                const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, p.x, p.y, 0, hwnd, nullptr);
                DestroyMenu(menu);
                PostMessageW(hwnd, WM_NULL, 0, 0);
                if (cmd == open_id) show();
                if (cmd == pause_id) {
                    last_sequence = GetClipboardSequenceNumber();
                    paused = !paused;
                    if (registered) {
                        NOTIFYICONDATAW n = tray; n.uFlags = NIF_TIP;
                        lstrcpynW(n.szTip, paused ? L"RePaste - paused" : L"RePaste - Clipboard", ARRAYSIZE(n.szTip));
                        Shell_NotifyIconW(NIM_MODIFY, &n);
                    }
                    update_status();
                }
                if (cmd == clear_id) clear_history(false);
                if (cmd == replace_id) toggle_winv();
                if (cmd == exit_id) DestroyWindow(hwnd);
            }
        }
        return 0;
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        disable_winv();
        store.stop();
        clear_history(true);
        if (hotkey_registered) UnregisterHotKey(hwnd, hotkey_id);
        if (listening) RemoveClipboardFormatListener(hwnd);
        if (session_registered) WTSUnRegisterSessionNotification(hwnd);
        if (registered) Shell_NotifyIconW(NIM_DELETE, &tray);
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\RePastePhase0Prototype");
    if (!mutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(mutex); return 0; }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"RePastePhase0";
    if (!RegisterClassW(&wc)) { CloseHandle(mutex); return 1; }
    persistent = store.open(history);
    for (const auto& item : history) history_bytes += item.text.size() * sizeof(wchar_t);
    next_id = static_cast<uint64_t>(history.size()) + 1;
    panel = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"RePaste - Clipboard preview",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
        CW_USEDEFAULT, CW_USEDEFAULT, 440, 350, nullptr, nullptr, instance, nullptr);
    if (!panel) { CloseHandle(mutex); return 1; }
    if (persistent) persistent = store.start(panel, storage_message);
    add_tray();
    if (!persistent) notify(L"Encrypted storage unavailable. Existing file preserved; session-only history.");
    hotkey_registered = RegisterHotKey(panel, hotkey_id, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'V') != FALSE;
    exclude_format = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    history_format = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    cloud_format = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
    private_format = RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
    file_group_a = RegisterClipboardFormatW(L"FileGroupDescriptor");
    file_group_w = RegisterClipboardFormatW(L"FileGroupDescriptorW");
    last_sequence = GetClipboardSequenceNumber();
    listening = exclude_format && history_format && cloud_format && private_format &&
        file_group_a && file_group_w && AddClipboardFormatListener(panel);
    paused = !listening;
    session_registered = WTSRegisterSessionNotification(panel, NOTIFY_FOR_THIS_SESSION) != FALSE;
    if (!registered || !hotkey_registered || !listening || !session_registered) {
        MessageBoxW(panel, L"Some prototype integrations are unavailable. Use the tray or close the sample window.", L"RePaste", MB_OK | MB_ICONWARNING);
        show();
    }
    MSG msg{};
    int result{};
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (msg.message == WM_IME_STARTCOMPOSITION) ime_active = true;
        if (msg.message == WM_IME_ENDCOMPOSITION) ime_active = false;
        if (msg.message == WM_KEYDOWN && IsWindowVisible(panel) &&
            (msg.hwnd == search || msg.hwnd == list || msg.hwnd == panel) && !ime_active) {
            if (msg.wParam == VK_ESCAPE) { if (!query().empty()) SetWindowTextW(search, L""); else hide(); continue; }
            if (msg.wParam == VK_RETURN) { use_selection(down(VK_CONTROL)); continue; }
            if (msg.hwnd == search && (msg.wParam == VK_UP || msg.wParam == VK_DOWN)) {
                navigate(msg.wParam == VK_UP ? -1 : 1); continue;
            }
            if (msg.wParam == VK_TAB && down(VK_CONTROL)) { set_view(!pinned_view); continue; }
            if (msg.wParam == VK_TAB) { SetFocus(msg.hwnd == search ? list : search); continue; }
            if (msg.wParam == 'P' && down(VK_CONTROL)) { pin_selection(); continue; }
            if (msg.wParam == VK_DELETE && msg.hwnd == list) { delete_selection(); continue; }
            if (msg.wParam == 'F' && down(VK_CONTROL)) { SetFocus(search); continue; }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CloseHandle(mutex);
    return result < 0 ? 1 : static_cast<int>(msg.wParam);
}
