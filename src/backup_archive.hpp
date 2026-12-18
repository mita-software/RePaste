#pragma once
#include "vault_crypto.hpp"
#include <filesystem>
#include <algorithm>
#include <string>
#include <cstdint>

namespace repaste::backup {
using namespace vault_crypto;
enum Section : size_t { history, pinned, prompts, secrets, settings, count };
constexpr size_t maximum=72*1024*1024;
constexpr BYTE signature[]{'R','P','B','A','C','K',1,0};
constexpr std::array<size_t,count> limits{33*1024*1024,33*1024*1024,32*1024*1024,4*1024*1024+64,16384};
struct Archive {
    std::array<SecretBytes,count> sections;
    bool has(Section s) const{return !sections[s].empty();}
    void clear(){for(auto& b:sections){wipe(b);b.clear();}}
};
inline void put(Bytes& b,DWORD v){const auto p=reinterpret_cast<const BYTE*>(&v);b.insert(b.end(),p,p+4);}
inline bool pack(const Archive& archive,SecretBytes& plain){
    size_t size=4;DWORD mask=0;
    for(size_t i=0;i<count;++i){
        const auto& b=archive.sections[i];if(b.empty())continue;
        if(b.size()>limits[i]||size+4+b.size()>maximum-28)return false;
        size+=4+b.size();mask|=1u<<i;
    }
    if(!mask)return false;
    wipe(plain);plain.clear();plain.reserve(size);put(plain,mask);
    for(const auto& b:archive.sections)if(!b.empty()){
        put(plain,static_cast<DWORD>(b.size()));plain.insert(plain.end(),b.begin(),b.end());
    }
    return true;
}
inline bool unpack(const Bytes& plain,Archive& archive){
    if(plain.size()>maximum-28)return false;
    size_t pos=0;
    auto read=[&](DWORD& n){if(plain.size()-pos<4)return false;std::memcpy(&n,plain.data()+pos,4);pos+=4;return true;};
    DWORD mask{};if(!read(mask)||!mask||(mask&~((1u<<count)-1)))return false;
    Archive candidate;
    for(size_t i=0;i<count;++i)if(mask&(1u<<i)){
        DWORD n{};if(!read(n)||!n||n>limits[i]||n>plain.size()-pos)return false;
        candidate.sections[i].assign(plain.begin()+pos,plain.begin()+pos+n);pos+=n;
    }
    if(pos!=plain.size())return false;
    archive.clear();for(size_t i=0;i<count;++i)archive.sections[i].swap(candidate.sections[i]);return true;
}
inline bool seal(const Archive& archive,std::wstring_view password,Bytes& file){
    if(password.size()<12||password.size()>256)return false;
    SecretBytes plain;SecretKey key;std::array<BYTE,16> salt{};Bytes cipher;
    if(!pack(archive,plain)||!random(salt.data(),16)||!derive(password,salt.data(),key)||
        !aead(true,key.value,plain.data(),plain.size(),cipher,"RePaste portable backup v1",maximum))return false;
    file.clear();file.reserve(sizeof(signature)+salt.size()+cipher.size());
    file.insert(file.end(),std::begin(signature),std::end(signature));
    file.insert(file.end(),salt.begin(),salt.end());file.insert(file.end(),cipher.begin(),cipher.end());return true;
}
inline bool unseal(const Bytes& file,std::wstring_view password,Archive& archive){
    constexpr size_t header=sizeof(signature)+16;
    if(password.size()<12||password.size()>256||file.size()<header+28||file.size()>header+maximum||
        std::memcmp(file.data(),signature,sizeof(signature)))return false;
    SecretKey key;SecretBytes plain;
    return derive(password,file.data()+sizeof(signature),key)&&
        aead(false,key.value,file.data()+header,file.size()-header,plain,"RePaste portable backup v1",maximum)&&unpack(plain,archive);
}
inline bool read_file(const std::filesystem::path& path,Bytes& result){
    HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE)return false;
    LARGE_INTEGER size{};
    if(GetFileType(f)!=FILE_TYPE_DISK||!GetFileSizeEx(f,&size)||size.QuadPart<52||size.QuadPart>static_cast<LONGLONG>(maximum+24)){CloseHandle(f);return false;}
    try{result.resize(static_cast<size_t>(size.QuadPart));}catch(...){CloseHandle(f);return false;}
    DWORD n{};const bool ok=ReadFile(f,result.data(),static_cast<DWORD>(result.size()),&n,nullptr)&&n==result.size();CloseHandle(f);
    return ok;
}
// Only ciphertext reaches disk; never overwrite an existing backup.
inline bool write_new(const std::filesystem::path& path,const Bytes& data){
    if(data.empty()||data.size()>maximum+24)return false;
    std::array<BYTE,12> suffix{};if(!random(suffix.data(),static_cast<ULONG>(suffix.size())))return false;
    auto temp=path;temp+=L".partial-";constexpr wchar_t hex[]=L"0123456789abcdef";
    std::wstring tail;for(BYTE b:suffix){tail+=hex[b>>4];tail+=hex[b&15];}temp+=tail;
    HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE)return false;
    DWORD n{};bool ok=WriteFile(f,data.data(),static_cast<DWORD>(data.size()),&n,nullptr)&&n==data.size()&&FlushFileBuffers(f);
    CloseHandle(f);if(ok)ok=MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_WRITE_THROUGH)!=FALSE;
    if(!ok)DeleteFileW(temp.c_str());return ok;
}
}
