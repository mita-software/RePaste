#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <array>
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
#include "thumbnail.hpp"
#include "settings.hpp"
#include "resource.h"
#include "frontend.hpp"
#include "restore_commit.hpp"

namespace {
constexpr UINT tray_message = WM_APP + 1, storage_message = WM_APP + 2, winv_message = WM_APP + 3, thumbnail_message = WM_APP + 4;
constexpr int hotkey_id = 1, search_id = 2, list_id = 3, winv_id = 4;
constexpr UINT open_id = 101, exit_id = 102, pause_id = 103, clear_id = 104, replace_id = 105, settings_id = 106, manage_prompts_id = 107;
constexpr int clipboard_id = 5, pinned_id = 6;
using repaste::Item;
using repaste::max_items;
using repaste::max_item_bytes;
using repaste::max_history_bytes;
repaste::HistoryStore store;
repaste::WinVHook winv_hook;
repaste::frontend::Shortcuts shortcuts;
bool emoji_period_registered{},emoji_semicolon_registered{};
constexpr int emoji_period_id=21,emoji_semicolon_id=22,prompts_hotkey_id=23,secrets_hotkey_id=24;
repaste::ThumbnailWorker thumbnail_worker;
std::vector<repaste::Thumbnail> thumbnails;
repaste::Settings settings;
std::vector<std::wstring> excluded_apps;
bool settings_unreadable{};
bool persistent{}, save_error{}, winv_registered{}, winv_enabled{};
std::vector<Item> history;
uint64_t next_id = 1;
size_t history_bytes{};
bool paused{}, pinned_view{}, session_locked{};
uint64_t pending_plain_id{};
std::array<UINT, repaste::format_count> clipboard_formats{};
DWORD last_sequence{};
DWORD secret_sequence{};
UINT secret_clear_attempts{};
constexpr UINT_PTR secret_timer = 71;
UINT exclude_format{}, history_format{}, cloud_format{}, private_format{}, file_group_a{}, file_group_w{};
HWND panel{}, search{}, list{}, status{}, clipboard_tab{}, pinned_tab{}, target{}, target_focus{};
DWORD target_thread{}, target_pid{};
UINT taskbar_created{};
bool registered{}, listening{}, session_registered{}, hotkey_registered{}, ime_active{};
std::vector<size_t> visible;
NOTIFYICONDATAW tray{};
HICON tray_active_icon{}, tray_paused_icon{};
constexpr int default_width = 600, default_height = 460;
int preferred_width = default_width, preferred_height = default_height;
HFONT panel_font{};
bool placing_panel{};
repaste::frontend::PanelView* frontend_view{};
HANDLE instance_mutex{};
bool shutting_down{}, settings_open{};
HWND ui_hwnd() { return frontend_view ? frontend_view->window_handle() : panel; }
bool ui_visible() { return IsWindowVisible(ui_hwnd()) != FALSE; }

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
    if(winv_registered)UnregisterHotKey(panel,winv_id);
    if(emoji_period_registered)UnregisterHotKey(panel,emoji_period_id);
    if(emoji_semicolon_registered)UnregisterHotKey(panel,emoji_semicolon_id);
    if(shortcuts.prompts)UnregisterHotKey(panel,prompts_hotkey_id);
    if(shortcuts.secrets)UnregisterHotKey(panel,secrets_hotkey_id);
    winv_hook.stop();
    winv_registered=winv_enabled=emoji_period_registered=emoji_semicolon_registered=false;
    shortcuts={};
}
bool register_shortcuts(const repaste::frontend::Shortcuts& next){
    unsigned mask=0;
    shortcuts=next;
    if(next.winv){winv_registered=RegisterHotKey(panel,winv_id,MOD_WIN|MOD_NOREPEAT,'V')!=FALSE;if(!winv_registered)mask|=1;}
    if(next.emoji){
        emoji_period_registered=RegisterHotKey(panel,emoji_period_id,MOD_WIN|MOD_NOREPEAT,VK_OEM_PERIOD)!=FALSE;
        emoji_semicolon_registered=RegisterHotKey(panel,emoji_semicolon_id,MOD_WIN|MOD_NOREPEAT,VK_OEM_1)!=FALSE;
        if(!emoji_period_registered)mask|=2;if(!emoji_semicolon_registered)mask|=4;
    }
    if(mask&&!winv_hook.start(panel,winv_message,mask)){disable_winv();return false;}
    if((next.prompts&&!RegisterHotKey(panel,prompts_hotkey_id,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,next.prompts))||
        (next.secrets&&!RegisterHotKey(panel,secrets_hotkey_id,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,next.secrets))){
        disable_winv();return false;
    }
    winv_enabled=next.winv;return true;
}
bool configure_shortcuts(const repaste::frontend::Shortcuts& next){
    const auto valid=[](UINT key){return !key||(key>='A'&&key<='Z'&&key!='V');};
    if(!valid(next.prompts)||!valid(next.secrets)||(next.prompts&&next.prompts==next.secrets))return false;
    const auto old=shortcuts;
    if(old.winv==next.winv&&old.emoji==next.emoji&&old.prompts==next.prompts&&old.secrets==next.secrets)return true;
    disable_winv();
    if(register_shortcuts(next))return true;
    if(!register_shortcuts(old))notify(L"Some previous shortcuts could not be restored.");
    return false;
}
void toggle_winv(){
    auto next=shortcuts;next.winv=!next.winv;
    if(!configure_shortcuts(next))notify(L"Win+V unavailable. Ctrl+Alt+V still works.");
}
void save_history() {
    if (persistent) store.queue(history);
}
// Two small static icons, created once. Alpha and AND mask are both set
// explicitly; the shell can scale the 32px artwork for the current tray DPI.
HICON create_tray_icon(bool inactive) {
    constexpr int edge=32;
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=edge;info.bmiHeader.biHeight=-edge;
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    void* bits=nullptr;
    HBITMAP color=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!color||!bits){if(color)DeleteObject(color);return nullptr;}
    auto* pixels=static_cast<DWORD*>(bits);
    BYTE mask_bits[edge*(edge/8)]{};
    std::memset(mask_bits,0xff,sizeof(mask_bits));
    const DWORD outline=inactive?0xff444444u:0xff24465fu;
    const DWORD back=inactive?0xffc4c4c4u:0xffb5d6eeu;
    const DWORD front=inactive?0xff777777u:0xff2478b9u;
    for(int y=0;y<edge;++y)for(int x=0;x<edge;++x){
        const int u=x/2,v=y/2;DWORD value=0;
        if(u>=5&&u<=14&&v>=4&&v<=14&&
           !((u==5||u==14)&&(v==4||v==14)))
            value=u==5||u==14||v==4||v==14?outline:back;
        if(u>=1&&u<=11&&v>=1&&v<=11&&
           !((u==1||u==11)&&(v==1||v==11))){
            value=u==1||u==11||v==1||v==11?outline:front;
            if(inactive){
                if(v>=4&&v<=8&&(u==4||u==5||u==7||u==8))value=0xffffffffu;
            }else if((v==6&&u>=3&&u<=9)||(u==7&&(v==4||v==8))||
                     (u==8&&(v==5||v==7)))value=0xffffffffu;
        }
        pixels[y*edge+x]=value;
        if(value)mask_bits[(edge-1-y)*(edge/8)+x/8]&=static_cast<BYTE>(~(0x80u>>(x%8)));
    }
    HBITMAP mask=CreateBitmap(edge,edge,1,1,mask_bits);
    HICON result=nullptr;
    if(mask){ICONINFO icon{};icon.fIcon=TRUE;icon.hbmColor=color;icon.hbmMask=mask;
        result=CreateIconIndirect(&icon);DeleteObject(mask);}
    DeleteObject(color);return result;
}
const wchar_t* monitoring_label(){
    if(!listening)return L"Monitoring unavailable";
    if(settings_unreadable)return L"Monitoring blocked by settings";
    return paused?L"Monitoring paused":L"Monitoring active";
}
void set_tray_appearance(){
    const bool inactive=!listening||settings_unreadable||paused;
    auto& icon=inactive?tray_paused_icon:tray_active_icon;
    if(!icon)icon=create_tray_icon(inactive);
    tray.hIcon=icon?icon:LoadIconW(nullptr,IDI_APPLICATION);
    lstrcpynW(tray.szTip,L"RePaste - ",ARRAYSIZE(tray.szTip));
    lstrcatW(tray.szTip,monitoring_label());
}
void update_tray_appearance(){
    if(!registered)return;
    set_tray_appearance();
    auto n=tray;n.uFlags=NIF_ICON|NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY,&n);
}
void add_tray() {
    tray = {};
    tray.cbSize = sizeof(tray);
    tray.hWnd = panel;
    tray.uID = 1;
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray.uCallbackMessage = tray_message;
    set_tray_appearance();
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
    if (frontend_view) return frontend_view->selection();
    const auto index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= visible.size()) return 0;
    return history[visible[static_cast<size_t>(index)]].id;
}
void update_status() {
    if (!status && !frontend_view) return;
    std::wstring text = settings_unreadable ? L"Monitoring blocked: settings" : paused ? L"Monitoring paused" : L"Monitoring active";
    text += L" | " + std::to_wstring(history.size()) + L" items";
    text += !persistent ? L" (session only)\n" : save_error ? L" (save failed)\n" : L" (local encrypted)\n";
    if (frontend_view) { frontend_view->status_text(text); return; }
    text += visible.empty() ? L"No items. Copy text or change search."
                           : L"Enter: paste | Shift+Enter: text | Ctrl+Enter: copy";
    SetWindowTextW(status, text.c_str());
}
void refresh(uint64_t preferred = 0) {
    if (frontend_view) { frontend_view->render(history, pinned_view, preferred); update_status(); return; }
    if (!list || !search) return;
    const auto q = query();
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    visible.clear();
    int selection = 0;
    for (size_t i = 0; i < history.size(); ++i) {
        const auto& item = history[i];
        const wchar_t* type = item.image() ? L"Image" : item.rich() ? L"Formatted text" : L"Text";
        if ((pinned_view && !item.pinned) ||
            (!repaste::matches(item.text, q) && !repaste::matches(type, q))) continue;
        std::wstring label = item.pinned ? L"[Pinned] " : L"";
        if (item.image()) label += L"[Image] ";
        else if (item.rich()) label += L"[Formatted] ";
        if (item.text.empty()) label += std::to_wstring((item.bytes() + 1023) / 1024) + L" KiB";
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
    const auto id = history[index].id;
    for (auto it=thumbnails.begin(); it!=thumbnails.end(); ++it) if (it->id==id) {
        if (!it->pixels.empty()) SecureZeroMemory(it->pixels.data(),it->pixels.size());
        thumbnails.erase(it); break;
    }
    history_bytes -= history[index].bytes();
    history[index].wipe();
    history.erase(history.begin() + static_cast<std::ptrdiff_t>(index));
}
void enforce_limits() {
    size_t count=0, bytes=0;
    for (const auto& item:history) if (!item.pinned) { ++count; bytes+=item.bytes(); }
    const size_t budget=size_t(settings.megabytes)*1024*1024;
    for (size_t i=history.size(); i>0 && (count>settings.count || bytes>budget); --i) {
        if (!history[i-1].pinned) { --count; bytes-=history[i-1].bytes(); erase_item(i-1); }
    }
}
void clear_history(bool all) {
    visible.clear();
    for (size_t i = history.size(); i > 0; --i)
        if (all || !history[i - 1].pinned) erase_item(i - 1);
    if (!all) save_history();
    if (ui_visible()) refresh();
}
void set_view(bool pinned) {
    pinned_view = pinned;
    if (frontend_view) { frontend_view->clear_query(); refresh(); return; }
    SetWindowTextW(search, L"");
    refresh();
    SetFocus(search);
}
void pin_selection() {
    const auto id_selected = selected_id();
    const auto found = std::find_if(history.begin(), history.end(), [=](const auto& item){ return item.id == id_selected; });
    if (found == history.end()) return;
    auto& item = *found;
    item.pinned = !item.pinned;
    const auto id = item.id;
    enforce_limits();
    save_history();
    refresh(id);
}
void delete_selection() {
    const auto id = selected_id();
    const auto found = std::find_if(history.begin(), history.end(), [=](const auto& item){ return item.id == id; });
    if (found == history.end()) return;
    erase_item(static_cast<size_t>(found-history.begin()));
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
void record_item(Item item) {
    const auto preferred = ui_visible() ? selected_id() : 0;
    auto found = std::find_if(history.begin(), history.end(), [&](const Item& old) { return old.text == item.text && old.formats == item.formats; });
    if (found != history.end()) {
        std::rotate(history.begin(), found, found + 1);
        item.wipe();
    } else {
        const size_t bytes = item.bytes();
        if (bytes > size_t(settings.megabytes)*1024*1024) { item.wipe(); return; }
        size_t pinned_count = 0, pinned_bytes = 0;
        for (const auto& old : history) if (old.pinned) {
            ++pinned_count; pinned_bytes += old.bytes();
        }
        if (pinned_count >= max_items || pinned_bytes + bytes > max_history_bytes) {
            item.wipe();
            notify(L"Pinned items fill the history limit.");
            return;
        }
        while (history.size() >= max_items || history_bytes + bytes > max_history_bytes) {
            const auto evict = std::find_if(history.rbegin(), history.rend(), [](const Item& item) { return !item.pinned; });
            if (evict == history.rend()) {
                item.wipe();
                return;
            }
            erase_item(static_cast<size_t>(std::distance(history.begin(), evict.base()) - 1));
        }
        item.id = next_id++;
        history.insert(history.begin(), std::move(item));
        history_bytes += bytes;
    }
    enforce_limits();
    save_history();
    if (ui_visible()) refresh(preferred);
    else visible.clear();
}
void capture_clipboard() {
    if (paused || settings_unreadable || session_locked || !exclude_format || !history_format || !cloud_format ||
        !private_format || !file_group_a || !file_group_w) return;
    const DWORD sequence = GetClipboardSequenceNumber();
    if (sequence == last_sequence || GetClipboardOwner() == panel) return;
    if (!OpenClipboard(panel)) return;
    Item item;
    if (GetClipboardOwner() != panel && !repaste::excluded_owner(GetClipboardOwner(),excluded_apps) &&
        !IsClipboardFormatAvailable(CF_HDROP) &&
        !IsClipboardFormatAvailable(file_group_a) && !IsClipboardFormatAvailable(file_group_w) &&
        !IsClipboardFormatAvailable(exclude_format) && !IsClipboardFormatAvailable(private_format) &&
        !denies_capture(history_format) && !denies_capture(cloud_format)) {
        if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
            const HANDLE handle = GetClipboardData(CF_UNICODETEXT);
            const size_t bytes = handle ? GlobalSize(handle) : 0;
            if (bytes >= sizeof(wchar_t) && bytes <= max_item_bytes + sizeof(wchar_t)) {
                const auto* data = static_cast<const wchar_t*>(GlobalLock(handle));
                if (data) {
                    const auto* end = std::wmemchr(data, L'\0', bytes / sizeof(wchar_t));
                    if (end && end != data && static_cast<size_t>(end - data) * sizeof(wchar_t) <= max_item_bytes)
                        item.text.assign(data, end);
                    GlobalUnlock(handle);
                }
            }
        }
        size_t total = item.bytes();
        // Copy only known HGLOBAL formats; never interpret or execute rich content.
        for (size_t i = 0; i < clipboard_formats.size(); ++i) {
            const UINT format = clipboard_formats[i];
            if (!format || !IsClipboardFormatAvailable(format)) continue;
            const HANDLE handle = GetClipboardData(format);
            size_t bytes = handle ? GlobalSize(handle) : 0;
            if (!bytes || bytes > repaste::max_format_bytes ||
                bytes > repaste::max_record_bytes - total) continue;
            const auto* data = static_cast<const BYTE*>(GlobalLock(handle));
            if (!data) continue;
            if (i == repaste::html || i == repaste::rtf) {
                const auto* end = static_cast<const BYTE*>(std::memchr(data, 0, bytes));
                bytes = end ? static_cast<size_t>(end - data) + 1 : 0;
            }
            if (bytes) {
                item.formats[i].assign(data, data + bytes);
                total += bytes;
            }
            GlobalUnlock(handle);
        }
    }
    last_sequence = GetClipboardSequenceNumber();
    CloseClipboard();
    if (item.bytes()) record_item(std::move(item));
}

void hide() {
    pending_plain_id = 0;
    if (frontend_view) {
        target = target_focus = nullptr; target_thread = target_pid = 0;
        frontend_view->hide_panel(); return;
    }
    ShowWindow(panel, SW_HIDE);
    if (list) SendMessageW(list, LB_RESETCONTENT, 0, 0);
    visible.clear();
    target = target_focus = nullptr;
    target_thread = target_pid = 0;
}

UINT window_dpi(HWND hwnd) {
    const UINT dpi = GetDpiForWindow(hwnd);
    return dpi ? dpi : 96;
}
int scale(int value, UINT dpi) { return MulDiv(value, static_cast<int>(dpi), 96); }

void fit_to_work_area(RECT& rect, const RECT& work) {
    const LONG width = std::min(rect.right - rect.left, work.right - work.left);
    const LONG height = std::min(rect.bottom - rect.top, work.bottom - work.top);
    rect.left = std::clamp(rect.left, work.left, work.right - width);
    rect.top = std::clamp(rect.top, work.top, work.bottom - height);
    rect.right = rect.left + width;
    rect.bottom = rect.top + height;
}

void place_panel(POINT anchor, LONG above_y) {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const RECT work = monitor.rcWork;
    // Move while hidden, so GetDpiForWindow reports the destination monitor's DPI.
    // Ignore the automatic suggested size during this controlled placement.
    placing_panel = true;
    RECT current{};
    GetWindowRect(ui_hwnd(), &current);
    const int first_width = std::min(static_cast<int>(current.right - current.left),
                                     static_cast<int>(work.right - work.left));
    const int first_height = std::min(static_cast<int>(current.bottom - current.top),
                                      static_cast<int>(work.bottom - work.top));
    SetWindowPos(ui_hwnd(), HWND_TOPMOST, work.left, work.top, first_width, first_height, SWP_NOACTIVATE);
    const UINT dpi = window_dpi(ui_hwnd());
    const LONG width = std::min<LONG>(scale(preferred_width, dpi), work.right - work.left);
    const LONG height = std::min<LONG>(scale(preferred_height, dpi), work.bottom - work.top);
    const LONG gap = scale(6, dpi);
    LONG y = anchor.y + gap;
    if (y + height > work.bottom && above_y - gap - height >= work.top)
        y = above_y - gap - height;
    RECT final_rect{anchor.x, y, anchor.x + width, y + height};
    fit_to_work_area(final_rect, work);
    SetWindowPos(ui_hwnd(), HWND_TOPMOST, final_rect.left, final_rect.top,
                 final_rect.right - final_rect.left, final_rect.bottom - final_rect.top, SWP_NOACTIVATE);
    placing_panel = false;
}

void show(int requested_section=-1) {
    if (session_locked || shutting_down || settings_open) return;
    if (ui_visible()) {
        if(frontend_view&&requested_section==8){
            const auto w=target,f=target_focus;const auto t=target_thread,p=target_pid;
            frontend_view->open_secret_panel(w,f,t,p);
        }else hide();
        return;
    }
    target = GetForegroundWindow();
    target_focus = nullptr;
    target_pid = 0;
    target_thread = target ? GetWindowThreadProcessId(target, &target_pid) : 0;
    POINT pos{};
    GetCursorPos(&pos);
    LONG above_y = pos.y;
    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    if (target_thread && GetGUIThreadInfo(target_thread, &gui)) {
        target_focus = gui.hwndFocus;
        if (gui.hwndCaret) {
            POINT caret{gui.rcCaret.left, gui.rcCaret.bottom};
            POINT top{gui.rcCaret.left, gui.rcCaret.top};
            if (ClientToScreen(gui.hwndCaret, &caret)) {
                pos = caret;
                above_y = ClientToScreen(gui.hwndCaret, &top) ? top.y : caret.y;
            }
        }
    }
    place_panel(pos, above_y);
    if (frontend_view) { pinned_view=frontend_view->prepare_open(requested_section); frontend_view->clear_query(); refresh(); frontend_view->activate_panel(); return; }
    SetWindowTextW(search, L"");
    refresh();
    ShowWindow(panel, SW_SHOW);
    SetForegroundWindow(panel);
    SetFocus(search);
}

// Install all privacy markers before exposing the text.
void clear_private_clipboard() {
    KillTimer(panel,secret_timer);
    if(!secret_sequence)return;
    if(GetClipboardSequenceNumber()!=secret_sequence||GetClipboardOwner()!=panel){secret_sequence=0;return;}
    if(!OpenClipboard(panel)){
        if(!shutting_down&&++secret_clear_attempts<=10)SetTimer(panel,secret_timer,250,nullptr);
        else secret_sequence=0;
        return;
    }
    if(GetClipboardSequenceNumber()==secret_sequence&&GetClipboardOwner()==panel&&
        IsClipboardFormatAvailable(exclude_format)&&IsClipboardFormatAvailable(private_format)){
        if(!EmptyClipboard()){
            CloseClipboard();
            if(!shutting_down&&++secret_clear_attempts<=10)SetTimer(panel,secret_timer,250,nullptr);
            else secret_sequence=0;
            return;
        }
    }
    CloseClipboard();secret_sequence=0;
}
bool private_copy(HWND source,const std::wstring& value,UINT seconds) {
    if(shutting_down||session_locked||!source||GetForegroundWindow()!=source||value.empty()||
       value.size()>16384||value.find(L'\0')!=std::wstring::npos||seconds<10||seconds>300||
       !exclude_format||!history_format||!cloud_format||!private_format)return false;
    UINT formats[]{exclude_format,history_format,cloud_format,private_format,CF_UNICODETEXT};
    HGLOBAL handles[5]{};
    auto cleanup=[&]{
        for(auto h:handles)if(h){
            if(void* p=GlobalLock(h)){SecureZeroMemory(p,GlobalSize(h));GlobalUnlock(h);}
            GlobalFree(h);
        }
    };
    for(size_t i=0;i<5;++i){
        const size_t bytes=i==4?(value.size()+1)*sizeof(wchar_t):sizeof(DWORD);
        handles[i]=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,bytes);
        if(!handles[i]){cleanup();return false;}
        if(i==4){
            void* p=GlobalLock(handles[i]);if(!p){cleanup();return false;}
            std::memcpy(p,value.c_str(),bytes);GlobalUnlock(handles[i]);
        }
    }
    if(!OpenClipboard(panel)){cleanup();return false;}
    if(!EmptyClipboard()){CloseClipboard();cleanup();return false;}
    KillTimer(panel,secret_timer);secret_sequence=0;
    bool ok=SetTimer(panel,secret_timer,seconds*1000,nullptr)!=0;
    for(size_t i=0;i<5&&ok;++i){
        if(SetClipboardData(formats[i],handles[i]))handles[i]=nullptr;else ok=false;
    }
    if(!ok){EmptyClipboard();KillTimer(panel,secret_timer);}
    if(ok){secret_sequence=GetClipboardSequenceNumber();secret_clear_attempts=0;last_sequence=secret_sequence;}
    CloseClipboard();
    if(ok&&GetClipboardOwner()==panel){secret_sequence=GetClipboardSequenceNumber();last_sequence=secret_sequence;}
    else if(ok){KillTimer(panel,secret_timer);secret_sequence=0;ok=false;}
    cleanup();return ok;
}

