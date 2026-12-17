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
    ClipboardTab().Checked([this](auto const&,auto const&){if (!loading_) select_section(0);});
    PinnedTab().Checked([this](auto const&,auto const&){if (!loading_) select_section(1);});
    PromptsTab().Checked([this](auto const&,auto const&){if (!loading_) select_section(2);});
    ManageButton().Click([this](auto const&,auto const&){open_manager();});
    SavePromptButton().Click([this](auto const&,auto const&){auto text=core::selected_clipboard_text(selection());if(!text.empty())open_manager(std::move(text));});
    Theme().SelectionChanged([this](auto const&,auto const&){
        const auto i=Theme().SelectedIndex();
        Root().RequestedTheme(i==1?ElementTheme::Light:i==2?ElementTheme::Dark:ElementTheme::Default);
    });
    PinButton().Click([this](auto const&,auto const&){if(!prompt_section_)core::pin();});
    DeleteButton().Click([this](auto const&,auto const&){if(!prompt_section_)core::remove();});
    CopyButton().Click([this](auto const&,auto const&){transfer(true);});
    PasteButton().Click([this](auto const&,auto const&){transfer();});
    Items().SelectionChanged([this](auto const&,auto const&){if(!loading_)selection_changed();});
    Items().DoubleTapped([this](auto const&,auto const&){transfer();});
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
    if(prompt_section_){render_prompts(preferred);return;}
    loading_=true;
    pinned_=pinned;
    ClipboardTab().IsChecked(box_value(!pinned).as<Windows::Foundation::IReference<bool>>());
    PinnedTab().IsChecked(box_value(pinned).as<Windows::Foundation::IReference<bool>>());
    PromptsTab().IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());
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
    EmptyState().Text(L"No items. Copy something or change the search.");
    EmptyState().Visibility(visible_.empty()?Visibility::Visible:Visibility::Collapsed);
    loading_=false;selection_changed();
}
void MainWindow::status_text(const std::wstring& text) { if(!prompt_section_)Status().Text(hstring(text)); }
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
void MainWindow::exit_app() { exiting_=true; if(manager_)manager_.Close(); Close(); Application::Current().Exit(); }
void MainWindow::selection_changed() {
    const int index=Items().SelectedIndex();
    const bool has=index>=0&&size_t(index)<pins_.size();
    PinButton().IsEnabled(has&&!prompt_section_);DeleteButton().IsEnabled(has&&!prompt_section_);CopyButton().IsEnabled(has);PasteButton().IsEnabled(has);
    SavePromptButton().IsEnabled(has&&!prompt_section_);
    PinButton().Content(box_value(has&&pins_[size_t(index)]?L"Unpin":L"Pin"));
    thumbnail_ready();
}
void MainWindow::thumbnail_ready() {
    const auto id=prompt_section_?0:selection();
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
    else if(key==VirtualKey::Tab&&ctrl)select_section(((prompt_section_?2:pinned_?1:0)+(shift?2:1))%3);
    else if(key==VirtualKey::P&&ctrl&&!prompt_section_)core::pin();
    else if(key==VirtualKey::Delete&&in_list&&!prompt_section_)core::remove();
    else if(key==VirtualKey::Enter&&(in_search||in_list)) {
        if(shift&&!ctrl)plain_id_=selection();else transfer(ctrl);
    } else if(in_search&&(key==VirtualKey::Up||key==VirtualKey::Down)&&!visible_.empty()) {
        const int next=std::clamp(Items().SelectedIndex()+(key==VirtualKey::Up?-1:1),0,static_cast<int>(visible_.size())-1);
        Items().SelectedIndex(next);Items().ScrollIntoView(Items().SelectedItem());
    } else return;
    e.Handled(true);
}
void MainWindow::key_up(Input::KeyRoutedEventArgs const& e) {
    if(e.Key()==Windows::System::VirtualKey::Shift&&plain_id_&&!(GetAsyncKeyState(VK_SHIFT)&0x8000)) {
        const auto id=plain_id_;plain_id_=0;
        if(shown_&&!composing_&&id==selection())transfer(false,true);
        e.Handled(true);
    }
}

