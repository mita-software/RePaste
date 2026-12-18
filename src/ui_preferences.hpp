#pragma once
#include "settings.hpp"
#include <array>
namespace repaste {
// No content or credentials in these preferences; fixed-size validated registry record.
struct UiPreferences {
    DWORD version=2,theme=0,emoji=0,hidden=0,default_section=0,replace_winv=0;
    std::array<DWORD,9> order{0,1,2,8,3,4,7,5,6};
    DWORD replace_emoji=0,prompts_key=0,secrets_key=0;
    bool visible(unsigned id) const{return id<9&&!(hidden&(1u<<id));}
    bool valid() const {
        if(version!=2||theme>2||emoji>1||hidden>510+1||!visible(default_section)||default_section==8||replace_winv>1||
            (replace_winv&&!visible(0))||replace_emoji>1||(replace_emoji&&!visible(4))||
            (prompts_key&&!visible(2))||(secrets_key&&!visible(8)))return false;
        const auto key=[](DWORD k){return !k||(k>='A'&&k<='Z'&&k!='V');};
        if(!key(prompts_key)||!key(secrets_key)||(prompts_key&&prompts_key==secrets_key))return false;
        unsigned seen=0;for(auto id:order){if(id>=9||(seen&(1u<<id)))return false;seen|=1u<<id;}
        return seen==511;
    }
};
inline bool load_ui_preferences(UiPreferences& p){
    UiPreferences next;DWORD bytes=sizeof(next);
    auto result=RegGetValueW(HKEY_CURRENT_USER,settings_key,L"UiPreferences",RRF_RT_REG_BINARY,nullptr,&next,&bytes);
    if(result==ERROR_FILE_NOT_FOUND||result==ERROR_PATH_NOT_FOUND)return true;
    if(result!=ERROR_SUCCESS)return false;
    if(bytes==sizeof(next)-3*sizeof(DWORD)&&next.version==1){next.version=2;next.replace_emoji=next.prompts_key=next.secrets_key=0;}
    else if(bytes!=sizeof(next))return false;
    if(!next.valid())return false;
    p=next;return true;
}
inline bool save_ui_preferences(const UiPreferences& p){
    if(!p.valid())return false;
    HKEY key{};
    if(RegCreateKeyExW(HKEY_CURRENT_USER,settings_key,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)!=ERROR_SUCCESS)return false;
    const bool ok=RegSetValueExW(key,L"UiPreferences",0,REG_BINARY,reinterpret_cast<const BYTE*>(&p),sizeof(p))==ERROR_SUCCESS;
    RegCloseKey(key);return ok;
}
inline constexpr const wchar_t* section_names[]{L"Clipboard",L"Pinned",L"AI Prompts",L"Recent",L"Emoji",L"Kaomoji",L"Symbols",L"GIF",L"Secrets"};
}
