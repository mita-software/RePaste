#include "backup_sections.hpp"
int main(){
    using namespace repaste::backup;
    Archive a,b;
    a.sections[history]={1,2,3};a.sections[secrets]={4,5};
    Bytes file;
    if(!seal(a,L"synthetic backup password",file)||!unseal(file,L"synthetic backup password",b))return 1;
    if(b.sections[history]!=a.sections[history]||b.sections[secrets]!=a.sections[secrets]||b.has(prompts))return 2;
    if(unseal(file,L"incorrect backup password",b))return 3;
    file.back()^=1;if(unseal(file,L"synthetic backup password",b))return 4;
    SecretBytes plain;
    if(!pack(a,plain))return 5;
    plain.push_back(0);if(unpack(plain,b))return 6;
    plain.pop_back();plain[0]=128;if(unpack(plain,b))return 7;
    if(b.sections[secrets]!=a.sections[secrets])return 8;
    using namespace repaste;
    Archive typed;
    Item h;h.id=1;h.text=L"history";
    Item p;p.id=2;p.text=L"pinned";p.pinned=true;
    const std::vector<Item> items{h,p};
    if(!encode_history(items,false,typed.sections[history])||
       !encode_history(items,true,typed.sections[pinned]))return 9;
    SettingsData preferences;preferences.clipboard.exclusions=L"example.exe";preferences.startup=true;
    if(!encode_settings(preferences,typed.sections[settings]))return 10;
    if(!PromptStore::export_records({}, {},typed.sections[prompts]))return 11;
    put(typed.sections[secrets],1);put(typed.sections[secrets],2);put(typed.sections[secrets],60);
    put(typed.sections[secrets],0); // Empty protected vault.
    auto candidate=prepare(typed);
    if(!candidate||candidate->history_items.items.size()!=1||candidate->pinned_items.items.size()!=1||
        candidate->history_items.items[0].id!=1||candidate->pinned_items.items[0].id!=2||
        candidate->preferences.clipboard.exclusions!=L"example.exe"||!candidate->preferences.startup||
        candidate->vault_mode!=VaultMode::pin||!candidate->secret_items.empty())return 12;
    typed.sections[settings].push_back(0);if(prepare(typed))return 13;
    typed.sections[settings].pop_back();
    typed.sections[history].swap(typed.sections[pinned]);if(prepare(typed))return 14;
    typed.sections[history].swap(typed.sections[pinned]);
    typed.sections[secrets][4]=0;if(prepare(typed))return 15;
    typed.sections[secrets][4]=2;
    typed.sections[prompts].push_back(0);if(prepare(typed))return 16;
    Archive selective;
    if(!encode_history({},false,selective.sections[history])||!prepare(selective)||selective.has(pinned))return 17;

    // A selected empty history clears history only; destination pins survive.
    auto empty=prepare(selective);
    auto replacement=prepare_history_replacement(selective,*empty,items);
    if(!replacement||replacement->items.size()!=1||replacement->items[0].id!=p.id||
        !replacement->items[0].pinned||items.size()!=2)return 18;

    Archive history_only;
    Item incoming=h;incoming.id=3;incoming.text=L"restored";
    if(!encode_history({incoming},false,history_only.sections[history]))return 19;
    auto decoded=prepare(history_only);
    if(!decoded)return 20;
    replacement=prepare_history_replacement(history_only,*decoded,items);
    if(!replacement||replacement->items.size()!=2||
        replacement->items[0].id!=p.id||replacement->items[0].text!=p.text||
        replacement->items[1].id!=incoming.id||replacement->items[1].text!=incoming.text)return 21;

    Archive pinned_only;
    if(!encode_history({},true,pinned_only.sections[pinned]))return 22;
    decoded=prepare(pinned_only);
    if(!decoded)return 23;
    replacement=prepare_history_replacement(pinned_only,*decoded,items);
    if(!replacement||replacement->items.size()!=1||replacement->items[0].id!=h.id||
        replacement->items[0].pinned)return 24;

    // An identity collision with a retained record must not erase that record.
    incoming.id=p.id;
    if(!encode_history({incoming},false,history_only.sections[history]))return 25;
    decoded=prepare(history_only);
    if(!decoded||prepare_history_replacement(history_only,*decoded,items))return 26;

    Archive full_clipboard;
    if(!encode_history(items,false,full_clipboard.sections[history])||
        !encode_history(items,true,full_clipboard.sections[pinned]))return 27;
    decoded=prepare(full_clipboard);
    if(!decoded)return 28;
    replacement=prepare_history_replacement(full_clipboard,*decoded,{});
    if(!replacement||replacement->items.size()!=2||replacement->items[0].id!=h.id||
        replacement->items[1].id!=p.id)return 29;

    // Combined capacity is checked against the destination before any write.
    std::vector<Item> retained(max_items,p);
    for(size_t i=0;i<retained.size();++i)retained[i].id=100+i;
    incoming.id=3;
    if(!encode_history({incoming},false,history_only.sections[history]))return 30;
    decoded=prepare(history_only);
    if(!decoded||prepare_history_replacement(history_only,*decoded,retained)||
        retained.size()!=max_items)return 31;
    return 0;
}