bool copy_item(const Item& item, bool plain,const std::vector<BYTE>* gif=nullptr) {
    // Allocate all representations before replacing the clipboard.
    std::array<HGLOBAL, repaste::format_count + 2> handles{};
    const UINT gif_format=gif&&!gif->empty()?RegisterClipboardFormatW(L"GIF"):0;
    const auto free_handles = [&] { for (auto h : handles) if (h) GlobalFree(h); };
    const auto prepare = [&](size_t index, const void* data, size_t bytes) {
        handles[index] = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!handles[index]) return false;
        void* dest = GlobalLock(handles[index]);
        if (!dest) return false;
        std::memcpy(dest, data, bytes);
        GlobalUnlock(handles[index]);
        return true;
    };
    if (!item.text.empty() && !prepare(0, item.text.c_str(), (item.text.size() + 1) * sizeof(wchar_t))) {
        free_handles(); return false;
    }
    if (!plain) for (size_t i = 0; i < item.formats.size(); ++i) {
        if (!item.formats[i].empty() && (!clipboard_formats[i] ||
            !prepare(i + 1, item.formats[i].data(), item.formats[i].size()))) {
            free_handles(); return false;
        }
    }
    if(gif&&!gif->empty()&&(!gif_format||!prepare(handles.size()-1,gif->data(),gif->size()))){free_handles();return false;}
    if (!OpenClipboard(panel)) { free_handles(); return false; }
    bool ok = EmptyClipboard() != FALSE;
    if (ok) {
        for (size_t i = 0; i < handles.size(); ++i) {
            if (!handles[i]) continue;
            const UINT format = i==handles.size()-1?gif_format:i?clipboard_formats[i-1]:CF_UNICODETEXT;
            if (SetClipboardData(format, handles[i])) handles[i] = nullptr;
            else { ok = false; break; }
        }
    }
    CloseClipboard();
    free_handles();
    return ok;
}

