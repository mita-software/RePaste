#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#include <microsoft.ui.xaml.window.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <winrt/Microsoft.UI.Input.h>
#pragma comment(lib,"dwmapi.lib")
#include <algorithm>
#include <cstring>
#include "../src/search.hpp"
#include "../src/attachment_preview.hpp"
#include "../src/local_characters.hpp"
#include "../src/backup_sections.hpp"
namespace winrt::RePastePreview::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace core=repaste::frontend;
namespace backup=repaste::backup;
static bool held(int key) { return (GetKeyState(key)&0x8000)!=0; }
static core::Shortcuts shortcuts_for(const repaste::UiPreferences& p){return {p.replace_winv!=0,p.replace_emoji!=0,p.prompts_key,p.secrets_key};}
static bool matches_prompt(const repaste::Prompt& p,const std::wstring& q) {
    return repaste::matches(p.title,q)||repaste::matches(p.text,q)||repaste::matches(p.category,q)||
        std::any_of(p.attachments.begin(),p.attachments.end(),[&](const auto& a){return repaste::matches(a.name,q);});
}

// Attachment types use local filename extensions only; no shell thumbnail
// handlers, document parsing or file creation is needed.
static bool attachment_is_image(const repaste::Attachment& a){
    const auto extension=PathFindExtensionW(a.name.c_str());
    for(const auto value:{L".png",L".jpg",L".jpeg",L".bmp",L".gif",L".tif",L".tiff"})
        if(CompareStringOrdinal(extension,-1,value,-1,TRUE)==CSTR_EQUAL)return true;
    return false;
}
static const wchar_t* attachment_glyph(const repaste::Attachment& a){
    return attachment_is_image(a)?L"\uE8A5":L"\uE7C3";
}
static FontIcon prompt_icon(const wchar_t* glyph,double size=16){
    FontIcon icon;icon.FontFamily(Media::FontFamily(L"Segoe Fluent Icons"));icon.Glyph(glyph);icon.FontSize(size);return icon;
}
static Button prompt_button(const wchar_t* glyph,const wchar_t* name){
    Button button;button.Content(prompt_icon(glyph));
    Automation::AutomationProperties::SetName(button,name);
    ToolTipService::SetToolTip(button,box_value(name));
    return button;
}

