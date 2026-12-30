#pragma once
#include "pch.h"
#include <microsoft.ui.xaml.window.h>
#include <winrt/Windows.UI.Text.h>
#include "../src/backup_sections.hpp"
#include "../src/frontend.hpp"
#include "../src/search.hpp"

namespace winrt::RePastePreview::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;

// Isolated content hosted inside the Quick Panel; vault records never enter the general list.
class VaultView {
    repaste::VaultStore store_;
    ContentControl host_{nullptr};
    DataTemplate card_template_{nullptr};
    Style card_container_{nullptr};
    std::wstring pending_secret_;
    bool transferring_{};
    bool list_page_{},composing_{};
    void clear_pending(){repaste::vault_crypto::wipe(pending_secret_);pending_secret_.clear();}
    DispatcherTimer timer_{nullptr};
    StackPanel root_{nullptr};
    TextBlock status_{nullptr};
    TextBox search_{nullptr},title_{nullptr},category_{nullptr},username_{nullptr},url_{nullptr},notes_{nullptr};
    PasswordBox secret_{nullptr};
    ListView list_{nullptr};
    std::vector<uint64_t> ids_;
    uint64_t editing_{};
    bool opened_{},valid_{},visible_{},closing_{},loading_{};
    HWND hwnd_{};
    ElementTheme theme_=ElementTheme::Default;
    UINT clipboard_seconds_=30;
    repaste::frontend::PasteTarget destination_{};
    std::vector<PasswordBox> credentials_;
    bool recovered_{},hello_busy_{};
    uint64_t security_epoch_{};
    static Button button(StackPanel const& parent,const wchar_t* label){
        Button b;b.Content(box_value(label));parent.Children().Append(b);return b;
    }
    static TextBlock label(StackPanel const& parent,const wchar_t* text){
        TextBlock t;t.Text(text);t.TextWrapping(TextWrapping::Wrap);parent.Children().Append(t);return t;
    }
    void message(const wchar_t* text){
        if(status_){status_.Text(text);status_.Visibility(*text?Visibility::Visible:Visibility::Collapsed);}
    }
    bool ready(){
        if(!visible_||hello_busy_||!store_.unlocked())return false;
        if(store_.expired()){lock();return false;}
        store_.touch();return true;
    }
    static void block_copy(TextBox const& box){
        box.CopyingToClipboard([](auto const&,auto const& e){e.Handled(true);});
        box.CuttingToClipboard([](auto const&,auto const& e){e.Handled(true);});
        box.CanDrag(false);
        box.IsSpellCheckEnabled(false);box.IsTextPredictionEnabled(false);
    }
    TextBox text(StackPanel const& panel,const wchar_t* caption,int max,bool multi=false){
        TextBox box;box.Header(box_value(caption));box.MaxLength(max);block_copy(box);
        box.TextCompositionStarted([this](auto const&,auto const&){composing_=true;});
        box.TextCompositionEnded([this](auto const&,auto const&){composing_=false;});
        if(multi){box.AcceptsReturn(true);box.TextWrapping(TextWrapping::Wrap);box.MinHeight(90);}
        panel.Children().Append(box);return box;
    }
    PasswordBox password(StackPanel const& panel,const wchar_t* caption){
        PasswordBox box;box.Header(box_value(caption));box.MaxLength(256);
        box.PasswordRevealMode(PasswordRevealMode::Hidden);panel.Children().Append(box);credentials_.push_back(box);return box;
    }
    void reset_controls(){
        if(timer_)timer_.Stop();
        loading_=true;list_page_=false;composing_=false;
        for(const auto& box:credentials_){box.PasswordRevealMode(PasswordRevealMode::Hidden);box.Password(L"");}
        credentials_.clear();
        if(search_)search_.Text(L"");
        for(auto const& field:{title_,category_,username_,url_,notes_})if(field)field.Text(L"");
        if(secret_){secret_.PasswordRevealMode(PasswordRevealMode::Hidden);secret_.Password(L"");}
        if(list_)list_.Items().Clear();
        search_=title_=category_=username_=url_=notes_=nullptr;secret_=nullptr;list_=nullptr;
        ids_.clear();editing_=0;loading_=false;status_=nullptr;
    }
    void page(const wchar_t* heading){
        reset_controls();
        root_=StackPanel();root_.Spacing(8);root_.Padding(Thickness{4,0,4,4});root_.RequestedTheme(theme_);
        if(*heading){TextBlock head=label(root_,heading);head.FontSize(16);head.FontWeight(Windows::UI::Text::FontWeights::SemiBold());}
        ScrollViewer scroll;
        scroll.HorizontalScrollMode(ScrollMode::Disabled);scroll.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        scroll.VerticalScrollMode(ScrollMode::Enabled);scroll.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
        scroll.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        scroll.Content(root_);host_.Content(scroll);
    }
    void auth_page(bool setup=false,bool recovery=false){
        page(L"Unlock Secrets");
        if(!valid_){label(root_,L"Encrypted vault unavailable. Existing data has not been changed.");return;}
        if(setup||!store_.exists()){policy_page();return;}
        if(store_.mode()==repaste::VaultMode::open){
            if(store_.unlock())editor_page();else label(root_,L"Could not open vault.");
            return;
        }
        if(store_.mode()==repaste::VaultMode::hello&&!recovery){
            label(root_,L"Unlock with your Windows PIN, fingerprint or face recognition.");
            auto unlock=button(root_,L"Unlock with Windows Hello");
            auto recover=button(root_,L"Use recovery password");status_=label(root_,L"");
            unlock.Click([this](auto const&,auto const&){hello_unlock();});
            recover.Click([this](auto const&,auto const&){if(!hello_busy_)auth_page(false,true);});
            return;
        }
        auto credential=password(root_,recovery?L"Recovery password":L"RePaste PIN");
        auto unlock=button(root_,L"Unlock");auto toggle=button(root_,recovery?(store_.mode()==repaste::VaultMode::hello?L"Use Windows Hello":L"Use PIN"):L"Use recovery password");status_=label(root_,L"");
        toggle.Click([this,credential,recovery](auto const&,auto const&){credential.Password(L"");auth_page(false,!recovery);});
        const auto submit=[this,credential,recovery]{
            if(!visible_||hello_busy_)return;
            std::wstring value=credential.Password().c_str();credential.Password(L"");
            const bool ok=store_.unlock(value,recovery);repaste::vault_crypto::wipe(value);
            if(ok){recovered_=recovery;editor_page();}else message(L"Could not unlock. Check credentials or try again later.");
        };
        unlock.Click([submit](auto const&,auto const&){submit();});
        credential.PreviewKeyDown([submit](auto const&,Input::KeyRoutedEventArgs const& e){
            if(e.Key()==Windows::System::VirtualKey::Enter){e.Handled(true);submit();}
        });
        credential.Focus(FocusState::Programmatic);
    }
    winrt::fire_and_forget hello_unlock(){
        if(!visible_||hello_busy_||store_.mode()!=repaste::VaultMode::hello)co_return;
        hello_busy_=true;
        const auto epoch=security_epoch_;
        const auto envelope=store_.hello_envelope();const HWND owner=hwnd_;
        message(L"Waiting for Windows Hello…");
        repaste::vault_crypto::SecretKey proof;
        winrt::apartment_context ui;
        bool success=false;
        co_await winrt::resume_background();
        try{success=repaste::hello::unwrap(envelope,owner,proof);}catch(...){}
        co_await ui;
        hello_busy_=false;
        if(!visible_||closing_||epoch!=security_epoch_)co_return;
        if(GetForegroundWindow()!=hwnd_){repaste::frontend::dismiss();co_return;}
        if(success&&store_.unlock_hello(proof)){recovered_=false;editor_page();}
        else message(L"Windows Hello could not unlock the vault. Retry or use your recovery password.");
    }
    winrt::fire_and_forget apply_policy(repaste::VaultMode mode,std::wstring pin,std::wstring recovery,UINT seconds,std::wstring current,bool recovered){
        // The store stays on its owning UI thread. Only native Hello operations run on a worker.
        struct WipeInputs{std::wstring& a;std::wstring& b;std::wstring& c;~WipeInputs(){repaste::vault_crypto::wipe(a);repaste::vault_crypto::wipe(b);repaste::vault_crypto::wipe(c);}} wipe_inputs{pin,recovery,current};
        if(hello_busy_||!visible_)co_return;
        if(store_.exists()&&!ready())co_return;
        if(seconds<10||seconds>3600||(mode!=repaste::VaultMode::open&&recovery.size()<12)||
            (mode==repaste::VaultMode::pin&&(pin.size()<6||pin.size()>12||pin.find_first_not_of(L"0123456789")!=std::wstring::npos))){
            message(L"Check the PIN, recovery password and auto-lock interval.");co_return;
        }
        hello_busy_=true;
        const auto epoch=security_epoch_;
        const bool verify_hello=store_.exists()&&store_.mode()==repaste::VaultMode::hello&&!recovered;
        const auto envelope=store_.hello_envelope();const HWND owner=hwnd_;
        repaste::vault_crypto::SecretKey proof;
        repaste::hello::Enrollment enrollment;
        bool success=true;
        if(verify_hello||mode==repaste::VaultMode::hello){
            message(L"Waiting for Windows Hello…");
            winrt::apartment_context ui;
            co_await winrt::resume_background();
            try{
                if(verify_hello)success=repaste::hello::unwrap(envelope,owner,proof);
                if(success&&mode==repaste::VaultMode::hello)success=repaste::hello::enroll(owner,enrollment);
            }catch(...){success=false;}
            co_await ui;
        }
        hello_busy_=false;
        if(!visible_||closing_||epoch!=security_epoch_)co_return;
        if(GetForegroundWindow()!=hwnd_){repaste::frontend::dismiss();co_return;}
        if(store_.exists()&&store_.expired()){lock();co_return;}
        if(success&&store_.configure(mode,pin,recovery,seconds,current,recovered,verify_hello?&proof:nullptr,
            mode==repaste::VaultMode::hello?&enrollment:nullptr)){
            recovered_=false;editor_page();
        }else message(L"Could not save secure access settings. Existing protection has not changed.");
    }
    void policy_page(){
        if(store_.exists()&&!ready())return;
        page(store_.exists()?L"Access settings":L"Set up Secrets");
        label(root_,L"Choose how to unlock your secrets.");
        ComboBox mode;mode.Items().Append(box_value(L"PIN"));mode.Items().Append(box_value(L"Open"));mode.Items().Append(box_value(L"Windows Hello"));mode.SelectedIndex(store_.mode()==repaste::VaultMode::hello?2:store_.mode()==repaste::VaultMode::open&&store_.exists()?1:0);
        root_.Children().Append(mode);
        auto current=password(root_,recovered_?L"Current recovery password":L"Current PIN (when changing protected access)");
        if(!recovered_&&(!store_.exists()||store_.mode()!=repaste::VaultMode::pin))current.Visibility(Visibility::Collapsed);
        auto pin=password(root_,L"New PIN (6–12 digits)"),confirm=password(root_,L"Confirm PIN");
        auto recovery=password(root_,L"Recovery password (at least 12 characters)"),again=password(root_,L"Confirm recovery password");
        auto timeout=text(root_,L"Auto-lock seconds (10–3600)",4);timeout.Text(hstring(std::to_wstring(store_.timeout())));
        auto consent=CheckBox();consent.Content(box_value(L"I understand Open mode has no additional authentication."));root_.Children().Append(consent);
        const auto fields=[mode,pin,confirm,recovery,again,consent,timeout]{
            const int i=mode.SelectedIndex();
            pin.Visibility(i==0?Visibility::Visible:Visibility::Collapsed);confirm.Visibility(pin.Visibility());
            recovery.Visibility(i==1?Visibility::Collapsed:Visibility::Visible);again.Visibility(recovery.Visibility());
            consent.Visibility(i==1?Visibility::Visible:Visibility::Collapsed);
            timeout.Visibility(i==1?Visibility::Collapsed:Visibility::Visible);
        };
        fields();mode.SelectionChanged([fields](auto const&,auto const&){fields();});
        auto save=button(root_,store_.exists()?L"Save":L"Continue");status_=label(root_,L"");
        if(store_.exists()){auto cancel=button(root_,L"Cancel");cancel.Click([this](auto const&,auto const&){if(ready())editor_page();});}
        save.Click([this,mode,current,pin,confirm,recovery,again,timeout,consent](auto const&,auto const&){
            if(!visible_||(store_.exists()&&!ready()))return;
            const auto open=mode.SelectedIndex()==1;
            const auto hello=mode.SelectedIndex()==2;
            if(open&&recovered_){message(L"Recovery can reset the PIN but cannot remove protection.");return;}
            if(open&&(!consent.IsChecked()||!consent.IsChecked().Value())){message(L"Confirm Open mode first.");return;}
            std::wstring p=pin.Password().c_str(),c=confirm.Password().c_str(),r=recovery.Password().c_str(),a=again.Password().c_str(),old=current.Password().c_str();
            pin.Password(L"");confirm.Password(L"");recovery.Password(L"");again.Password(L"");current.Password(L"");
            const auto raw=timeout.Text();UINT seconds=0;
            for(wchar_t ch:raw){if(ch<L'0'||ch>L'9'){seconds=0;break;}seconds=seconds*10+UINT(ch-L'0');}
            const bool matches=open||((hello||p==c)&&r==a);
            repaste::vault_crypto::wipe(c);repaste::vault_crypto::wipe(a);
            if(!matches){for(auto* value:{&p,&r,&old})repaste::vault_crypto::wipe(*value);message(L"Check credential confirmation.");return;}
            apply_policy(open?repaste::VaultMode::open:hello?repaste::VaultMode::hello:repaste::VaultMode::pin,std::move(p),std::move(r),seconds,std::move(old),recovered_);
        });
        if(store_.unlocked()&&store_.mode()!=repaste::VaultMode::open)timer_.Start();
        root_.PreviewKeyDown([this](auto const&,auto const&){if(store_.unlocked()&&!store_.expired())store_.touch();});
    }
    void update_outline(){
        if(!list_)return;
        for(size_t i=0;i<ids_.size();++i)
            if(auto container=list_.ContainerFromIndex(static_cast<int>(i)).try_as<ListViewItem>())
                if(auto root=container.ContentTemplateRoot().try_as<FrameworkElement>())
                    if(auto border=root.FindName(L"SecretSelectionBorder").try_as<Border>())
                        border.Visibility(static_cast<int>(i)==list_.SelectedIndex()?Visibility::Visible:Visibility::Collapsed);
    }
    void refresh(){
        if(!list_||!ready())return;
        loading_=true;list_.Items().Clear();ids_.clear();
        std::wstring q=search_.Text().c_str();
        int selected=-1;
        for(const auto& r:store_.records()){
            if(!repaste::matches(r.title,q)&&!repaste::matches(r.category,q)&&!repaste::matches(r.username,q))continue;
            if(r.id==editing_)selected=static_cast<int>(ids_.size());
            ids_.push_back(r.id);
            list_.Items().Append(box_value(hstring(r.category.empty()?r.title:r.title+L" — "+r.category)));
        }
        repaste::vault_crypto::wipe(q);
        if(selected<0&&!ids_.empty())selected=0;
        list_.SelectedIndex(selected);editing_=selected>=0?ids_[size_t(selected)]:0;loading_=false;update_outline();
    }
    void edit(uint64_t id){
        if(!ready())return;
        editing_=id;
        const auto& records=store_.records();
        const auto it=std::find_if(records.begin(),records.end(),[=](const auto& r){return r.id==id;});
        if(it==records.end())editing_=0;
        loading_=true;
        title_.Text(it==records.end()?hstring{}:hstring(it->title));
        category_.Text(it==records.end()?hstring{}:hstring(it->category));
        username_.Text(it==records.end()?hstring{}:hstring(it->username));
        url_.Text(it==records.end()?hstring{}:hstring(it->url));
        notes_.Text(it==records.end()?hstring{}:hstring(it->notes));
        secret_.PasswordRevealMode(PasswordRevealMode::Hidden);
        secret_.Password(it==records.end()?hstring{}:hstring(it->secret));
        loading_=false;message(L"");
    }
    void save(){
        if(!ready())return;
        repaste::SecretRecord record;
        record.title=title_.Text().c_str();record.category=category_.Text().c_str();record.username=username_.Text().c_str();
        record.secret=secret_.Password().c_str();record.url=url_.Text().c_str();record.notes=notes_.Text().c_str();
        auto next=store_.records();
        record.id=editing_;
        if(!record.id){
            uint64_t id=0;for(const auto& r:next)id=std::max(id,r.id);
            if(id>=UINT32_MAX){message(L"Record limit reached.");return;}
            record.id=id+1;next.push_back(record);
        }else{
            auto r=std::find_if(next.begin(),next.end(),[&](const auto& v){return v.id==record.id;});
            if(r==next.end())return;r->wipe();*r=record;
        }
        if(!store_.save(next)){message(L"Could not save. Title and secret are required.");return;}
        editor_page();message(L"Saved");
    }
    void remove(){
        if(!ready()||!editing_)return;
        // Explicit confirmation inline; do not use a modal window that changes focus.
        auto confirm=button(root_,L"Confirm delete selected record");
        confirm.Click([this,id=editing_,confirm](auto const&,auto const&){
            if(!ready()||id!=editing_)return;
            auto next=store_.records();
            next.erase(std::remove_if(next.begin(),next.end(),[=](const auto& r){return r.id==id;}),next.end());
            if(store_.save(next)){editor_page();message(L"Deleted");}else message(L"Could not delete.");
            confirm.IsEnabled(false);confirm.Visibility(Visibility::Collapsed);
        });
    }
    void copy(int field,bool paste=false){
        if(!ready()||!editing_)return;
        const auto& records=store_.records();
        const auto it=std::find_if(records.begin(),records.end(),[&](const auto& r){return r.id==editing_;});
        if(it==records.end())return;
        const std::wstring* value=field==0?&it->username:field==1?&it->secret:field==2?&it->url:&it->notes;
        if(value->empty()){message(L"This field is empty.");return;}
        transferring_=true;
        const auto result=paste?repaste::frontend::paste_secret(hwnd_,destination_,*value,clipboard_seconds_):
            repaste::frontend::copy_secret(hwnd_,*value,clipboard_seconds_)?repaste::frontend::SecretTransfer::copied:repaste::frontend::SecretTransfer::failed;
        transferring_=false;
        if(result==repaste::frontend::SecretTransfer::pasted||
            (result==repaste::frontend::SecretTransfer::copied&&(!paste||GetForegroundWindow()!=hwnd_))){
            repaste::frontend::dismiss();return;
        }
        message(result==repaste::frontend::SecretTransfer::copied?L"Automatic paste not confirmed. Value copied privately.":L"Original destination unavailable. Use Copy instead.");
    }
    void activity(){
        if(store_.mode()!=repaste::VaultMode::open)timer_.Start();
        root_.PreviewKeyDown([this](auto const&,auto const&){if(store_.unlocked()&&!store_.expired())store_.touch();});
        root_.PointerPressed([this](auto const&,auto const&){if(store_.unlocked()&&!store_.expired())store_.touch();});
    }
    void quick_save_page(){
        if(!ready()||pending_secret_.empty())return;
        page(L"Save as secret");
        auto name=text(root_,L"Name",200);title_=name;
        const bool multiline=pending_secret_.find_first_of(L"\r\n")!=std::wstring::npos;
        name.Text(hstring(std::wstring(multiline?L"Secure note":L"Password")+L" ("+std::to_wstring(pending_secret_.size())+L" characters)"));
        label(root_,L"The value stays hidden. The original remains in clipboard history.");
        StackPanel actions;actions.Orientation(Orientation::Horizontal);actions.Spacing(8);root_.Children().Append(actions);
        auto save_button=button(actions,L"Save"),cancel=button(actions,L"Cancel");
        status_=label(root_,L"");
        const auto submit=[this,name]{
            if(!ready()||pending_secret_.empty())return;
            repaste::SecretRecord record;record.title=name.Text().c_str();
            if(record.title.empty()){message(L"Enter a name.");return;}
            auto next=store_.records();uint64_t id=0;for(const auto& r:next)id=std::max(id,r.id);
            if(id>=UINT32_MAX){message(L"Record limit reached.");return;}
            record.id=id+1;record.secret=pending_secret_;next.push_back(record);
            if(!store_.save(next)){message(L"Could not save secret.");return;}
            clear_pending();editor_page();message(L"Saved");
        };
        save_button.Click([submit](auto const&,auto const&){submit();});
        name.PreviewKeyDown([this,submit](auto const&,Input::KeyRoutedEventArgs const& e){if(!composing_&&e.Key()==Windows::System::VirtualKey::Enter){e.Handled(true);submit();}});
        cancel.Click([this](auto const&,auto const&){clear_pending();editor_page();});
        activity();name.Focus(FocusState::Programmatic);name.SelectAll();
    }
    void edit_page(uint64_t id){
        if(!ready())return;
        page(L"");
        // Only the fields scroll; title and actions stay available at any scroll position.
        auto scroll=host_.Content().as<ScrollViewer>();
        host_.Content(nullptr);
        Grid layout;layout.RowSpacing(8);
        RowDefinition top;top.Height(GridLength{1,GridUnitType::Auto});layout.RowDefinitions().Append(top);
        RowDefinition middle;middle.Height(GridLength{1,GridUnitType::Star});layout.RowDefinitions().Append(middle);
        RowDefinition bottom;bottom.Height(GridLength{1,GridUnitType::Auto});layout.RowDefinitions().Append(bottom);
        TextBlock heading;heading.Text(id?L"Edit secret":L"New secret");heading.FontSize(16);
        heading.FontWeight(Windows::UI::Text::FontWeights::SemiBold());heading.Margin(Thickness{4,0,4,0});
        layout.Children().Append(heading);
        Grid::SetRow(scroll,1);layout.Children().Append(scroll);
        title_=text(root_,L"Name",200);secret_=password(root_,L"Secret");secret_.MaxLength(16384);
        auto reveal=CheckBox();reveal.Content(box_value(L"Reveal secret"));root_.Children().Append(reveal);
        Expander details;details.Header(box_value(L"More fields"));
        details.HorizontalAlignment(HorizontalAlignment::Stretch);
        details.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        details.IsExpanded(false);
        StackPanel fields;fields.Spacing(8);fields.HorizontalAlignment(HorizontalAlignment::Stretch);
        category_=text(fields,L"Category",256);username_=text(fields,L"Username",1024);
        url_=text(fields,L"URL",2048);notes_=text(fields,L"Notes",16384,true);details.Content(fields);root_.Children().Append(details);
        StackPanel footer;footer.Spacing(4);footer.Padding(Thickness{4,0,4,0});
        Grid::SetRow(footer,2);layout.Children().Append(footer);
        status_=label(footer,L"");status_.FontSize(12);status_.Visibility(Visibility::Collapsed);
        StackPanel actions;actions.Orientation(Orientation::Horizontal);actions.Spacing(8);
        actions.HorizontalAlignment(HorizontalAlignment::Right);footer.Children().Append(actions);
        auto cancel=button(actions,L"Cancel"),save_button=button(actions,L"Save");
        save_button.Click([this](auto const&,auto const&){save();});
        cancel.Click([this](auto const&,auto const&){editor_page();});
        reveal.Checked([this](auto const&,auto const&){if(ready()&&secret_)secret_.PasswordRevealMode(PasswordRevealMode::Visible);});
        reveal.Unchecked([this](auto const&,auto const&){if(secret_)secret_.PasswordRevealMode(PasswordRevealMode::Hidden);});
        for(auto const& box:{title_,category_,username_,url_,notes_})box.TextChanged([this](auto const&,auto const&){if(!loading_&&!store_.expired())store_.touch();});
        secret_.PasswordChanged([this](auto const&,auto const&){if(!loading_&&!store_.expired())store_.touch();});
        host_.Content(layout);
        edit(id);activity();title_.Focus(FocusState::Programmatic);
    }
    void editor_page(){
        if(!ready())return;
        if(!pending_secret_.empty()){quick_save_page();return;}
        page(L"");
        // Keep the search/actions above a virtualized, independently scrollable list.
        Grid layout;layout.RowSpacing(8);
        RowDefinition top;top.Height(GridLength{1,GridUnitType::Auto});layout.RowDefinitions().Append(top);
        RowDefinition middle;middle.Height(GridLength{1,GridUnitType::Star});layout.RowDefinitions().Append(middle);
        RowDefinition bottom;bottom.Height(GridLength{1,GridUnitType::Auto});layout.RowDefinitions().Append(bottom);
        if(auto old=host_.Content().try_as<ScrollViewer>())old.Content(nullptr);
        layout.Children().Append(root_);
        search_=text(root_,L"",256);search_.Header(nullptr);search_.PlaceholderText(L"Search secrets");
        StackPanel actions;actions.Orientation(Orientation::Horizontal);actions.Spacing(6);root_.Children().Append(actions);
        auto add=button(actions,L"New"),lock_button=button(actions,L"Lock");
        lock_button.Visibility(store_.mode()==repaste::VaultMode::open?Visibility::Collapsed:Visibility::Visible);
        Button more;more.Content(box_value(L"…"));MenuFlyout options;
        MenuFlyoutItem access;access.Text(L"Access settings");access.Click([this](auto const&,auto const&){policy_page();});options.Items().Append(access);
        MenuFlyoutItem ttl;ttl.Text(L"Clipboard timeout");ttl.Click([this](auto const&,auto const&){clipboard_page();});options.Items().Append(ttl);
        more.Flyout(options);actions.Children().Append(more);
        list_=ListView();list_.SelectionMode(ListViewSelectionMode::Single);list_.ItemTemplate(card_template_);list_.ItemContainerStyle(card_container_);
        ScrollViewer::SetVerticalScrollBarVisibility(list_,ScrollBarVisibility::Auto);
        ScrollViewer::SetHorizontalScrollBarVisibility(list_,ScrollBarVisibility::Disabled);
        Grid::SetRow(list_,1);layout.Children().Append(list_);
        StackPanel footer;footer.Spacing(4);Grid::SetRow(footer,2);layout.Children().Append(footer);
        StackPanel transfer;transfer.Orientation(Orientation::Horizontal);transfer.Spacing(6);footer.Children().Append(transfer);
        auto paste_button=button(transfer,L"Paste secret"),copy_button=button(transfer,L"Copy");
        Button record_more;record_more.Content(box_value(L"…"));MenuFlyout menu;
        MenuFlyoutItem edit_item;edit_item.Text(L"Edit");edit_item.Click([this](auto const&,auto const&){if(editing_)edit_page(editing_);});menu.Items().Append(edit_item);
        for(int i:{0,2,3}){MenuFlyoutItem item;const wchar_t* names[]{L"Copy username",L"Copy secret",L"Copy URL",L"Copy notes"};item.Text(names[i]);item.Click([this,i](auto const&,auto const&){copy(i);});menu.Items().Append(item);}
        for(int i:{0,2,3}){MenuFlyoutItem item;const wchar_t* names[]{L"Paste username",L"Paste secret",L"Paste URL",L"Paste notes"};item.Text(names[i]);item.Click([this,i](auto const&,auto const&){copy(i,true);});menu.Items().Append(item);}
        MenuFlyoutItem del;del.Text(L"Delete");del.Click([this](auto const&,auto const&){remove();});menu.Items().Append(del);
        record_more.Flyout(menu);transfer.Children().Append(record_more);
        status_=label(footer,L"");status_.FontSize(12);
        add.Click([this](auto const&,auto const&){edit_page(0);});
        lock_button.Click([this](auto const&,auto const&){repaste::frontend::clear_secret_clipboard();lock();});
        paste_button.Click([this](auto const&,auto const&){copy(1,true);});
        copy_button.Click([this](auto const&,auto const&){copy(1);});
        search_.TextChanged([this](auto const&,auto const&){if(!loading_)refresh();});
        list_.ContainerContentChanging([this](auto const&,ContainerContentChangingEventArgs const& e){
            if(auto root=e.ItemContainer().ContentTemplateRoot().try_as<FrameworkElement>())
                if(auto border=root.FindName(L"SecretSelectionBorder").try_as<Border>())
                    border.Visibility(!e.InRecycleQueue()&&e.ItemIndex()==list_.SelectedIndex()?Visibility::Visible:Visibility::Collapsed);
        });
        list_.SelectionChanged([this](auto const&,auto const&){
            if(loading_)return;
            const int i=list_.SelectedIndex();editing_=i>=0&&size_t(i)<ids_.size()?ids_[size_t(i)]:0;
            if(store_.unlocked()&&!store_.expired())store_.touch();
            update_outline();
        });
        host_.Content(layout);list_page_=true;
        refresh();activity();search_.Focus(FocusState::Programmatic);
        if(ids_.empty())message(L"No secrets. Use New or Save as secret from clipboard.");
    }
    void clipboard_page(){
        if(!ready())return;
        page(L"Clipboard timeout");
        label(root_,L"Other applications may read copied values until cleared.");
        ComboBox ttl;
        for(auto t:{L"10 seconds",L"30 seconds",L"60 seconds",L"5 minutes"})ttl.Items().Append(box_value(t));
        ttl.SelectedIndex(clipboard_seconds_==10?0:clipboard_seconds_==60?2:clipboard_seconds_==300?3:1);root_.Children().Append(ttl);
        ttl.SelectionChanged([this,ttl](auto const&,auto const&){const UINT durations[]{10,30,60,300};const int i=ttl.SelectedIndex();if(i>=0&&i<4)clipboard_seconds_=durations[i];});
        auto done=button(root_,L"Done");done.Click([this](auto const&,auto const&){editor_page();});activity();
    }

public:
    // Backup/restore asks for local authentication in Settings; the vault is
    // locked again immediately after the single authenticated operation.
    Windows::Foundation::IAsyncOperation<bool> authorize_backup(XamlRoot root,HWND owner){
        if(visible_||hello_busy_||closing_)co_return false;
        if(!opened_){opened_=true;valid_=store_.open_local();}
        if(!valid_)co_return false;
        if(!store_.exists()||store_.mode()==repaste::VaultMode::open)co_return true;
        store_.lock();
        const auto epoch=security_epoch_;
        const auto mode=store_.mode();
        ContentDialog dialog;dialog.XamlRoot(root);
        dialog.Title(box_value(L"Unlock Secrets"));
        dialog.PrimaryButtonText(mode==repaste::VaultMode::hello?L"Windows Hello":L"Unlock");
        dialog.SecondaryButtonText(L"Recovery password");dialog.CloseButtonText(L"Cancel");
        PasswordBox pin;pin.Header(box_value(L"RePaste PIN"));pin.MaxLength(12);pin.PasswordRevealMode(PasswordRevealMode::Hidden);
        if(mode==repaste::VaultMode::pin)dialog.Content(pin);
        else {TextBlock note;note.Text(L"Authenticate to include Secrets.");note.TextWrapping(TextWrapping::Wrap);dialog.Content(note);}
        const auto answer=co_await dialog.ShowAsync();
        std::wstring credential=pin.Password().c_str();pin.Password(L"");
        struct Wipe{std::wstring& s;~Wipe(){repaste::vault_crypto::wipe(s);}} wipe{credential};
        if(epoch!=security_epoch_||closing_||visible_||answer==ContentDialogResult::None)co_return false;
        if(answer==ContentDialogResult::Secondary){
            ContentDialog recover;recover.XamlRoot(root);recover.Title(box_value(L"Recovery password"));
            recover.PrimaryButtonText(L"Unlock");recover.CloseButtonText(L"Cancel");
            PasswordBox field;field.MaxLength(256);field.PasswordRevealMode(PasswordRevealMode::Hidden);recover.Content(field);
            const auto result=co_await recover.ShowAsync();
            repaste::vault_crypto::wipe(credential);credential=field.Password().c_str();field.Password(L"");
            if(epoch!=security_epoch_||closing_||visible_||result!=ContentDialogResult::Primary)co_return false;
            co_return store_.unlock(credential,true);
        }
        if(mode==repaste::VaultMode::pin)co_return store_.unlock(credential);
        hello_busy_=true;
        const auto envelope=store_.hello_envelope();
        repaste::vault_crypto::SecretKey proof;
        winrt::apartment_context ui;
        bool success=false;co_await winrt::resume_background();
        try{success=repaste::hello::unwrap(envelope,owner,proof);}catch(...){}
        co_await ui;hello_busy_=false;
        if(epoch!=security_epoch_||closing_||visible_)co_return false;
        co_return success&&store_.unlock_hello(proof);
    }
    void end_backup_access(){if(!visible_)store_.lock();}
    bool stage_restore_backup(const repaste::backup::Prepared& prepared,repaste::backup::Bytes& out){
        if(!opened_){opened_=true;valid_=store_.open_local();}
        if(!valid_)return false;
        if(!store_.exists())return store_.stage_restore_file(prepared.secret_items,prepared.vault_mode,prepared.vault_timeout,out);
        if(store_.mode()==repaste::VaultMode::open&&!store_.unlocked()){
            if(!store_.unlock())return false;
            const bool ok=store_.stage_restore_file(prepared.secret_items,prepared.vault_mode,prepared.vault_timeout,out);
            store_.lock();return ok;
        }
        const bool ok=store_.unlocked()&&!store_.expired()&&store_.stage_restore_file(prepared.secret_items,prepared.vault_mode,prepared.vault_timeout,out);
        end_backup_access();return ok;
    }
    bool export_backup(repaste::backup::SecretBytes& out){
        if(!opened_){opened_=true;valid_=store_.open_local();}
        if(!valid_)return false;
        if(!store_.exists()){
            repaste::backup::put(out,1);
            repaste::backup::put(out,static_cast<DWORD>(repaste::VaultMode::open));
            repaste::backup::put(out,60);
            repaste::backup::put(out,0);
            return true;
        }
        if(store_.mode()==repaste::VaultMode::open&&!store_.unlocked()){
            if(!store_.unlock())return false;
            const bool ok=repaste::backup::encode_secrets(store_,out);
            store_.lock();return ok;
        }
        const bool ok=store_.unlocked()&&!store_.expired()&&repaste::backup::encode_secrets(store_,out);
        end_backup_access();return ok;
    }
    void show(ContentControl const& host,HWND hwnd,ElementTheme theme,repaste::frontend::PasteTarget destination,
        DataTemplate const& card_template,Style const& card_container,std::wstring& pending){
        if(hello_busy_)return;
        ++security_epoch_;store_.lock();recovered_=false;destination_=destination;
        host_=host;hwnd_=hwnd;theme_=theme;card_template_=card_template;card_container_=card_container;
        clear_pending();pending_secret_.swap(pending);
        if(!opened_){opened_=true;valid_=store_.open_local();}
        if(!timer_){
            timer_=DispatcherTimer();timer_.Interval(std::chrono::seconds(1));
            timer_.Tick([this](auto const&,auto const&){if(store_.expired())lock();});
        }
        visible_=true;auth_page();
    }
    bool active()const{return visible_;}
    bool browsing()const{return list_page_&&!composing_;}
    void focus_search(){if(list_page_&&search_)search_.Focus(FocusState::Programmatic);}
    bool busy()const{return hello_busy_||transferring_;}
    void remask(){if(secret_)secret_.PasswordRevealMode(PasswordRevealMode::Hidden);}
    bool handle_key(Input::KeyRoutedEventArgs const& e){
        if(!visible_||composing_)return false;
        using Windows::System::VirtualKey;
        const auto key=e.Key();
        if(key==VirtualKey::Escape){
            if(hello_busy_)return true;
            if(!pending_secret_.empty()){clear_pending();if(store_.unlocked()&&!store_.expired())editor_page();else repaste::frontend::dismiss();return true;}
            if(list_page_&&search_&&!search_.Text().empty()){search_.Text(L"");return true;}
            if(!list_page_&&store_.unlocked()&&!store_.expired()){editor_page();return true;}
            repaste::frontend::dismiss();return true;
        }
        if(!list_page_||!list_||hello_busy_)return false;
        const bool ctrl=(GetKeyState(VK_CONTROL)&0x8000)!=0;
        const bool shift=(GetKeyState(VK_SHIFT)&0x8000)!=0,alt=(GetKeyState(VK_MENU)&0x8000)!=0;
        if(ctrl&&key==VirtualKey::F){search_.Focus(FocusState::Programmatic);return true;}
        if(!ctrl&&!shift&&!alt&&(key==VirtualKey::Up||key==VirtualKey::Down)&&!ids_.empty()){
            list_.SelectedIndex(std::clamp(list_.SelectedIndex()+(key==VirtualKey::Up?-1:1),0,static_cast<int>(ids_.size())-1));
            list_.ScrollIntoView(list_.SelectedItem());return true;
        }
        // Secret transfer remains an explicit field action, never automatic after unlock.
        return false;
    }
    void lock(){
        ++security_epoch_;store_.lock();recovered_=false;clear_pending();
        if(host_){reset_controls();if(visible_)auth_page();else host_.Content(nullptr);}
    }
    void hide(bool clear_clipboard=true){
        visible_=false;destination_={};lock();
        if(clear_clipboard)repaste::frontend::clear_secret_clipboard();
    }
    void close(){hide();closing_=true;host_=nullptr;}
    void theme(ElementTheme value){theme_=value;if(root_)root_.RequestedTheme(value);}
};
}