bool transfer_item(const Item& item, bool copy_only, bool plain,const std::vector<BYTE>* gif=nullptr) {
    if (GetForegroundWindow() != ui_hwnd()) return false;
    const HWND old_target = target, old_focus = target_focus;
    const DWORD old_thread = target_thread, old_pid = target_pid;
    const bool was_foreground = GetForegroundWindow() == ui_hwnd();
    if (plain && item.text.empty()) { notify(L"No plain text representation."); return false; }
    if (!copy_item(item, plain,gif)) {
        notify(L"Clipboard unavailable. Try again.");
        return false;
    }
    if (copy_only) { hide(); return true; }
    const DWORD sequence = GetClipboardSequenceNumber();
    DWORD pid{};
    if (!was_foreground || GetForegroundWindow() != ui_hwnd() ||
        !old_target || !old_focus || old_target == ui_hwnd() || old_target == panel ||
        !IsWindow(old_target) || !IsWindow(old_focus) ||
        GetWindowThreadProcessId(old_target, &pid) != old_thread || pid != old_pid) {
        hide();
        notify(L"Original paste target unavailable. Item copied.");
        return true;
    }
    // Request activation while our panel still owns the foreground.
    // Cross-thread activation is asynchronous; WM_NULL synchronizes it
    // without a fixed sleep. The timeout only bounds an unresponsive target.
    // https://devblogs.microsoft.com/oldnewthing/20161118-00/?p=94745
    const BOOL activated = SetForegroundWindow(old_target);
    if (ui_visible()) hide();
    DWORD_PTR ignored{};
    if (!activated ||
        !SendMessageTimeoutW(old_target, WM_NULL, 0, 0,
                             SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 150, &ignored)) {
        notify(L"Could not activate original window. Item copied.");
        return true;
    }
    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    if (GetForegroundWindow() != old_target ||
        GetWindowThreadProcessId(old_target, &pid) != old_thread || pid != old_pid ||
        !GetGUIThreadInfo(old_thread, &gui) || gui.hwndFocus != old_focus) {
        notify(L"Original focus not restored. Item copied.");
        return true;
    }
    if (GetClipboardSequenceNumber() != sequence || GetClipboardOwner() != panel) {
        notify(L"Clipboard changed. Automatic paste canceled.");
        return true;
    }
    for (int key : {VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN}) {
        if (GetAsyncKeyState(key) & 0x8000) {
            notify(L"Modifier key still held. Item copied.");
            return true;
        }
    }
    if (GetForegroundWindow() != old_target) {
        notify(L"Destination changed. Automatic paste canceled.");
        return true;
    }
    INPUT input[4]{};
    for (auto& event : input) event.type = INPUT_KEYBOARD;
    input[0].ki.wVk = VK_CONTROL;
    input[1].ki.wVk = 'V';
    input[2].ki.wVk = 'V'; input[2].ki.dwFlags = KEYEVENTF_KEYUP;
    input[3].ki.wVk = VK_CONTROL; input[3].ki.dwFlags = KEYEVENTF_KEYUP;
    if (SendInput(ARRAYSIZE(input), input, sizeof(INPUT)) != ARRAYSIZE(input))
        notify(L"Automatic paste not confirmed. Item remains on clipboard.");
    return true;
}

