#pragma once
#include <windows.h>
#include <thread>
#include <atomic>
#include <array>

namespace repaste {
// Dedicated message pump: clipboard rendering or UI work cannot stall this hook.
// Track only modifier state and the requested shortcut; never store keystrokes.
class WinVHook {
    inline static WinVHook* active_{};
    HWND receiver_{};
    UINT message_{};
    HANDLE ready_{};
    std::thread thread_;
    DWORD thread_id_{};
    HHOOK hook_{};
    bool win_l_{}, win_r_{}, shift_l_{}, shift_r_{}, ctrl_l_{}, ctrl_r_{}, alt_l_{}, alt_r_{};
    std::array<bool,3> swallowed_{};
    std::atomic<unsigned> mask_{1};
    static LRESULT CALLBACK callback(int code, WPARAM wp, LPARAM lp) {
        if (code == HC_ACTION && active_) {
            auto& self = *active_;
            const auto& key = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
            if (!(key.flags & LLKHF_INJECTED)) {
                const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
                const bool up = wp == WM_KEYUP || wp == WM_SYSKEYUP;
                if (down || up) {
                    switch (key.vkCode) {
                    case VK_LWIN: self.win_l_ = down; break;
                    case VK_RWIN: self.win_r_ = down; break;
                    case VK_LSHIFT: self.shift_l_ = down; break;
                    case VK_RSHIFT: self.shift_r_ = down; break;
                    case VK_LCONTROL: self.ctrl_l_ = down; break;
                    case VK_RCONTROL: self.ctrl_r_ = down; break;
                    case VK_LMENU: self.alt_l_ = down; break;
                    case VK_RMENU: self.alt_r_ = down; break;
                    case 'V': case VK_OEM_PERIOD: case VK_OEM_1: {
                        const unsigned index=key.vkCode=='V'?0:key.vkCode==VK_OEM_PERIOD?1:2;
                        if (self.swallowed_[index]) {
                            if (up) self.swallowed_[index] = false;
                            return 1;
                        }
                        if ((self.mask_.load(std::memory_order_relaxed)&(1u<<index)) && down && (self.win_l_ || self.win_r_) &&
                            !(self.shift_l_ || self.shift_r_ || self.ctrl_l_ || self.ctrl_r_ ||
                              self.alt_l_ || self.alt_r_ || (key.flags & LLKHF_ALTDOWN))) {
                            if (PostMessageW(self.receiver_, self.message_, index==0?0:4, 0)) {
                                self.swallowed_[index] = true;
                                // The shell did not see V, so it would interpret Win-up
                                // as a standalone Win press. Mask this combination only.
                                // 0xFF has no key mapping; keep the real Win-up intact.
                                INPUT mask{};
                                mask.type = INPUT_KEYBOARD;
                                mask.ki.wVk = 0xFF;
                                mask.ki.dwFlags = KEYEVENTF_KEYUP;
                                SendInput(1, &mask, sizeof(mask));
                                return 1;
                            }
                        }
                        break;
                    }
                    }
                }
            }
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }
    void run() {
        thread_id_ = GetCurrentThreadId();
        MSG msg{};
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        const auto pressed = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        win_l_ = pressed(VK_LWIN); win_r_ = pressed(VK_RWIN);
        shift_l_ = pressed(VK_LSHIFT); shift_r_ = pressed(VK_RSHIFT);
        ctrl_l_ = pressed(VK_LCONTROL); ctrl_r_ = pressed(VK_RCONTROL);
        alt_l_ = pressed(VK_LMENU); alt_r_ = pressed(VK_RMENU);
        swallowed_.fill(false);
        active_ = this;
        hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, callback, GetModuleHandleW(nullptr), 0);
        SetEvent(ready_);
        if (hook_) {
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg); DispatchMessageW(&msg);
            }
            UnhookWindowsHookEx(hook_);
        }
        active_ = nullptr;
    }
public:
    ~WinVHook() { stop(); }
    bool start(HWND receiver, UINT message,unsigned mask=1) {
        mask_.store(mask,std::memory_order_relaxed);
        if (thread_.joinable()) return true;
        receiver_ = receiver; message_ = message;
        ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ready_) return false;
        try { thread_ = std::thread([this] { run(); }); }
        catch (...) { CloseHandle(ready_); ready_ = nullptr; return false; }
        WaitForSingleObject(ready_, INFINITE);
        CloseHandle(ready_); ready_ = nullptr;
        if (!hook_) { thread_.join(); return false; }
        return true;
    }
    void stop() {
        if (!thread_.joinable()) return;
        PostThreadMessageW(thread_id_, WM_QUIT, 0, 0);
        thread_.join();
        hook_ = nullptr;
    }
};
}