// An explicit DPI-scaled window region keeps the popup rounded even when
// the compositor does not round a title-bar-free resizable window.
static LRESULT CALLBACK quick_panel_frame(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR){
    switch(msg){
    case WM_NCCALCSIZE:
        // Keep the resizable native window style, but give its entire area to XAML.
        return 0;
    case WM_NCPAINT:
        return 0;
    case WM_NCHITTEST: {
        RECT r{};
        GetWindowRect(hwnd,&r);
        const int edge=MulDiv(6,static_cast<int>(GetDpiForWindow(hwnd)),96);
        const int x=GET_X_LPARAM(lp),y=GET_Y_LPARAM(lp);
        const bool left=x<r.left+edge,right=x>=r.right-edge;
        const bool top=y<r.top+edge,bottom=y>=r.bottom-edge;
        if(top)return left?HTTOPLEFT:right?HTTOPRIGHT:HTTOP;
        if(bottom)return left?HTBOTTOMLEFT:right?HTBOTTOMRIGHT:HTBOTTOM;
        if(left)return HTLEFT;
        if(right)return HTRIGHT;
        return HTCLIENT;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd,quick_panel_frame,id);
        break;
    }
    return DefSubclassProc(hwnd,msg,wp,lp);
}
static void round_quick_panel(HWND hwnd){
    RECT r{};
    if(!GetWindowRect(hwnd,&r)||r.right<=r.left||r.bottom<=r.top)return;
    const int diameter=MulDiv(24,static_cast<int>(GetDpiForWindow(hwnd)),96);
    if(auto region=CreateRoundRectRgn(0,0,r.right-r.left,r.bottom-r.top,diameter,diameter)){
        if(!SetWindowRgn(hwnd,region,TRUE))DeleteObject(region);
    }
}
MainWindow::MainWindow() {
    InitializeComponent();
    Title(L"RePaste");
    static_cast<Window>(*this).as<IWindowNative>()->get_WindowHandle(&hwnd_);
    AppWindow().IsShownInSwitchers(false);
    auto presenter=AppWindow().Presenter().as<Microsoft::UI::Windowing::OverlappedPresenter>();
    presenter.SetBorderAndTitleBar(true,false);
    presenter.IsMinimizable(false);presenter.IsMaximizable(false);presenter.IsResizable(true);
    SetWindowSubclass(hwnd_,quick_panel_frame,1,0);
    const COLORREF no_border=DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(hwnd_,DWMWA_BORDER_COLOR,&no_border,sizeof(no_border));
    SetWindowPos(hwnd_,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
    AppWindow().Changed([this](auto const&,Microsoft::UI::Windowing::AppWindowChangedEventArgs const& e){
        if(e.DidSizeChange())round_quick_panel(hwnd_);
    });
    AppWindow().Closing([this](auto const&,auto const& e){
        if (!exiting_) { e.Cancel(true); core::dismiss(); }
    });
    Search().TextChanged([this](auto const&,auto const&){numbered_id_=0;if (!loading_ && shown_ && (search_all_||section_!=7)) core::refresh_view();});
    Search().TextCompositionStarted([this](auto const&,auto const&){composing_=true; plain_id_=0; numbered_id_=0;});
    Search().TextCompositionEnded([this](auto const&,auto const&){composing_=false;});
    const auto choose_tab=[this](int section){
        if(loading_)return;
        if(section_==section&&!search_all_){sync_tabs();return;}
        select_section(section);
    };
    ClipboardTab().Click([choose_tab](auto const&,auto const&){choose_tab(0);});
    PinnedTab().Click([choose_tab](auto const&,auto const&){choose_tab(1);});
    PromptsTab().Click([choose_tab](auto const&,auto const&){choose_tab(2);});
    RecentTab().Click([choose_tab](auto const&,auto const&){choose_tab(3);});
    EmojiTab().Click([choose_tab](auto const&,auto const&){choose_tab(4);});
    KaomojiTab().Click([choose_tab](auto const&,auto const&){choose_tab(5);});
    SymbolsTab().Click([choose_tab](auto const&,auto const&){choose_tab(6);});
    GifTab().Click([choose_tab](auto const&,auto const&){choose_tab(7);});
    OnlineSearch().Click([this](auto const&,auto const&){search_online();});
    SearchAll().Checked([this](auto const&,auto const&){if(!loading_)set_search_all(true);});
    SearchAll().Unchecked([this](auto const&,auto const&){if(!loading_)set_search_all(false);});
    for(uint32_t i=0;i<EmojiCategories().Children().Size();++i){
        auto tab=EmojiCategories().Children().GetAt(i).as<Button>();
        tab.Click([this,i](auto const&,auto const&){
            if(loading_||section_!=4||search_all_)return;
            emoji_category_=static_cast<int>(i);
            sync_emoji_categories();render_extra();
            Search().Focus(FocusState::Programmatic);
        });
    }
    PromptCategoryFilter().SelectionChanged([this](auto const&,auto const&){
        if(!loading_&&shown_&&section_==2&&!search_all_)render_prompts();
    });
    PromptFavorites().Click([this](auto const&,auto const&){
        if(!loading_&&shown_&&section_==2&&!search_all_){render_prompts();Search().Focus(FocusState::Programmatic);}
    });
    PromptCategoryFilter().DropDownClosed([this](auto const&,auto const&){
        if(shown_&&section_==2&&!search_all_)Search().Focus(FocusState::Programmatic);
    });
    NewQuickPrompt().Click([this](auto const&,auto const&){open_manager();edit_prompt(0);refresh_manager();title_.Focus(FocusState::Programmatic);});
    ManageQuickPrompts().Click([this](auto const&,auto const&){open_manager();});
    SettingsButton().Click([this](auto const&,auto const&){open_settings();});
    Root().PointerPressed([this](auto const&,Input::PointerRoutedEventArgs const& e){
        if(!shown_||drag_pointer_||!e.GetCurrentPoint(Root()).Properties().IsLeftButtonPressed())return;
        // Only the title bar, including its surrounding padding and gaps.
        // Tabs, search and content below the title bar never initiate dragging.
        const auto point=e.GetCurrentPoint(Root()).Position();
        const auto bottom=DragArea().TransformToVisual(Root()).TransformPoint(
            Windows::Foundation::Point{0,static_cast<float>(DragArea().ActualHeight())});
        if(point.Y<0||point.Y>=bottom.Y)return;
        for(auto node=e.OriginalSource().try_as<DependencyObject>();node;node=Media::VisualTreeHelper::GetParent(node)){
            if(node.try_as<Primitives::ButtonBase>())return;
            if(node==Root().as<DependencyObject>())break;
        }
        POINT cursor{};RECT window{};
        if(!GetCursorPos(&cursor)||!GetWindowRect(hwnd_,&window)||!Root().CapturePointer(e.Pointer()))return;
        drag_offset_={cursor.x-window.left,cursor.y-window.top};
        drag_pointer_=e.Pointer();
        e.Handled(true);
    });
    Root().PointerMoved([this](auto const&,Input::PointerRoutedEventArgs const& e){
        if(!drag_pointer_||e.Pointer().PointerId()!=drag_pointer_.PointerId())return;
        if(!e.GetCurrentPoint(Root()).Properties().IsLeftButtonPressed()){
            finish_drag(true);e.Handled(true);return;
        }
        POINT cursor{};RECT window{};
        if(GetCursorPos(&cursor)&&GetWindowRect(hwnd_,&window)){
            const int x=cursor.x-drag_offset_.x,y=cursor.y-drag_offset_.y;
            if(x!=window.left||y!=window.top)
                SetWindowPos(hwnd_,nullptr,x,y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        }
        e.Handled(true);
    });
    const auto end_drag=[this](auto const&,Input::PointerRoutedEventArgs const& e){
        if(!drag_pointer_||e.Pointer().PointerId()!=drag_pointer_.PointerId())return;
        e.Handled(true);finish_drag(true);
    };
    Root().PointerReleased(end_drag);
    Root().PointerCanceled(end_drag);
    Root().PointerCaptureLost([this](auto const&,Input::PointerRoutedEventArgs const& e){
        if(drag_pointer_&&e.Pointer().PointerId()==drag_pointer_.PointerId()){
            drag_pointer_=nullptr;
            if(shown_&&GetForegroundWindow()==hwnd_){
                if(section_==8)vault_.focus_search();else Search().Focus(FocusState::Programmatic);
            }
        }
    });
    ClosePanelButton().Click([this](auto const&,auto const&){core::dismiss();});
    SecretsButton().Click([this](auto const&,auto const&){show_secrets();});
    for(const auto& view:{Items().as<ListViewBase>(),EmojiItems().as<ListViewBase>(),KaomojiItems().as<ListViewBase>()}){
    view.SelectionChanged([this](Windows::Foundation::IInspectable const& sender,auto const&){
        if(!loading_&&sender.try_as<ListViewBase>()==result_list())selection_changed();
    });
    view.ContainerContentChanging([this](Windows::Foundation::IInspectable const& sender,ContainerContentChangingEventArgs const& args){
        if(sender.try_as<ListViewBase>()!=result_list())return;
        const auto root=args.ItemContainer().ContentTemplateRoot().try_as<FrameworkElement>();
        if(!root)return;
        const auto preview=root.FindName(L"CardPreview").try_as<Image>();
        if(preview){
            preview.Source(nullptr);preview.Visibility(Visibility::Collapsed);
            if(preview_target_==preview)preview_target_=nullptr;
        }
        if(args.InRecycleQueue())return;
        const int index=args.ItemIndex();
        if(index<0||static_cast<size_t>(index)>=kinds_.size())return;
        if(auto outline=root.FindName(L"CardSelectionBorder").try_as<Border>())
            outline.Visibility(index==result_list().SelectedIndex()?Visibility::Visible:Visibility::Collapsed);
        if(character_grid_){
            update_character_tile(size_t(index),root);
            if(!loading_)load_emoji_tiles();
            return;
        }
        if(const auto number=root.FindName(L"CardNumber").try_as<TextBlock>()){
            number.Text(index<9?hstring(std::to_wstring(index+1)):hstring{});
            number.Visibility(index<9?Visibility::Visible:Visibility::Collapsed);
        }
        if(preview&&!loading_&&shown_){
            if(kinds_[size_t(index)]==repaste::RecentKind::clipboard)update_card_thumbnail(size_t(index),preview);
            else if(index==result_list().SelectedIndex()&&preview_source_&&media_id_==row_id())attach_card_preview(preview);
        }
        update_prompt_card(size_t(index),root);
        const auto pin=root.FindName(L"CardPin").try_as<Button>();
        const auto icon=root.FindName(L"CardPinIcon").try_as<FontIcon>();
        if(!pin||!icon)return;
        const bool clipboard=kinds_[size_t(index)]==repaste::RecentKind::clipboard;
        pin.Visibility(clipboard?Visibility::Visible:Visibility::Collapsed);
        icon.Glyph(pins_[size_t(index)]?L"\uE77A":L"\uE718");
        const hstring action=pins_[size_t(index)]?L"Unpin":L"Pin";
        Automation::AutomationProperties::SetName(pin,action);
        ToolTipService::SetToolTip(pin,box_value(action));
    });
    }
    Root().PreviewKeyDown([this](auto const&,auto const& e){key_down(e);});
    Root().PreviewKeyUp([this](auto const&,auto const& e){key_up(e);});
    Activated([this](auto const&,auto const& e){
        if (shown_ && e.WindowActivationState()==WindowActivationState::Deactivated) {
            vault_.remask();
            if(vault_.busy())return;
            // A XAML flyout can own a separate HWND in this process.
            DWORD pid{}; GetWindowThreadProcessId(GetForegroundWindow(),&pid);
            if (pid!=GetCurrentProcessId()) core::dismiss();
        }
    });
}
uint64_t MainWindow::selection() { return is_clipboard_selection()?row_id():0; }
repaste::RecentKind MainWindow::selected_kind(){const int i=result_list().SelectedIndex();return i>=0&&size_t(i)<kinds_.size()?kinds_[size_t(i)]:repaste::RecentKind{};}
bool MainWindow::is_clipboard_selection(){return selected_kind()==repaste::RecentKind::clipboard;}
uint64_t MainWindow::row_id() {
    const int i=result_list().SelectedIndex();
    return i>=0 && size_t(i)<visible_.size()?visible_[size_t(i)]:0;
}
void MainWindow::render(const std::vector<repaste::Item>& history,bool pinned,uint64_t preferred) {
    if (loading_||section_==8) return;
    if(search_all_){render_all();return;}
    if(section_==7){render_gifs();return;}
    if(section_>=3){render_extra();return;}
    if(prompt_section_){render_prompts(preferred);return;}
    loading_=true;
    pinned_=pinned;
    section_=pinned?1:0;sync_tabs();
    auto list=result_list().Items();++results_epoch_;list.Clear();visible_.clear();pins_.clear();kinds_.clear();
    const std::wstring q=Search().Text().c_str();
    int selected=0;
    for(const auto& item:history) {
        if(pinned&&!item.pinned)continue;
        const wchar_t* type=item.image()?L"Image":item.rich()?L"Formatted text":L"Text";
        if(!repaste::matches(item.text,q)&&!repaste::matches(type,q))continue;
        std::wstring label;
        if(item.image())label+=L"[Image] ";else if(item.rich())label+=L"[Formatted] ";
        label+=item.text.substr(0,240);
        if(item.text.size()>240)label+=L"\u2026";
        if(item.text.empty())label+=std::to_wstring((item.bytes()+1023)/1024)+L" KiB";
        if(item.id==preferred)selected=static_cast<int>(visible_.size());
        visible_.push_back(item.id);pins_.push_back(item.pinned);kinds_.push_back(repaste::RecentKind::clipboard);list.Append(box_value(hstring(label)));
    }
    if(!visible_.empty())result_list().SelectedIndex(selected);
    EmptyState().Text(L"No items. Copy something or change the search.");
    EmptyState().Visibility(visible_.empty()?Visibility::Visible:Visibility::Collapsed);
    loading_=false;selection_changed();
}
void MainWindow::panel_message(hstring const& message){
    Status().Text(message);Status().Visibility(message.empty()?Visibility::Collapsed:Visibility::Visible);
}
void MainWindow::status_text(const std::wstring& text){
    if(!search_all_&&section_<2){
        const bool ordinary=text.starts_with(L"Monitoring active")&&text.find(L"(local encrypted)")!=std::wstring::npos;
        panel_message(ordinary?hstring{}:hstring(text));
    }
}
void MainWindow::clear_query() {
    loading_=true;Search().Text(L"");loading_=false;
}
void MainWindow::activate_panel() {
    round_quick_panel(hwnd_);
    shown_=true;Activate();SetForegroundWindow(hwnd_);
    if(section_==8){show_secrets();return;}
    Search().Focus(FocusState::Programmatic);
    reveal_active_tab();
    thumbnail_ready();
}
void MainWindow::finish_drag(bool restore_focus){
    if(!drag_pointer_)return;
    auto pointer=drag_pointer_;drag_pointer_=nullptr;
    Root().ReleasePointerCapture(pointer);
    if(restore_focus&&shown_&&GetForegroundWindow()==hwnd_){
        if(section_==8)vault_.focus_search();else Search().Focus(FocusState::Programmatic);
    }
}
void MainWindow::hide_panel() {
    if(!shown_)return;
    finish_drag(false);
    if(card_menu_)card_menu_.Hide();
    core::remember_size();
    panel_message(L"");
    shown_=false;plain_id_=0;numbered_id_=0;composing_=false;clear_media();gifs_.clear();search_all_=false;
    if(vault_.active())vault_.hide(false);
    SecretsHost().Visibility(Visibility::Collapsed);SearchRow().Visibility(Visibility::Visible);ResultsRow().Visibility(Visibility::Visible);
    loading_=true;SearchAll().IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());loading_=false;
    AppWindow().Hide();
    loading_=true;++results_epoch_;result_list().Items().Clear();visible_.clear();pins_.clear();kinds_.clear();Search().Text(L"");loading_=false;
    set_card_preview(nullptr);
    // Keep successfully downloaded public artwork across panel openings.
    std::erase_if(emoji_tiles_,[](const auto& entry){return !entry.bitmap;});
}
void MainWindow::secure_lock() { vault_.hide(); }
void MainWindow::exit_app() { exiting_=true; vault_.close(); recent_.stop(); attachment_clipboard_.close(); if(manager_)manager_.Close(); Close(); Application::Current().Exit(); }
int MainWindow::card_index(Windows::Foundation::IInspectable const& sender){
    auto element=sender.try_as<DependencyObject>();
    while(element){
        if(element.try_as<ListViewItem>()||element.try_as<GridViewItem>()){
            return result_list().IndexFromContainer(element);
        }
        element=Media::VisualTreeHelper::GetParent(element);
    }
    return -1;
}
void MainWindow::card_tapped(Windows::Foundation::IInspectable const& sender,Input::TappedRoutedEventArgs const& e){
    e.Handled(true);
    const int index=card_index(sender);
    if(!shown_||index<0||size_t(index)>=visible_.size())return;
    result_list().SelectedIndex(index);transfer();
}
void MainWindow::card_pin(Windows::Foundation::IInspectable const& sender,RoutedEventArgs const&){
    const int index=card_index(sender);
    if(!shown_||index<0||size_t(index)>=kinds_.size()||kinds_[size_t(index)]!=repaste::RecentKind::clipboard)return;
    result_list().SelectedIndex(index);core::pin();
}
void MainWindow::card_more(Windows::Foundation::IInspectable const& sender,RoutedEventArgs const&){
    show_card_menu(card_index(sender),sender.as<FrameworkElement>());
}
void MainWindow::card_context(Windows::Foundation::IInspectable const& sender,Input::ContextRequestedEventArgs const& e){
    e.Handled(true);
    show_card_menu(card_index(sender),sender.as<FrameworkElement>());
}
void MainWindow::show_card_menu(int index,FrameworkElement const& anchor){
    if(!shown_||index<0||size_t(index)>=visible_.size())return;
    result_list().SelectedIndex(index);
    if(card_menu_)card_menu_.Hide();
    card_menu_=MenuFlyout();
    const auto epoch=results_epoch_;
    auto add=[&](const wchar_t* title,auto action){
        MenuFlyoutItem item;item.Text(title);
        item.Click([this,index,epoch,action](auto const&,auto const&){
            if(!shown_||epoch!=results_epoch_||size_t(index)>=visible_.size())return;
            result_list().SelectedIndex(index);action();
        });
        card_menu_.Items().Append(item);
    };
    add(L"Paste",[this]{transfer();});
    add(L"Copy",[this]{transfer(true);});
    if(is_clipboard_selection()){
        add(L"Paste as plain text",[this]{transfer(false,true);});
        add(L"Save as prompt",[this]{auto text=core::selected_clipboard_text(selection());if(!text.empty())open_manager(std::move(text));});
        if(preferences_.visible(8)){
            auto text=core::selected_clipboard_text(selection());
            const bool eligible=!text.empty()&&text.size()<=16384&&text.find(L'\0')==std::wstring::npos;
            repaste::vault_crypto::wipe(text);
            if(eligible)add(L"Save as secret",[this]{
                auto value=core::selected_clipboard_text(selection());
                if(!value.empty())show_secrets(std::move(value));
            });
        }
        add(L"Delete",[]{core::remove();});
    }
    if(selected_kind()==repaste::RecentKind::prompt){
        add(L"Edit prompt",[this]{const auto id=row_id();open_manager();edit_prompt(id);refresh_manager(id);});
        add(L"Manage prompts",[this]{open_manager();});
    }
    const bool gif=!search_all_&&section_==7,twemoji=!search_all_&&section_==4&&preferences_.emoji==1;
    if(twemoji)add(L"Copy as image",[this]{copy_online(true);});
    if(gif||twemoji){
        if(gif)add(L"Load preview",[this]{preview_online();});
        add(L"Source and license",[this]{
            const auto id=row_id();
            const std::wstring url=section_==7&&id&&id<=gifs_.size()?gifs_[size_t(id-1)].source:L"https://github.com/jdecked/twemoji/blob/main/LICENSE-GRAPHICS";
            ShellExecuteW(hwnd_,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        });
    }
    card_menu_.ShowAt(anchor);
}
void MainWindow::attach_card_preview(Image const& target){
    if(preview_target_&&preview_target_!=target){
        preview_target_.Source(nullptr);preview_target_.Visibility(Visibility::Collapsed);
    }
    preview_target_=target;
    if(preview_target_){
        preview_target_.Source(preview_source_);
        preview_target_.Visibility(preview_source_?Visibility::Visible:Visibility::Collapsed);
    }
}
void MainWindow::set_card_preview(Media::ImageSource const& source){
    preview_source_=source;
    Image target{nullptr};
    if(preview_source_&&result_list().SelectedIndex()>=0){
        if(auto container=result_list().ContainerFromIndex(result_list().SelectedIndex()).try_as<ContentControl>())
            if(auto root=container.ContentTemplateRoot().try_as<FrameworkElement>())
                target=root.FindName(L"CardPreview").try_as<Image>();
    }
    attach_card_preview(target);
}
void MainWindow::selection_changed(){
    if(media_id_!=row_id())clear_media();
    else if(preview_source_)set_card_preview(preview_source_);
    thumbnail_ready();
}
void MainWindow::update_card_thumbnail(size_t index,Image const& target){
    if(index>=visible_.size()||kinds_[index]!=repaste::RecentKind::clipboard||target.Source())return;
    const auto* image=core::thumbnail(visible_[index]);
    if(!image||image->pixels.empty())return;
    Media::Imaging::WriteableBitmap bitmap(static_cast<int>(image->width),static_cast<int>(image->height));
    auto buffer=bitmap.PixelBuffer();
    std::memcpy(buffer.data(),image->pixels.data(),image->pixels.size());
    for(size_t i=3;i<image->pixels.size();i+=4)buffer.data()[i]=255;
    bitmap.Invalidate();
    target.Source(bitmap);target.Visibility(Visibility::Visible);
}
void MainWindow::thumbnail_ready(){
    if(!shown_||loading_)return;
    // Only realized containers request work. The existing worker processes one
    // image at a time and calls this method again when that image is ready.
    for(size_t i=0;i<visible_.size();++i){
        if(auto container=result_list().ContainerFromIndex(static_cast<int>(i)).try_as<ContentControl>()){
            if(auto root=container.ContentTemplateRoot().try_as<FrameworkElement>()){
                if(auto outline=root.FindName(L"CardSelectionBorder").try_as<Border>())
                    outline.Visibility(static_cast<int>(i)==result_list().SelectedIndex()?Visibility::Visible:Visibility::Collapsed);
                if(character_grid_)update_character_tile(i,root);
                else if(kinds_[i]==repaste::RecentKind::clipboard)
                    if(auto preview=root.FindName(L"CardPreview").try_as<Image>())
                        update_card_thumbnail(i,preview);
            }
        }
    }
    if(twemoji_grid())load_emoji_tiles();
}
void MainWindow::key_down(Input::KeyRoutedEventArgs const& e) {
    using Windows::System::VirtualKey;
    if(!shown_||composing_)return;
    const auto key=e.Key();
    const bool ctrl=held(VK_CONTROL),shift=held(VK_SHIFT),alt=held(VK_MENU);
    if(section_==8){
        if(vault_.browsing()&&!vault_.busy()&&ctrl&&!alt){
            if(key==VirtualKey::Tab){navigate_section(shift?-1:1);e.Handled(true);return;}
            if(!shift&&(key==VirtualKey::Left||key==VirtualKey::Right)){navigate_section(key==VirtualKey::Left?-1:1);e.Handled(true);return;}
            const auto digit=static_cast<unsigned>(key);
            if(!shift&&digit>=0x31&&digit<=0x39){numbered_section(digit-0x31);e.Handled(true);return;}
        }
        if(vault_.handle_key(e))e.Handled(true);
        return;
    }
    const auto focused=Input::FocusManager::GetFocusedElement(Root().XamlRoot());
    bool in_search=false,in_combo=false;
    for(auto node=focused.try_as<DependencyObject>();node;node=Media::VisualTreeHelper::GetParent(node)){
        if(node==Search().as<DependencyObject>())in_search=true;
        if(node.try_as<ComboBox>())in_combo=true;
        if(node==Root().as<DependencyObject>())break;
    }
    const int focused_row=card_index(focused);
    const bool in_list=(result_list().FocusState()!=FocusState::Unfocused||focused_row>=0)&&!focused.try_as<Button>();
    if(key!=VirtualKey::Enter && key!=VirtualKey::Shift)plain_id_=0;
    const auto digit=static_cast<unsigned>(key);
    if(alt&&!ctrl&&!shift&&(in_search||in_list)&&digit>=0x31&&digit<=0x39){
        numbered_id_=0;
        const auto index=static_cast<size_t>(digit-0x31);
        if(index<visible_.size()){
            result_list().SelectedIndex(static_cast<int>(index));
            result_list().ScrollIntoView(result_list().SelectedItem());
            numbered_id_=row_id();numbered_kind_=selected_kind();numbered_section_=section_;numbered_all_=search_all_;
        }
        e.Handled(true);return;
    }
    if(key!=VirtualKey::Menu)numbered_id_=0;
    if(key==VirtualKey::Escape) {
        if(!Search().Text().empty())Search().Text(L"");else core::dismiss();
    } else if(key==VirtualKey::F&&ctrl)Search().Focus(FocusState::Programmatic);
    else if(key==VirtualKey::Tab&&ctrl)navigate_section(shift?-1:1);
    else if(ctrl&&!shift&&!alt&&!in_combo&&(key==VirtualKey::Left||key==VirtualKey::Right))navigate_section(key==VirtualKey::Left?-1:1);
    else if(ctrl&&static_cast<unsigned>(key)>=0x31&&static_cast<unsigned>(key)<=0x39)numbered_section(static_cast<unsigned>(key)-0x31);
    else if(key==VirtualKey::F10&&shift){
        const auto index=focused_row>=0?focused_row:result_list().SelectedIndex();
        if(index>=0){
            auto anchor=result_list().ContainerFromIndex(index).try_as<FrameworkElement>();
            show_card_menu(index,anchor?anchor:result_list().as<FrameworkElement>());
        }
    }
    else if(key==VirtualKey::P&&ctrl&&is_clipboard_selection())core::pin();
    else if(key==VirtualKey::Delete&&in_list&&is_clipboard_selection())core::remove();
    else if(key==VirtualKey::Enter&&in_search&&!search_all_&&section_==7&&!ctrl&&!shift) {search_online();}
    else if(key==VirtualKey::Enter&&(in_search||in_list)) {
        if(shift&&!ctrl){plain_id_=row_id();plain_kind_=selected_kind();}else transfer(ctrl);
    } else if(!in_combo&&!ctrl&&!alt&&!shift&&!visible_.empty()&&
        (key==VirtualKey::Up||key==VirtualKey::Down||
         (character_grid_&&(!in_search||Search().Text().empty())&&(key==VirtualKey::Left||key==VirtualKey::Right)))) {
        int columns=1;
        if(character_grid_){
            const double width=character_grid_==5?112:56;
            if(auto panel=result_list().ItemsPanelRoot().try_as<ItemsWrapGrid>())
                columns=std::max(1,static_cast<int>(panel.ActualWidth()/width));
            else columns=std::max(1,static_cast<int>((result_list().ActualWidth()-16)/width));
        }
        const int delta=key==VirtualKey::Up?-columns:key==VirtualKey::Down?columns:key==VirtualKey::Left?-1:1;
        const int next=std::clamp(result_list().SelectedIndex()+delta,0,static_cast<int>(visible_.size())-1);
        result_list().SelectedIndex(next);result_list().ScrollIntoView(result_list().SelectedItem());
    } else return;
    e.Handled(true);
}
void MainWindow::key_up(Input::KeyRoutedEventArgs const& e) {
    if(e.Key()==Windows::System::VirtualKey::Menu&&numbered_id_&&!(GetAsyncKeyState(VK_MENU)&0x8000)){
        const auto id=numbered_id_;numbered_id_=0;
        if(shown_&&!composing_&&section_==numbered_section_&&search_all_==numbered_all_&&id==row_id()&&numbered_kind_==selected_kind()&&!held(VK_CONTROL)&&!held(VK_SHIFT))transfer();
        e.Handled(true);return;
    }
    if(e.Key()==Windows::System::VirtualKey::Shift&&plain_id_&&!(GetAsyncKeyState(VK_SHIFT)&0x8000)) {
        const auto id=plain_id_;plain_id_=0;
        if(shown_&&!composing_&&id==row_id()&&plain_kind_==selected_kind())transfer(false,true);
        e.Handled(true);
    }
}

bool MainWindow::ensure_prompts() {
    if(!prompts_loaded_){prompts_loaded_=true;prompts_ok_=prompt_store_.open(prompts_,categories_);}
    return prompts_ok_;
}
void MainWindow::select_section(int section) {
    numbered_id_=0;
    if(section<0||section>8||!preferences_.visible(static_cast<unsigned>(section)))return;
    if(vault_.busy())return;
    if(section==8){show_secrets();return;}
    if(vault_.active())vault_.hide(false);
    SecretsHost().Visibility(Visibility::Collapsed);SearchRow().Visibility(Visibility::Visible);ResultsRow().Visibility(Visibility::Visible);
    panel_message(L"");
    clear_media();gifs_.clear();search_all_=false;
    loading_=true;SearchAll().IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());loading_=false;
    section_=section;prompt_section_=section==2;plain_id_=0;clear_query();
    if(section==7){clear_query();render_gifs();}
    else if(section>=3){clear_query();render_extra();}
    else if(prompt_section_){clear_query();render_prompts();}
    else core::section(section==1);
    Search().Focus(FocusState::Programmatic);
    reveal_active_tab();
}
void MainWindow::sync_prompt_filters(){
    auto filter=PromptCategoryFilter();
    auto items=filter.Items();
    bool same=items.Size()==categories_.size()+2;
    if(same)for(size_t i=0;i<categories_.size();++i){
        if(unbox_value<hstring>(items.GetAt(static_cast<uint32_t>(i+2)))!=hstring(categories_[i])){same=false;break;}
    }
    if(same)return;
    const int old=filter.SelectedIndex();
    hstring previous;
    if(old>=2&&static_cast<uint32_t>(old)<items.Size())previous=unbox_value<hstring>(items.GetAt(old));
    items.Clear();items.Append(box_value(L"All categories"));items.Append(box_value(L"Uncategorized"));
    int selected=old==1?1:0;
    for(size_t i=0;i<categories_.size();++i){
        items.Append(box_value(hstring(categories_[i])));
        if(!previous.empty()&&previous==hstring(categories_[i]))selected=static_cast<int>(i)+2;
    }
    filter.SelectedIndex(selected);
}
void MainWindow::update_prompt_card(size_t index,FrameworkElement const& root){
    const auto detail=root.FindName(L"PromptCardDetails").try_as<StackPanel>();
    const auto text=root.FindName(L"CardText").try_as<TextBlock>();
    if(!detail||!text)return;
    const auto p=index<visible_.size()&&index<kinds_.size()&&kinds_[index]==repaste::RecentKind::prompt
        ?std::find_if(prompts_.begin(),prompts_.end(),[&](const auto& item){return item.id==visible_[index];})
        :prompts_.end();
    const bool prompt=p!=prompts_.end();
    detail.Visibility(prompt?Visibility::Visible:Visibility::Collapsed);
    text.Visibility(prompt?Visibility::Collapsed:Visibility::Visible);
    auto files=root.FindName(L"PromptCardFiles").as<StackPanel>();
    files.Children().Clear();
    if(!prompt)return;
    root.FindName(L"PromptCardTitle").as<TextBlock>().Text(hstring(p->title));
    root.FindName(L"PromptCardBody").as<TextBlock>().Text(hstring(p->text.substr(0,160)));
    root.FindName(L"PromptCardCategory").as<TextBlock>().Text(p->category.empty()?hstring(L"Uncategorized"):hstring(p->category));
    root.FindName(L"PromptCardStar").as<FontIcon>().Visibility(p->favorite?Visibility::Visible:Visibility::Collapsed);
    const auto style=Root().Resources().Lookup(box_value(L"PromptTileSurface")).as<Style>();
    const size_t count=std::min<size_t>(p->attachments.size(),5);
    for(size_t i=0;i<count;++i){
        Border tile;tile.Style(style);tile.Width(20);tile.Height(20);tile.CornerRadius(CornerRadius{3,3,3,3});
        tile.Child(prompt_icon(attachment_glyph(p->attachments[i]),12));
        ToolTipService::SetToolTip(tile,box_value(hstring(p->attachments[i].name)));
        files.Children().Append(tile);
    }
    if(p->attachments.size()>count){
        TextBlock more;more.Text(hstring(L"+"+std::to_wstring(p->attachments.size()-count)));more.FontSize(11);
        more.VerticalAlignment(VerticalAlignment::Center);files.Children().Append(more);
    }
}
void MainWindow::render_prompts(uint64_t preferred) {
    if(loading_)return;
    loading_=true;
    sync_tabs();
    auto list=result_list().Items();++results_epoch_;list.Clear();visible_.clear();pins_.clear();kinds_.clear();
    const bool ok=ensure_prompts();sync_prompt_filters();
    const std::wstring q=Search().Text().c_str();
    const int category=PromptCategoryFilter().SelectedIndex();
    const auto favorites=PromptFavorites().IsChecked();
    int selected=0;
    if(ok)for(const auto& p:prompts_){
        if(favorites&&favorites.Value()&&!p.favorite)continue;
        if(category==1&&!p.category.empty())continue;
        if(category>=2&&size_t(category-2)<categories_.size()&&!repaste::category_under(p.category,categories_[size_t(category-2)]))continue;
        if(!matches_prompt(p,q))continue;
        std::wstring label=p.favorite?L"[Favorite] ":L"";label+=p.title;
        if(!p.category.empty())label+=L"  |  "+p.category;
        if(!p.attachments.empty())label+=L"  |  "+std::to_wstring(p.attachments.size())+L" files";
        label+=L"\n"+p.text.substr(0,160);
        if(p.id==preferred)selected=static_cast<int>(visible_.size());
        visible_.push_back(p.id);pins_.push_back(false);kinds_.push_back(repaste::RecentKind::prompt);list.Append(box_value(hstring(label)));
    }
    if(!visible_.empty())result_list().SelectedIndex(selected);
    EmptyState().Text(ok?L"No matching prompts. Use + to create one.":L"Encrypted prompts unavailable. Existing data preserved.");
    EmptyState().Visibility(visible_.empty()?Visibility::Visible:Visibility::Collapsed);
    panel_message(L"");
    loading_=false;selection_changed();
}
void MainWindow::reveal_active_tab(){
    Button tabs[]{ClipboardTab(),PinnedTab(),PromptsTab(),RecentTab(),EmojiTab(),KaomojiTab(),SymbolsTab(),GifTab(),SecretsButton()};
    if(section_>=0&&section_<9&&preferences_.visible(static_cast<unsigned>(section_)))
        tabs[section_].StartBringIntoView();
}
void MainWindow::sync_tabs(){
    Button tabs[]{ClipboardTab(),PinnedTab(),PromptsTab(),RecentTab(),EmojiTab(),KaomojiTab(),SymbolsTab(),GifTab(),SecretsButton()};
    Border indicators[]{ClipboardIndicator(),PinnedIndicator(),PromptsIndicator(),RecentIndicator(),EmojiIndicator(),KaomojiIndicator(),SymbolsIndicator(),GifIndicator(),SecretsIndicator()};
    for(int i=0;i<9;++i){
        Automation::AutomationProperties::SetItemStatus(tabs[i],i==section_?L"Selected":L"");
        indicators[i].Visibility(i==section_?Visibility::Visible:Visibility::Collapsed);
    }
    const wchar_t* hints[]{L"Search clipboard",L"Search pinned items",L"Search prompts",L"Search recent items",L"Search emoji",L"Search kaomoji",L"Search symbols",L"Search public-domain GIFs",L"Search secrets"};
    Search().PlaceholderText(search_all_?L"Search all local content":hints[section_]);
    Automation::AutomationProperties::SetName(Search(),Search().PlaceholderText());
    PromptFilters().Visibility(!search_all_&&section_==2?Visibility::Visible:Visibility::Collapsed);
    EmojiCategories().Visibility(!search_all_&&section_==4?Visibility::Visible:Visibility::Collapsed);
    sync_emoji_categories();
    OnlineSearch().Visibility(!search_all_&&section_==7?Visibility::Visible:Visibility::Collapsed);
    set_character_grid(!search_all_&&section_>=4&&section_<=6?section_:0);
}
bool MainWindow::twemoji_grid() const{
    return character_grid_==4&&section_==4&&!search_all_&&preferences_.emoji==1;
}
ListViewBase MainWindow::result_list(){
    if(character_grid_==5)return KaomojiItems().as<ListViewBase>();
    return character_grid_?EmojiItems().as<ListViewBase>():Items().as<ListViewBase>();
}
void MainWindow::set_character_grid(int section){
    if(character_grid_==section)return;
    // Fixed controls: no runtime template or items-panel replacement.
    result_list().Items().Clear();
    character_grid_=section;
    Items().Visibility(!section?Visibility::Visible:Visibility::Collapsed);
    EmojiItems().Visibility(section==4||section==6?Visibility::Visible:Visibility::Collapsed);
    KaomojiItems().Visibility(section==5?Visibility::Visible:Visibility::Collapsed);
}
void MainWindow::update_character_tile(size_t index,FrameworkElement const& root){
    if(!character_grid_||index>=visible_.size()||index>=kinds_.size())return;
    const auto* ch=repaste::local_character(kinds_[index],visible_[index]);
    const auto glyph=root.FindName(L"EmojiGlyph").try_as<TextBlock>();
    const auto artwork=root.FindName(L"EmojiArtwork").try_as<Image>();
    if(!ch||!glyph||!artwork)return;
    Automation::AutomationProperties::SetName(root,ch->name);
    ToolTipService::SetToolTip(root,box_value(hstring(ch->name)));
    glyph.FontSize(character_grid_==5?14:30);
    glyph.FontFamily(Media::FontFamily(character_grid_==4?L"Segoe UI Emoji":L"Segoe UI"));
    if(!twemoji_grid()){
        artwork.Source(nullptr);artwork.Visibility(Visibility::Collapsed);
        glyph.Text(ch->value);glyph.Visibility(Visibility::Visible);return;
    }
    const auto found=std::find_if(emoji_tiles_.begin(),emoji_tiles_.end(),[&](const auto& entry){return entry.id==ch->id;});
    const bool loaded=found!=emoji_tiles_.end()&&found->bitmap;
    artwork.Source(loaded?found->bitmap.as<Media::ImageSource>():Media::ImageSource{nullptr});
    artwork.Visibility(loaded?Visibility::Visible:Visibility::Collapsed);
    glyph.Text(found==emoji_tiles_.end()?L"…":L"×");
    glyph.Visibility(loaded?Visibility::Collapsed:Visibility::Visible);
    if(found!=emoji_tiles_.end()&&!loaded)
        ToolTipService::SetToolTip(root,box_value(hstring(std::wstring(ch->name)+L" — Twemoji unavailable")));
}
winrt::fire_and_forget MainWindow::load_emoji_tiles(){
    if(emoji_loading_||!shown_||loading_||!twemoji_grid())co_return;
    auto lifetime=get_strong();
    emoji_loading_=true;
    struct Reset{bool& flag;~Reset(){flag=false;}} reset{emoji_loading_};
    winrt::apartment_context ui;
    while(shown_&&!exiting_&&twemoji_grid()){
        uint64_t id=0;
        for(size_t i=0;i<visible_.size();++i){
            if(!result_list().ContainerFromIndex(static_cast<int>(i)))continue;
            const auto candidate=visible_[i];
            if(std::none_of(emoji_tiles_.begin(),emoji_tiles_.end(),[=](const auto& entry){return entry.id==candidate;})){id=candidate;break;}
        }
        if(!id)break;
        const auto* ch=repaste::local_character(repaste::RecentKind::emoji,id);
        if(!ch)break;
        const auto path=repaste::online::emoji_path(ch->value);
        const auto epoch=results_epoch_;
        repaste::online::Media result;
        co_await winrt::resume_background();
        const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        try{if(SUCCEEDED(com)||com==RPC_E_CHANGED_MODE)result=repaste::online::load(path,false);}catch(...){}
        if(SUCCEEDED(com))CoUninitialize();
        co_await ui;
        if(!shown_||exiting_||!twemoji_grid())break;
        if(epoch!=results_epoch_)continue;
        EmojiTile entry;entry.id=id;
        try{
            if(!result.png.empty()){
                Windows::Storage::Streams::InMemoryRandomAccessStream stream;
                Windows::Storage::Streams::DataWriter writer(stream);
                writer.WriteBytes(result.png);co_await writer.StoreAsync();writer.DetachStream();stream.Seek(0);
                Media::Imaging::BitmapImage bitmap;co_await bitmap.SetSourceAsync(stream);
                entry.bitmap=bitmap;entry.png=std::move(result.png);
            }
        }catch(...){}
        if(!shown_||exiting_||!twemoji_grid())break;
        if(epoch!=results_epoch_)continue;
        emoji_tiles_.push_back(std::move(entry));
        for(size_t i=0;i<visible_.size();++i)if(visible_[i]==id)
            if(auto container=result_list().ContainerFromIndex(static_cast<int>(i)).try_as<ContentControl>())
                if(auto root=container.ContentTemplateRoot().try_as<FrameworkElement>())update_character_tile(i,root);
    }
}
void MainWindow::sync_emoji_categories(){
    for(uint32_t i=0;i<EmojiCategories().Children().Size();++i){
        auto tab=EmojiCategories().Children().GetAt(i).as<Button>();
        const bool selected=static_cast<int>(i)==emoji_category_;
        Automation::AutomationProperties::SetItemStatus(tab,selected?L"Selected":L"");
        auto content=tab.Content().as<Grid>();
        content.Children().GetAt(1).as<Border>().Visibility(selected?Visibility::Visible:Visibility::Collapsed);
    }
}
void MainWindow::render_extra(){
    if(loading_)return;
    loading_=true;sync_tabs();
    auto list=result_list().Items();++results_epoch_;list.Clear();visible_.clear();pins_.clear();kinds_.clear();
    const std::wstring q=Search().Text().c_str();
    using repaste::RecentKind;
    auto add=[&](RecentKind kind,uint64_t id,bool pinned,const std::wstring& label){
        visible_.push_back(id);pins_.push_back(pinned);kinds_.push_back(kind);list.Append(box_value(hstring(label)));
    };
    auto add_character=[&](const repaste::LocalCharacter& ch){
        if(repaste::matches(ch.value,q)||repaste::matches(ch.name,q)||repaste::matches(ch.category,q))
            add(ch.kind,ch.id,false,character_grid_?std::wstring(ch.value):std::wstring(ch.value)+L"   "+ch.name+L"  ·  "+ch.category);
    };
    if(section_==3){
        for(const auto& ref:recent_.entries()){
            if(ref.kind==RecentKind::clipboard){
                const auto& history=core::clipboard_items();
                const auto found=std::find_if(history.begin(),history.end(),[&](const auto& item){return item.id==ref.id;});
                if(found==history.end())continue;
                const wchar_t* type=found->image()?L"Image":found->rich()?L"Formatted text":L"Text";
                if(!repaste::matches(found->text,q)&&!repaste::matches(type,q))continue;
                std::wstring label=std::wstring(type)+L"  ·  "+found->text.substr(0,240);
                if(found->text.empty())label+=std::to_wstring((found->bytes()+1023)/1024)+L" KiB";
                add(ref.kind,ref.id,found->pinned,label);
            }else if(ref.kind==RecentKind::prompt){
                if(!ensure_prompts())continue;
                const auto p=std::find_if(prompts_.begin(),prompts_.end(),[&](const auto& item){return item.id==ref.id&&item.created==ref.generation;});
                if(p!=prompts_.end()&&matches_prompt(*p,q))add(ref.kind,ref.id,false,L"Prompt  ·  "+p->title+L"\n"+p->text.substr(0,160));
            }else if(const auto* ch=repaste::local_character(ref.kind,ref.id))add_character(*ch);
        }
    }else{
        const auto kind=section_==4?RecentKind::emoji:section_==5?RecentKind::kaomoji:RecentKind::symbol;
        if(character_grid_==4&&emoji_category_==1){
            for(const auto& ref:recent_.entries())
                if(ref.kind==RecentKind::emoji)
                    if(const auto* ch=repaste::local_character(ref.kind,ref.id))add_character(*ch);
        }else{
            constexpr const wchar_t* categories[]{L"",L"",L"Faces",L"People",L"Nature",L"Food",L"Activities",L"Objects and hearts"};
            for(const auto& ch:repaste::local_characters)
                if(ch.kind==kind&&(character_grid_!=4||emoji_category_==0||std::wstring_view(ch.category)==categories[emoji_category_]))
                    add_character(ch);
        }
    }
    if(!visible_.empty())result_list().SelectedIndex(0);
    EmptyState().Text(section_==3?L"No recent items. Use content from RePaste first.":
        character_grid_==4&&emoji_category_==1?L"No recent emoji.":L"No matching characters.");
    EmptyState().Visibility(visible_.empty()?Visibility::Visible:Visibility::Collapsed);
    panel_message(twemoji_grid()?L"Twemoji · Twitter and contributors · CC BY 4.0":L"");
    loading_=false;selection_changed();
}

void MainWindow::set_search_all(bool enabled){
    numbered_id_=0;
    if(!shown_||search_all_==enabled)return;
    search_all_=enabled;plain_id_=0;clear_media();gifs_.clear();
    core::refresh_view();Search().Focus(FocusState::Programmatic);
}
void MainWindow::render_all(){
    if(loading_)return;
    const auto old_id=row_id();const auto old_kind=selected_kind();
    loading_=true;sync_tabs();
    auto list=result_list().Items();++results_epoch_;list.Clear();visible_.clear();pins_.clear();kinds_.clear();
    using repaste::RecentKind;
    const std::wstring q=Search().Text().c_str();
    int selected=0;
    auto add=[&](RecentKind kind,uint64_t id,bool pinned,const std::wstring& label){
        if(kind==old_kind&&id==old_id)selected=static_cast<int>(visible_.size());
        visible_.push_back(id);pins_.push_back(pinned);kinds_.push_back(kind);list.Append(box_value(hstring(label)));
    };
    // Only canonical local sources. Never inspect the vault, recent references or online results.
    bool prompts_available=true;
    if(!q.empty()){
        for(const auto& item:core::clipboard_items()){
            const wchar_t* type=item.image()?L"Image":item.rich()?L"Formatted text":L"Text";
            if(!repaste::matches(item.text,q)&&!repaste::matches(type,q))continue;
            std::wstring label=L"Clipboard · ";
            label+=type;label+=L"  ";label+=item.text.substr(0,240);
            if(item.text.empty())label+=std::to_wstring((item.bytes()+1023)/1024)+L" KiB";
            add(RecentKind::clipboard,item.id,item.pinned,label);
        }
        prompts_available=ensure_prompts();
        if(prompts_available)for(const auto& p:prompts_){
            if(matches_prompt(p,q))add(RecentKind::prompt,p.id,false,L"AI Prompt · "+p.title+L"  "+p.category+L"\n"+p.text.substr(0,160));
        }
        for(const auto& ch:repaste::local_characters){
            if(repaste::matches(ch.value,q)||repaste::matches(ch.name,q)||repaste::matches(ch.category,q)){
                const wchar_t* name=ch.kind==RecentKind::emoji?L"Emoji":ch.kind==RecentKind::kaomoji?L"Kaomoji":L"Symbol";
                add(ch.kind,ch.id,false,std::wstring(name)+L" · "+ch.value+L"  "+ch.name);
            }
        }
    }
    if(!visible_.empty())result_list().SelectedIndex(selected);
    EmptyState().Text(q.empty()?L"Type to search local content. Secrets and online media are excluded.":L"No matching local content.");
    EmptyState().Visibility(visible_.empty()?Visibility::Visible:Visibility::Collapsed);
    panel_message(prompts_available?L"":L"Prompts unavailable");
    loading_=false;selection_changed();
}

void MainWindow::transfer(bool copy_only,bool plain) {
    if(!search_all_&&section_==7){copy_online(copy_only);return;}
    using repaste::RecentKind;
    const auto id=row_id();const auto kind=selected_kind();
    if(!id)return;
    if(kind==RecentKind::clipboard){
        if(core::paste(copy_only,plain))recent_.record(kind,id);
    }else if(kind==RecentKind::prompt){
        const auto found=std::find_if(prompts_.begin(),prompts_.end(),[=](const auto& p){return p.id==id;});
        if(found!=prompts_.end()&&core::paste_text(found->text,copy_only))recent_.record(kind,id,found->created);
    }else if(const auto* ch=repaste::local_character(kind,id)){
        const bool ok=kind==RecentKind::emoji&&!copy_only?core::insert_unicode(ch->value):core::paste_text(ch->value,copy_only);
        if(ok)recent_.record(kind,id);
    }
}

void MainWindow::clear_media(){
    ++media_epoch_;media_id_=0;media_={};
    if(media_bitmap_){media_bitmap_.Stop();media_bitmap_=nullptr;}
    set_card_preview(nullptr);
}
void MainWindow::render_gifs(){
    if(loading_)return;
    const auto previous=row_id();
    loading_=true;sync_tabs();auto list=result_list().Items();++results_epoch_;list.Clear();visible_.clear();pins_.clear();kinds_.clear();
    for(size_t i=0;i<gifs_.size();++i){
        visible_.push_back(i+1);pins_.push_back(false);kinds_.push_back(repaste::RecentKind{});list.Append(box_value(hstring(gifs_[i].title)));
    }
    if(!gifs_.empty())result_list().SelectedIndex(previous&&previous<=gifs_.size()?static_cast<int>(previous-1):0);
    EmptyState().Text(L"Search Wikimedia Commons. Only public-domain and CC0 GIFs are shown.");
    EmptyState().Visibility(gifs_.empty()?Visibility::Visible:Visibility::Collapsed);
    if(!online_busy_)panel_message(L"");
    loading_=false;selection_changed();
}
winrt::fire_and_forget MainWindow::search_online(){
    auto lifetime=get_strong();
    if(!shown_||search_all_||section_!=7||online_busy_)co_return;
    const std::wstring query=Search().Text().c_str();
    if(query.empty()||query.size()>120){panel_message(L"Enter a search of 1–120 characters.");co_return;}
    clear_media();gifs_.clear();render_gifs();online_busy_=true;
    const auto epoch=media_epoch_;panel_message(L"Searching…");
    std::vector<repaste::online::Gif> results;
    winrt::apartment_context ui;co_await winrt::resume_background();
    try{results=repaste::online::search_gifs(query);}catch(...){}
    co_await ui;online_busy_=false;
    if(exiting_||!shown_||section_!=7||epoch!=media_epoch_)co_return;
    gifs_=std::move(results);render_gifs();
    if(gifs_.empty())panel_message(L"No eligible GIFs or provider unavailable.");
}
winrt::fire_and_forget MainWindow::preview_online(){
    auto lifetime=get_strong();
    const bool gif=section_==7;
    const auto id=row_id();
    if(!shown_||search_all_||online_busy_||!id||(!gif&&(section_!=4||preferences_.emoji!=1)))co_return;
    std::wstring path;
    if(gif){if(id>gifs_.size())co_return;path=gifs_[size_t(id-1)].path;}
    else {const auto* ch=repaste::local_character(repaste::RecentKind::emoji,id);if(!ch)co_return;path=repaste::online::emoji_path(ch->value);}
    clear_media();online_busy_=true;media_id_=id;
    const auto epoch=media_epoch_;panel_message(L"Loading preview…");
    repaste::online::Media result;
    winrt::apartment_context ui;co_await winrt::resume_background();
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try{if(SUCCEEDED(com)||com==RPC_E_CHANGED_MODE)result=repaste::online::load(path,gif);}catch(...){}
    if(SUCCEEDED(com))CoUninitialize();
    co_await ui;
    if(exiting_||!shown_||epoch!=media_epoch_||id!=row_id()){online_busy_=false;co_return;}
    if(result.png.empty()){online_busy_=false;panel_message(L"Image unavailable or exceeds preview limits.");co_return;}
    try{
        auto const& bytes=gif?result.gif:result.png;
        Windows::Storage::Streams::InMemoryRandomAccessStream stream;
        Windows::Storage::Streams::DataWriter writer(stream);
        writer.WriteBytes(bytes);co_await writer.StoreAsync();writer.DetachStream();stream.Seek(0);
        Media::Imaging::BitmapImage bitmap;bitmap.AutoPlay(false);co_await bitmap.SetSourceAsync(stream);
        if(exiting_||!shown_||epoch!=media_epoch_||id!=row_id()){online_busy_=false;co_return;}
        media_=std::move(result);media_id_=id;media_bitmap_=bitmap;
        set_card_preview(bitmap);
        if(gif&&Windows::UI::ViewManagement::UISettings().AnimationsEnabled())bitmap.Play();
        panel_message(gif?L"Wikimedia Commons · public domain / CC0":L"Twemoji · Twitter and contributors · CC BY 4.0");
    }catch(...){if(shown_&&epoch==media_epoch_)panel_message(L"Could not display preview.");}
    online_busy_=false;
}
void MainWindow::copy_online(bool copy_only){
    const auto id=row_id();
    if(!id)return;
    if(twemoji_grid()){
        const auto found=std::find_if(emoji_tiles_.begin(),emoji_tiles_.end(),[=](const auto& entry){return entry.id==id;});
        if(found==emoji_tiles_.end()||found->png.empty()){panel_message(L"Twemoji artwork is not available yet.");return;}
        core::paste_media(found->png,{},true);return;
    }
    if(media_id_!=id||media_.png.empty()){preview_online();return;}
    core::paste_media(media_.png,media_.gif,copy_only);
}


void MainWindow::initialize_preferences(){
    preferences_valid_=repaste::load_ui_preferences(preferences_);
    apply_preferences();
    if(!core::apply_shortcuts(shortcuts_for(preferences_))){
        panel_message(L"Configured shortcut unavailable. Use Ctrl+Alt+V and check Settings.");
    }
}
void MainWindow::apply_preferences(){
    preference_loading_=true;
    const auto theme=preferences_.theme==1?ElementTheme::Light:preferences_.theme==2?ElementTheme::Dark:ElementTheme::Default;
    Root().RequestedTheme(theme);vault_.theme(theme);
    if(manager_root_)manager_root_.RequestedTheme(theme);
    if(settings_root_)settings_root_.RequestedTheme(theme);
    const bool was_loading=loading_;loading_=true;
    auto children=TabStrip().Children();
    UIElement tabs[]{ClipboardTab(),PinnedTab(),PromptsTab(),RecentTab(),EmojiTab(),KaomojiTab(),SymbolsTab(),GifTab(),SecretsButton()};
    children.Clear();
    for(auto id:preferences_.order)if(preferences_.visible(id))children.Append(tabs[id]);
    loading_=was_loading;preference_loading_=false;
}
bool MainWindow::prepare_open(int requested_section){
    const auto id=requested_section>=0&&preferences_.visible(static_cast<unsigned>(requested_section))?
        requested_section:static_cast<int>(preferences_.default_section);
    search_all_=false;loading_=true;SearchAll().IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());loading_=false;
    section_=id;prompt_section_=section_==2;return section_==1;
}
void MainWindow::open_secret_panel(HWND,HWND,DWORD,DWORD){
    if(!preferences_.visible(8)||vault_.busy())return;
    if(section_==8&&vault_.active()){core::dismiss();return;}
    show_secrets();
}
void MainWindow::show_secrets(std::wstring pending){
    struct Wipe{std::wstring& value;~Wipe(){repaste::vault_crypto::wipe(value);}} wipe{pending};
    if(!preferences_.visible(8)||vault_.busy())return;
    if(vault_.active()&&pending.empty())return;
    if(pending.size()>16384||pending.find(L'\0')!=std::wstring::npos)return;
    const auto destination=core::secret_target();
    if(card_menu_)card_menu_.Hide();
    clear_media();gifs_.clear();search_all_=false;section_=8;prompt_section_=false;plain_id_=numbered_id_=0;
    loading_=true;++results_epoch_;
    result_list().Items().Clear();visible_.clear();pins_.clear();kinds_.clear();Search().Text(L"");
    SearchAll().IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());
    loading_=false;panel_message(L"");sync_tabs();
    SearchRow().Visibility(Visibility::Collapsed);ResultsRow().Visibility(Visibility::Collapsed);
    SecretsHost().Visibility(Visibility::Visible);
    auto resources=Root().Resources();
    vault_.show(SecretsHost(),hwnd_,Root().RequestedTheme(),destination,
        resources.Lookup(box_value(L"SecretCardTemplate")).as<DataTemplate>(),
        resources.Lookup(box_value(L"SecretCardContainer")).as<Style>(),pending);
    reveal_active_tab();
}
void MainWindow::navigate_section(int delta){
    const auto& order=preferences_.order;
    const auto it=std::find(order.begin(),order.end(),static_cast<DWORD>(section_));
    int i=it==order.end()?0:static_cast<int>(it-order.begin());
    for(int count=0;count<9;++count){i=(i+delta+9)%9;if(preferences_.visible(order[size_t(i)])){select_section(static_cast<int>(order[size_t(i)]));return;}}
}
void MainWindow::numbered_section(unsigned index){
    unsigned n=0;for(auto id:preferences_.order)if(preferences_.visible(id)){if(n++==index){select_section(static_cast<int>(id));return;}}
}
void MainWindow::open_settings(){
    core::dismiss();
    if(!manager_){ensure_prompts();build_manager();}
    manager_visible_=false;++draft_epoch_;request_attachment_preview();
    settings_visible_=true;settings_page();manager_.Activate();
}
void MainWindow::settings_page(){
    auto draft=std::make_shared<repaste::UiPreferences>(preferences_);
    const auto clip=core::clipboard_settings();
    const auto resources=Root().Resources();
    const auto card_style=resources.Lookup(box_value(L"SettingsCard")).as<Style>();
    const auto description_style=resources.Lookup(box_value(L"SettingsDescription")).as<Style>();
    Grid root;root.RequestedTheme(Root().RequestedTheme());
    RowDefinition nav_row;nav_row.Height(GridLength{1,GridUnitType::Star});root.RowDefinitions().Append(nav_row);
    NavigationView nav;nav.PaneDisplayMode(NavigationViewPaneDisplayMode::Auto);
    nav.OpenPaneLength(208);nav.CompactPaneLength(48);nav.ExpandedModeThresholdWidth(760);nav.CompactModeThresholdWidth(600);
    nav.IsSettingsVisible(false);nav.IsBackButtonVisible(NavigationViewBackButtonVisible::Collapsed);
    TextBlock pane_title;pane_title.Text(L"Settings");pane_title.FontSize(20);
    pane_title.FontWeight(Windows::UI::Text::FontWeights::SemiBold());pane_title.Margin(Thickness{12,0,0,0});
    nav.PaneHeader(pane_title);
    Button back;back.Content(box_value(L"AI Prompts"));back.HorizontalAlignment(HorizontalAlignment::Stretch);
    back.Margin(Thickness{8,8,8,12});Automation::AutomationProperties::SetName(back,L"Open AI Prompts");
    nav.PaneFooter(back);
    constexpr const wchar_t* names[]{L"Appearance",L"Quick Panel",L"Clipboard",L"Shortcuts & startup",L"Backup & restore"};
    constexpr const wchar_t* glyphs[]{L"\uE790",L"\uE8A9",L"\uE77F",L"\uE765",L"\uE74E"};
    constexpr const wchar_t* descriptions[]{
        L"Choose how RePaste looks and which emoji artwork it displays.",
        L"Choose the default tab, visible tabs and their order.",
        L"Control history limits, previews and applications excluded from capture.",
        L"Configure keyboard shortcuts and Windows sign-in behavior.",
        L"Protect and transfer your saved RePaste data."
    };
    std::array<StackPanel,5> pages;
    std::array<NavigationViewItem,5> nav_items;
    StackPanel page_host;
    for(size_t i=0;i<pages.size();++i){
        auto item=nav_items[i];item.Content(box_value(names[i]));
        FontIcon icon;icon.FontFamily(Media::FontFamily(L"Segoe Fluent Icons"));icon.Glyph(glyphs[i]);item.Icon(icon);
        nav.MenuItems().Append(item);
        auto page=pages[i];page.Spacing(8);page.MaxWidth(760);
        page.HorizontalAlignment(HorizontalAlignment::Stretch);
        TextBlock title;title.Text(names[i]);title.FontSize(28);
        title.FontWeight(Windows::UI::Text::FontWeights::SemiBold());page.Children().Append(title);
        TextBlock description;description.Style(description_style);description.Text(descriptions[i]);description.Margin(Thickness{0,0,0,12});
        page.Children().Append(description);
        page.Visibility(i==0?Visibility::Visible:Visibility::Collapsed);page_host.Children().Append(page);
    }
    auto note=[&](StackPanel const& page,const wchar_t* value){
        TextBlock t;t.Style(description_style);t.Text(value);page.Children().Append(t);
    };
    auto heading=[&](StackPanel const& page,const wchar_t* value){
        TextBlock t;t.Text(value);t.FontSize(16);t.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
        t.Margin(Thickness{0,8,0,0});page.Children().Append(t);
    };
    auto card=[&](StackPanel const& page,const wchar_t* title,const wchar_t* detail,FrameworkElement const& control){
        Border border;border.Style(card_style);
        Grid row;row.ColumnSpacing(16);
        ColumnDefinition label;label.Width(GridLength{1,GridUnitType::Star});row.ColumnDefinitions().Append(label);
        ColumnDefinition field;field.Width(GridLength{1,GridUnitType::Auto});row.ColumnDefinitions().Append(field);
        StackPanel text;text.Spacing(4);text.VerticalAlignment(VerticalAlignment::Center);
        TextBlock name;name.Text(title);name.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
        name.TextWrapping(TextWrapping::Wrap);text.Children().Append(name);
        if(*detail){TextBlock description;description.Style(description_style);description.Text(detail);text.Children().Append(description);}
        row.Children().Append(text);
        control.VerticalAlignment(VerticalAlignment::Center);control.MaxWidth(220);
        Automation::AutomationProperties::SetName(control,title);
        Grid::SetColumn(control,1);row.Children().Append(control);
        border.Child(row);page.Children().Append(border);
    };
    auto block=[&](StackPanel const& page){
        Border border;border.Style(card_style);StackPanel panel;panel.Spacing(8);border.Child(panel);page.Children().Append(border);return panel;
    };
    auto combo=[&](StackPanel const& page,const wchar_t* title,const wchar_t* detail,std::initializer_list<const wchar_t*> options,int selected){
        ComboBox box;box.Width(168);for(auto value:options)box.Items().Append(box_value(value));
        box.SelectedIndex(selected);card(page,title,detail,box);return box;
    };
    auto number=[&](StackPanel const& page,const wchar_t* title,const wchar_t* detail,UINT value){
        NumberBox box;box.Width(136);box.Value(value);box.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Inline);
        card(page,title,detail,box);return box;
    };
    auto toggle_card=[&](StackPanel const& page,const wchar_t* title,const wchar_t* detail,bool enabled){
        ToggleSwitch toggle;toggle.IsOn(enabled);card(page,title,detail,toggle);return toggle;
    };
    auto theme=combo(pages[0],L"App theme",L"Follow Windows, or choose light or dark appearance.",{L"System",L"Light",L"Dark"},draft->theme);
    auto emoji=combo(pages[0],L"Emoji package",L"Artwork shown in the Emoji panel.",{L"Windows Emoji",L"Twemoji"},draft->emoji);

    // Keep the same draft and controls alive while navigating between pages.
    ComboBox default_box;default_box.Width(168);
    card(pages[1],L"Default tab",L"Section shown when the Quick Panel opens.",default_box);
    heading(pages[1],L"Visible tabs and order");
    auto layout=block(pages[1]);
    note(layout,L"Select a tab to show, hide or reorder it. At least one regular tab must remain visible.");
    ListView list;list.SelectionMode(ListViewSelectionMode::Single);list.Padding(Thickness{0,0,0,0});
    Automation::AutomationProperties::SetName(list,L"Quick Panel tabs");layout.Children().Append(list);
    auto refresh=[draft,list,default_box](){
        const int previous=list.SelectedIndex();list.Items().Clear();default_box.Items().Clear();
        int selected=-1;
        for(size_t i=0;i<draft->order.size();++i){
            const auto id=draft->order[i];
            list.Items().Append(box_value(hstring(std::wstring(draft->visible(id)?L"Visible  ·  ":L"Hidden  ·  ")+repaste::section_names[id])));
            if(draft->visible(id)&&id!=8){
                if(id==draft->default_section)selected=static_cast<int>(default_box.Items().Size());
                default_box.Items().Append(box_value(hstring(repaste::section_names[id])));
            }
        }
        list.SelectedIndex(previous>=0?previous:0);
        default_box.SelectedIndex(selected>=0?selected:0);
    };
    refresh();
    auto remember_default=[draft,default_box](){
        const int index=default_box.SelectedIndex();int n=0;
        for(auto id:draft->order)if(draft->visible(id)&&id!=8){if(n++==index){draft->default_section=id;return;}}
    };

    StackPanel actions;actions.Orientation(Orientation::Horizontal);actions.Spacing(8);layout.Children().Append(actions);
    Button up;up.Content(box_value(L"Move up"));actions.Children().Append(up);
    Button down;down.Content(box_value(L"Move down"));actions.Children().Append(down);
    Button toggle;toggle.Content(box_value(L"Hide"));actions.Children().Append(toggle);
    Button reset;reset.Content(box_value(L"Reset tab layout"));reset.HorizontalAlignment(HorizontalAlignment::Left);layout.Children().Append(reset);
    auto update_actions=[draft,up,down,toggle](int index){
        const bool selected=index>=0&&index<9;
        up.IsEnabled(selected&&index>0);down.IsEnabled(selected&&index<8);toggle.IsEnabled(selected);
        toggle.Content(box_value(selected&&draft->visible(draft->order[size_t(index)])?L"Hide":L"Show"));
    };
    list.SelectionChanged([update_actions](Windows::Foundation::IInspectable const& sender,auto const&){
        update_actions(sender.as<ListView>().SelectedIndex());
    });update_actions(list.SelectedIndex());
    auto move=[draft,list,refresh,remember_default](int delta){
        const int i=list.SelectedIndex(),j=i+delta;if(i<0||j<0||j>=9)return;remember_default();
        std::swap(draft->order[size_t(i)],draft->order[size_t(j)]);refresh();list.SelectedIndex(j);
    };
    up.Click([move](auto const&,auto const&){move(-1);});down.Click([move](auto const&,auto const&){move(1);});
    toggle.Click([draft,list,refresh,remember_default](auto const&,auto const&){
        const int i=list.SelectedIndex();if(i<0||i>=9)return;remember_default();
        const auto id=draft->order[size_t(i)];const auto next=draft->hidden^(1u<<id);
        if((next&255u)==255u)return; // Keep a usable ordinary default section.
        draft->hidden=next;
        if(!draft->visible(draft->default_section))for(auto section:draft->order)if(section!=8&&draft->visible(section)){draft->default_section=section;break;}
        refresh();
    });
    reset.Click([draft,refresh](auto const&,auto const&){repaste::UiPreferences defaults;draft->order=defaults.order;draft->hidden=0;draft->default_section=0;refresh();});

    auto count=number(pages[2],L"Maximum unpinned items",L"Pinned entries are kept outside the ordinary item limit.",clip.count);
    count.Minimum(1);count.Maximum(repaste::max_items);
    auto storage=number(pages[2],L"Storage limit (MiB)",L"Maximum storage for clipboard history.",clip.megabytes);
    storage.Minimum(1);storage.Maximum(repaste::max_history_bytes/(1024*1024));
    note(pages[2],L"Reducing these limits may permanently remove unpinned history. Pinned items are kept.");
    auto thumbs=toggle_card(pages[2],L"Image thumbnails",L"Show image previews in clipboard history.",clip.thumbnails);
    heading(pages[2],L"Excluded applications");
    auto exclusions=block(pages[2]);
    note(exclusions,L"Clipboard changes from these applications are not captured. Enter one executable name per line.");
    TextBox excluded;excluded.AcceptsReturn(true);excluded.MaxLength(4096);excluded.MinHeight(100);
    excluded.TextWrapping(TextWrapping::Wrap);excluded.Text(hstring(clip.exclusions));
    Automation::AutomationProperties::SetName(excluded,L"Excluded application executable names");exclusions.Children().Append(excluded);

    heading(pages[3],L"Windows shortcuts");
    auto winv=toggle_card(pages[3],L"Replace Win+V",L"Open RePaste instead of Windows clipboard history.",draft->replace_winv!=0);
    auto replace_emoji=toggle_card(pages[3],L"Replace Win+. / Win+;",L"Open RePaste instead of the Windows emoji panel.",draft->replace_emoji!=0);
    heading(pages[3],L"RePaste shortcuts");
    auto shortcut=[&](const wchar_t* title,DWORD key){
        ComboBox box;box.Width(168);box.Items().Append(box_value(L"Disabled"));
        int selected=0;
        for(wchar_t ch=L'A';ch<=L'Z';++ch){if(ch==L'V')continue;
            if(key==static_cast<DWORD>(ch))selected=static_cast<int>(box.Items().Size());
            box.Items().Append(box_value(hstring(std::wstring(L"Ctrl+Alt+")+ch)));
        }
        box.SelectedIndex(selected);card(pages[3],title,L"",box);return box;
    };
    auto prompts_key=shortcut(L"AI Prompts",draft->prompts_key);
    auto secrets_key=shortcut(L"Secrets",draft->secrets_key);
    heading(pages[3],L"Startup");
    auto startup=toggle_card(pages[3],L"Start with Windows",L"Launch RePaste when you sign in.",core::startup_enabled());

    Button backup_button;backup_button.Content(box_value(L"Create backup"));
    card(pages[4],L"Create encrypted backup",L"Save selected sections to a password-protected file.",backup_button);
    Button restore_button;restore_button.Content(box_value(L"Restore backup"));
    card(pages[4],L"Restore from backup",L"Review the sections before replacing existing data.",restore_button);
    note(pages[4],L"Backup uses saved settings. Restore requires confirmation and closes RePaste when successful.");

    Grid content;content.Padding(Thickness{24,16,24,16});content.RowSpacing(12);
    RowDefinition body;body.Height(GridLength{1,GridUnitType::Star});content.RowDefinitions().Append(body);
    RowDefinition bottom;bottom.Height(GridLength{1,GridUnitType::Auto});content.RowDefinitions().Append(bottom);
    ScrollViewer scroll;scroll.HorizontalScrollMode(ScrollMode::Disabled);
    scroll.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);scroll.VerticalScrollMode(ScrollMode::Enabled);
    scroll.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);scroll.HorizontalContentAlignment(HorizontalAlignment::Stretch);
    scroll.Content(page_host);content.Children().Append(scroll);
    Grid footer;footer.ColumnSpacing(12);footer.Padding(Thickness{0,8,0,0});
    ColumnDefinition message_column;message_column.Width(GridLength{1,GridUnitType::Star});footer.ColumnDefinitions().Append(message_column);
    ColumnDefinition save_column;save_column.Width(GridLength{1,GridUnitType::Auto});footer.ColumnDefinitions().Append(save_column);
    TextBlock status;status.TextWrapping(TextWrapping::Wrap);status.VerticalAlignment(VerticalAlignment::Center);
    if(!preferences_valid_)status.Text(L"Preferences could not be loaded. Saving will replace them.");
    else status.Text(L"Save to apply your changes.");
    footer.Children().Append(status);
    Button save;save.Content(box_value(L"Save settings"));save.VerticalAlignment(VerticalAlignment::Center);
    Grid::SetColumn(save,1);footer.Children().Append(save);Grid::SetRow(footer,1);content.Children().Append(footer);
    nav.Content(content);root.Children().Append(nav);
    nav.SelectionChanged([pages,nav_items,scroll](auto const& sender,auto const&){
        const auto selected=sender.SelectedItem().template try_as<NavigationViewItem>();
        for(size_t i=0;i<pages.size();++i)pages[i].Visibility(selected==nav_items[i]?Visibility::Visible:Visibility::Collapsed);
        scroll.ChangeView(nullptr,box_value(0.0).as<Windows::Foundation::IReference<double>>(),nullptr,true);
    });
    nav.SelectedItem(nav_items[0]);
    backup_button.Click([this,status](auto const&,auto const&){create_backup(status);});
    restore_button.Click([this,status](auto const&,auto const&){restore_backup(status);});
    back.Click([this](auto const&,auto const&){open_manager();});
    save.Click([this,draft,theme,emoji,count,storage,thumbs,excluded,winv,replace_emoji,prompts_key,secrets_key,startup,status,remember_default](auto const&,auto const&){
        remember_default();
        auto next=*draft;next.theme=static_cast<DWORD>(theme.SelectedIndex());next.emoji=static_cast<DWORD>(emoji.SelectedIndex());
        next.replace_winv=winv.IsOn()?1:0;
        next.replace_emoji=replace_emoji.IsOn()?1:0;
        auto key=[](int index)->DWORD{if(index<=0||index>25)return 0;DWORD ch=static_cast<DWORD>('A'+index-1);return ch>='V'?ch+1:ch;};
        next.prompts_key=key(prompts_key.SelectedIndex());next.secrets_key=key(secrets_key.SelectedIndex());
        if(!next.valid()){status.Text(L"Keep the default section visible, disable shortcuts for hidden tabs, and choose distinct shortcut keys.");return;}
        const double n=count.Value(),mb=storage.Value();
        if(!(n>=1&&n<=repaste::max_items&&mb>=1&&mb<=repaste::max_history_bytes/(1024*1024))||
            n!=static_cast<UINT>(n)||mb!=static_cast<UINT>(mb)){status.Text(L"Enter whole numbers within the limits.");return;}
        repaste::Settings clipboard;clipboard.count=static_cast<UINT>(n);clipboard.megabytes=static_cast<UINT>(mb);
        clipboard.thumbnails=thumbs.IsOn();clipboard.exclusions=excluded.Text().c_str();
        const auto old=preferences_;
        const bool requested=startup.IsOn(),previous=core::startup_enabled();
        if(!core::apply_shortcuts(shortcuts_for(next))){status.Text(L"Shortcut unavailable. Choose another key.");return;}
        if(!repaste::save_ui_preferences(next)){core::apply_shortcuts(shortcuts_for(old));status.Text(L"Could not save preferences.");return;}
        if(requested!=previous&&!core::set_startup(requested)){
            repaste::save_ui_preferences(old);core::apply_shortcuts(shortcuts_for(old));status.Text(L"Could not update Windows startup.");return;
        }
        if(!core::apply_clipboard_settings(clipboard)){
            if(requested!=previous)core::set_startup(previous);
            repaste::save_ui_preferences(old);core::apply_shortcuts(shortcuts_for(old));status.Text(L"Could not save clipboard settings.");return;
        }
        preferences_=next;preferences_valid_=true;apply_preferences();status.Text(L"Settings saved.");
    });
    // Make edits after a successful save visible without changing the
    // existing explicit, validated save operation.
    const auto changed=[status](auto const&,auto const&){status.Text(L"Unsaved changes");};
    for(const auto& box:{theme,emoji,default_box,prompts_key,secrets_key})box.SelectionChanged(changed);
    for(const auto& box:{count,storage})box.ValueChanged(changed);
    for(const auto& box:{winv,replace_emoji,thumbs,startup})box.Toggled(changed);
    excluded.TextChanged(changed);
    for(const auto& button:{up,down,toggle,reset})button.Click(changed);
    settings_root_=root;manager_.Title(L"RePaste — Settings");manager_.Content(root);
}


