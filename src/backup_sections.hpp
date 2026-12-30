#pragma once
#include "backup_archive.hpp"
#include "history_store.hpp"
#include "prompt_store.hpp"
#include "ui_preferences.hpp"
#include "vault_store.hpp"
#include <memory>

namespace repaste::backup {
// Portable section payloads contain data and policy, never local key envelopes,
// authentication state, registry paths or executable paths.
struct SettingsData {
    Settings clipboard;
    UiPreferences ui;
    bool startup{};
};
struct HistoryData {
    std::vector<Item> items;
    ~HistoryData(){for(auto& item:items)item.wipe();}
};
struct Prepared {
    HistoryData history_items,pinned_items;
    std::vector<Prompt> prompt_items;
    std::vector<std::wstring> categories;
    std::vector<SecretRecord> secret_items;
    VaultMode vault_mode=VaultMode::open;
    UINT vault_timeout=60;
    SettingsData preferences;
};
struct Reader {
    const Bytes& bytes;
    size_t pos{};
    bool get(DWORD& n){
        if(bytes.size()-pos<4)return false;
        std::memcpy(&n,bytes.data()+pos,4);pos+=4;return true;
    }
    bool end() const{return pos==bytes.size();}
};
inline bool valid_preferences(const SettingsData& s){
    return valid_settings(s.clipboard)&&s.clipboard.exclusions.find(L'\0')==std::wstring::npos&&s.ui.valid();
}
inline bool encode_settings(const SettingsData& s,SecretBytes& out){
    if(!valid_preferences(s))return false;
    SecretBytes next;
    put(next,1);put(next,s.clipboard.count);put(next,s.clipboard.megabytes);
    put(next,s.clipboard.thumbnails?1:0);put(next,s.startup?1:0);
    const auto& p=s.ui;
    for(DWORD n:{p.version,p.theme,p.emoji,p.hidden,p.default_section,p.replace_winv})put(next,n);
    for(DWORD n:p.order)put(next,n);
    for(DWORD n:{p.replace_emoji,p.prompts_key,p.secrets_key})put(next,n);
    const auto& names=s.clipboard.exclusions;
    put(next,static_cast<DWORD>(names.size()));
    const auto data=reinterpret_cast<const BYTE*>(names.data());
    next.insert(next.end(),data,data+names.size()*sizeof(wchar_t));
    wipe(out);out.swap(next);return true;
}
inline bool decode_settings(const Bytes& bytes,SettingsData& out){
    Reader r{bytes};SettingsData next;
    DWORD version{},n{},mb{},thumbs{},startup{},length{};
    if(!r.get(version)||version!=1||!r.get(n)||!r.get(mb)||!r.get(thumbs)||thumbs>1||
        !r.get(startup)||startup>1)return false;
    next.clipboard.count=n;next.clipboard.megabytes=mb;next.clipboard.thumbnails=thumbs!=0;next.startup=startup!=0;
    auto& p=next.ui;
    for(auto field:{&p.version,&p.theme,&p.emoji,&p.hidden,&p.default_section,&p.replace_winv})if(!r.get(*field))return false;
    for(auto& id:p.order)if(!r.get(id))return false;
    for(auto field:{&p.replace_emoji,&p.prompts_key,&p.secrets_key})if(!r.get(*field))return false;
    if(!r.get(length)||length>4096||size_t(length)*sizeof(wchar_t)!=bytes.size()-r.pos)return false;
    next.clipboard.exclusions.resize(length);
    if(length)std::memcpy(next.clipboard.exclusions.data(),bytes.data()+r.pos,length*sizeof(wchar_t));
    if(!valid_preferences(next))return false;
    out=std::move(next);return true;
}
inline bool encode_history(const std::vector<Item>& items,bool pinned_only,SecretBytes& out){
    HistoryData selected;
    for(const auto& item:items)if(item.pinned==pinned_only)selected.items.push_back(item);
    SecretBytes next;
    auto bytes=HistoryStore::export_records(selected.items);next.swap(bytes);
    HistoryData check;
    if(!HistoryStore::import_records(next.data(),next.size(),check.items))return false;
    wipe(out);out.swap(next);return true;
}
inline bool decode_history(const Bytes& bytes,bool pinned_only,HistoryData& out){
    if(!HistoryStore::import_records(bytes.data(),bytes.size(),out.items))return false;
    return std::all_of(out.items.begin(),out.items.end(),[=](const Item& i){return i.pinned==pinned_only;});
}
inline bool encode_secrets(const VaultStore& vault,SecretBytes& out){
    SecretBytes records,next;
    if(!vault.export_records(records))return false;
    put(next,1);put(next,static_cast<DWORD>(vault.mode()));put(next,vault.timeout());
    next.insert(next.end(),records.begin(),records.end());
    wipe(out);out.swap(next);return true;
}
inline bool decode_secrets(const Bytes& bytes,Prepared& out){
    Reader r{bytes};DWORD version{},mode{},timeout{};
    if(!r.get(version)||version!=1||!r.get(mode)||mode<1||mode>3||
       !r.get(timeout)||timeout<10||timeout>3600)return false;
    SecretBytes records(bytes.begin()+r.pos,bytes.end());
    if(!VaultStore::import_records(records,out.secret_items))return false;
    out.vault_mode=static_cast<VaultMode>(mode);out.vault_timeout=timeout;return true;
}
// Decode every selected section before exposing any candidate to the restore path.
// An empty, encoded record list is distinct from an absent section.
inline std::unique_ptr<Prepared> prepare(const Archive& archive){
    auto next=std::make_unique<Prepared>();bool any=false;
    for(size_t i=0;i<count;++i){
        if(archive.sections[i].empty())continue;
        any=true;if(archive.sections[i].size()>limits[i])return {};
    }
    if(!any)return {};
    if(archive.has(history)&&!decode_history(archive.sections[history],false,next->history_items))return {};
    if(archive.has(pinned)&&!decode_history(archive.sections[pinned],true,next->pinned_items))return {};
    size_t total=0;
    for(const auto& i:next->history_items.items){
        total+=i.bytes();
        if(std::any_of(next->pinned_items.items.begin(),next->pinned_items.items.end(),
            [&](const Item& p){return p.id==i.id;}))return {};
    }
    for(const auto& i:next->pinned_items.items)total+=i.bytes();
    if(total>max_history_bytes||next->history_items.items.size()+next->pinned_items.items.size()>max_items)return {};
    const auto& p=archive.sections[prompts];
    if(archive.has(prompts)&&!PromptStore::import_records(p.data(),p.size(),next->prompt_items,next->categories))return {};
    if(archive.has(secrets)&&!decode_secrets(archive.sections[secrets],*next))return {};
    if(archive.has(settings)&&!decode_settings(archive.sections[settings],next->preferences))return {};
    return next;
}

// Stage the selected clipboard sections against the destination snapshot.
// This is a preflight operation only: no persistence, eviction or ID rewriting.
// Preserve the relative order and IDs of records in every unselected section.
inline std::unique_ptr<HistoryData> prepare_history_replacement(
    const Archive& archive,const Prepared& prepared,const std::vector<Item>& current){
    const bool replace_history=archive.has(history),replace_pinned=archive.has(pinned);
    if(!replace_history&&!replace_pinned)return {};
    auto next=std::make_unique<HistoryData>();
    size_t total=0;
    const auto append=[&](const Item& item){
        const auto bytes=item.bytes();
        if(!item.id||!bytes||bytes>max_record_bytes||next->items.size()>=max_items||
            bytes>max_history_bytes-total||
            std::any_of(next->items.begin(),next->items.end(),
                [&](const Item& existing){return existing.id==item.id;}))return false;
        next->items.push_back(item);total+=bytes;return true;
    };
    // Keep destination records outside the selected sections, then append the
    // incoming section lists in their stored order. Fail rather than silently
    // evict an unrelated record or overwrite a colliding identity.
    for(const auto& item:current){
        if(item.pinned?replace_pinned:replace_history)continue;
        if(!append(item))return {};
    }
    if(replace_history)
        for(const auto& item:prepared.history_items.items)
            if(item.pinned||!append(item))return {};
    if(replace_pinned)
        for(const auto& item:prepared.pinned_items.items)
            if(!item.pinned||!append(item))return {};
    return next;
}

// Local ciphertext candidates for the restore transaction. Empty buffers mean
// untouched stores. History and pins share one physical file. No live writes.
struct StagedFiles {
    Bytes history_file,prompt_file,vault_file;
};
inline bool protect_local(SecretBytes& plain,const wchar_t* description,Bytes& result){
    DATA_BLOB in{static_cast<DWORD>(plain.size()),plain.data()},out{};
    if(!CryptProtectData(&in,description,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))return false;
    struct Release { DATA_BLOB& blob; ~Release(){LocalFree(blob.pbData);} } release{out};
    Bytes next(out.pbData,out.pbData+out.cbData);result.swap(next);return true;
}
inline std::unique_ptr<StagedFiles> stage_content_files(const Archive& archive,const Prepared& prepared,
    const HistoryData* replacement){
    auto staged=std::make_unique<StagedFiles>();
    if(archive.has(history)||archive.has(pinned)){
        if(!replacement)return {};
        SecretBytes plain;
        auto encoded=HistoryStore::export_records(replacement->items);plain.swap(encoded);
        if(!protect_local(plain,L"RePaste history",staged->history_file))return {};
    }
    if(archive.has(prompts)){
        SecretBytes plain;
        if(!PromptStore::export_records(prepared.prompt_items,prepared.categories,plain)||
            !protect_local(plain,L"RePaste prompts",staged->prompt_file))return {};
    }
    return staged;
}
inline std::unique_ptr<StagedFiles> stage_files(const Archive& archive,const Prepared& prepared,
    const std::vector<Item>& current,const VaultStore* vault){
    auto replacement=prepare_history_replacement(archive,prepared,current);
    auto staged=stage_content_files(archive,prepared,replacement.get());
    if(!staged)return {};
    if(archive.has(secrets)&&(!vault||!vault->stage_restore_file(prepared.secret_items,
        prepared.vault_mode,prepared.vault_timeout,staged->vault_file)))return {};
    return staged;
}
}
