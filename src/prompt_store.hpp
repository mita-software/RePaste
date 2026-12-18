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
#include <memory>

namespace repaste {
inline constexpr size_t attachment_limit=8*1024*1024, attachment_count=16;
struct Attachment {
    std::wstring name;
    std::shared_ptr<const std::vector<BYTE>> data;
};
inline bool valid_attachment_name(const std::wstring& name) {
    return !name.empty()&&name.size()<MAX_PATH&&name!=L"."&&name!=L".."&&
        name.find(L'\0')==std::wstring::npos&&name.find_first_of(L"\\/:*?\"<>|")==std::wstring::npos;
}
inline uint64_t prompt_now() {
    FILETIME ft{};GetSystemTimeAsFileTime(&ft);
    return (uint64_t(ft.dwHighDateTime)<<32)|ft.dwLowDateTime;
}
struct Prompt {
    uint64_t id{};
    std::wstring title, text, category;
    bool favorite{};
    uint64_t created{},updated{};
    std::vector<Attachment> attachments;
};
inline bool category_under(const std::wstring& path,const std::wstring& root) {
    return path==root || (!root.empty() && path.size()>root.size() && path.compare(0,root.size(),root)==0 && path[root.size()]==L'/');
}
inline std::wstring parent_category(const std::wstring& path) {
    const auto pos=path.rfind(L'/');return pos==std::wstring::npos?L"":path.substr(0,pos);
}
inline bool valid_category(const std::wstring& path) {
    return !path.empty()&&path.size()<=256&&path.find(L'\0')==std::wstring::npos;
}
inline bool new_category_valid(const std::wstring& path) {
    if(!valid_category(path)||path.front()==L'/'||path.back()==L'/'||path.find(L"//")!=std::wstring::npos)return false;
    size_t start=0;
    while(start<path.size()){
        const auto end=path.find(L'/',start);const auto part=path.substr(start,end==std::wstring::npos?end:end-start);
        if(part.find_first_not_of(L" \t\r\n")==std::wstring::npos||part==L"."||part==L"..")return false;
        if(end==std::wstring::npos)break;start=end+1;
    }
    return true;
}
inline void add_category_path(std::vector<std::wstring>& paths,std::wstring path) {
    while(valid_category(path)){
        if(std::find(paths.begin(),paths.end(),path)==paths.end())paths.push_back(path);
        path=parent_category(path);
    }
    std::sort(paths.begin(),paths.end());
}
class PromptStore {
    static constexpr DWORD magic1=0x31505250, magic2=0x32505250, magic3=0x33505250;
    static constexpr size_t limit=32*1024*1024, max_count=1000;
    std::filesystem::path path_;
    static void put(std::vector<BYTE>& out,DWORD n) {
        auto p=reinterpret_cast<const BYTE*>(&n);out.insert(out.end(),p,p+sizeof(n));
    }
    static void put64(std::vector<BYTE>& out,uint64_t n){put(out,static_cast<DWORD>(n));put(out,static_cast<DWORD>(n>>32));}
    static void put_text(std::vector<BYTE>& out,const std::wstring& text) {
        put(out,static_cast<DWORD>(text.size()));
        auto p=reinterpret_cast<const BYTE*>(text.data());out.insert(out.end(),p,p+text.size()*sizeof(wchar_t));
    }
    static bool valid(const Prompt& p) {
        return p.id>0 && p.id<=UINT32_MAX && !p.title.empty() && p.title.size()<=200 &&
            !p.text.empty() && p.text.size()<=131072 && p.category.size()<=256 &&
            p.title.find(L'\0')==std::wstring::npos && p.text.find(L'\0')==std::wstring::npos &&
            p.category.find(L'\0')==std::wstring::npos && p.attachments.size()<=attachment_count &&
            std::all_of(p.attachments.begin(),p.attachments.end(),[](const auto& a){return valid_attachment_name(a.name)&&a.data&&a.data->size()<=attachment_limit;});
    }
    static bool decode(const BYTE* data,size_t size,std::vector<Prompt>& result,std::vector<std::wstring>& categories) {
        if(size>limit)return false;
        size_t pos=0;
        auto read=[&](DWORD& n){if(size-pos<4)return false;std::memcpy(&n,data+pos,4);pos+=4;return true;};
        auto read64=[&](uint64_t& n){DWORD lo{},hi{};if(!read(lo)||!read(hi))return false;n=(uint64_t(hi)<<32)|lo;return true;};
        auto read_text=[&](std::wstring& text,size_t max){
            DWORD n{};if(!read(n)||n>max||size_t(n)*sizeof(wchar_t)>size-pos)return false;
            text.resize(n);if(n)std::memcpy(text.data(),data+pos,size_t(n)*sizeof(wchar_t));
            pos+=size_t(n)*sizeof(wchar_t);return true;
        };
        DWORD version{},count{};
        if(!read(version)||(version!=magic1&&version!=magic2&&version!=magic3))return false;
        std::vector<std::wstring> paths;
        if(version!=magic1){
            DWORD n{};if(!read(n)||n>max_count)return false;
            for(DWORD i=0;i<n;++i){
                std::wstring path;
                if(!read_text(path,256)||!valid_category(path)||std::find(paths.begin(),paths.end(),path)!=paths.end())return false;
                paths.push_back(std::move(path));
            }
        }
        if(!read(count)||count>max_count)return false;
        std::vector<Prompt> next;next.reserve(count);
        for(DWORD i=0;i<count;++i){
            DWORD id{},favorite{};Prompt p;
            if(!read(id)||!read(favorite)||favorite>1||!read_text(p.title,200)||
               !read_text(p.text,131072)||!read_text(p.category,256))return false;
            p.id=id;p.favorite=favorite!=0;
            if(version==magic3){
                DWORD n{};if(!read64(p.created)||!read64(p.updated)||!read(n)||n>attachment_count)return false;
                for(DWORD j=0;j<n;++j){
                    Attachment a;DWORD bytes{};
                    if(!read_text(a.name,MAX_PATH-1)||!valid_attachment_name(a.name)||!read(bytes)||bytes>attachment_limit||bytes>size-pos)return false;
                    a.data=std::make_shared<const std::vector<BYTE>>(data+pos,data+pos+bytes);
                    pos+=bytes;p.attachments.push_back(std::move(a));
                }
            }
            if(!valid(p)||std::any_of(next.begin(),next.end(),[&](const auto& other){return other.id==p.id;}))return false;
            if(version==magic1&&!p.category.empty())add_category_path(paths,p.category);
            if(version!=magic1&&!p.category.empty()&&std::find(paths.begin(),paths.end(),p.category)==paths.end())return false;
            next.push_back(std::move(p));
        }
        if(pos!=size||paths.size()>max_count)return false;
        std::sort(paths.begin(),paths.end());categories=std::move(paths);result=std::move(next);return true;
    }
public:
    bool open(std::vector<Prompt>& result,std::vector<std::wstring>& categories) {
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
        const bool decoded=decode(out.pbData,out.cbData,result,categories);
        if(out.cbData)SecureZeroMemory(out.pbData,out.cbData);
        LocalFree(out.pbData);return decoded;
    }
    static bool export_records(const std::vector<Prompt>& items,const std::vector<std::wstring>& categories,std::vector<BYTE>& plain) {
        if(items.size()>max_count||categories.size()>max_count)return false;
        size_t bytes=12;
        for(const auto& path:categories){if(!valid_category(path))return false;bytes+=4+path.size()*sizeof(wchar_t);}
        if(bytes>limit)return false;
        for(const auto& p:items){
            if(!valid(p)||(!p.category.empty()&&std::find(categories.begin(),categories.end(),p.category)==categories.end()))return false;
            bytes+=40+(p.title.size()+p.text.size()+p.category.size())*sizeof(wchar_t);
            if(bytes>limit)return false;
            for(const auto& a:p.attachments){bytes+=8+a.name.size()*sizeof(wchar_t)+a.data->size();if(bytes>limit)return false;}
        }
        if(!plain.empty())SecureZeroMemory(plain.data(),plain.size());plain.clear();plain.reserve(bytes);put(plain,magic3);put(plain,static_cast<DWORD>(categories.size()));for(const auto& path:categories)put_text(plain,path);put(plain,static_cast<DWORD>(items.size()));
        for(const auto& p:items){put(plain,static_cast<DWORD>(p.id));put(plain,p.favorite?1:0);put_text(plain,p.title);put_text(plain,p.text);put_text(plain,p.category);put64(plain,p.created);put64(plain,p.updated);put(plain,static_cast<DWORD>(p.attachments.size()));
            for(const auto& a:p.attachments){put_text(plain,a.name);put(plain,static_cast<DWORD>(a.data->size()));plain.insert(plain.end(),a.data->begin(),a.data->end());}}
        return true;
    }
    static bool import_records(const BYTE* data,size_t size,std::vector<Prompt>& items,std::vector<std::wstring>& categories){return decode(data,size,items,categories);}
    bool save(const std::vector<Prompt>& items,const std::vector<std::wstring>& categories){
        if(path_.empty())return false;
        std::vector<BYTE> plain;if(!export_records(items,categories,plain))return false;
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
