#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>
#include "search.hpp"

namespace {
constexpr UINT tray_message = WM_APP + 1;
constexpr int hotkey_id = 1, search_id = 2, list_id = 3;
constexpr UINT open_id = 101, exit_id = 102;
constexpr UINT_PTR paste_timer = 1;
constexpr UINT paste_delay_ms = 60;
struct PasteTarget {
    HWND window{}, focus{};
    DWORD thread{}, pid{}, clipboard_sequence{};
};
PasteTarget pending{};
bool enter_armed{}, enter_copy_only{};
const wchar_t* last_paste = L"Not attempted";
constexpr std::array<const wchar_t*, 5> samples{
    L"RePaste prototype: sample text",
    L"cmake --build --preset release",
    L"Review the source code without modifying it.",
    L"\u0645\u062a\u0646 \u0622\u0632\u0645\u0627\u06cc\u0634\u06cc \u0641\u0627\u0631\u0633\u06cc",
    L"Hello, Windows!"
};
HWND panel{}, search{}, list{}, status{}, target{}, target_focus{};
DWORD target_thread{}, target_pid{};
UINT taskbar_created{};
unsigned long long clipboard_events{};
bool registered{}, listening{}, session_registered{}, hotkey_registered{}, ime_active{};
std::vector<size_t> visible;
NOTIFYICONDATAW tray{};

bool down(int key) { return (GetKeyState(key) & 0x8000) != 0; }
bool physically_down(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }

void cancel_pending() {
    if (panel) KillTimer(panel, paste_timer);
    pending = {};
}

bool same_target(const PasteTarget& t) {
    DWORD pid{};
    return t.window && t.focus && t.window != panel &&
        IsWindow(t.window) && IsWindow(t.focus) &&
        GetWindowThreadProcessId(t.window, &pid) == t.thread && pid == t.pid;
}

void notify(const wchar_t* message) {
    if (!registered) return;
    NOTIFYICONDATAW n = tray;
    n.uFlags = NIF_INFO;
    lstrcpynW(n.szInfoTitle, L"RePaste prototype", ARRAYSIZE(n.szInfoTitle));
    lstrcpynW(n.szInfo, message, ARRAYSIZE(n.szInfo));
    n.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void add_tray() {
    tray = {};
    tray.cbSize = sizeof(tray);
    tray.hWnd = panel;
    tray.uID = 1;
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray.uCallbackMessage = tray_message;
    tray.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpynW(tray.szTip, L"RePaste prototype (Ctrl+Alt+V)", ARRAYSIZE(tray.szTip));
    registered = Shell_NotifyIconW(NIM_ADD, &tray) != FALSE;
}

std::wstring query() {
    const int len = GetWindowTextLengthW(search);
    std::wstring value(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(search, value.data(), len + 1);
    value.resize(static_cast<size_t>(copied));
    return value;
}

void refresh() {
    if (!list || !search) return;
    const auto q = query();
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    visible.clear();
    for (size_t i = 0; i < samples.size(); ++i) {
        if (repaste::matches(samples[i], q)) {
            const auto result = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(samples[i]));
            if (result >= 0) visible.push_back(i);
        }
    }
    if (!visible.empty()) SendMessageW(list, LB_SETCURSEL, 0, 0);
}

void update_status() {
    if (!status) return;
    const auto text = L"Enter: paste | Ctrl+Enter: copy | Esc: close\nClipboard events: " +
        std::to_wstring(clipboard_events) + L" (contents not captured)\nPaste: " + last_paste;
    SetWindowTextW(status, text.c_str());
}

void hide() {
    enter_armed = false;
    ime_active = false;
    ShowWindow(panel, SW_HIDE);
    target = target_focus = nullptr;
    target_thread = target_pid = 0;
}

void show(bool from_hotkey = false) {
    cancel_pending();
    if (IsWindowVisible(panel)) { hide(); return; }
    target = from_hotkey ? GetForegroundWindow() : nullptr;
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

bool copy_sample(const wchar_t* value) {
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

void paste_result(const wchar_t* reason, bool warn = true) {
    last_paste = reason;
    if (warn) notify(reason);
    update_status();
}

void finish_paste() {
    const auto t = pending;
    cancel_pending(); // One shot only; no recurring polling or delayed retries.
    if (!t.window) return;
    if (!same_target(t) || GetForegroundWindow() != t.window) {
        paste_result(L"Target changed. Use Ctrl+V manually.");
        return;
    }
    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    if (!GetGUIThreadInfo(t.thread, &gui) || gui.hwndFocus != t.focus) {
        paste_result(L"Focus changed. Use Ctrl+V manually.");
        return;
    }
    if (GetClipboardSequenceNumber() != t.clipboard_sequence || GetClipboardOwner() != panel) {
        paste_result(L"Clipboard changed. Automatic paste canceled.");
        return;
    }
    if (physically_down(VK_CONTROL) || physically_down(VK_SHIFT) ||
        physically_down(VK_MENU) || physically_down(VK_LWIN) ||
        physically_down(VK_RWIN) || physically_down(VK_RETURN) || physically_down('V')) {
        paste_result(L"Keys still held. Use Ctrl+V manually.");
        return;
    }
    // Recheck the foreground immediately before injection. Windows does not
    // provide an atomic foreground-checked SendInput operation.
    if (GetForegroundWindow() != t.window || !GetGUIThreadInfo(t.thread, &gui) ||
        gui.hwndFocus != t.focus || GetClipboardSequenceNumber() != t.clipboard_sequence) {
        paste_result(L"Destination or clipboard changed. Paste canceled.");
        return;
    }
    INPUT input[4]{};
    for (auto& event : input) event.type = INPUT_KEYBOARD;
    input[0].ki.wVk = VK_CONTROL;
    input[1].ki.wVk = 'V';
    input[2].ki.wVk = 'V'; input[2].ki.dwFlags = KEYEVENTF_KEYUP;
    input[3].ki.wVk = VK_CONTROL; input[3].ki.dwFlags = KEYEVENTF_KEYUP;
    const UINT sent = SendInput(ARRAYSIZE(input), input, sizeof(INPUT));
    if (sent == ARRAYSIZE(input))
        paste_result(L"Ctrl+V sent; insertion not verified.", false);
    else
        paste_result(L"SendInput incomplete or blocked. Check editor.");
}

void use_selection(bool copy_only) {
    cancel_pending();
    const auto index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= visible.size()) return;
    if (GetForegroundWindow() != panel) return;
    PasteTarget t{target, target_focus, target_thread, target_pid, 0};
    // Only synthetic sample text is transferable in this validation slice.
    if (!copy_sample(samples[visible[static_cast<size_t>(index)]])) {
        paste_result(L"Clipboard unavailable. Try again.");
        return;
    }
    t.clipboard_sequence = GetClipboardSequenceNumber();
    if (copy_only) { hide(); return; }
    if (!same_target(t) || GetForegroundWindow() != panel) {
        hide();
        paste_result(L"No verified target. Use Ctrl+V manually.");
        return;
    }
    // Request restoration while still foreground; activation may hide the
    // panel synchronously. Keep the original target in the local snapshot.
    SetForegroundWindow(t.window);
    if (IsWindowVisible(panel)) hide();
    pending = t;
    if (!SetTimer(panel, paste_timer, paste_delay_ms, nullptr)) {
        cancel_pending();
        paste_result(L"Paste timer failed. Use Ctrl+V manually.");
    }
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
    MoveWindow(search, s(12), s(12), width, s(26), TRUE);
    MoveWindow(list, s(12), s(46), width, std::max(1, static_cast<int>(r.bottom) - s(125)), TRUE);
    MoveWindow(status, s(12), std::max(s(46), static_cast<int>(r.bottom) - s(72)), width, s(64), TRUE);
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (taskbar_created && msg == taskbar_created) { add_tray(); return 0; }
    switch (msg) {
    case WM_CREATE: {
        panel = hwnd;
        search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(search_id)), nullptr, nullptr);
        list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(list_id)), nullptr, nullptr);
        status = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
        if (!search || !list || !status) return -1;
        for (HWND child : {search, list, status})
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        SendMessageW(search, EM_SETLIMITTEXT, 256, 0);
        SendMessageW(search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search samples..."));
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
    case WM_HOTKEY: if (wp == hotkey_id) show(true); return 0;
    case WM_TIMER: if (wp == paste_timer) finish_paste(); return 0;
    case WM_CLIPBOARDUPDATE: ++clipboard_events; if (IsWindowVisible(hwnd)) update_status(); return 0;
    case WM_WTSSESSION_CHANGE: if (wp == WTS_SESSION_LOCK) { cancel_pending(); hide(); } return 0;
    case WM_POWERBROADCAST: if (wp == PBT_APMSUSPEND) { cancel_pending(); hide(); } return TRUE;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE && IsWindowVisible(hwnd)) hide(); return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == search_id && HIWORD(wp) == EN_CHANGE) refresh();
        if (LOWORD(wp) == list_id && HIWORD(wp) == LBN_DBLCLK) use_selection(false);
        return 0;
    case tray_message:
        if (lp == WM_LBUTTONUP) show();
        if (lp == WM_RBUTTONUP) {
            POINT p{}; GetCursorPos(&p);
            HMENU menu = CreatePopupMenu();
            if (menu) {
                AppendMenuW(menu, MF_STRING, open_id, L"Open prototype");
                AppendMenuW(menu, MF_STRING, exit_id, L"Exit");
                SetForegroundWindow(hwnd);
                const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, p.x, p.y, 0, hwnd, nullptr);
                DestroyMenu(menu);
                PostMessageW(hwnd, WM_NULL, 0, 0);
                if (cmd == open_id) show();
                if (cmd == exit_id) DestroyWindow(hwnd);
            }
        }
        return 0;
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        cancel_pending();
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
    panel = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"RePaste - Phase 0 samples only",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
        CW_USEDEFAULT, CW_USEDEFAULT, 440, 350, nullptr, nullptr, instance, nullptr);
    if (!panel) { CloseHandle(mutex); return 1; }
    add_tray();
    hotkey_registered = RegisterHotKey(panel, hotkey_id, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'V') != FALSE;
    listening = AddClipboardFormatListener(panel) != FALSE;
    session_registered = WTSRegisterSessionNotification(panel, NOTIFY_FOR_THIS_SESSION) != FALSE;
    if (!registered || !hotkey_registered || !listening || !session_registered) {
        MessageBoxW(panel, L"Some prototype integrations are unavailable. Use the tray or close the sample window.", L"RePaste", MB_OK | MB_ICONWARNING);
        show();
    }
    MSG msg{};
    int result{};
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (msg.message == WM_IME_STARTCOMPOSITION) { ime_active = true; enter_armed = false; }
        if (msg.message == WM_IME_ENDCOMPOSITION) ime_active = false;
        if (msg.message == WM_KEYUP && msg.wParam == VK_RETURN && enter_armed) {
            const bool copy_only = enter_copy_only;
            enter_armed = false;
            if (IsWindowVisible(panel) && GetForegroundWindow() == panel && !ime_active)
                use_selection(copy_only);
            continue;
        }
        if (msg.message == WM_KEYDOWN && IsWindowVisible(panel) &&
            (msg.hwnd == search || msg.hwnd == list || msg.hwnd == panel) && !ime_active) {
            if (msg.wParam == VK_ESCAPE) { if (!query().empty()) SetWindowTextW(search, L""); else hide(); continue; }
            if (msg.wParam == VK_RETURN) {
                if (!enter_armed) { enter_armed = true; enter_copy_only = down(VK_CONTROL); }
                continue;
            }
            if (msg.hwnd == search && (msg.wParam == VK_UP || msg.wParam == VK_DOWN)) {
                navigate(msg.wParam == VK_UP ? -1 : 1); continue;
            }
            if (msg.wParam == VK_TAB) { SetFocus(msg.hwnd == search ? list : search); continue; }
            if (msg.wParam == 'F' && down(VK_CONTROL)) { SetFocus(search); continue; }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CloseHandle(mutex);
    return result < 0 ? 1 : static_cast<int>(msg.wParam);
}
