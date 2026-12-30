#pragma once
#include "backup_sections.hpp"

namespace repaste::backup::restore {
// Only these existing stores participate. No paths from the portable archive
// are used. The encrypted undo file exists only while a restore is publishing.
constexpr size_t slots=6;
constexpr size_t max_value=128*1024;
constexpr size_t max_undo=80*1024*1024;
constexpr std::array<size_t,slots> bounds{34*1024*1024,33*1024*1024,9*1024*1024,max_value,max_value,max_value};
inline constexpr const wchar_t* files[]{L"history.dpapi",L"prompts.dpapi",L"vault.dpapi"};
inline constexpr const wchar_t* run_key=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
struct Value {
    bool selected{},exists{};
    DWORD type{};
    Bytes data;
};
using Values=std::array<Value,slots>;

inline const wchar_t* registry_key(size_t index){return index==5?run_key:settings_key;}
inline const wchar_t* registry_name(size_t index){return index==3?settings_value:index==4?L"UiPreferences":L"RePaste";}
inline bool absent(DWORD error){return error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND;}
inline bool local_folder(std::filesystem::path& path){
    PWSTR raw{};
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&raw)))return false;
    path=std::filesystem::path(raw)/L"RePaste";CoTaskMemFree(raw);return true;
}
inline bool read_existing(const std::filesystem::path& path,size_t limit,Value& value){
    HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE)return absent(GetLastError());
    struct Close { HANDLE f;~Close(){CloseHandle(f);} } close{f};
    LARGE_INTEGER size{};
    if(GetFileType(f)!=FILE_TYPE_DISK||!GetFileSizeEx(f,&size)||size.QuadPart<0||
        static_cast<unsigned long long>(size.QuadPart)>limit)return false;
    value.data.resize(static_cast<size_t>(size.QuadPart));
    DWORD read{};
    if(!value.data.empty()&&(!ReadFile(f,value.data.data(),static_cast<DWORD>(value.data.size()),&read,nullptr)||read!=value.data.size()))return false;
    value.exists=true;return true;
}
inline bool write_atomic(const std::filesystem::path& path,const Bytes& data){
    auto temp=path;temp+=L".restore-tmp";
    HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE)return false;
    DWORD written{};
    bool ok=(data.empty()||(WriteFile(f,data.data(),static_cast<DWORD>(data.size()),&written,nullptr)&&written==data.size()))&&FlushFileBuffers(f);
    CloseHandle(f);
    if(ok)ok=MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
    if(!ok)DeleteFileW(temp.c_str());
    return ok;
}
inline bool remove_file(const std::filesystem::path& path){
    return DeleteFileW(path.c_str())!=FALSE||absent(GetLastError());
}
inline bool read_registry(size_t index,Value& value){
    HKEY key{};
    auto status=RegOpenKeyExW(HKEY_CURRENT_USER,registry_key(index),0,KEY_QUERY_VALUE,&key);
    if(status!=ERROR_SUCCESS)return absent(status);
    struct Close { HKEY key;~Close(){RegCloseKey(key);} } close{key};
    DWORD bytes{};
    status=RegQueryValueExW(key,registry_name(index),nullptr,&value.type,nullptr,&bytes);
    if(status!=ERROR_SUCCESS)return absent(status);
    if(bytes>bounds[index])return false;
    value.data.resize(bytes);
    status=RegQueryValueExW(key,registry_name(index),nullptr,&value.type,value.data.data(),&bytes);
    if(status!=ERROR_SUCCESS||bytes>value.data.size())return false;
    value.data.resize(bytes);value.exists=true;return true;
}
inline bool write_registry(size_t index,const Value& value){
    HKEY key{};
    auto status=value.exists?
        RegCreateKeyExW(HKEY_CURRENT_USER,registry_key(index),0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr):
        RegOpenKeyExW(HKEY_CURRENT_USER,registry_key(index),0,KEY_SET_VALUE,&key);
    if(status!=ERROR_SUCCESS)return !value.exists&&absent(status);
    struct Close { HKEY key;~Close(){RegCloseKey(key);} } close{key};
    status=value.exists?
        RegSetValueExW(key,registry_name(index),0,value.type,value.data.data(),static_cast<DWORD>(value.data.size())):
        RegDeleteValueW(key,registry_name(index));
    if(status!=ERROR_SUCCESS&&!(absent(status)&&!value.exists))return false;
    return RegFlushKey(key)==ERROR_SUCCESS;
}
inline bool write_values(const std::filesystem::path& folder,const Values& values){
    for(size_t i=0;i<slots;++i){
        const auto& v=values[i];if(!v.selected)continue;
        if(i<3){
            const auto path=folder/files[i];
            if(!(v.exists?write_atomic(path,v.data):remove_file(path)))return false;
        }else if(!write_registry(i,v))return false;
    }
    return true;
}
inline bool encode_undo(const Values& values,Bytes& encrypted){
    SecretBytes plain;
    put(plain,1);
    for(size_t i=0;i<slots;++i){
        const auto& v=values[i];
        if(v.data.size()>bounds[i]||(!v.exists&&!v.data.empty()))return false;
        put(plain,v.selected? (v.exists?2:1):0);
        put(plain,v.selected&&v.exists?v.type:0);
        put(plain,static_cast<DWORD>(v.selected&&v.exists?v.data.size():0));
        if(v.selected&&v.exists)plain.insert(plain.end(),v.data.begin(),v.data.end());
    }
    return plain.size()<=max_undo&&protect_local(plain,L"RePaste restore undo",encrypted);
}
inline bool decode_undo(const Bytes& encrypted,Values& values){
    if(encrypted.empty()||encrypted.size()>max_undo+1024*1024)return false;
    DATA_BLOB in{static_cast<DWORD>(encrypted.size()),const_cast<BYTE*>(encrypted.data())},out{};
    if(!CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))return false;
    struct Release { DATA_BLOB& blob;~Release(){SecureZeroMemory(blob.pbData,blob.cbData);LocalFree(blob.pbData);} } release{out};
    if(out.cbData>max_undo)return false;
    SecretBytes plain(out.pbData,out.pbData+out.cbData);Reader r{plain};DWORD version{};
    if(!r.get(version)||version!=1)return false;
    Values next;
    for(size_t i=0;i<slots;++i){
        DWORD flag{},type{},length{};
        if(!r.get(flag)||flag>2||!r.get(type)||!r.get(length)||length>bounds[i]||
            length>plain.size()-r.pos||(flag!=2&&(type||length))||(i<3&&type))return false;
        auto& v=next[i];v.selected=flag!=0;v.exists=flag==2;v.type=type;
        v.data.assign(plain.begin()+r.pos,plain.begin()+r.pos+length);r.pos+=length;
    }
    if(!r.end())return false;
    values=std::move(next);return true;
}
inline std::filesystem::path undo_path(const std::filesystem::path& folder){return folder/L"restore.undo.dpapi";}

