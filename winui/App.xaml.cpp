#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
namespace winrt::RePastePreview::implementation {
App::App() { InitializeComponent(); }
void App::OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&) {
    auto impl=winrt::make_self<MainWindow>();
    window=impl.as<Microsoft::UI::Xaml::Window>();
    if(!repaste::frontend::start(*impl)) {
        MessageBoxW(nullptr,L"RePaste is already running or could not start. Exit the other version from its tray menu first.",L"RePaste",MB_OK|MB_ICONINFORMATION);
        Exit();
    } else impl->initialize_preferences();
}
}