bool use_selection(bool copy_only, bool plain = false) {
    const auto id=selected_id();
    const auto found=std::find_if(history.begin(),history.end(),[=](const auto& item){return item.id==id;});
    return found!=history.end()&&transfer_item(*found,copy_only,plain);
}
void navigate(int delta) {
    if (visible.empty()) return;
    const auto current = SendMessageW(list, LB_GETCURSEL, 0, 0);
    const int next = std::clamp(static_cast<int>(current) + delta, 0, static_cast<int>(visible.size()) - 1);
    SendMessageW(list, LB_SETCURSEL, next, 0);
}

void layout() {
    if (!search || !list || !status || !clipboard_tab || !pinned_tab) return;
    RECT r{};
    GetClientRect(panel, &r);
    const int dpi = static_cast<int>(window_dpi(panel));
    const auto s = [dpi](int n) { return MulDiv(n, dpi, 96); };
    const int width = std::max(1, static_cast<int>(r.right) - s(24));
    const int footer = std::max(s(85), static_cast<int>(r.bottom) - s(56));
    MoveWindow(clipboard_tab, s(12), s(8), s(115), s(28), TRUE);
    MoveWindow(pinned_tab, s(135), s(8), s(100), s(28), TRUE);
    MoveWindow(search, s(12), s(44), width, s(30), TRUE);
    MoveWindow(list, s(12), s(82), width, std::max(1, footer - s(88)), TRUE);
    MoveWindow(status, s(12), footer, width, s(48), TRUE);
}

void update_panel_font(UINT dpi) {
    if (!list) return;
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    HFONT font{};
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi)) {
        metrics.lfMessageFont.lfHeight = -MulDiv(11, static_cast<int>(dpi), 72);
        font = CreateFontIndirectW(&metrics.lfMessageFont);
    }
    if (font) {
        for (HWND child : {search, list, status, clipboard_tab, pinned_tab})
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (panel_font) DeleteObject(panel_font);
        panel_font = font;
    }
    SendMessageW(list, LB_SETITEMHEIGHT, 0, scale(54, dpi));
    InvalidateRect(list, nullptr, TRUE);
}