winrt::fire_and_forget MainWindow::create_backup(TextBlock status){
    auto lifetime=get_strong();
    if(backup_busy_||exiting_)co_return;
    backup_busy_=true;
    struct Reset { bool& busy; ~Reset(){busy=false;} } reset{backup_busy_};
    try {
        ContentDialog dialog;dialog.XamlRoot(manager_.Content().as<FrameworkElement>().XamlRoot());
        dialog.Title(box_value(L"Create encrypted backup"));
        dialog.PrimaryButtonText(L"Choose file");dialog.CloseButtonText(L"Cancel");
        StackPanel panel;panel.Spacing(8);
        TextBlock hint;hint.Text(L"Choose sections to include. Saved settings and saved prompts are used. Protected Secrets require local authentication. Choose a new file; existing backups are not overwritten.");
        hint.TextWrapping(TextWrapping::Wrap);panel.Children().Append(hint);
        constexpr const wchar_t* labels[]{L"Clipboard history",L"Pinned items",L"AI Prompts and attachments",L"Secrets",L"Settings"};
        std::array<CheckBox,backup::count> checks;
        for(size_t i=0;i<checks.size();++i){
            checks[i].Content(box_value(labels[i]));
            checks[i].IsChecked(box_value(i!=backup::secrets).as<Windows::Foundation::IReference<bool>>());
            panel.Children().Append(checks[i]);
        }
        PasswordBox password_box,confirm_box;
        password_box.Header(box_value(L"Backup password (at least 12 characters)"));
        confirm_box.Header(box_value(L"Confirm password"));
        for(auto const& field:{password_box,confirm_box}){
            field.MaxLength(256);field.PasswordRevealMode(PasswordRevealMode::Hidden);panel.Children().Append(field);
        }
        dialog.Content(panel);
        const auto result=co_await dialog.ShowAsync();
        std::wstring password=password_box.Password().c_str(),confirmation=confirm_box.Password().c_str();
        struct Wipe { std::wstring& a;std::wstring& b;~Wipe(){repaste::vault_crypto::wipe(a);repaste::vault_crypto::wipe(b);} } wipe{password,confirmation};
        password_box.Password(L"");confirm_box.Password(L"");
        if(result!=ContentDialogResult::Primary||exiting_)co_return;
        if(password.size()<12||password!=confirmation){status.Text(L"Use matching backup passwords of at least 12 characters.");co_return;}
        repaste::vault_crypto::wipe(confirmation);confirmation.clear();
        std::array<bool,backup::count> selected{};
        for(size_t i=0;i<selected.size();++i){auto check=checks[i].IsChecked();selected[i]=check&&check.Value();}
        if(std::none_of(selected.begin(),selected.end(),[](bool value){return value;})){status.Text(L"Select at least one section.");co_return;}
        HWND owner{};manager_.as<IWindowNative>()->get_WindowHandle(&owner);
        winrt::com_ptr<IFileSaveDialog> picker;
        if(FAILED(CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(picker.put())))){
            status.Text(L"Could not open the file picker.");co_return;
        }
        FILEOPENDIALOGOPTIONS options{};
        const COMDLG_FILTERSPEC filter{L"RePaste backup (*.repastebackup)",L"*.repastebackup"};
        if(FAILED(picker->GetOptions(&options))||
           FAILED(picker->SetOptions(options|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_DONTADDTORECENT))||
           FAILED(picker->SetFileTypes(1,&filter))||FAILED(picker->SetDefaultExtension(L"repastebackup"))||
           FAILED(picker->SetFileName(L"RePaste.repastebackup"))){
            status.Text(L"Could not configure the file picker.");co_return;
        }
        const HRESULT picked=picker->Show(owner);
        if(picked==HRESULT_FROM_WIN32(ERROR_CANCELLED)||exiting_)co_return;
        winrt::com_ptr<IShellItem> item;
        PWSTR raw{};
        if(FAILED(picked)||FAILED(picker->GetResult(item.put()))||FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&raw))){
            status.Text(L"Could not select the backup file.");co_return;
        }
        struct FreePath { PWSTR value;~FreePath(){CoTaskMemFree(value);} } free_path{raw};
        const std::filesystem::path path(raw);
        // Snapshot on the owner thread. Only independent copies go to the worker.
        backup::Archive archive;
        if(selected[backup::secrets]){
            if(!co_await vault_.authorize_backup(manager_.Content().as<FrameworkElement>().XamlRoot(),owner)){
                status.Text(L"Secrets authorization cancelled or failed.");co_return;
            }
            if(exiting_||!settings_visible_){vault_.end_backup_access();co_return;}
            if(!vault_.export_backup(archive.sections[backup::secrets])){
                vault_.end_backup_access();status.Text(L"Could not export Secrets.");co_return;
            }
        }
        backup::HistoryData clipboard;
        if(selected[backup::history]||selected[backup::pinned])clipboard.items=core::clipboard_items();
        std::vector<repaste::Prompt> prompts;
        std::vector<std::wstring> categories;
        if(selected[backup::prompts]){
            if(!ensure_prompts()){status.Text(L"Could not read saved prompts.");co_return;}
            prompts=prompts_;categories=categories_;
        }
        backup::SettingsData preferences;
        if(selected[backup::settings]){
            if(!preferences_valid_){status.Text(L"Save valid settings before backing them up.");co_return;}
            preferences.clipboard=core::clipboard_settings();preferences.ui=preferences_;preferences.startup=core::startup_enabled();
        }
        status.Text(L"Creating encrypted backup…");
        winrt::apartment_context ui;
        bool ok=false;
        co_await winrt::resume_background();
        try {
            backup::Bytes file;
            ok=(!selected[backup::history]||backup::encode_history(clipboard.items,false,archive.sections[backup::history]))&&
               (!selected[backup::pinned]||backup::encode_history(clipboard.items,true,archive.sections[backup::pinned]))&&
               (!selected[backup::prompts]||repaste::PromptStore::export_records(prompts,categories,archive.sections[backup::prompts]))&&
               (!selected[backup::settings]||backup::encode_settings(preferences,archive.sections[backup::settings]))&&
               backup::seal(archive,password,file)&&backup::write_new(path,file);
        } catch(...) {}
        repaste::vault_crypto::wipe(password);password.clear();
        archive.clear();
        co_await ui;
        if(!exiting_)status.Text(ok?L"Backup created.":L"Could not create backup. Check file access, free space and whether the file already exists.");
    } catch(...) {
        if(!exiting_)status.Text(L"Could not create backup.");
    }
}


