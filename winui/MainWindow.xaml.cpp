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
namespace core=repaste::frontend;
static bool held(int key) { return (GetKeyState(key)&0x8000)!=0; }

MainWindow::MainWindow() {
    InitializeComponent();
    Title(L"RePaste");
    static_cast<Window>(*this).as<IWindowNative>()->get_WindowHandle(&hwnd_);
    AppWindow().IsShownInSwitchers(false);
    AppWindow().Closing([this](auto const&,auto const& e){
        if (!exiting_) { e.Cancel(true); core::dismiss(); }
    });
    Search().TextChanged([this](auto const&,auto const&){if (!loading_ && shown_) core::refresh_view();});
    Search().TextCompositionStarted([this](auto const&,auto const&){composing_=true; plain_id_=0;});
    Search().TextCompositionEnded([this](auto const&,auto const&){composing_=false;});
    ClipboardTab().Checked([this](auto const&,auto const&){if (!loading_) core::section(false);});
    PinnedTab().Checked([this](auto const&,auto const&){if (!loading_) core::section(true);});
    Theme().SelectionChanged([this](auto const&,auto const&){
        const auto i=Theme().SelectedIndex();
        Root().RequestedTheme(i==1?ElementTheme::Light:i==2?ElementTheme::Dark:ElementTheme::Default);
    });
    PinButton().Click([](auto const&,auto const&){core::pin();});
    DeleteButton().Click([](auto const&,auto const&){core::remove();});
    CopyButton().Click([](auto const&,auto const&){core::paste(true);});
    PasteButton().Click([](auto const&,auto const&){core::paste();});
    Items().SelectionChanged([this](auto const&,auto const&){if(!loading_)selection_changed();});
    Items().DoubleTapped([](auto const&,auto const&){core::paste();});
    Root().PreviewKeyDown([this](auto const&,auto const& e){key_down(e);});
    Root().PreviewKeyUp([this](auto const&,auto const& e){key_up(e);});
    Activated([this](auto const&,auto const& e){
        if (shown_ && e.WindowActivationState()==WindowActivationState::Deactivated) {
            // A XAML flyout can own a separate HWND in this process.
            DWORD pid{}; GetWindowThreadProcessId(GetForegroundWindow(),&pid);
            if (pid!=GetCurrentProcessId()) core::dismiss();
        }
    });
}
uint64_t MainWindow::selection() const {
    const int i=Items().SelectedIndex();
    return i>=0 && size_t(i)<visible_.size()?visible_[size_t(i)]:0;
}
void MainWindow::render(const std::vector<repaste::Item>& history,bool pinned,uint64_t preferred) {
    if (loading_) return;
    loading_=true;
    pinned_=pinned;
    ClipboardTab().IsChecked(box_value(!pinned).as<Windows::Foundation::IReference<bool>>());
    PinnedTab().IsChecked(box_value(pinned).as<Windows::Foundation::IReference<bool>>());
    auto list=Items().Items();list.Clear();visible_.clear();pins_.clear();
    const std::wstring q=Search().Text().c_str();
    int selected=0;
    for(const auto& item:history) {
        if(pinned&&!item.pinned)continue;
        const wchar_t* type=item.image()?L"Image":item.rich()?L"Formatted text":L"Text";
        if(!repaste::matches(item.text,q)&&!repaste::matches(type,q))continue;
        std::wstring label=item.pinned?L"[Pinned] ":L"";
        if(item.image())label+=L"[Image] ";else if(item.rich())label+=L"[Formatted] ";
        label+=item.text.substr(0,240);
        if(item.text.size()>240)label+=L"\u2026";
        if(item.text.empty())label+=std::to_wstring((item.bytes()+1023)/1024)+L" KiB";
        if(item.id==preferred)selected=static_cast<int>(visible_.size());
        visible_.push_back(item.id);pins_.push_back(item.pinned);list.Append(box_value(hstring(label)));
    }
    if(!visible_.empty())Items().SelectedIndex(selected);
    EmptyState().Visibility(visible_.empty()?Visibility::Visible:Visibility::Collapsed);
    loading_=false;selection_changed();
}
void MainWindow::status_text(const std::wstring& text) { Status().Text(hstring(text)); }
void MainWindow::clear_query() {
    loading_=true;Search().Text(L"");loading_=false;
}
void MainWindow::activate_panel() {
    shown_=true;Activate();SetForegroundWindow(hwnd_);
    Search().Focus(FocusState::Programmatic);
    thumbnail_ready();
}
void MainWindow::hide_panel() {
    if(!shown_)return;
    shown_=false;plain_id_=0;composing_=false;
    AppWindow().Hide();
    loading_=true;Items().Items().Clear();visible_.clear();pins_.clear();Search().Text(L"");loading_=false;
    ImagePreview().Source(nullptr);ImagePreview().Visibility(Visibility::Collapsed);displayed_thumbnail_=0;
}
void MainWindow::exit_app() { exiting_=true; Close(); Application::Current().Exit(); }
void MainWindow::selection_changed() {
    const int index=Items().SelectedIndex();
    const bool has=index>=0&&size_t(index)<pins_.size();
    PinButton().IsEnabled(has);DeleteButton().IsEnabled(has);CopyButton().IsEnabled(has);PasteButton().IsEnabled(has);
    PinButton().Content(box_value(has&&pins_[size_t(index)]?L"Unpin":L"Pin"));
    thumbnail_ready();
}
void MainWindow::thumbnail_ready() {
    const auto id=selection();
    if(id!=displayed_thumbnail_) {
        ImagePreview().Source(nullptr);ImagePreview().Visibility(Visibility::Collapsed);displayed_thumbnail_=0;
    }
    if(!id||id==displayed_thumbnail_||!shown_)return;
    const auto* image=core::thumbnail(id);
    if(!image||image->pixels.empty())return;
    Media::Imaging::WriteableBitmap bitmap(static_cast<int>(image->width),static_cast<int>(image->height));
    auto buffer=bitmap.PixelBuffer();
    std::memcpy(buffer.data(),image->pixels.data(),image->pixels.size());
    for(size_t i=3;i<image->pixels.size();i+=4)buffer.data()[i]=255;
    bitmap.Invalidate();
    ImagePreview().Source(bitmap);ImagePreview().Visibility(Visibility::Visible);displayed_thumbnail_=id;
}
void MainWindow::key_down(Input::KeyRoutedEventArgs const& e) {
    using Windows::System::VirtualKey;
    if(!shown_||composing_)return;
    const auto key=e.Key();
    const bool ctrl=held(VK_CONTROL),shift=held(VK_SHIFT);
    const bool in_search=Search().FocusState()!=FocusState::Unfocused;
    const bool in_list=Items().FocusState()!=FocusState::Unfocused;
    if(key!=VirtualKey::Enter && key!=VirtualKey::Shift)plain_id_=0;
    if(key==VirtualKey::Escape) {
        if(!Search().Text().empty())Search().Text(L"");else core::dismiss();
    } else if(key==VirtualKey::F&&ctrl)Search().Focus(FocusState::Programmatic);
    else if(key==VirtualKey::Tab&&ctrl)core::section(!pinned_);
    else if(key==VirtualKey::P&&ctrl)core::pin();
    else if(key==VirtualKey::Delete&&in_list)core::remove();
    else if(key==VirtualKey::Enter&&(in_search||in_list)) {
        if(shift&&!ctrl)plain_id_=selection();else core::paste(ctrl);
    } else if(in_search&&(key==VirtualKey::Up||key==VirtualKey::Down)&&!visible_.empty()) {
        const int next=std::clamp(Items().SelectedIndex()+(key==VirtualKey::Up?-1:1),0,static_cast<int>(visible_.size())-1);
        Items().SelectedIndex(next);Items().ScrollIntoView(Items().SelectedItem());
    } else return;
    e.Handled(true);
}
void MainWindow::key_up(Input::KeyRoutedEventArgs const& e) {
    if(e.Key()==Windows::System::VirtualKey::Shift&&plain_id_&&!(GetAsyncKeyState(VK_SHIFT)&0x8000)) {
        const auto id=plain_id_;plain_id_=0;
        if(shown_&&!composing_&&id==selection())core::paste(false,true);
        e.Handled(true);
    }
}
}