void draw_history_row(const DRAWITEMSTRUCT& row) {
    if (row.itemID == static_cast<UINT>(-1)) return;
    const bool selected = (row.itemState & ODS_SELECTED) != 0;
    const int bg = selected ? COLOR_HIGHLIGHT : COLOR_WINDOW;
    const int fg = selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT;
    FillRect(row.hDC, &row.rcItem, GetSysColorBrush(bg));
    const int saved = SaveDC(row.hDC);
    if (!saved) return;
    if (panel_font) SelectObject(row.hDC, panel_font);
    SetTextColor(row.hDC, GetSysColor(fg));
    SetBkMode(row.hDC, TRANSPARENT);
    RECT text_rect = row.rcItem;
    const UINT dpi = window_dpi(panel);
    InflateRect(&text_rect, -scale(9, dpi), -scale(5, dpi));
    if (settings.thumbnails && row.itemID < visible.size()) {
        const auto& item=history[visible[row.itemID]];
        if (item.image()) {
            const auto found=std::find_if(thumbnails.begin(),thumbnails.end(),[&](const auto& t){return t.id==item.id;});
            const int box=scale(44,dpi);
            if (found==thumbnails.end()) thumbnail_worker.request(item,panel,thumbnail_message);
            else if (!found->pixels.empty()) {
                const int w=std::max(1,MulDiv(box,static_cast<int>(found->width),static_cast<int>(std::max(found->width,found->height))));
                const int h=std::max(1,MulDiv(box,static_cast<int>(found->height),static_cast<int>(std::max(found->width,found->height))));
                BITMAPINFO info{};
                info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth=static_cast<LONG>(found->width);
                info.bmiHeader.biHeight=-static_cast<LONG>(found->height);
                info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32; info.bmiHeader.biCompression=BI_RGB;
                StretchDIBits(row.hDC,text_rect.left+(box-w)/2,text_rect.top+(box-h)/2,w,h,
                    0,0,static_cast<int>(found->width),static_cast<int>(found->height),
                    found->pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
            }
            text_rect.left += box+scale(8,dpi);
        }
    }
    const auto length = SendMessageW(list, LB_GETTEXTLEN, row.itemID, 0);
    if (length > 0 && length <= 512) {
        std::wstring label(static_cast<size_t>(length) + 1, L'\0');
        const auto copied = SendMessageW(list, LB_GETTEXT, row.itemID, reinterpret_cast<LPARAM>(label.data()));
        if (copied > 0) DrawTextW(row.hDC, label.data(), static_cast<int>(copied), &text_rect,
            DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX | DT_EDITCONTROL);
    }
    RestoreDC(row.hDC, saved);
    if (row.itemState & ODS_FOCUS) DrawFocusRect(row.hDC, &row.rcItem);
}

INT_PTR CALLBACK settings_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM) {
    if (msg==WM_INITDIALOG) {
        SetDlgItemInt(hwnd,IDC_COUNT,settings.count,FALSE);
        SetDlgItemInt(hwnd,IDC_STORAGE,settings.megabytes,FALSE);
        CheckDlgButton(hwnd,IDC_THUMBNAILS,settings.thumbnails?BST_CHECKED:BST_UNCHECKED);
        SendDlgItemMessageW(hwnd,IDC_EXCLUSIONS,EM_SETLIMITTEXT,4096,0);
        SetDlgItemTextW(hwnd,IDC_EXCLUSIONS,settings.exclusions.c_str());
        return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL) { EndDialog(hwnd,IDCANCEL); return TRUE; }
    if (msg==WM_COMMAND && LOWORD(wp)==IDOK) {
        BOOL count_ok{},storage_ok{};
        repaste::Settings next;
        next.count=GetDlgItemInt(hwnd,IDC_COUNT,&count_ok,FALSE);
        next.megabytes=GetDlgItemInt(hwnd,IDC_STORAGE,&storage_ok,FALSE);
        next.thumbnails=IsDlgButtonChecked(hwnd,IDC_THUMBNAILS)==BST_CHECKED;
        wchar_t names[4097]{};
        GetDlgItemTextW(hwnd,IDC_EXCLUSIONS,names,4097);
        next.exclusions=names;
        if (!count_ok || !storage_ok || !repaste::valid_settings(next)) {
            MessageBoxW(hwnd,L"Enter item and storage limits within the displayed ranges.",L"RePaste",MB_OK|MB_ICONWARNING);
            return TRUE;
        }
        if (!repaste::save_settings(next)) {
            MessageBoxW(hwnd,L"Could not save encrypted preferences.",L"RePaste",MB_OK|MB_ICONWARNING);
            return TRUE;
        }
        settings=std::move(next);
        excluded_apps=repaste::exclusion_names(settings.exclusions);
        settings_unreadable=false;
        update_tray_appearance();
        enforce_limits();
        save_history();
        EndDialog(hwnd,IDOK);
        return TRUE;
    }
    return FALSE;
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (taskbar_created && msg == taskbar_created) { if(!shutting_down)add_tray(); return 0; }
    if(shutting_down&&(msg==tray_message||msg==winv_message||msg==WM_HOTKEY||msg==WM_CLIPBOARDUPDATE))return 0;
    switch (msg) {
    case WM_CREATE: {
        panel = hwnd;
        if (frontend_view) return 0;
        clipboard_tab = CreateWindowW(L"BUTTON", L"Clipboard", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(clipboard_id)), nullptr, nullptr);
        pinned_tab = CreateWindowW(L"BUTTON", L"Pinned", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(pinned_id)), nullptr, nullptr);
        search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(search_id)), nullptr, nullptr);
        list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(list_id)), nullptr, nullptr);
        status = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
        if (!search || !list || !status || !clipboard_tab || !pinned_tab) return -1;
        for (HWND child : {search, list, status, clipboard_tab, pinned_tab})
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        update_panel_font(window_dpi(hwnd));
        SendMessageW(search, EM_SETLIMITTEXT, 256, 0);
        SendMessageW(search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search clipboard..."));
        refresh();
        update_status();
        return 0;
    }
    case WM_SIZE: layout(); return 0;
    case WM_MEASUREITEM: {
        auto* item = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        if (item->CtlID == list_id) { item->itemHeight = scale(54, window_dpi(hwnd)); return TRUE; }
        break;
    }
    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (item->CtlID == list_id) { draw_history_row(*item); return TRUE; }
        break;
    }
    case WM_DPICHANGED: {
        update_panel_font(HIWORD(wp));
        if (!placing_panel) {
            RECT r = *reinterpret_cast<const RECT*>(lp);
            MONITORINFO monitor{};
            monitor.cbSize = sizeof(monitor);
            if (GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &monitor))
                fit_to_work_area(r, monitor.rcWork);
            SetWindowPos(hwnd, nullptr, r.left, r.top, r.right-r.left, r.bottom-r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        layout(); return 0;
    }
    case WM_EXITSIZEMOVE: {
        RECT r{};
        if (GetWindowRect(hwnd, &r)) {
            const int dpi = static_cast<int>(window_dpi(hwnd));
            preferred_width = MulDiv(r.right - r.left, 96, dpi);
            preferred_height = MulDiv(r.bottom - r.top, 96, dpi);
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        const UINT dpi = window_dpi(hwnd);
        LONG min_width = scale(340, dpi), min_height = scale(280, dpi);
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
            min_width = std::min(min_width, monitor.rcWork.right - monitor.rcWork.left);
            min_height = std::min(min_height, monitor.rcWork.bottom - monitor.rcWork.top);
        }
        info->ptMinTrackSize = {min_width, min_height};
        return 0;
    }
    case WM_HOTKEY:
        if(wp==hotkey_id)show();
        else if(wp==winv_id&&winv_enabled)show(0);
        else if((wp==emoji_period_id||wp==emoji_semicolon_id)&&shortcuts.emoji)show(4);
        else if(wp==prompts_hotkey_id&&shortcuts.prompts)show(2);
        else if(wp==secrets_hotkey_id&&shortcuts.secrets)show(8);
        return 0;
    case winv_message: if(wp==0&&shortcuts.winv)show(0);else if(wp==4&&shortcuts.emoji)show(4);return 0;
    case thumbnail_message: {
        auto image=thumbnail_worker.take();
        if (image && std::any_of(history.begin(),history.end(),[&](const auto& item){return item.id==image->id;})) {
            if (thumbnails.size()>=48) {
                auto& first=thumbnails.front();
                if (!first.pixels.empty()) SecureZeroMemory(first.pixels.data(),first.pixels.size());
                thumbnails.erase(thumbnails.begin());
            }
            thumbnails.push_back(std::move(*image));
        }
        if (frontend_view && ui_visible()) frontend_view->thumbnail_ready();
        else if (IsWindowVisible(hwnd)) InvalidateRect(list,nullptr,FALSE);
        return 0;
    }
    case storage_message:
        if (!wp && !save_error) notify(L"History could not be saved. Previous encrypted file preserved.");
        save_error = !wp;
        update_status();
        return 0;
    case WM_CLIPBOARDUPDATE: capture_clipboard(); return 0;
    case WM_TIMER: if(wp==secret_timer){clear_private_clipboard();return 0;} break;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK) { session_locked = true; if(frontend_view)frontend_view->secure_lock(); clear_private_clipboard(); hide(); }
        if (wp == WTS_SESSION_UNLOCK) { last_sequence = GetClipboardSequenceNumber(); session_locked = false; }
        return 0;
    case WM_POWERBROADCAST: if (wp == PBT_APMSUSPEND) { if(frontend_view)frontend_view->secure_lock(); clear_private_clipboard(); hide(); } return TRUE;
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
                AppendMenuW(menu,MF_STRING|MF_GRAYED,0,monitoring_label());
                AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
                AppendMenuW(menu, MF_STRING, open_id, L"Open RePaste");
                if(frontend_view)AppendMenuW(menu,MF_STRING,manage_prompts_id,L"Manage AI Prompts");
                AppendMenuW(menu, MF_STRING, settings_id, frontend_view?L"Settings...":L"Clipboard settings...");
                if(!frontend_view)AppendMenuW(menu, MF_STRING | (winv_enabled ? MF_CHECKED : MF_UNCHECKED), replace_id, L"Replace Win+V (this session)");
                AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
                AppendMenuW(menu, MF_STRING | (listening&&!settings_unreadable?MF_ENABLED:MF_GRAYED), pause_id, paused ? L"Resume monitoring" : L"Pause monitoring");
                AppendMenuW(menu, MF_STRING, clear_id, L"Clear unpinned history");
                AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
                AppendMenuW(menu, MF_STRING, exit_id, L"Exit");
                SetForegroundWindow(hwnd);
                const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, p.x, p.y, 0, hwnd, nullptr);
                DestroyMenu(menu);
                PostMessageW(hwnd, WM_NULL, 0, 0);
                if (cmd == open_id) show();
                if (cmd == pause_id&&listening&&!settings_unreadable) {
                    last_sequence = GetClipboardSequenceNumber();
                    paused = !paused;
                    update_tray_appearance();
                    update_status();
                }
                if (cmd == clear_id&&MessageBoxW(hwnd,L"Clear all unpinned clipboard history? Pinned items will be kept.",L"RePaste",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES)
                    clear_history(false);
                if(cmd==manage_prompts_id&&frontend_view)frontend_view->open_prompts();
                if (cmd == settings_id) {
                    hide();
                    if(frontend_view)frontend_view->open_settings();
                    else {settings_open = true;
                    DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_CLIPBOARD_SETTINGS),nullptr,settings_proc,0);
                    settings_open = false;}
                }
                if (cmd == replace_id) toggle_winv();
                if (cmd == exit_id) DestroyWindow(hwnd);
            }
        }
        return 0;
    case WM_CLOSE: hide(); return 0;
    case WM_ENDSESSION: if (wp) DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        shutting_down = true;
        if(frontend_view)frontend_view->secure_lock();
        clear_private_clipboard();
        if (frontend_view) hide();
        if (panel_font) { DeleteObject(panel_font); panel_font = nullptr; }
        disable_winv();
        thumbnail_worker.stop();
        store.stop();
        clear_history(true);
        if (hotkey_registered) UnregisterHotKey(hwnd, hotkey_id);
        if (listening) RemoveClipboardFormatListener(hwnd);
        if (session_registered) WTSUnRegisterSessionNotification(hwnd);
        if (registered) Shell_NotifyIconW(NIM_DELETE, &tray);
        if(tray_active_icon){DestroyIcon(tray_active_icon);tray_active_icon=nullptr;}
        if(tray_paused_icon){DestroyIcon(tray_paused_icon);tray_paused_icon=nullptr;}
        if (instance_mutex) { CloseHandle(instance_mutex); instance_mutex = nullptr; }
        if (frontend_view) frontend_view->exit_app(); else PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}

