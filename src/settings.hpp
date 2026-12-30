#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <algorithm>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>
#include "history_store.hpp"

namespace repaste {
struct Settings {
    UINT count = static_cast<UINT>(max_items);
    UINT megabytes = static_cast<UINT>(max_history_bytes / (1024*1024));
    bool thumbnails = true;
    std::wstring exclusions;
};
inline constexpr wchar_t settings_key[] = L"Software\\RePaste";
inline constexpr wchar_t settings_value[] = L"ClipboardPreferences";
inline bool valid_settings(const Settings& s) {
    return s.count >= 1 && s.count <= max_items && s.megabytes >= 1 &&
        s.megabytes <= max_history_bytes / (1024*1024) && s.exclusions.size() <= 4096;
}
inline bool encode_settings_value(const Settings& s,std::vector<BYTE>& value) {
    if (!valid_settings(s)) return false;
    std::wstring text = std::to_wstring(s.count) + L"\n" + std::to_wstring(s.megabytes) +
        L"\n" + (s.thumbnails ? L"1\n" : L"0\n") + s.exclusions;
    DATA_BLOB plain{static_cast<DWORD>(text.size()*sizeof(wchar_t)),reinterpret_cast<BYTE*>(text.data())}, cipher{};
    const BOOL ok = CryptProtectData(&plain,L"RePaste preferences",nullptr,nullptr,nullptr,
        CRYPTPROTECT_UI_FORBIDDEN,&cipher);
    SecureZeroMemory(text.data(),text.size()*sizeof(wchar_t));
    if(!ok)return false;
    struct Release { DATA_BLOB& blob; ~Release(){LocalFree(blob.pbData);} } release{cipher};
    value.assign(cipher.pbData,cipher.pbData+cipher.cbData);return true;
}
inline bool save_settings(const Settings& s) {
    std::vector<BYTE> cipher;if(!encode_settings_value(s,cipher))return false;
    HKEY key{};
    bool ok = RegCreateKeyExW(HKEY_CURRENT_USER,settings_key,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)==ERROR_SUCCESS;
    if (ok) {
        ok = RegSetValueExW(key,settings_value,0,REG_BINARY,cipher.data(),static_cast<DWORD>(cipher.size()))==ERROR_SUCCESS;
        RegCloseKey(key);
    }
    return ok;
}
inline bool load_settings(Settings& s) {
    DWORD bytes{};
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER,settings_key,settings_value,RRF_RT_REG_BINARY,nullptr,nullptr,&bytes);
    if (status==ERROR_FILE_NOT_FOUND || status==ERROR_PATH_NOT_FOUND) return true;
    if (status!=ERROR_SUCCESS || !bytes || bytes>32768) return false;
    std::vector<BYTE> data(bytes);
    if (RegGetValueW(HKEY_CURRENT_USER,settings_key,settings_value,RRF_RT_REG_BINARY,nullptr,data.data(),&bytes)!=ERROR_SUCCESS) return false;
    DATA_BLOB cipher{bytes,data.data()}, plain{};
    if (!CryptUnprotectData(&cipher,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&plain)) return false;
    std::wstring text;
    if (plain.cbData % sizeof(wchar_t)==0 && plain.cbData<=9000) {
        text.resize(plain.cbData/sizeof(wchar_t));
        if (!text.empty()) std::memcpy(text.data(),plain.pbData,plain.cbData);
    }
    if (plain.cbData) SecureZeroMemory(plain.pbData,plain.cbData);
    LocalFree(plain.pbData);
    const auto a=text.find(L'\n'), b=a==std::wstring::npos?a:text.find(L'\n',a+1),
               c=b==std::wstring::npos?b:text.find(L'\n',b+1);
    bool ok=false;
    if (c!=std::wstring::npos) {
        const auto number=[](const std::wstring& value)->UINT {
            if (value.empty() || value.size()>3 || value.find_first_not_of(L"0123456789")!=std::wstring::npos) return 0;
            return static_cast<UINT>(std::wcstoul(value.c_str(),nullptr,10));
        };
        Settings candidate;
        candidate.count=number(text.substr(0,a));
        candidate.megabytes=number(text.substr(a+1,b-a-1));
        const auto flag=text.substr(b+1,c-b-1);
        candidate.thumbnails=flag==L"1";
        candidate.exclusions=text.substr(c+1);
        if ((flag==L"1"||flag==L"0") && valid_settings(candidate)) { s=std::move(candidate); ok=true; }
    }
    if (!text.empty()) SecureZeroMemory(text.data(),text.size()*sizeof(wchar_t));
    return ok;
}
inline std::vector<std::wstring> exclusion_names(std::wstring_view text) {
    std::vector<std::wstring> names;
    while (!text.empty()) {
        const auto end=text.find_first_of(L"\r\n;,");
        auto name=text.substr(0,end);
        const auto first=name.find_first_not_of(L" \t"), last=name.find_last_not_of(L" \t");
        if (first!=std::wstring_view::npos) {
            name=name.substr(first,last-first+1);
            const auto slash=name.find_last_of(L"\\/");
            if (slash!=std::wstring_view::npos) name.remove_prefix(slash+1);
            if (!name.empty()) names.emplace_back(name);
        }
        if (end==std::wstring_view::npos) break;
        text.remove_prefix(end+1);
    }
    return names;
}
inline bool excluded_owner(HWND owner,const std::vector<std::wstring>& names) {
    if (names.empty()) return false;
    DWORD pid{};
    if (!owner || !GetWindowThreadProcessId(owner,&pid)) return true;
    const HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if (!process) return true;
    std::wstring path(32768,L'\0');
    DWORD length=static_cast<DWORD>(path.size());
    const BOOL ok=QueryFullProcessImageNameW(process,0,path.data(),&length);
    CloseHandle(process);
    if (!ok) return true;
    path.resize(length);
    const auto pos=path.find_last_of(L"\\/");
    const wchar_t* name=path.c_str()+(pos==std::wstring::npos?0:pos+1);
    for (const auto& excluded:names)
        if (CompareStringOrdinal(name,-1,excluded.c_str(),-1,TRUE)==CSTR_EQUAL) return true;
    return false;
}
}
