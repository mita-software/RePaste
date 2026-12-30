#pragma once
#include "pch.h"
#include <microsoft.ui.xaml.window.h>
#include "../src/backup_sections.hpp"
#include "../src/frontend.hpp"
#include "../src/search.hpp"

namespace winrt::RePastePreview::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;

// Independent surface: no vault rows or queries enter the general panel.
class VaultView {
    repaste::VaultStore store_;
    Window window_{nullptr};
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
    void message(const wchar_t* text){if(status_)status_.Text(text);}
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
        if(multi){box.AcceptsReturn(true);box.TextWrapping(TextWrapping::Wrap);box.MinHeight(90);}
        panel.Children().Append(box);return box;
    }
    PasswordBox password(StackPanel const& panel,const wchar_t* caption){
        PasswordBox box;box.Header(box_value(caption));box.MaxLength(256);
        box.PasswordRevealMode(PasswordRevealMode::Hidden);panel.Children().Append(box);credentials_.push_back(box);return box;
    }
    void reset_controls(){
        if(timer_)timer_.Stop();
        loading_=true;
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
        root_=StackPanel();root_.Spacing(10);root_.Padding(Thickness{20,20,20,20});root_.RequestedTheme(theme_);
        TextBlock head=label(root_,heading);head.FontSize(24);
        ScrollViewer scroll;scroll.Content(root_);window_.Content(scroll);
    }
    void auth_page(bool setup=false,bool recovery=false){
        page(L"Secrets");
        if(!valid_){label(root_,L"Encrypted vault unavailable. Existing data has not been changed.");return;}
        if(setup||!store_.exists()){policy_page();return;}
        if(store_.mode()==repaste::VaultMode::open){
            label(root_,L"Open mode: anyone with access to this Windows account can open the vault.");
            auto unlock=button(root_,L"Open vault");status_=label(root_,L"");
            unlock.Click([this](auto const&,auto const&){if(visible_&&store_.unlock())editor_page();else message(L"Could not open vault.");});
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
        unlock.Click([this,credential,recovery](auto const&,auto const&){
            if(!visible_||hello_busy_)return;
            std::wstring value=credential.Password().c_str();credential.Password(L"");
            const bool ok=store_.unlock(value,recovery);repaste::vault_crypto::wipe(value);
            if(ok){recovered_=recovery;editor_page();}else message(L"Could not unlock. Check credentials or try again later.");
        });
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
        if(store_.exists()&&store_.expired()){lock();co_return;}
        if(success&&store_.configure(mode,pin,recovery,seconds,current,recovered,verify_hello?&proof:nullptr,
            mode==repaste::VaultMode::hello?&enrollment:nullptr)){
            recovered_=false;editor_page();
        }else message(L"Could not save secure access settings. Existing protection has not changed.");
    }
    void policy_page(){
        if(store_.exists()&&!ready())return;
        page(L"Vault access");
        label(root_,L"Windows Hello uses a device-local protected key. PIN adds independent protection. Open relies on your Windows account.");
        ComboBox mode;mode.Items().Append(box_value(L"PIN"));mode.Items().Append(box_value(L"Open"));mode.Items().Append(box_value(L"Windows Hello"));mode.SelectedIndex(store_.mode()==repaste::VaultMode::hello?2:store_.mode()==repaste::VaultMode::open&&store_.exists()?1:0);
        root_.Children().Append(mode);
        auto current=password(root_,recovered_?L"Current recovery password":L"Current PIN (when changing protected access)");
        if(!recovered_&&(!store_.exists()||store_.mode()!=repaste::VaultMode::pin))current.Visibility(Visibility::Collapsed);
        auto pin=password(root_,L"New PIN (6–12 digits)"),confirm=password(root_,L"Confirm PIN");
        auto recovery=password(root_,L"Recovery password (at least 12 characters)"),again=password(root_,L"Confirm recovery password");
        auto timeout=text(root_,L"Auto-lock seconds (10–3600)",4);timeout.Text(hstring(std::to_wstring(store_.timeout())));
        auto consent=CheckBox();consent.Content(box_value(L"I understand Open mode has no additional authentication."));root_.Children().Append(consent);
        auto save=button(root_,L"Save access settings");status_=label(root_,L"");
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
        repaste::vault_crypto::wipe(q);list_.SelectedIndex(selected);loading_=false;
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
        edit(record.id);refresh();message(L"Saved");
    }
    void remove(){
        if(!ready()||!editing_)return;
        // Explicit confirmation inline; do not use a modal window that changes focus.
        auto confirm=button(root_,L"Confirm delete selected record");
        confirm.Click([this,id=editing_,confirm](auto const&,auto const&){
            if(!ready()||id!=editing_)return;
            auto next=store_.records();
            next.erase(std::remove_if(next.begin(),next.end(),[=](const auto& r){return r.id==id;}),next.end());
            if(store_.save(next)){edit(0);refresh();message(L"Deleted");}else message(L"Could not delete.");
            confirm.IsEnabled(false);confirm.Visibility(Visibility::Collapsed);
        });
    }
    void copy(int field,bool paste=false){
        if(!ready()||!editing_)return;
        const auto& records=store_.records();
        const auto it=std::find_if(records.begin(),records.end(),[&](const auto& r){return r.id==editing_;});
        if(it==records.end())return;
        const std::wstring* value=field==0?&it->username:field==1?&it->secret:field==2?&it->url:&it->notes;
        if(paste){
            const auto result=repaste::frontend::paste_secret(hwnd_,destination_,*value,clipboard_seconds_);
            if(result==repaste::frontend::SecretTransfer::pasted){
                // Clipboard expiry remains armed; do not clear before target processes Ctrl+V.
                hide(false);return;
            }
            message(result==repaste::frontend::SecretTransfer::copied?L"Automatic paste not confirmed. Value copied privately.":L"Original destination unavailable. Use Copy instead.");
        }else message(repaste::frontend::copy_secret(hwnd_,*value,clipboard_seconds_)?L"Copied privately. Paste into the intended application.":L"Could not copy the selected field.");
    }
    void editor_page(){
        if(!ready())return;
        page(L"Secrets");
        label(root_,L"Clipboard values may be read by other applications until cleared.");
        StackPanel actions;actions.Orientation(Orientation::Horizontal);actions.Spacing(8);root_.Children().Append(actions);
        auto add=button(actions,L"New"),lock_button=button(actions,L"Lock"),settings=button(actions,L"Access settings");
        search_=text(root_,L"Search vault",256);
        list_=ListView();list_.MaxHeight(200);root_.Children().Append(list_);
        title_=text(root_,L"Title",200);category_=text(root_,L"Category",256);username_=text(root_,L"Username",1024);
        secret_=password(root_,L"Secret");secret_.MaxLength(16384);
        auto reveal=CheckBox();reveal.Content(box_value(L"Reveal secret"));root_.Children().Append(reveal);
        url_=text(root_,L"URL",2048);notes_=text(root_,L"Notes",16384,true);
        auto ttl=ComboBox();ttl.Header(box_value(L"Clear copied value after"));
        for(auto t:{L"10 seconds",L"30 seconds",L"60 seconds",L"5 minutes"})ttl.Items().Append(box_value(t));
        ttl.SelectedIndex(clipboard_seconds_==10?0:clipboard_seconds_==60?2:clipboard_seconds_==300?3:1);root_.Children().Append(ttl);
        StackPanel bottom;bottom.Orientation(Orientation::Horizontal);bottom.Spacing(8);root_.Children().Append(bottom);
        auto save_button=button(bottom,L"Save");
        Button more;more.Content(box_value(L"More"));MenuFlyout menu;
        for(int i=0;i<4;++i){MenuFlyoutItem item;const wchar_t* names[]{L"Copy username",L"Copy secret",L"Copy URL",L"Copy notes"};item.Text(names[i]);item.Click([this,i](auto const&,auto const&){copy(i);});menu.Items().Append(item);}
        for(int i=0;i<4;++i){MenuFlyoutItem item;const wchar_t* names[]{L"Paste username",L"Paste secret",L"Paste URL",L"Paste notes"};item.Text(names[i]);item.IsEnabled(destination_.window!=nullptr);item.Click([this,i](auto const&,auto const&){copy(i,true);});menu.Items().Append(item);}
        MenuFlyoutItem del;del.Text(L"Delete");del.Click([this](auto const&,auto const&){remove();});menu.Items().Append(del);more.Flyout(menu);bottom.Children().Append(more);
        status_=label(root_,L"");
        add.Click([this,reveal](auto const&,auto const&){reveal.IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());edit(0);refresh();});
        lock_button.Click([this](auto const&,auto const&){repaste::frontend::clear_secret_clipboard();lock();});
        settings.Click([this](auto const&,auto const&){policy_page();});
        save_button.Click([this,reveal](auto const&,auto const&){reveal.IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());save();});
        reveal.Checked([this](auto const&,auto const&){if(ready())secret_.PasswordRevealMode(PasswordRevealMode::Visible);});
        reveal.Unchecked([this](auto const&,auto const&){if(secret_)secret_.PasswordRevealMode(PasswordRevealMode::Hidden);});
        ttl.SelectionChanged([this,ttl](auto const&,auto const&){const UINT durations[]{10,30,60,300};const int i=ttl.SelectedIndex();if(i>=0&&i<4)clipboard_seconds_=durations[i];});
        search_.TextChanged([this](auto const&,auto const&){if(!loading_)refresh();});
        list_.SelectionChanged([this,reveal](auto const&,auto const&){if(loading_)return;const int i=list_.SelectedIndex();if(i>=0&&size_t(i)<ids_.size()){reveal.IsChecked(box_value(false).as<Windows::Foundation::IReference<bool>>());edit(ids_[size_t(i)]);}});
        for(auto const& box:{title_,category_,username_,url_,notes_})box.TextChanged([this](auto const&,auto const&){if(!loading_)store_.touch();});
        secret_.PasswordChanged([this](auto const&,auto const&){if(!loading_)store_.touch();});
        root_.PreviewKeyDown([this](auto const&,auto const&){if(store_.unlocked()&&!store_.expired())store_.touch();});
        refresh();
        if(store_.mode()!=repaste::VaultMode::open)timer_.Start();
    }