static int start_core(HINSTANCE instance, repaste::frontend::PanelView* view) {
    instance_mutex = CreateMutexW(nullptr, FALSE, L"Local\\RePastePhase0Prototype");
    if (!instance_mutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(instance_mutex); instance_mutex = nullptr; return 2; }
    // Resolve only an interrupted restore, before opening the existing stores.
    try {
        std::filesystem::path folder;
        if (!repaste::backup::restore::local_folder(folder)||!repaste::backup::restore::recover(folder)) {
            MessageBoxW(nullptr,L"An interrupted restore could not be resolved. Check access to RePaste data and start again.",L"RePaste",MB_OK|MB_ICONERROR);
            CloseHandle(instance_mutex);instance_mutex=nullptr;return 1;
        }
    } catch(...) {
        CloseHandle(instance_mutex);instance_mutex=nullptr;return 1;
    }
    frontend_view = view;
    if(view){preferred_width=380;preferred_height=440;}
    if (!view) SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"RePastePhase0";
    if (!RegisterClassW(&wc)) { CloseHandle(instance_mutex); instance_mutex = nullptr; return 1; }
    settings_unreadable = !repaste::load_settings(settings);
    excluded_apps = repaste::exclusion_names(settings.exclusions);
    persistent = store.open(history);
    for (const auto& item : history) history_bytes += item.bytes();
    FILETIME now{}; GetSystemTimeAsFileTime(&now);
    next_id=(uint64_t(now.dwHighDateTime)<<32)|now.dwLowDateTime;
    for(const auto& item:history) if(item.id<UINT64_MAX)next_id=std::max(next_id,item.id+1);
    if (!settings_unreadable) enforce_limits();
    panel = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"RePaste - Clipboard preview",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
        0, 0, default_width, default_height, nullptr, nullptr, instance, nullptr);
    if (!panel) { CloseHandle(instance_mutex); instance_mutex = nullptr; return 1; }
    if (persistent) persistent = store.start(panel, storage_message);
    hotkey_registered = RegisterHotKey(panel, hotkey_id, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'V') != FALSE;
    exclude_format = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    history_format = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    cloud_format = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
    private_format = RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
    file_group_a = RegisterClipboardFormatW(L"FileGroupDescriptor");
    file_group_w = RegisterClipboardFormatW(L"FileGroupDescriptorW");
    clipboard_formats = {RegisterClipboardFormatW(L"HTML Format"), RegisterClipboardFormatW(L"Rich Text Format"),
                         RegisterClipboardFormatW(L"PNG"), CF_DIBV5, CF_DIB};
    last_sequence = GetClipboardSequenceNumber();
    listening = exclude_format && history_format && cloud_format && private_format &&
        file_group_a && file_group_w && AddClipboardFormatListener(panel);
    paused = !listening;
    add_tray();
    if (!persistent) notify(L"Encrypted storage unavailable. Existing file preserved; session-only history.");
    if (settings_unreadable) notify(L"Preferences unavailable. Monitoring disabled until settings are saved.");
    session_registered = WTSRegisterSessionNotification(panel, NOTIFY_FOR_THIS_SESSION) != FALSE;
    if (!registered || !hotkey_registered || !listening || !session_registered) {
        MessageBoxW(panel, L"Some prototype integrations are unavailable. Use the tray or close the sample window.", L"RePaste", MB_OK | MB_ICONWARNING);
        show();
    }
    return 0;
}

