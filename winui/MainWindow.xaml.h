#pragma once
#include "pch.h"
#include "MainWindow.g.h"
#include "../src/history_store.hpp"
#include <vector>
namespace winrt::RePastePreview::implementation {
struct MainWindow : MainWindowT<MainWindow> {
    MainWindow();
private:
    HWND hwnd_{};
    std::vector<repaste::Item> items_;
    std::vector<size_t> visible_;
    bool pinned_{}, loading_{};
    void refresh();
    void copy();
    void pin();
};
}
namespace winrt::RePastePreview::factory_implementation {
struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};
}