winrt::fire_and_forget MainWindow::restore_backup(TextBlock status){
    auto lifetime=get_strong();
    if(backup_busy_||exiting_)co_return;
    backup_busy_=true;
    struct Reset { bool& busy;~Reset(){busy=false;} } reset{backup_busy_};
    try {
        HWND owner{};manager_.as<IWindowNative>()->get_WindowHandle(&owner);
        winrt::com_ptr<IFileOpenDialog> picker;
        if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(picker.put())))){
            status.Text(L"Could not open the file picker.");co_return;
        }
        FILEOPENDIALOGOPTIONS options{};
        const COMDLG_FILTERSPEC filter{L"RePaste backup (*.repastebackup)",L"*.repastebackup"};
        if(FAILED(picker->GetOptions(&options))||
            FAILED(picker->SetOptions(options|FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_DONTADDTORECENT))||
            FAILED(picker->SetFileTypes(1,&filter))){
            status.Text(L"Could not configure the file picker.");co_return;
        }
        const HRESULT picked=picker->Show(owner);
        if(picked==HRESULT_FROM_WIN32(ERROR_CANCELLED)||exiting_)co_return;
        winrt::com_ptr<IShellItem> item;PWSTR raw{};
        if(FAILED(picked)||FAILED(picker->GetResult(item.put()))||FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&raw))){
            status.Text(L"Could not select the backup file.");co_return;
        }
        struct FreePath { PWSTR value;~FreePath(){CoTaskMemFree(value);} } free_path{raw};
        const std::filesystem::path path(raw);
        ContentDialog password_dialog;password_dialog.XamlRoot(manager_.Content().as<FrameworkElement>().XamlRoot());
        password_dialog.Title(box_value(L"Open backup"));password_dialog.PrimaryButtonText(L"Open");
        password_dialog.CloseButtonText(L"Cancel");
        PasswordBox field;field.Header(box_value(L"Backup password"));field.MaxLength(256);
        field.PasswordRevealMode(PasswordRevealMode::Hidden);password_dialog.Content(field);
        const auto opened=co_await password_dialog.ShowAsync();
        std::wstring password=field.Password().c_str();field.Password(L"");
        struct Wipe { std::wstring& value;~Wipe(){repaste::vault_crypto::wipe(value);} } wipe{password};
        if(opened!=ContentDialogResult::Primary||exiting_)co_return;
        if(password.size()<12){status.Text(L"Enter the backup password.");co_return;}
        status.Text(L"Checking backup…");
        backup::Archive archive;
        std::unique_ptr<backup::Prepared> prepared;
        winrt::apartment_context ui;
        co_await winrt::resume_background();
        try {
            backup::Bytes file;
            if(backup::read_file(path,file)&&backup::unseal(file,password,archive))prepared=backup::prepare(archive);
        } catch(...) {}
        repaste::vault_crypto::wipe(password);password.clear();
        co_await ui;
        if(exiting_||!settings_visible_)co_return;
        if(!prepared){status.Text(L"Could not read backup. Check the password, file and backup version.");co_return;}
        ContentDialog confirm;confirm.XamlRoot(manager_.Content().as<FrameworkElement>().XamlRoot());
        confirm.Title(box_value(L"Restore backup?"));
        confirm.PrimaryButtonText(L"Restore and close");confirm.CloseButtonText(L"Cancel");
        std::wstring summary=L"The following sections will replace their existing data:\n";
        constexpr const wchar_t* labels[]{L"Clipboard history",L"Pinned items",L"AI Prompts and attachments",L"Secrets",L"Settings"};
        for(size_t i=0;i<backup::count;++i)if(archive.has(static_cast<backup::Section>(i))){
            summary+=L"• ";summary+=labels[i];summary+=L"\n";
        }
        summary+=L"\nOther sections are kept. RePaste will close; open it again after restore.";
        if(archive.has(backup::secrets))summary+=L"\nA protected source vault requires the same protection configured and unlocked on this computer.";
        TextBlock note;note.Text(hstring(summary));note.TextWrapping(TextWrapping::Wrap);confirm.Content(note);
        if(co_await confirm.ShowAsync()!=ContentDialogResult::Primary||exiting_||!settings_visible_)co_return;
        backup::Bytes vault_file;
        if(archive.has(backup::secrets)){
            if(!co_await vault_.authorize_backup(manager_.Content().as<FrameworkElement>().XamlRoot(),owner)){
                status.Text(L"Secrets authorization cancelled or failed.");co_return;
            }
            if(exiting_||!settings_visible_){vault_.end_backup_access();co_return;}
            if(!vault_.stage_restore_backup(*prepared,vault_file)){
                vault_.end_backup_access();status.Text(L"Configure the required local vault protection before restoring.");co_return;
            }
        }
        if(!core::restore_and_exit(archive,*prepared,std::move(vault_file)))
            status.Text(L"Restore cannot preserve all existing and restored data within the clipboard limits. No data was changed.");
    } catch(...) {
        if(!exiting_)status.Text(L"Could not restore backup.");
    }
}