namespace repaste::frontend {
bool start(PanelView& view) { return start_core(GetModuleHandleW(nullptr), &view) == 0; }
void dismiss() { if (!shutting_down) ::hide(); }
void refresh_view(uint64_t preferred) { if (!shutting_down) ::refresh(preferred); }
void section(bool pinned) { if (!shutting_down) ::set_view(pinned); }
Settings clipboard_settings(){return settings;}
bool apply_clipboard_settings(const Settings& next){
    if(shutting_down||!repaste::save_settings(next))return false;
    settings=next;excluded_apps=repaste::exclusion_names(settings.exclusions);settings_unreadable=false;
    update_tray_appearance();
    enforce_limits();save_history();if(ui_visible())::refresh();return true;
}
bool replace_winv(bool enabled){
    auto next=shortcuts;next.winv=enabled;return !shutting_down&&configure_shortcuts(next);
}
bool apply_shortcuts(const Shortcuts& next){return !shutting_down&&configure_shortcuts(next);}
static constexpr wchar_t run_key[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static constexpr wchar_t run_value[]=L"RePaste";
static std::wstring startup_command(){
    std::wstring path(32768,L'\0');const DWORD n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!n||n>=path.size())return {};
    path.resize(n);return L"\""+path+L"\"";
}
bool startup_enabled(){
    wchar_t value[32770]{};DWORD bytes=sizeof(value);
    if(RegGetValueW(HKEY_CURRENT_USER,run_key,run_value,RRF_RT_REG_SZ,nullptr,value,&bytes)!=ERROR_SUCCESS)return false;
    return startup_command()==value;
}
bool set_startup(bool enabled){
    HKEY key{};if(RegCreateKeyExW(HKEY_CURRENT_USER,run_key,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)!=ERROR_SUCCESS)return false;
    LSTATUS status{};
    if(enabled){
        const auto command=startup_command();
        status=command.empty()?ERROR_INVALID_DATA:RegSetValueExW(key,run_value,0,REG_SZ,reinterpret_cast<const BYTE*>(command.c_str()),static_cast<DWORD>((command.size()+1)*sizeof(wchar_t)));
    }else status=RegDeleteValueW(key,run_value);
    RegCloseKey(key);return status==ERROR_SUCCESS||(!enabled&&status==ERROR_FILE_NOT_FOUND);
}

bool restore_and_exit(const backup::Archive& archive,const backup::Prepared& prepared,std::vector<BYTE> vault_file){
    if(shutting_down)return false;
    const bool clipboard=archive.has(backup::history)||archive.has(backup::pinned);
    const bool preferences=archive.has(backup::settings);
    if((clipboard||preferences)&&!persistent&&!(archive.has(backup::history)&&archive.has(backup::pinned)))return false;
    if(clipboard&&!preferences&&settings_unreadable)return false;
    auto replacement=backup::prepare_history_replacement(archive,prepared,history);
    if(clipboard&&!replacement)return false;
    if(archive.has(backup::secrets)&&vault_file.empty())return false;
    // Never let the next startup silently evict unselected or restored records.
    if(clipboard||preferences){
        const auto& records=clipboard?replacement->items:history;
        const auto& limits=preferences?prepared.preferences.clipboard:settings;
        size_t count=0,bytes=0;
        for(const auto& item:records)if(!item.pinned){++count;bytes+=item.bytes();}
        if(count>limits.count||bytes>size_t(limits.megabytes)*1024*1024)return false;
    }
    // The confirmed operation closes RePaste. Stop the existing writer before
    // publishing; no live data is mutated while any store is still in use.
    shutting_down=true;
    if(frontend_view)frontend_view->secure_lock();
    ::hide();
    if(listening){RemoveClipboardFormatListener(panel);listening=false;}
    if(hotkey_registered){UnregisterHotKey(panel,hotkey_id);hotkey_registered=false;}
    disable_winv();
    if(registered){Shell_NotifyIconW(NIM_DELETE,&tray);registered=false;}
    store.stop();
    auto result=backup::restore::Result::unchanged;
    try {
        std::filesystem::path folder;
        auto staged=backup::stage_content_files(archive,prepared,replacement.get());
        if(staged&&backup::restore::local_folder(folder)){
            staged->vault_file.swap(vault_file);
            backup::restore::Values values;
            if(backup::restore::prepare_values(*staged,preferences?&prepared.preferences:nullptr,startup_command(),values))
                result=backup::restore::commit(folder,values);
        }
    } catch(...) {
        // A real interruption during publication leaves the encrypted undo file.
        // Startup will resolve it before any store is opened.
        result=backup::restore::Result::recovery_required;
    }
    const auto message=result==backup::restore::Result::success?
        L"Restore complete. Open RePaste again to use the restored data.":
        result==backup::restore::Result::unchanged?
        L"Restore could not be completed. Your previous data was kept. Open RePaste again.":
        L"Restore was interrupted. Open RePaste again to resolve it before using your data.";
    MessageBoxW(nullptr,message,L"RePaste",MB_OK|MB_TASKMODAL|(result==backup::restore::Result::success?MB_ICONINFORMATION:MB_ICONERROR));
    DestroyWindow(panel);return true;
}
bool paste(bool copy_only, bool plain) { return !shutting_down&&::use_selection(copy_only,plain); }
// Emoji is typed as Unicode, not pasted from a replacement clipboard.
bool insert_unicode(const std::wstring& text){
    if(shutting_down||session_locked||text.empty()||text.size()>64)return false;
    const auto fail=[](const wchar_t* message){notify(message);return false;};
    if(GetForegroundWindow()!=ui_hwnd())return fail(L"Emoji not inserted: RePaste is not the active window.");
    const HWND destination=target,focus=target_focus;
    const DWORD thread=target_thread,process=target_pid;
    DWORD pid{};
    if(!destination||!focus||!IsWindow(destination)||!IsWindow(focus)||process==GetCurrentProcessId()||
        GetWindowThreadProcessId(destination,&pid)!=thread||pid!=process||GetWindowThreadProcessId(focus,nullptr)!=thread)return fail(L"Emoji not inserted: original input target unavailable.");
    for(int key:{VK_CONTROL,VK_SHIFT,VK_MENU,VK_LWIN,VK_RWIN})if(GetAsyncKeyState(key)&0x8000)return fail(L"Emoji not inserted: a modifier key is still pressed.");
    const BOOL activated=SetForegroundWindow(destination);
    if(ui_visible())hide();
    DWORD_PTR ignored{};
    if(!activated||!SendMessageTimeoutW(destination,WM_NULL,0,0,SMTO_ABORTIFHUNG|SMTO_BLOCK|SMTO_ERRORONEXIT,150,&ignored))return fail(L"Emoji not inserted: could not activate original window.");
    GUITHREADINFO gui{};gui.cbSize=sizeof(gui);
    if(GetForegroundWindow()!=destination||GetWindowThreadProcessId(destination,&pid)!=thread||pid!=process||
        !GetGUIThreadInfo(thread,&gui)||gui.hwndFocus!=focus)return fail(L"Emoji not inserted: original input focus was not restored.");
    for(int key:{VK_CONTROL,VK_SHIFT,VK_MENU,VK_LWIN,VK_RWIN})if(GetAsyncKeyState(key)&0x8000)return fail(L"Emoji not inserted: a modifier key is still pressed.");
    std::vector<INPUT> input(text.size()*2);
    for(size_t i=0;i<text.size();++i){
        auto& press=input[i*2];press.type=INPUT_KEYBOARD;press.ki.wScan=static_cast<WORD>(text[i]);press.ki.dwFlags=KEYEVENTF_UNICODE;
        auto& release=input[i*2+1];release=press;release.ki.dwFlags|=KEYEVENTF_KEYUP;
    }
    if(GetForegroundWindow()!=destination)return fail(L"Emoji not inserted: destination changed.");
    const UINT count=static_cast<UINT>(input.size());
    if(SendInput(count,input.data(),sizeof(INPUT))!=count)return fail(L"Emoji input was not accepted by Windows.");
    return true;
}
bool paste_text(const std::wstring& text,bool copy_only) {
    if(shutting_down||text.empty()||text.size()>max_item_bytes/sizeof(wchar_t))return false;
    Item item;item.text=text;const bool ok=::transfer_item(item,copy_only,true);item.wipe();return ok;
}
bool paste_media(const std::vector<BYTE>& png,const std::vector<BYTE>& gif,bool copy_only){
    if(shutting_down||png.empty()||png.size()>max_format_bytes||gif.size()>max_format_bytes)return false;
    Item item;item.formats[repaste::png]=png;
    const bool ok=::transfer_item(item,copy_only,false,&gif);item.wipe();return ok;
}
bool copy_secret(HWND source,const std::wstring& value,UINT seconds){return ::private_copy(source,value,seconds);}
PasteTarget secret_target(){
    if(GetForegroundWindow()!=ui_hwnd()||target_pid==GetCurrentProcessId())return {};
    return {target,target_focus,target_thread,target_pid};
}
void clear_secret_clipboard(){::clear_private_clipboard();}
SecretTransfer paste_secret(HWND source,const PasteTarget& d,const std::wstring& value,UINT seconds){
    DWORD pid{};
    // Never transfer on stale, absent or own-process destinations.
    if(!d.window||!d.focus||!IsWindow(d.window)||!IsWindow(d.focus)||
        d.pid==GetCurrentProcessId()||GetWindowThreadProcessId(d.window,&pid)!=d.thread||pid!=d.pid||
        GetWindowThreadProcessId(d.focus,nullptr)!=d.thread||GetForegroundWindow()!=source)return SecretTransfer::failed;
    if(!::private_copy(source,value,seconds))return SecretTransfer::failed;
    const DWORD sequence=secret_sequence;
    if(!SetForegroundWindow(d.window))return SecretTransfer::copied;
    DWORD_PTR ignored{};
    if(!SendMessageTimeoutW(d.window,WM_NULL,0,0,SMTO_ABORTIFHUNG|SMTO_BLOCK|SMTO_ERRORONEXIT,150,&ignored))
        return SecretTransfer::copied;
    GUITHREADINFO gui{};gui.cbSize=sizeof(gui);
    if(GetForegroundWindow()!=d.window||GetWindowThreadProcessId(d.window,&pid)!=d.thread||pid!=d.pid||
        !GetGUIThreadInfo(d.thread,&gui)||gui.hwndFocus!=d.focus||!sequence||
        GetClipboardSequenceNumber()!=sequence||GetClipboardOwner()!=panel)return SecretTransfer::copied;
    for(int key:{VK_CONTROL,VK_SHIFT,VK_MENU,VK_LWIN,VK_RWIN})if(GetAsyncKeyState(key)&0x8000)return SecretTransfer::copied;
    if(GetForegroundWindow()!=d.window||GetClipboardSequenceNumber()!=sequence)return SecretTransfer::copied;
    INPUT input[4]{};for(auto& event:input)event.type=INPUT_KEYBOARD;
    input[0].ki.wVk=VK_CONTROL;input[1].ki.wVk='V';input[2].ki.wVk='V';input[2].ki.dwFlags=KEYEVENTF_KEYUP;
    input[3].ki.wVk=VK_CONTROL;input[3].ki.dwFlags=KEYEVENTF_KEYUP;
    return SendInput(ARRAYSIZE(input),input,sizeof(INPUT))==ARRAYSIZE(input)?SecretTransfer::pasted:SecretTransfer::copied;
}
const std::vector<Item>& clipboard_items(){return history;}
std::wstring selected_clipboard_text(uint64_t id) {
    const auto found=std::find_if(history.begin(),history.end(),[=](const auto& item){return item.id==id;});
    return found==history.end()?std::wstring{}:found->text;
}
void pin() { if (!shutting_down) ::pin_selection(); }
void remove() { if (!shutting_down) ::delete_selection(); }
void remember_size() {
    RECT r{}; if (!placing_panel && GetWindowRect(ui_hwnd(),&r)) {
        const int dpi=static_cast<int>(window_dpi(ui_hwnd()));
        preferred_width=MulDiv(r.right-r.left,96,dpi); preferred_height=MulDiv(r.bottom-r.top,96,dpi);
    }
}
const Thumbnail* thumbnail(uint64_t id) {
    if (!settings.thumbnails || shutting_down) return nullptr;
    const auto found=std::find_if(thumbnails.begin(),thumbnails.end(),[=](const auto& t){return t.id==id;});
    if (found!=thumbnails.end()) return &*found;
    const auto item=std::find_if(history.begin(),history.end(),[=](const auto& i){return i.id==id;});
    if (item!=history.end() && item->image()) thumbnail_worker.request(*item,panel,thumbnail_message);
    return nullptr;
}
}

