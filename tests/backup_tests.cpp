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
    return 0;
}
