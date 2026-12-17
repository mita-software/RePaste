#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <filesystem>
#include <vector>
#include <string>
#include <cstring>
#include <cstdint>
#include <algorithm>

namespace repaste {
struct Prompt {
    uint64_t id{};
    std::wstring title, text, category;
    bool favorite{};
};
class PromptStore {
    static constexpr DWORD magic=0x31505250;
    static constexpr size_t limit=8*1024*1024, max_count=1000;
    std::filesystem::path path_;
    static void put(std::vector<BYTE>& out,DWORD n) {
        auto p=reinterpret_cast<const BYTE*>(&n);out.insert(out.end(),p,p+sizeof(n));
    }
    static void put_text(std::vector<BYTE>& out,const std::wstring& text) {
        put(out,static_cast<DWORD>(text.size()));
        auto p=reinterpret_cast<const BYTE*>(text.data());out.insert(out.end(),p,p+text.size()*sizeof(wchar_t));
    }
    static bool valid(const Prompt& p) {
        return p.id>0 && p.id<=UINT32_MAX && !p.title.empty() && p.title.size()<=200 &&
            !p.text.empty() && p.text.size()<=131072 && p.category.size()<=256 &&
            p.title.find(L'\0')==std::wstring::npos && p.text.find(L'\0')==std::wstring::npos &&
            p.category.find(L'\0')==std::wstring::npos;
    }
    static bool decode(const BYTE* data,size_t size,std::vector<Prompt>& result) {
        if(size>limit)return false;
        size_t pos=0;
        auto read=[&](DWORD& n){if(size-pos<4)return false;std::memcpy(&n,data+pos,4);pos+=4;return true;};
        auto read_text=[&](std::wstring& text,size_t max){
            DWORD n{};if(!read(n)||n>max||size_t(n)*sizeof(wchar_t)>size-pos)return false;
            text.resize(n);if(n)std::memcpy(text.data(),data+pos,size_t(n)*sizeof(wchar_t));
            pos+=size_t(n)*sizeof(wchar_t);return true;
        };
        DWORD version{},count{};
        if(!read(version)||version!=magic||!read(count)||count>max_count)return false;
        std::vector<Prompt> next;next.reserve(count);
        for(DWORD i=0;i<count;++i){
            DWORD id{},favorite{};Prompt p;
            if(!read(id)||!read(favorite)||favorite>1||!read_text(p.title,200)||
               !read_text(p.text,131072)||!read_text(p.category,256))return false;
            p.id=id;p.favorite=favorite!=0;
            if(!valid(p)||std::any_of(next.begin(),next.end(),[&](const auto& other){return other.id==p.id;}))return false;
            next.push_back(std::move(p));
        }
        if(pos!=size)return false;
        result=std::move(next);return true;
    }
public:
    bool open(std::vector<Prompt>& result) {
        PWSTR folder{};if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&folder)))return false;
        path_=std::filesystem::path(folder)/L"RePaste";CoTaskMemFree(folder);
        std::error_code ec;std::filesystem::create_directories(path_,ec);if(ec)return false;
        path_/=L"prompts.dpapi";
        HANDLE f=CreateFileW(path_.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(f==INVALID_HANDLE_VALUE)return GetLastError()==ERROR_FILE_NOT_FOUND;
        LARGE_INTEGER size{};
        if(!GetFileSizeEx(f,&size)||size.QuadPart<=0||size.QuadPart>static_cast<LONGLONG>(limit+65536)){CloseHandle(f);return false;}
        std::vector<BYTE> encrypted(static_cast<size_t>(size.QuadPart));DWORD read{};
        const bool ok=ReadFile(f,encrypted.data(),static_cast<DWORD>(encrypted.size()),&read,nullptr)&&read==encrypted.size();
        CloseHandle(f);if(!ok)return false;
        DATA_BLOB in{static_cast<DWORD>(encrypted.size()),encrypted.data()},out{};
        if(!CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))return false;
        const bool decoded=decode(out.pbData,out.cbData,result);
        if(out.cbData)SecureZeroMemory(out.pbData,out.cbData);
        LocalFree(out.pbData);return decoded;
    }
    bool save(const std::vector<Prompt>& items) {
        if(path_.empty()||items.size()>max_count)return false;
        size_t bytes=8;
        for(const auto& p:items){
            if(!valid(p))return false;
            bytes+=20+(p.title.size()+p.text.size()+p.category.size())*sizeof(wchar_t);
            if(bytes>limit)return false;
        }
        std::vector<BYTE> plain;plain.reserve(bytes);put(plain,magic);put(plain,static_cast<DWORD>(items.size()));
        for(const auto& p:items){put(plain,static_cast<DWORD>(p.id));put(plain,p.favorite?1:0);put_text(plain,p.title);put_text(plain,p.text);put_text(plain,p.category);}
        DATA_BLOB in{static_cast<DWORD>(plain.size()),plain.data()},out{};
        const BOOL encrypted=CryptProtectData(&in,L"RePaste prompts",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out);
        SecureZeroMemory(plain.data(),plain.size());if(!encrypted)return false;
        auto temp=path_;temp+=L".tmp";
        HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        DWORD written{};bool ok=f!=INVALID_HANDLE_VALUE;
        if(ok){ok=WriteFile(f,out.pbData,out.cbData,&written,nullptr)&&written==out.cbData&&FlushFileBuffers(f);CloseHandle(f);}
        LocalFree(out.pbData);
        if(ok)ok=MoveFileExW(temp.c_str(),path_.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
        if(!ok)DeleteFileW(temp.c_str());
        return ok;
    }
};
}