#ifndef REPASTE_WINUI
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    const int started = start_core(instance, nullptr);
    if (started) return started == 2 ? 0 : started;
    MSG msg{};
    int result{};
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (msg.message == WM_IME_STARTCOMPOSITION) { ime_active = true; pending_plain_id = 0; }
        // Only Shift+Enter waits for Shift release; normal Enter remains immediate.
        if (msg.message == WM_KEYUP && msg.wParam == VK_SHIFT && pending_plain_id &&
            !(GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
            const auto id = pending_plain_id;
            pending_plain_id = 0;
            if (GetForegroundWindow() == ui_hwnd() && selected_id() == id && !ime_active)
                use_selection(false, true);
            continue;
        }
        if (msg.message == WM_IME_ENDCOMPOSITION) ime_active = false;
        if (msg.message == WM_KEYDOWN && ui_visible() &&
            (msg.hwnd == search || msg.hwnd == list || msg.hwnd == panel) && !ime_active) {
            if (msg.wParam != VK_RETURN && msg.wParam != VK_SHIFT) pending_plain_id = 0;
            if (msg.wParam == VK_ESCAPE) { if (!query().empty()) SetWindowTextW(search, L""); else hide(); continue; }
            if (msg.wParam == VK_RETURN) {
                if (down(VK_SHIFT) && !down(VK_CONTROL)) pending_plain_id = selected_id();
                else { pending_plain_id = 0; use_selection(down(VK_CONTROL)); }
                continue;
            }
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
    if (instance_mutex) CloseHandle(instance_mutex);
    return result < 0 ? 1 : static_cast<int>(msg.wParam);
}
#endif
