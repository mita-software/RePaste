#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#include <microsoft.ui.xaml.window.h>
#include <algorithm>
#include <cstring>
#include "../src/search.hpp"
namespace winrt::RePastePreview::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
MainWindow::MainWindow() {
    InitializeComponent();
    Title(L"RePaste — WinUI evaluation");
    static_cast<Window>(*this).as<IWindowNative>()->get_WindowHandle(&hwnd_);
    const UINT dpi=GetDpiForWindow(hwnd_);
    SetWindowPos(hwnd_,nullptr,0,0,MulDiv(600,dpi,96),MulDiv(460,dpi,96),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    // Load the existing DPAPI history without writing or migrating it.
    // This separate evaluation executable never starts a second clipboard monitor.
    repaste::HistoryStore store;
    if (!store.open(items_) || items_.empty()) {
        items_.push_back({1,L"RePaste — Fluent controls and keyboard navigation",false,{}});
        items_.push_back({2,L"\u0633\u0644\u0627\u0645\u060c \u0627\u06cc\u0646 \u06cc\u06a9 \u0645\u062a\u0646 \u0641\u0627\u0631\u0633\u06cc \u0628\u0627 English 123 \u0627\u0633\u062a.",true,{}});
        items_.push_back({3,L"Long clipboard preview: select, search and switch between light and dark themes.",false,{}});
    }
    Search().TextChanged([this](auto const&,auto const&){refresh();});
    ClipboardTab().Checked([this](auto const&,auto const&){pinned_=false;refresh();});
    PinnedTab().Checked([this](auto const&,auto const&){pinned_=true;refresh();});
    Theme().SelectionChanged([this](auto const&,auto const&){
        const auto i=Theme().SelectedIndex();
        Root().RequestedTheme(i==1?ElementTheme::Light:i==2?ElementTheme::Dark:ElementTheme::Default);
    });
    PinButton().Click([this](auto const&,auto const&){pin();});
    CopyButton().Click([this](auto const&,auto const&){copy();});
    Root().KeyDown([this](auto const&,Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e){
        using Windows::System::VirtualKey;
        if(e.Key()==VirtualKey::Escape) { Search().Text(L""); e.Handled(true); }
        if(e.Key()==VirtualKey::Enter && Items().SelectedIndex()>=0) { copy();e.Handled(true); }
    });
    refresh();
    Activated([this](auto const&,auto const& e){
        if(e.WindowActivationState()!=WindowActivationState::Deactivated) Search().Focus(FocusState::Programmatic);
    });
}
void MainWindow::refresh() {
    if(loading_) return;
    loading_=true;
    auto list=Items().Items(); list.Clear(); visible_.clear();
    const std::wstring q=Search().Text().c_str();
    for(size_t i=0;i<items_.size();++i) {
        const auto& item=items_[i];
        if(pinned_&&!item.pinned) continue;
        std::wstring text=item.image()?L"[Image] ":item.rich()?L"[Formatted] ":L"";
        text+=item.text.substr(0,240);
        if(item.text.empty()) text+=std::to_wstring(item.bytes()/1024)+L" KiB";
        if(!repaste::matches(text,q)&&!repaste::matches(item.text,q))continue;
        if(item.pinned)text=L"[Pinned] "+text;
        visible_.push_back(i);list.Append(box_value(hstring(text)));
    }
    if(!visible_.empty())Items().SelectedIndex(0);
    Status().Text(hstring(std::to_wstring(visible_.size())+L" items • evaluation only"));
    loading_=false;
}
void MainWindow::pin(){
    const int i=Items().SelectedIndex();if(i<0||size_t(i)>=visible_.size())return;
    auto& item=items_[visible_[size_t(i)]];item.pinned=!item.pinned;refresh();
}
void MainWindow::copy(){
    const int i=Items().SelectedIndex();if(i<0||size_t(i)>=visible_.size())return;
    const auto& text=items_[visible_[size_t(i)]].text;if(text.empty())return;
    const size_t bytes=(text.size()+1)*sizeof(wchar_t);
    HGLOBAL mem=GlobalAlloc(GMEM_MOVEABLE,bytes);if(!mem)return;
    void* data=GlobalLock(mem);if(!data){GlobalFree(mem);return;}
    std::memcpy(data,text.c_str(),bytes);GlobalUnlock(mem);
    if(!OpenClipboard(hwnd_)){GlobalFree(mem);return;}
    const bool ok=EmptyClipboard()&&SetClipboardData(CF_UNICODETEXT,mem);
    CloseClipboard();if(!ok)GlobalFree(mem);
    Status().Text(ok?L"Text copied":L"Clipboard unavailable");
}
}
