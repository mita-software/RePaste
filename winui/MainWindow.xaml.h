#pragma once
#include "pch.h"
#include "MainWindow.g.h"
#include "../src/frontend.hpp"
#include "../src/prompt_store.hpp"
#include "../src/attachment_clipboard.hpp"
#include "../src/recent_store.hpp"
#include "vault_view.hpp"
#include "online_media.hpp"
#include "../src/ui_preferences.hpp"
#include <vector>
namespace winrt::RePastePreview::implementation {
struct MainWindow : MainWindowT<MainWindow>, repaste::frontend::PanelView {
    MainWindow();
    HWND window_handle() const override { return hwnd_; }
    uint64_t selection() override;
    void render(const std::vector<repaste::Item>& history, bool pinned, uint64_t preferred) override;
    void status_text(const std::wstring& text) override;
    void clear_query() override;
    void activate_panel() override;
    void hide_panel() override;
    void thumbnail_ready() override;
    void exit_app() override;
    void secure_lock() override;
    void open_settings() override;
    void open_prompts() override;
    bool prepare_open(int requested_section) override;
    void open_secret_panel(HWND window,HWND focus,DWORD thread,DWORD pid) override;
    void initialize_preferences();
    void card_tapped(Windows::Foundation::IInspectable const& sender,Microsoft::UI::Xaml::Input::TappedRoutedEventArgs const& e);
    void card_more(Windows::Foundation::IInspectable const& sender,Microsoft::UI::Xaml::RoutedEventArgs const& e);
    void card_pin(Windows::Foundation::IInspectable const& sender,Microsoft::UI::Xaml::RoutedEventArgs const& e);
    void card_context(Windows::Foundation::IInspectable const& sender,Microsoft::UI::Xaml::Input::ContextRequestedEventArgs const& e);
private:
    HWND hwnd_{};
    Microsoft::UI::Xaml::Input::Pointer drag_pointer_{nullptr};
    POINT drag_offset_{};
    void finish_drag(bool restore_focus);
    std::vector<uint64_t> visible_;
    std::vector<bool> pins_;
    std::vector<repaste::RecentKind> kinds_;
    repaste::RecentStore recent_;
    VaultView vault_;
    int section_{};
    bool search_all_{};
    void render_all();
    void set_search_all(bool enabled);
    repaste::UiPreferences preferences_;
    bool preference_loading_{},settings_visible_{},preferences_valid_{true};
    Microsoft::UI::Xaml::Controls::Grid manager_root_{nullptr};
    Microsoft::UI::Xaml::Controls::Grid settings_root_{nullptr};
    void apply_preferences();
    void navigate_section(int delta);
    void numbered_section(unsigned index);
    void show_secrets(std::wstring pending={});
    void settings_page();
    bool backup_busy_{};
    winrt::fire_and_forget create_backup(Microsoft::UI::Xaml::Controls::TextBlock status);
    winrt::fire_and_forget restore_backup(Microsoft::UI::Xaml::Controls::TextBlock status);
    std::vector<repaste::online::Gif> gifs_;
    repaste::online::Media media_;
    Microsoft::UI::Xaml::Media::Imaging::BitmapImage media_bitmap_{nullptr};
    uint64_t media_epoch_{},media_id_{};
    bool online_busy_{};
    void clear_media();
    void render_gifs();
    winrt::fire_and_forget search_online();
    winrt::fire_and_forget preview_online();
    void copy_online(bool copy_only);
    repaste::RecentKind selected_kind();
    uint64_t row_id();
    repaste::RecentKind plain_kind_{};
    int character_grid_{};
    bool emoji_loading_{};
    int emoji_category_{};
    void sync_emoji_categories();
    Microsoft::UI::Xaml::Controls::ListViewBase result_list();
    struct EmojiTile {
        uint64_t id{};
        Microsoft::UI::Xaml::Media::Imaging::BitmapImage bitmap{nullptr};
        std::vector<BYTE> png;
    };
    std::vector<EmojiTile> emoji_tiles_;
    bool twemoji_grid() const;
    void set_character_grid(int section);
    void update_character_tile(size_t index,Microsoft::UI::Xaml::FrameworkElement const& root);
    winrt::fire_and_forget load_emoji_tiles();
    void render_extra();
    void sync_tabs();
    void reveal_active_tab();
    bool is_clipboard_selection();
    bool loading_{}, shown_{}, composing_{}, exiting_{}, pinned_{};
    uint64_t plain_id_{}, numbered_id_{};
    repaste::RecentKind numbered_kind_{};
    int numbered_section_{};
    bool numbered_all_{};
    repaste::PromptStore prompt_store_;
    std::vector<repaste::Prompt> prompts_;
    std::vector<repaste::Attachment> draft_attachments_;
    repaste::AttachmentClipboard attachment_clipboard_;
    Microsoft::UI::Xaml::Controls::GridView attachment_list_{nullptr};
    Microsoft::UI::Xaml::Controls::TextBlock attachment_heading_{nullptr};
    std::vector<Microsoft::UI::Xaml::Controls::Image> attachment_tiles_;
    std::vector<Microsoft::UI::Xaml::Controls::FontIcon> attachment_icons_;
    std::vector<bool> attachment_decoded_;
    Microsoft::UI::Xaml::Controls::Image attachment_preview_{nullptr};
    bool manager_visible_{}, import_busy_{}, preview_busy_{};
    uint64_t draft_epoch_{}, preview_epoch_{};
    std::vector<std::wstring> categories_;
    Microsoft::UI::Xaml::Controls::ComboBox category_filter_{nullptr}, category_choice_{nullptr};
    bool prompts_loaded_{}, prompts_ok_{}, prompt_section_{};
    Microsoft::UI::Xaml::Window manager_{nullptr};
    Microsoft::UI::Xaml::Controls::ListView manage_list_{nullptr};
    Microsoft::UI::Xaml::Controls::TextBox manage_search_{nullptr}, title_{nullptr}, body_{nullptr};
    Microsoft::UI::Xaml::Controls::Primitives::ToggleButton favorite_{nullptr};
    Microsoft::UI::Xaml::Controls::Primitives::ToggleButton manage_favorites_{nullptr};
    Microsoft::UI::Xaml::Controls::TextBlock manage_status_{nullptr};
    std::vector<uint64_t> manage_ids_;
    uint64_t editing_{};
    bool manage_loading_{};
    bool ensure_prompts();
    void render_prompts(uint64_t preferred=0);
    void sync_prompt_filters();
    void update_prompt_card(size_t index,Microsoft::UI::Xaml::FrameworkElement const& root);
    void select_section(int section);
    void transfer(bool copy_only=false,bool plain=false);
    void open_manager(std::wstring prefill={});
    void build_manager();
    void refresh_manager(uint64_t preferred=0);
    void edit_prompt(uint64_t id);
    void save_prompt(bool duplicate=false);
    void delete_prompt();
    void refresh_attachments();
    void add_attachments();
    void request_attachment_preview();
    winrt::fire_and_forget preview_selected_attachment();
    winrt::fire_and_forget import_attachments(std::vector<std::wstring> paths,size_t requested);
    winrt::fire_and_forget drop_attachments(Microsoft::UI::Xaml::DragEventArgs args);
    void remove_attachment();
    void copy_attachment();
    std::wstring category_filter() const;
    std::wstring category_choice() const;
    void refresh_categories(const std::wstring& filter,const std::wstring& choice);
    winrt::fire_and_forget category_dialog(int action);
    uint64_t results_epoch_{};
    Microsoft::UI::Xaml::Controls::MenuFlyout card_menu_{nullptr};
    int card_index(Windows::Foundation::IInspectable const& sender);
    void show_card_menu(int index,Microsoft::UI::Xaml::FrameworkElement const& anchor);
    void panel_message(hstring const& message);
    Microsoft::UI::Xaml::Controls::Image preview_target_{nullptr};
    Microsoft::UI::Xaml::Media::ImageSource preview_source_{nullptr};
    void update_card_thumbnail(size_t index,Microsoft::UI::Xaml::Controls::Image const& target);
    void attach_card_preview(Microsoft::UI::Xaml::Controls::Image const& target);
    void set_card_preview(Microsoft::UI::Xaml::Media::ImageSource const& source);
    void selection_changed();
    void key_down(Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e);
    void key_up(Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e);
};
}
namespace winrt::RePastePreview::factory_implementation {
struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};
}