bool MainWindow::ensure_prompts() {
    if(!prompts_loaded_){prompts_loaded_=true;prompts_ok_=prompt_store_.open(prompts_);}
    return prompts_ok_;
}
void MainWindow::select_section(int section) {
    prompt_section_=section==2;
    if(prompt_section_){clear_query();render_prompts();}
    else core::section(section==1);
    Search().Focus(FocusState::Programmatic);
}
void MainWindow::render_prompts(uint64_t preferred) {
    if(loading_)return;
    loading_=true;
    ClipboardTab().IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());
    PinnedTab().IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());
    PromptsTab().IsChecked(box_value(true).as<Windows::Foundation::IReference<bool>>());
    auto list=Items().Items();list.Clear();visible_.clear();pins_.clear();
    const bool ok=ensure_prompts();const std::wstring q=Search().Text().c_str();
    int selected=0;
    if(ok)for(const auto& p:prompts_){
        if(!repaste::matches(p.title,q)&&!repaste::matches(p.text,q)&&!repaste::matches(p.category,q))continue;
        std::wstring label=p.favorite?L"[Favorite] ":L"";label+=p.title;
        if(!p.category.empty())label+=L"  |  "+p.category;
        label+=L"\n"+p.text.substr(0,160);
        if(p.id==preferred)selected=static_cast<int>(visible_.size());
        visible_.push_back(p.id);pins_.push_back(false);list.Append(box_value(hstring(label)));
    }
    if(!visible_.empty())Items().SelectedIndex(selected);
    EmptyState().Text(ok?L"No prompts. Use Manage to create one.":L"Encrypted prompts unavailable. Existing data preserved.");
    EmptyState().Visibility(visible_.empty()?Visibility::Visible:Visibility::Collapsed);
    Status().Text(hstring(std::to_wstring(visible_.size())+L" prompts"));
    loading_=false;selection_changed();
}
void MainWindow::transfer(bool copy_only,bool plain) {
    if(!prompt_section_){core::paste(copy_only,plain);return;}
    const auto id=selection();
    const auto found=std::find_if(prompts_.begin(),prompts_.end(),[=](const auto& p){return p.id==id;});
    if(found!=prompts_.end())core::paste_text(found->text,copy_only);
}
void MainWindow::open_manager(std::wstring prefill) {
    core::dismiss();
    ensure_prompts();
    if(!manager_)build_manager();
    manager_.Activate();
    refresh_manager();
    if(!prefill.empty()&&prompts_ok_){edit_prompt(0);body_.Text(hstring(prefill));}
}
void MainWindow::build_manager() {
    manager_=Window();manager_.Title(L"RePaste — Management");
    auto root=Grid();root.Padding(Thickness{20,20,20,20});root.ColumnSpacing(18);
    root.RequestedTheme(Root().RequestedTheme());
    ColumnDefinition left;left.Width(GridLength{1,GridUnitType::Star});root.ColumnDefinitions().Append(left);
    ColumnDefinition right;right.Width(GridLength{1.6,GridUnitType::Star});root.ColumnDefinitions().Append(right);
    StackPanel browser;browser.Spacing(10);
    TextBlock heading;heading.Text(L"AI Prompts");heading.FontSize(24);browser.Children().Append(heading);
    manage_search_=TextBox();manage_search_.PlaceholderText(L"Search prompts");browser.Children().Append(manage_search_);
    Button add;add.Content(box_value(L"New prompt"));browser.Children().Append(add);
    manage_list_=ListView();manage_list_.MaxHeight(430);browser.Children().Append(manage_list_);
    root.Children().Append(browser);
    StackPanel editor;editor.Spacing(8);
    title_=TextBox();title_.Header(box_value(L"Title"));title_.MaxLength(200);editor.Children().Append(title_);
    category_=TextBox();category_.Header(box_value(L"Category (e.g. Work/Code)"));category_.MaxLength(256);editor.Children().Append(category_);
    favorite_=CheckBox();favorite_.Content(box_value(L"Favorite"));editor.Children().Append(favorite_);
    body_=TextBox();body_.Header(box_value(L"Prompt"));body_.AcceptsReturn(true);body_.TextWrapping(TextWrapping::Wrap);body_.MinHeight(180);body_.MaxLength(131072);editor.Children().Append(body_);
    StackPanel actions;actions.Orientation(Orientation::Horizontal);actions.Spacing(8);
    Button save;save.Content(box_value(L"Save"));actions.Children().Append(save);
    Button duplicate;duplicate.Content(box_value(L"Duplicate"));actions.Children().Append(duplicate);
    Button remove;remove.Content(box_value(L"Delete"));actions.Children().Append(remove);
    editor.Children().Append(actions);
    manage_status_=TextBlock();manage_status_.TextWrapping(TextWrapping::Wrap);editor.Children().Append(manage_status_);
    ScrollViewer scroll;scroll.Content(editor);Grid::SetColumn(scroll,1);root.Children().Append(scroll);
    manager_.Content(root);
    HWND handle{};manager_.as<IWindowNative>()->get_WindowHandle(&handle);
    const UINT dpi=GetDpiForWindow(handle);
    SetWindowPos(handle,nullptr,0,0,MulDiv(900,dpi,96),MulDiv(620,dpi,96),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    manager_.AppWindow().Closing([this](auto const&,auto const& e){if(!exiting_){e.Cancel(true);manager_.AppWindow().Hide();}});
    manage_search_.TextChanged([this](auto const&,auto const&){refresh_manager();});
    manage_list_.SelectionChanged([this](auto const&,auto const&){
        if(manage_loading_)return;
        const int i=manage_list_.SelectedIndex();if(i>=0&&size_t(i)<manage_ids_.size())edit_prompt(manage_ids_[size_t(i)]);
    });
    add.Click([this](auto const&,auto const&){edit_prompt(0);});
    save.Click([this](auto const&,auto const&){save_prompt();});
    duplicate.Click([this](auto const&,auto const&){save_prompt(true);});
    remove.Click([this](auto const&,auto const&){delete_prompt();});
    edit_prompt(0);
}
void MainWindow::refresh_manager(uint64_t preferred) {
    if(!manager_)return;
    manage_loading_=true;
    auto list=manage_list_.Items();list.Clear();manage_ids_.clear();
    const std::wstring q=manage_search_.Text().c_str();
    int selected=-1;
    for(const auto& p:prompts_){
        if(!repaste::matches(p.title,q)&&!repaste::matches(p.text,q)&&!repaste::matches(p.category,q))continue;
        if(p.id==(preferred?preferred:editing_))selected=static_cast<int>(manage_ids_.size());
        std::wstring label=p.favorite?L"[Favorite] ":L"";label+=p.title;
        if(!p.category.empty())label+=L" — "+p.category;
        list.Append(box_value(hstring(label)));manage_ids_.push_back(p.id);
    }
    manage_list_.SelectedIndex(selected);manage_loading_=false;
    if(!prompts_ok_)manage_status_.Text(L"Could not load encrypted prompts. Saving disabled; original data preserved.");
}
void MainWindow::edit_prompt(uint64_t id) {
    editing_=id;
    const auto p=std::find_if(prompts_.begin(),prompts_.end(),[=](const auto& item){return item.id==id;});
    if(p==prompts_.end()){editing_=0;title_.Text(L"");category_.Text(L"");body_.Text(L"");favorite_.IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());}
    else {title_.Text(hstring(p->title));category_.Text(hstring(p->category));body_.Text(hstring(p->text));favorite_.IsChecked(box_value(p->favorite).as<Windows::Foundation::IReference<bool>>());}
    manage_status_.Text(prompts_ok_?L"":L"Encrypted prompts unavailable.");
}
void MainWindow::save_prompt(bool duplicate) {
    if(!prompts_ok_)return;
    repaste::Prompt p;
    p.title=title_.Text().c_str();p.text=body_.Text().c_str();p.category=category_.Text().c_str();
    auto checked=favorite_.IsChecked();p.favorite=checked&&checked.Value();
    if(p.title.empty()||p.text.empty()){manage_status_.Text(L"Enter a title and prompt text.");return;}
    auto next=prompts_;
    p.id=duplicate?0:editing_;
    if(!p.id){
        uint64_t max_id=0;for(const auto& item:next)max_id=std::max(max_id,item.id);
        if(max_id>=UINT32_MAX){manage_status_.Text(L"Prompt ID limit reached.");return;}
        p.id=max_id+1;next.insert(next.begin(),p);
    }else{
        const auto found=std::find_if(next.begin(),next.end(),[&](const auto& item){return item.id==p.id;});
        if(found==next.end())return;*found=p;
    }
    if(!prompt_store_.save(next)){manage_status_.Text(L"Could not save encrypted prompts or storage limit reached.");return;}
    prompts_=std::move(next);edit_prompt(p.id);refresh_manager(p.id);manage_status_.Text(L"Saved");
    if(shown_&&prompt_section_)render_prompts(p.id);
}
void MainWindow::delete_prompt() {
    if(!prompts_ok_||!editing_)return;
    HWND handle{};manager_.as<IWindowNative>()->get_WindowHandle(&handle);
    if(MessageBoxW(handle,L"Delete this prompt?",L"RePaste",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
    auto next=prompts_;next.erase(std::remove_if(next.begin(),next.end(),[&](const auto& item){return item.id==editing_;}),next.end());
    if(!prompt_store_.save(next)){manage_status_.Text(L"Could not save encrypted prompts.");return;}
    prompts_=std::move(next);edit_prompt(0);refresh_manager();manage_status_.Text(L"Deleted");
    if(shown_&&prompt_section_)render_prompts();
}
}