void MainWindow::open_prompts(){open_manager();}
void MainWindow::open_manager(std::wstring prefill) {
    core::dismiss();
    ensure_prompts();
    if(!manager_)build_manager();
    settings_visible_=false;manager_.Title(L"RePaste — AI Prompts");manager_.Content(manager_root_);
    manager_visible_=true;
    manager_.Activate();
    refresh_manager();
    request_attachment_preview();
    if(!prefill.empty()&&prompts_ok_){edit_prompt(0);body_.Text(hstring(prefill));}
}
void MainWindow::build_manager() {
    manager_=Window();manager_.Title(L"RePaste — AI Prompts");
    const auto resources=Root().Resources();
    Grid root;root.Padding(Thickness{20,16,20,16});root.ColumnSpacing(16);root.RowSpacing(12);
    root.Style(resources.Lookup(box_value(L"PromptManagerRoot")).as<Style>());
    root.RequestedTheme(Root().RequestedTheme());
    RowDefinition head;head.Height(GridLength{1,GridUnitType::Auto});root.RowDefinitions().Append(head);
    RowDefinition content;content.Height(GridLength{1,GridUnitType::Star});root.RowDefinitions().Append(content);
    ColumnDefinition left;left.Width(GridLength{1,GridUnitType::Star});left.MinWidth(220);root.ColumnDefinitions().Append(left);
    ColumnDefinition right;right.Width(GridLength{1.75,GridUnitType::Star});right.MinWidth(280);root.ColumnDefinitions().Append(right);
    auto row_def=[](Grid const& grid,GridUnitType unit){RowDefinition row;row.Height(GridLength{1,unit});grid.RowDefinitions().Append(row);};
    Grid header;ColumnDefinition ht;ht.Width(GridLength{1,GridUnitType::Star});header.ColumnDefinitions().Append(ht);
    ColumnDefinition ha;ha.Width(GridLength{1,GridUnitType::Auto});header.ColumnDefinitions().Append(ha);
    TextBlock heading;heading.Text(L"AI Prompts");heading.FontSize(28);heading.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
    heading.VerticalAlignment(VerticalAlignment::Center);header.Children().Append(heading);
    Button settings_button=prompt_button(L"\uE713",L"Settings");Grid::SetColumn(settings_button,1);header.Children().Append(settings_button);
    settings_button.Click([this](auto const&,auto const&){open_settings();});
    Grid::SetColumnSpan(header,2);root.Children().Append(header);

    Grid browser;browser.RowSpacing(8);row_def(browser,GridUnitType::Auto);row_def(browser,GridUnitType::Star);
    StackPanel tools;tools.Spacing(8);
    Button add;add.Content(box_value(L"+  New prompt"));add.HorizontalAlignment(HorizontalAlignment::Stretch);tools.Children().Append(add);
    manage_search_=TextBox();manage_search_.PlaceholderText(L"Search prompts");Automation::AutomationProperties::SetName(manage_search_,L"Search prompts");tools.Children().Append(manage_search_);
    Grid filter_row;filter_row.ColumnSpacing(4);
    ColumnDefinition filter_width;filter_width.Width(GridLength{1,GridUnitType::Star});filter_row.ColumnDefinitions().Append(filter_width);
    for(int i=0;i<2;++i){ColumnDefinition col;col.Width(GridLength{1,GridUnitType::Auto});filter_row.ColumnDefinitions().Append(col);}
    category_filter_=ComboBox();category_filter_.MinWidth(0);category_filter_.HorizontalAlignment(HorizontalAlignment::Stretch);
    Automation::AutomationProperties::SetName(category_filter_,L"Filter categories");filter_row.Children().Append(category_filter_);
    manage_favorites_=Primitives::ToggleButton();manage_favorites_.Content(prompt_icon(L"\uE734"));Automation::AutomationProperties::SetName(manage_favorites_,L"Favorites only");
    ToolTipService::SetToolTip(manage_favorites_,box_value(L"Favorites only"));Grid::SetColumn(manage_favorites_,1);filter_row.Children().Append(manage_favorites_);
    Button category_menu=prompt_button(L"\uE712",L"Manage categories");
    MenuFlyout category_actions;
    MenuFlyoutItem create_category;create_category.Text(L"New category");
    MenuFlyoutItem move_category;move_category.Text(L"Rename or move");
    MenuFlyoutItem delete_category;delete_category.Text(L"Delete category");
    category_actions.Items().Append(create_category);category_actions.Items().Append(move_category);category_actions.Items().Append(delete_category);
    category_menu.Flyout(category_actions);Grid::SetColumn(category_menu,2);filter_row.Children().Append(category_menu);tools.Children().Append(filter_row);
    browser.Children().Append(tools);
    manage_list_=ListView();manage_list_.SelectionMode(ListViewSelectionMode::Single);
    manage_list_.ItemTemplate(resources.Lookup(box_value(L"PromptManagerCard")).as<DataTemplate>());
    manage_list_.ItemContainerStyle(resources.Lookup(box_value(L"PromptManagerContainer")).as<Style>());
    manage_list_.ContainerContentChanging([this](auto const&,ContainerContentChangingEventArgs const& args){
        if(args.InRecycleQueue())return;
        const int i=args.ItemIndex();if(i<0||size_t(i)>=manage_ids_.size())return;
        const auto p=std::find_if(prompts_.begin(),prompts_.end(),[&](const auto& item){return item.id==manage_ids_[size_t(i)];});
        if(p==prompts_.end())return;
        if(auto view=args.ItemContainer().ContentTemplateRoot().try_as<FrameworkElement>()){
            view.FindName(L"ManagerPromptTitle").as<TextBlock>().Text(hstring(p->title));
            view.FindName(L"ManagerPromptCategory").as<TextBlock>().Text(p->category.empty()?hstring(L"Uncategorized"):hstring(p->category));
            view.FindName(L"ManagerPromptStar").as<FontIcon>().Visibility(p->favorite?Visibility::Visible:Visibility::Collapsed);
        }
    });
    Grid::SetRow(manage_list_,1);browser.Children().Append(manage_list_);
    Grid::SetRow(browser,1);root.Children().Append(browser);

    Grid editor;editor.RowSpacing(8);row_def(editor,GridUnitType::Auto);row_def(editor,GridUnitType::Star);
    row_def(editor,GridUnitType::Auto);row_def(editor,GridUnitType::Auto);
    Grid editor_head;ColumnDefinition et;et.Width(GridLength{1,GridUnitType::Star});editor_head.ColumnDefinitions().Append(et);
    for(int i=0;i<2;++i){ColumnDefinition col;col.Width(GridLength{1,GridUnitType::Auto});editor_head.ColumnDefinitions().Append(col);}
    editor_head.ColumnSpacing(4);
    TextBlock edit_heading;edit_heading.Text(L"Prompt editor");edit_heading.FontSize(20);edit_heading.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
    edit_heading.VerticalAlignment(VerticalAlignment::Center);editor_head.Children().Append(edit_heading);
    favorite_=Primitives::ToggleButton();favorite_.Content(prompt_icon(L"\uE734"));Automation::AutomationProperties::SetName(favorite_,L"Favorite");
    ToolTipService::SetToolTip(favorite_,box_value(L"Favorite"));
    auto sync_star=[](Primitives::ToggleButton const& star){auto checked=star.IsChecked();star.Content().as<FontIcon>().Glyph(checked&&checked.Value()?L"\uE735":L"\uE734");};
    favorite_.Checked([sync_star](Windows::Foundation::IInspectable const& sender,auto const&){sync_star(sender.as<Primitives::ToggleButton>());});
    favorite_.Unchecked([sync_star](Windows::Foundation::IInspectable const& sender,auto const&){sync_star(sender.as<Primitives::ToggleButton>());});
    Grid::SetColumn(favorite_,1);editor_head.Children().Append(favorite_);
    Button more=prompt_button(L"\uE712",L"Prompt actions");MenuFlyout prompt_actions;
    MenuFlyoutItem duplicate;duplicate.Text(L"Duplicate prompt");prompt_actions.Items().Append(duplicate);
    MenuFlyoutItem remove;remove.Text(L"Delete prompt");prompt_actions.Items().Append(remove);
    more.Flyout(prompt_actions);Grid::SetColumn(more,2);editor_head.Children().Append(more);editor.Children().Append(editor_head);

    StackPanel fields;fields.Spacing(10);fields.Margin(Thickness{0,0,16,0});
    title_=TextBox();title_.Header(box_value(L"Title"));title_.MaxLength(200);title_.TextReadingOrder(TextReadingOrder::DetectFromContent);fields.Children().Append(title_);
    category_choice_=ComboBox();category_choice_.Header(box_value(L"Category"));category_choice_.HorizontalAlignment(HorizontalAlignment::Stretch);fields.Children().Append(category_choice_);
    body_=TextBox();body_.Header(box_value(L"Prompt"));body_.AcceptsReturn(true);body_.TextWrapping(TextWrapping::Wrap);body_.MinHeight(200);body_.MaxLength(131072);
    body_.TextReadingOrder(TextReadingOrder::DetectFromContent);fields.Children().Append(body_);
    // Attachments have a permanent row outside the scrolling text fields.
    StackPanel attachment_content;attachment_content.Spacing(6);attachment_content.Margin(Thickness{0,0,16,0});
    Grid attachment_tools;ColumnDefinition ah;ah.Width(GridLength{1,GridUnitType::Star});attachment_tools.ColumnDefinitions().Append(ah);
    for(int i=0;i<4;++i){ColumnDefinition col;col.Width(GridLength{1,GridUnitType::Auto});attachment_tools.ColumnDefinitions().Append(col);}
    attachment_tools.ColumnSpacing(4);
    attachment_heading_=TextBlock();attachment_heading_.Text(L"Attachments (0)");attachment_heading_.FontSize(16);
    attachment_heading_.FontWeight(Windows::UI::Text::FontWeights::SemiBold());attachment_heading_.VerticalAlignment(VerticalAlignment::Center);
    attachment_heading_.TextTrimming(TextTrimming::CharacterEllipsis);attachment_tools.Children().Append(attachment_heading_);
    Button attach=prompt_button(L"\uE710",L"Add files");Grid::SetColumn(attach,1);attachment_tools.Children().Append(attach);
    Button earlier=prompt_button(L"\uE76B",L"Move attachment earlier");Grid::SetColumn(earlier,2);attachment_tools.Children().Append(earlier);
    Button later=prompt_button(L"\uE76C",L"Move attachment later");Grid::SetColumn(later,3);attachment_tools.Children().Append(later);
    Button attachment_menu=prompt_button(L"\uE712",L"Attachment actions");Grid::SetColumn(attachment_menu,4);attachment_tools.Children().Append(attachment_menu);
    MenuFlyout attachment_actions;MenuFlyoutItem copy_file;copy_file.Text(L"Copy selected file");
    MenuFlyoutItem remove_file;remove_file.Text(L"Remove selected file");
    attachment_actions.Items().Append(copy_file);attachment_actions.Items().Append(remove_file);attachment_menu.Flyout(attachment_actions);
    attachment_content.Children().Append(attachment_tools);
    attachment_list_=GridView();attachment_list_.SelectionMode(ListViewSelectionMode::Single);
    attachment_list_.ItemsPanel(resources.Lookup(box_value(L"PromptAttachmentPanel")).as<ItemsPanelTemplate>());
    attachment_list_.ItemContainerStyle(resources.Lookup(box_value(L"PromptAttachmentContainer")).as<Style>());
    attachment_list_.Height(96);attachment_list_.Padding(Thickness{0,0,12,0});attachment_list_.AllowDrop(true);
    ScrollViewer::SetHorizontalScrollBarVisibility(attachment_list_,ScrollBarVisibility::Disabled);
    ScrollViewer::SetVerticalScrollBarVisibility(attachment_list_,ScrollBarVisibility::Auto);
    ToolTipService::SetToolTip(attachment_list_,box_value(L"Drop files here or use Add files"));
    Grid attachment_row;attachment_row.ColumnSpacing(8);
    ColumnDefinition tile_column;tile_column.Width(GridLength{1,GridUnitType::Star});attachment_row.ColumnDefinitions().Append(tile_column);
    ColumnDefinition preview_column;preview_column.Width(GridLength{1,GridUnitType::Auto});attachment_row.ColumnDefinitions().Append(preview_column);
    attachment_row.Children().Append(attachment_list_);
    attachment_preview_=Image();attachment_preview_.MaxHeight(96);attachment_preview_.MaxWidth(120);
    attachment_preview_.VerticalAlignment(VerticalAlignment::Center);attachment_preview_.Stretch(Media::Stretch::Uniform);
    attachment_preview_.Visibility(Visibility::Collapsed);Grid::SetColumn(attachment_preview_,1);attachment_row.Children().Append(attachment_preview_);
    attachment_content.Children().Append(attachment_row);
    attachment_list_.SelectionChanged([this](auto const&,auto const&){request_attachment_preview();});
    attachment_list_.DragOver([this](auto const&,DragEventArgs const& e){
        using namespace Windows::ApplicationModel::DataTransfer;
        e.AcceptedOperation(prompts_ok_&&!import_busy_&&e.DataView().Contains(StandardDataFormats::StorageItems())?DataPackageOperation::Copy:DataPackageOperation::None);
        e.Handled(true);
    });
    attachment_list_.Drop([this](auto const&,DragEventArgs const& e){drop_attachments(e);});

    auto reorder=[this](int delta){
        if(import_busy_)return;
        const int i=attachment_list_.SelectedIndex(),j=i+delta;
        if(i<0||size_t(i)>=draft_attachments_.size()||j<0||size_t(j)>=draft_attachments_.size())return;
        ++draft_epoch_;std::swap(draft_attachments_[size_t(i)],draft_attachments_[size_t(j)]);
        refresh_attachments();attachment_list_.SelectedIndex(j);manage_status_.Text(L"Save the prompt to apply changes.");
    };
    earlier.Click([reorder](auto const&,auto const&){reorder(-1);});
    later.Click([reorder](auto const&,auto const&){reorder(1);});
    Grid::SetRow(attachment_content,2);editor.Children().Append(attachment_content);
    ScrollViewer scroll;scroll.HorizontalScrollMode(ScrollMode::Disabled);scroll.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
    scroll.VerticalScrollMode(ScrollMode::Enabled);scroll.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);scroll.HorizontalContentAlignment(HorizontalAlignment::Stretch);
    scroll.Content(fields);Grid::SetRow(scroll,1);editor.Children().Append(scroll);
    Grid footer;footer.ColumnSpacing(8);
    ColumnDefinition status_column;status_column.Width(GridLength{1,GridUnitType::Star});footer.ColumnDefinitions().Append(status_column);
    for(int i=0;i<2;++i){ColumnDefinition col;col.Width(GridLength{1,GridUnitType::Auto});footer.ColumnDefinitions().Append(col);}
    manage_status_=TextBlock();manage_status_.TextWrapping(TextWrapping::Wrap);manage_status_.VerticalAlignment(VerticalAlignment::Center);footer.Children().Append(manage_status_);
    Button cancel;cancel.Content(box_value(L"Cancel"));Grid::SetColumn(cancel,1);footer.Children().Append(cancel);
    Button save;save.Content(box_value(L"Save"));Grid::SetColumn(save,2);footer.Children().Append(save);
    Grid::SetRow(footer,3);editor.Children().Append(footer);
    Grid::SetRow(editor,1);Grid::SetColumn(editor,1);root.Children().Append(editor);
    manager_root_=root;
    manager_.Content(root);
    HWND handle{};manager_.as<IWindowNative>()->get_WindowHandle(&handle);
    const UINT dpi=GetDpiForWindow(handle);
    SetWindowPos(handle,nullptr,0,0,MulDiv(900,dpi,96),MulDiv(620,dpi,96),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    manager_.AppWindow().Closing([this](auto const&,auto const& e){if(!exiting_){e.Cancel(true);manager_visible_=false;settings_visible_=false;++draft_epoch_;request_attachment_preview();manager_.AppWindow().Hide();}});
    manage_search_.TextChanged([this](auto const&,auto const&){refresh_manager();});
    category_filter_.SelectionChanged([this](auto const&,auto const&){if(!manage_loading_)refresh_manager();});
    manage_favorites_.Click([this](auto const&,auto const&){refresh_manager();});
    create_category.Click([this](auto const&,auto const&){category_dialog(0);});
    move_category.Click([this](auto const&,auto const&){category_dialog(1);});
    delete_category.Click([this](auto const&,auto const&){category_dialog(2);});
    attach.Click([this](auto const&,auto const&){add_attachments();});
    copy_file.Click([this](auto const&,auto const&){copy_attachment();});
    remove_file.Click([this](auto const&,auto const&){remove_attachment();});
    refresh_categories(L"",L"");
    manage_list_.SelectionChanged([this](auto const&,auto const&){
        if(manage_loading_)return;
        const int i=manage_list_.SelectedIndex();if(i>=0&&size_t(i)<manage_ids_.size())edit_prompt(manage_ids_[size_t(i)]);
    });
    add.Click([this](auto const&,auto const&){edit_prompt(0);refresh_manager();title_.Focus(FocusState::Programmatic);});
    cancel.Click([this](auto const&,auto const&){edit_prompt(editing_);refresh_manager(editing_);});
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
    const auto filter=category_filter();
    const bool uncategorized=category_filter_.SelectedIndex()==1;
    const auto favorites=manage_favorites_.IsChecked();
    int selected=-1;
    for(const auto& p:prompts_){
        if(favorites&&favorites.Value()&&!p.favorite)continue;
        if((uncategorized&&!p.category.empty())||(!filter.empty()&&!repaste::category_under(p.category,filter)))continue;
        if(!matches_prompt(p,q))continue;
        if(p.id==(preferred?preferred:editing_))selected=static_cast<int>(manage_ids_.size());
        std::wstring label=p.favorite?L"[Favorite] ":L"";label+=p.title;
        if(!p.category.empty())label+=L" — "+p.category;
        manage_ids_.push_back(p.id);list.Append(box_value(hstring(label)));
    }
    manage_list_.SelectedIndex(selected);manage_loading_=false;
    if(!prompts_ok_)manage_status_.Text(L"Could not load encrypted prompts. Saving disabled; original data preserved.");
}
void MainWindow::edit_prompt(uint64_t id) {
    ++draft_epoch_;
    editing_=id;
    const auto p=std::find_if(prompts_.begin(),prompts_.end(),[=](const auto& item){return item.id==id;});
    if(p==prompts_.end()){editing_=0;title_.Text(L"");refresh_categories(category_filter(),category_filter());body_.Text(L"");favorite_.IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());}
    else {title_.Text(hstring(p->title));refresh_categories(category_filter(),p->category);body_.Text(hstring(p->text));favorite_.IsChecked(box_value(p->favorite).as<Windows::Foundation::IReference<bool>>());}
    draft_attachments_=p==prompts_.end()?std::vector<repaste::Attachment>{}:p->attachments;
    refresh_attachments();
    manage_status_.Text(prompts_ok_?L"":L"Encrypted prompts unavailable.");
}
void MainWindow::save_prompt(bool duplicate) {
    if(!prompts_ok_)return;
    if(import_busy_){manage_status_.Text(L"Files are still being added.");return;}
    repaste::Prompt p;
    p.title=title_.Text().c_str();p.text=body_.Text().c_str();p.category=category_choice();p.attachments=draft_attachments_;p.updated=repaste::prompt_now();
    auto checked=favorite_.IsChecked();p.favorite=checked&&checked.Value();
    if(p.title.empty()||p.text.empty()){manage_status_.Text(L"Enter a title and prompt text.");return;}
    auto next=prompts_;
    p.id=duplicate?0:editing_;
    if(!p.id){
        uint64_t max_id=0;for(const auto& item:next)max_id=std::max(max_id,item.id);
        if(max_id>=UINT32_MAX){manage_status_.Text(L"Prompt ID limit reached.");return;}
        p.id=max_id+1;p.created=p.updated;next.insert(next.begin(),p);
    }else{
        const auto found=std::find_if(next.begin(),next.end(),[&](const auto& item){return item.id==p.id;});
        if(found==next.end())return;p.created=found->created;*found=p;
    }
    if(!prompt_store_.save(next,categories_)){manage_status_.Text(L"Could not save encrypted prompts or storage limit reached.");return;}
    prompts_=std::move(next);edit_prompt(p.id);refresh_manager(p.id);manage_status_.Text(L"Saved");
    if(shown_&&prompt_section_)render_prompts(p.id);
}
void MainWindow::delete_prompt() {
    if(!prompts_ok_||!editing_)return;
    HWND handle{};manager_.as<IWindowNative>()->get_WindowHandle(&handle);
    if(MessageBoxW(handle,L"Delete this prompt?",L"RePaste",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
    auto next=prompts_;next.erase(std::remove_if(next.begin(),next.end(),[&](const auto& item){return item.id==editing_;}),next.end());
    if(!prompt_store_.save(next,categories_)){manage_status_.Text(L"Could not save encrypted prompts.");return;}
    prompts_=std::move(next);edit_prompt(0);refresh_manager();manage_status_.Text(L"Deleted");
    if(shown_&&prompt_section_)render_prompts();
}

std::wstring MainWindow::category_filter() const {
    const int i=category_filter_.SelectedIndex();return i>=2&&size_t(i-2)<categories_.size()?categories_[size_t(i-2)]:L"";
}
std::wstring MainWindow::category_choice() const {
    const int i=category_choice_.SelectedIndex();return i>=1&&size_t(i-1)<categories_.size()?categories_[size_t(i-1)]:L"";
}
void MainWindow::refresh_categories(const std::wstring& filter,const std::wstring& choice) {
    const bool previous=manage_loading_;manage_loading_=true;
    const bool uncategorized=category_filter_.SelectedIndex()==1;
    auto filters=category_filter_.Items();auto choices=category_choice_.Items();
    filters.Clear();choices.Clear();filters.Append(box_value(L"All categories"));filters.Append(box_value(L"Uncategorized"));choices.Append(box_value(L"Uncategorized"));
    int f=filter.empty()&&uncategorized?1:0,c=0;
    for(size_t i=0;i<categories_.size();++i){
        filters.Append(box_value(hstring(categories_[i])));choices.Append(box_value(hstring(categories_[i])));
        if(categories_[i]==filter)f=static_cast<int>(i)+2;if(categories_[i]==choice)c=static_cast<int>(i)+1;
    }
    category_filter_.SelectedIndex(f);category_choice_.SelectedIndex(c);manage_loading_=previous;
}
winrt::fire_and_forget MainWindow::category_dialog(int action) {
    auto lifetime=get_strong();
    if(!prompts_ok_)co_return;
    const auto source=category_filter();
    if(action&&!repaste::valid_category(source)){manage_status_.Text(L"Select a category first.");co_return;}
    try {
        ContentDialog dialog;dialog.XamlRoot(manager_.Content().as<FrameworkElement>().XamlRoot());
        dialog.Title(box_value(action==0?L"New category":action==1?L"Rename or move category":L"Delete category"));
        dialog.PrimaryButtonText(action==2?L"Delete":L"Save");dialog.CloseButtonText(L"Cancel");
        TextBox field;
        if(action==2){
            TextBlock note;note.Text(L"Prompts will be kept and moved to the parent category. Subcategories will be removed.");
            note.TextWrapping(TextWrapping::Wrap);dialog.Content(note);
        }else{
            field.Header(box_value(L"Category path"));field.MaxLength(256);
            field.PlaceholderText(L"Work/Code");
            field.Text(action==1?hstring(source):source.empty()?hstring{}:hstring(source+L"/"));
            dialog.Content(field);
        }
        if(co_await dialog.ShowAsync()!=ContentDialogResult::Primary)co_return;
        auto paths=categories_;auto next=prompts_;auto choice=category_choice();std::wstring filter=source;
        if(action==0){
            const std::wstring destination=field.Text().c_str();
            if(!repaste::new_category_valid(destination)||std::find(paths.begin(),paths.end(),destination)!=paths.end()){
                manage_status_.Text(L"Enter a new valid category path.");co_return;
            }
            repaste::add_category_path(paths,destination);filter=destination;
        }else if(action==1){
            const std::wstring destination=field.Text().c_str();
            if(!repaste::new_category_valid(destination)||repaste::category_under(destination,source)||
                std::find(paths.begin(),paths.end(),destination)!=paths.end()){
                manage_status_.Text(L"Choose a different, unused path outside this category.");co_return;
            }
            for(auto& p:paths)if(repaste::category_under(p,source))p=destination+p.substr(source.size());
            for(auto& p:next)if(repaste::category_under(p.category,source))p.category=destination+p.category.substr(source.size());
            if(repaste::category_under(choice,source))choice=destination+choice.substr(source.size());
            repaste::add_category_path(paths,destination);filter=destination;
        }else{
            const auto parent=repaste::parent_category(source);
            paths.erase(std::remove_if(paths.begin(),paths.end(),[&](const auto& path){return repaste::category_under(path,source);}),paths.end());
            for(auto& p:next)if(repaste::category_under(p.category,source))p.category=parent;
            if(repaste::category_under(choice,source))choice=parent;
            filter=parent;
        }
        std::sort(paths.begin(),paths.end());paths.erase(std::unique(paths.begin(),paths.end()),paths.end());
        if(!prompt_store_.save(next,paths)){manage_status_.Text(L"Could not save categories or storage limit reached.");co_return;}
        categories_=std::move(paths);prompts_=std::move(next);refresh_categories(filter,choice);refresh_manager();
        manage_status_.Text(L"Categories saved");
    } catch(...) { if(manage_status_)manage_status_.Text(L"Could not update categories."); }
}

void MainWindow::refresh_attachments() {
    ++preview_epoch_;
    auto list=attachment_list_.Items();list.Clear();
    attachment_tiles_.clear();attachment_icons_.clear();attachment_decoded_.clear();
    const auto style=Root().Resources().Lookup(box_value(L"PromptTileSurface")).as<Style>();
    for(size_t i=0;i<draft_attachments_.size();++i){
        const auto& a=draft_attachments_[i];
        StackPanel tile;tile.Width(72);tile.Spacing(2);
        Border surface;surface.Style(style);surface.Width(64);surface.Height(64);
        Grid face;
        FontIcon icon=prompt_icon(attachment_glyph(a),26);icon.HorizontalAlignment(HorizontalAlignment::Center);icon.VerticalAlignment(VerticalAlignment::Center);
        face.Children().Append(icon);
        Image image;image.Stretch(Media::Stretch::Uniform);image.Visibility(Visibility::Collapsed);face.Children().Append(image);
        TextBlock number;number.Text(hstring(std::to_wstring(i+1)));number.FontSize(11);number.Margin(Thickness{4,2,0,0});
        number.HorizontalAlignment(HorizontalAlignment::Left);number.VerticalAlignment(VerticalAlignment::Top);face.Children().Append(number);
        surface.Child(face);tile.Children().Append(surface);
        TextBlock name;name.Text(hstring(a.name));name.FontSize(11);name.TextTrimming(TextTrimming::CharacterEllipsis);name.MaxLines(1);
        name.TextAlignment(TextAlignment::Center);tile.Children().Append(name);
        const auto label=hstring(std::to_wstring(i+1)+L". "+a.name+L" ("+std::to_wstring((a.data->size()+1023)/1024)+L" KiB)");
        ToolTipService::SetToolTip(tile,box_value(label));Automation::AutomationProperties::SetName(tile,label);
        attachment_tiles_.push_back(image);attachment_icons_.push_back(icon);attachment_decoded_.push_back(!attachment_is_image(a));
        list.Append(tile);
    }
    attachment_heading_.Text(hstring(L"Attachments ("+std::to_wstring(draft_attachments_.size())+L")"));
    request_attachment_preview();
}
void MainWindow::add_attachments() {
    if(!prompts_ok_||import_busy_)return;
    HWND handle{};manager_.as<IWindowNative>()->get_WindowHandle(&handle);
    winrt::com_ptr<IFileOpenDialog> picker;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(picker.put()))))return;
    FILEOPENDIALOGOPTIONS options{};
    if(FAILED(picker->GetOptions(&options))||FAILED(picker->SetOptions(options|FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_ALLOWMULTISELECT|FOS_DONTADDTORECENT)))return;
    if(FAILED(picker->Show(handle)))return;
    winrt::com_ptr<IShellItemArray> items;if(FAILED(picker->GetResults(items.put())))return;
    DWORD count{};if(FAILED(items->GetCount(&count)))return;
    std::vector<std::wstring> paths;
    for(DWORD i=0;i<count&&paths.size()<repaste::attachment_count;++i){
        winrt::com_ptr<IShellItem> item;if(FAILED(items->GetItemAt(i,item.put())))continue;
        PWSTR path{};if(FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path)))continue;
        paths.emplace_back(path);CoTaskMemFree(path);
    }
    import_attachments(std::move(paths),count);
}
winrt::fire_and_forget MainWindow::drop_attachments(DragEventArgs args) {
    auto lifetime=get_strong();
    using namespace Windows::ApplicationModel::DataTransfer;
    args.Handled(true);
    if(!prompts_ok_||import_busy_||!manager_visible_||!args.DataView().Contains(StandardDataFormats::StorageItems()))co_return;
    const auto epoch=draft_epoch_;
    auto deferral=args.GetDeferral();
    std::vector<std::wstring> paths;size_t requested=0;
    try {
        auto items=co_await args.DataView().GetStorageItemsAsync();
        requested=items.Size();
        for(const auto& item:items){
            if(paths.size()>=repaste::attachment_count)break;
            if(item.IsOfType(Windows::Storage::StorageItemTypes::File)&&!item.Path().empty())paths.emplace_back(item.Path().c_str());
        }
    } catch(...) {}
    deferral.Complete();
    if(!exiting_&&manager_visible_&&epoch==draft_epoch_)import_attachments(std::move(paths),requested);
}
winrt::fire_and_forget MainWindow::import_attachments(std::vector<std::wstring> paths,size_t requested) {
    auto lifetime=get_strong();
    if(import_busy_||exiting_||!manager_visible_)co_return;
    const auto epoch=draft_epoch_;
    if(paths.empty()){manage_status_.Text(L"No supported files selected.");co_return;}
    import_busy_=true;
    manage_status_.Text(L"Adding files…");
    size_t total=0;for(const auto& a:draft_attachments_)total+=a.data->size();
    const size_t slots=repaste::attachment_count-draft_attachments_.size();
    std::vector<repaste::Attachment> loaded;
    winrt::apartment_context ui;
    co_await winrt::resume_background();
    try {
        for(const auto& path:paths){
            if(loaded.size()>=slots||total>=32*1024*1024)break;
            repaste::Attachment a;
            if(!repaste::read_attachment(path.c_str(),a,32*1024*1024-total))continue;
            total+=a.data->size();loaded.push_back(std::move(a));
        }
    } catch(...) {}
    co_await ui;
    import_busy_=false;
    if(exiting_||!manager_visible_||epoch!=draft_epoch_)co_return;
    const auto count=loaded.size();
    for(auto& a:loaded)draft_attachments_.push_back(std::move(a));
    refresh_attachments();
    manage_status_.Text(count==requested?L"Files added. Save the prompt to keep them.":L"Some files could not be added (file size, count or access limit).");
}
void MainWindow::request_attachment_preview() {
    ++preview_epoch_;
    if(!attachment_preview_)return;
    attachment_preview_.Source(nullptr);attachment_preview_.Visibility(Visibility::Collapsed);
    if(!preview_busy_&&manager_visible_&&!exiting_)preview_selected_attachment();
}
winrt::fire_and_forget MainWindow::preview_selected_attachment() {
    auto lifetime=get_strong();
    winrt::apartment_context ui;
    preview_busy_=true;
    // Reuse the existing sequential, memory-only WIC worker. Decode only
    // known raster images in the current draft, never documents or videos.
    while(!exiting_&&manager_visible_){
        const int selected=attachment_list_.SelectedIndex();
        size_t index=0;
        while(index<attachment_decoded_.size()&&attachment_decoded_[index])++index;
        const bool thumbnail=index<attachment_decoded_.size();
        if(!thumbnail){
            if(selected<0||size_t(selected)>=draft_attachments_.size()||!attachment_is_image(draft_attachments_[size_t(selected)]))break;
            index=size_t(selected);
        }
        if(index>=draft_attachments_.size())break;
        const auto epoch=preview_epoch_;
        const auto attachment=draft_attachments_[index];
        repaste::Thumbnail image;
        co_await winrt::resume_background();
        const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        try { if(SUCCEEDED(com)||com==RPC_E_CHANGED_MODE)image=repaste::preview_attachment(attachment,thumbnail?64:480); } catch(...) {}
        if(SUCCEEDED(com))CoUninitialize();
        co_await ui;
        if(exiting_||!manager_visible_)break;
        if(epoch!=preview_epoch_)continue;
        if(thumbnail&&index<attachment_decoded_.size())attachment_decoded_[index]=true;
        if(!image.pixels.empty()){
            try {
                Media::Imaging::WriteableBitmap bitmap(static_cast<int>(image.width),static_cast<int>(image.height));
                auto buffer=bitmap.PixelBuffer();
                std::memcpy(buffer.data(),image.pixels.data(),image.pixels.size());bitmap.Invalidate();
                if(thumbnail&&index<attachment_tiles_.size()){
                    attachment_tiles_[index].Source(bitmap);attachment_tiles_[index].Visibility(Visibility::Visible);
                    attachment_icons_[index].Visibility(Visibility::Collapsed);
                }else if(!thumbnail){
                    attachment_preview_.Source(bitmap);attachment_preview_.Visibility(Visibility::Visible);
                }
            } catch(...) {}
        }
        if(!thumbnail)break;
    }
    preview_busy_=false;
}

void MainWindow::remove_attachment() {
    if(import_busy_)return;
    const int i=attachment_list_.SelectedIndex();if(i<0||size_t(i)>=draft_attachments_.size())return;
    ++draft_epoch_;
    draft_attachments_.erase(draft_attachments_.begin()+i);refresh_attachments();manage_status_.Text(L"Save the prompt to apply changes.");
}
void MainWindow::copy_attachment() {
    const int i=attachment_list_.SelectedIndex();if(i<0||size_t(i)>=draft_attachments_.size())return;
    manage_status_.Text(attachment_clipboard_.copy(draft_attachments_[size_t(i)])?
        L"File copied. Paste into an application that supports virtual files.":L"Could not copy the file.");
}
}
