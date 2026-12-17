#pragma once
#include "pch.h"
#include "MainWindow.g.h"
#include "../src/frontend.hpp"
#include <vector>
namespace winrt::RePastePreview::implementation {
struct MainWindow : MainWindowT<MainWindow>, repaste::frontend::PanelView {
    MainWindow();
    HWND window_handle() const override { return hwnd_; }
    uint64_t selection() const override;
    void render(const std::vector<repaste::Item>& history, bool pinned, uint64_t preferred) override;
    void status_text(const std::wstring& text) override;
    void clear_query() override;
    void activate_panel() override;
    void hide_panel() override;
    void thumbnail_ready() override;
    void exit_app() override;
private:
    HWND hwnd_{};
    std::vector<uint64_t> visible_;
    std::vector<bool> pins_;
    bool loading_{}, shown_{}, composing_{}, exiting_{}, pinned_{};
    uint64_t plain_id_{}, displayed_thumbnail_{};
    void selection_changed();
    void key_down(Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e);
    void key_up(Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e);
};
}
namespace winrt::RePastePreview::factory_implementation {
struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};
}
