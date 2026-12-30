#pragma once
#include <windows.h>
#include <cstdint>
#include <vector>
#include <string>
#include "history_store.hpp"
#include "thumbnail.hpp"
#include "settings.hpp"

namespace repaste::backup { struct Archive; struct Prepared; }
namespace repaste::frontend {
// All frontend operations run on the existing UI/message-pump thread.
struct PanelView {
    virtual HWND window_handle() const = 0;
    virtual uint64_t selection() = 0;
    virtual void render(const std::vector<Item>& history, bool pinned, uint64_t preferred) = 0;
    virtual void status_text(const std::wstring& text) = 0;
    virtual void clear_query() = 0;
    virtual void activate_panel() = 0;
    virtual void hide_panel() = 0;
    virtual void thumbnail_ready() = 0;
    virtual void exit_app() = 0;
    virtual void secure_lock() = 0;
    virtual void open_settings() = 0;
    virtual void open_prompts() = 0;
    virtual bool prepare_open(int requested_section) = 0;
    virtual void open_secret_panel(HWND window,HWND focus,DWORD thread,DWORD pid) = 0;
protected:
    ~PanelView() = default;
};
bool start(PanelView& view);
void dismiss();
void refresh_view(uint64_t preferred = 0);
void section(bool pinned);
Settings clipboard_settings();
bool apply_clipboard_settings(const Settings& next);
bool replace_winv(bool enabled);
struct Shortcuts {bool winv{},emoji{};UINT prompts{},secrets{};};
bool apply_shortcuts(const Shortcuts& next);
bool startup_enabled();
bool set_startup(bool enabled);
// Returns false only if preflight rejects the restore before shutdown.
bool restore_and_exit(const backup::Archive& archive,const backup::Prepared& prepared,std::vector<BYTE> vault_file);
bool paste(bool copy_only = false, bool plain = false);
bool paste_text(const std::wstring& text, bool copy_only);
bool insert_unicode(const std::wstring& text);
bool paste_media(const std::vector<BYTE>& png,const std::vector<BYTE>& gif,bool copy_only);
bool copy_secret(HWND source, const std::wstring& value, UINT seconds);
struct PasteTarget { HWND window{}, focus{}; DWORD thread{}, pid{}; };
PasteTarget secret_target();
enum class SecretTransfer { failed, copied, pasted };
SecretTransfer paste_secret(HWND source,const PasteTarget& destination,const std::wstring& value,UINT seconds);
void clear_secret_clipboard();
const std::vector<Item>& clipboard_items();
std::wstring selected_clipboard_text(uint64_t id);
void pin();
void remove();
void remember_size();
const Thumbnail* thumbnail(uint64_t id);
}