// Run before opening any store, under the single-instance mutex. An interrupted
// restore is reverted before normal application work is allowed to resume.
inline bool recover(const std::filesystem::path& folder){
    Value journal;
    if(!read_existing(undo_path(folder),max_undo+1024*1024,journal))return false;
    if(!journal.exists)return true;
    Values original;
    return decode_undo(journal.data,original)&&write_values(folder,original)&&remove_file(undo_path(folder));
}
enum class Result { success, unchanged, recovery_required };

// Run with all existing store writers stopped. All new ciphertext and settings
// must be ready before entering this function.
inline Result commit(const std::filesystem::path& folder,const Values& next){
    Value journal;
    if(!read_existing(undo_path(folder),max_undo+1024*1024,journal)||journal.exists)return Result::recovery_required;
    Values original;
    for(size_t i=0;i<slots;++i){
        if(!next[i].selected)continue;
        if(next[i].data.size()>bounds[i]||(!next[i].exists&&!next[i].data.empty()))return Result::unchanged;
        original[i].selected=true;
        if(!(i<3?read_existing(folder/files[i],bounds[i],original[i]):read_registry(i,original[i])))return Result::unchanged;
    }
    Bytes encrypted;
    if(!encode_undo(original,encrypted)||!write_atomic(undo_path(folder),encrypted))return Result::unchanged;
    if(write_values(folder,next)&&remove_file(undo_path(folder)))return Result::success;
    return recover(folder)?Result::unchanged:Result::recovery_required;
}
inline bool prepare_values(StagedFiles& staged,const SettingsData* settings,const std::wstring& startup_command,Values& values){
    Values next;
    Bytes* buffers[]{&staged.history_file,&staged.prompt_file,&staged.vault_file};
    for(size_t i=0;i<3;++i)if(!buffers[i]->empty()){
        next[i].selected=next[i].exists=true;next[i].data.swap(*buffers[i]);
    }
    if(settings){
        if(!valid_preferences(*settings)||(settings->startup&&startup_command.empty()))return false;
        next[3].selected=next[3].exists=true;next[3].type=REG_BINARY;
        if(!encode_settings_value(settings->clipboard,next[3].data))return false;
        next[4].selected=next[4].exists=true;next[4].type=REG_BINARY;
        const auto ui=reinterpret_cast<const BYTE*>(&settings->ui);
        next[4].data.assign(ui,ui+sizeof(settings->ui));
        next[5].selected=true;next[5].exists=settings->startup;
        if(settings->startup){
            next[5].type=REG_SZ;
            const auto p=reinterpret_cast<const BYTE*>(startup_command.c_str());
            next[5].data.assign(p,p+(startup_command.size()+1)*sizeof(wchar_t));
        }
    }
    values=std::move(next);return true;
}
}