public:
    bool stage_restore_backup(const repaste::backup::Prepared& prepared,repaste::backup::Bytes& out){
        if(!opened_){opened_=true;valid_=store_.open_local();}
        if(!valid_)return false;
        if(!store_.exists())return store_.stage_restore_file(prepared.secret_items,prepared.vault_mode,prepared.vault_timeout,out);
        if(store_.mode()==repaste::VaultMode::open&&!store_.unlocked()){
            if(!store_.unlock())return false;
            const bool ok=store_.stage_restore_file(prepared.secret_items,prepared.vault_mode,prepared.vault_timeout,out);
            store_.lock();return ok;
        }
        return ready()&&store_.stage_restore_file(prepared.secret_items,prepared.vault_mode,prepared.vault_timeout,out);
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
        return ready()&&repaste::backup::encode_secrets(store_,out);
    }
    void show(ElementTheme theme,repaste::frontend::PasteTarget destination){
        if(hello_busy_){if(window_)window_.Activate();return;}
        ++security_epoch_;store_.lock();recovered_=false;destination_=destination;
        theme_=theme;
        if(!opened_){opened_=true;valid_=store_.open_local();}
        if(!window_){
            window_=Window();window_.Title(L"RePaste — Secrets");
            window_.as<IWindowNative>()->get_WindowHandle(&hwnd_);
            SetWindowPos(hwnd_,nullptr,0,0,650,760,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            timer_=DispatcherTimer();timer_.Interval(std::chrono::seconds(1));
            timer_.Tick([this](auto const&,auto const&){if(store_.expired())lock();});
            window_.AppWindow().Closing([this](auto const&,auto const& e){if(!closing_){e.Cancel(true);hide();}});
            window_.Activated([this](auto const&,auto const& e){
                if(visible_&&e.WindowActivationState()==WindowActivationState::Deactivated&&secret_)
                    secret_.PasswordRevealMode(PasswordRevealMode::Hidden);
            });
        }
        visible_=true;auth_page();window_.Activate();
    }
    void lock(){
        ++security_epoch_;store_.lock();recovered_=false;
        if(window_){reset_controls();if(visible_)auth_page();else window_.Content(nullptr);}
    }
    void hide(bool clear_clipboard=true){
        visible_=false;destination_={};lock();if(window_)window_.AppWindow().Hide();
        if(clear_clipboard)repaste::frontend::clear_secret_clipboard();
    }
    void close(){hide();closing_=true;if(window_)window_.Close();window_=nullptr;}
    void theme(ElementTheme value){theme_=value;if(root_)root_.RequestedTheme(value);}
};
}
