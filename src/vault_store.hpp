#pragma once
#include "vault_crypto.hpp"
#include "hello_key.hpp"
#include <shlobj.h>
#include <filesystem>
#include <string>
#include <algorithm>

namespace repaste {
enum class VaultMode : DWORD { open=1,pin=2,hello=3 };
struct SecretRecord {
    uint64_t id{};
    std::wstring title,category,username,secret,url,notes;
    void wipe(){using vault_crypto::wipe;wipe(title);wipe(category);wipe(username);wipe(secret);wipe(url);wipe(notes);}
    ~SecretRecord(){wipe();}
};
class VaultStore {
    using Bytes=vault_crypto::Bytes;
    using SecretBytes=vault_crypto::SecretBytes;
    using SecretKey=vault_crypto::SecretKey;
    static constexpr DWORD magic=0x31564c52;
    static constexpr size_t limit=4*1024*1024, max_records=1000;
    std::filesystem::path path_;
    VaultMode mode_=VaultMode::open;
    Bytes primary_,recovery_,cipher_;
    SecretKey key_;
    std::vector<SecretRecord> records_;
    bool loaded_{},exists_{},unlocked_{};
    unsigned failures_{};
    ULONGLONG retry_at_{},last_activity_{};
    UINT timeout_=60;
    static void put(Bytes& b,DWORD n){const auto p=reinterpret_cast<const BYTE*>(&n);b.insert(b.end(),p,p+4);}
    static void blob(Bytes& b,const Bytes& x){put(b,static_cast<DWORD>(x.size()));b.insert(b.end(),x.begin(),x.end());}
    static bool valid(const SecretRecord& r){
        if(!r.id||r.id>UINT32_MAX||r.title.empty()||r.secret.empty())return false;
        const std::wstring* fields[]{&r.title,&r.category,&r.username,&r.secret,&r.url,&r.notes};
        const size_t bounds[]{200,256,1024,16384,2048,16384};
        for(size_t i=0;i<6;++i)if(fields[i]->size()>bounds[i]||fields[i]->find(L'\0')!=std::wstring::npos)return false;
        return true;
    }
    static bool encode(const std::vector<SecretRecord>& records,Bytes& bytes){
        if(records.size()>max_records)return false;
        size_t size=4;
        for(const auto& r:records){
            if(!valid(r))return false;
            size+=28+2*(r.title.size()+r.category.size()+r.username.size()+r.secret.size()+r.url.size()+r.notes.size());
            if(size>limit)return false;
        }
        bytes.reserve(size);put(bytes,static_cast<DWORD>(records.size()));
        for(const auto& r:records){
            put(bytes,static_cast<DWORD>(r.id));
            for(const auto* field:{&r.title,&r.category,&r.username,&r.secret,&r.url,&r.notes}){
                put(bytes,static_cast<DWORD>(field->size()));
                auto p=reinterpret_cast<const BYTE*>(field->data());bytes.insert(bytes.end(),p,p+field->size()*2);
            }
        }
        return true;
    }
    static bool decode(const Bytes& bytes,std::vector<SecretRecord>& result){
        if(bytes.size()>limit)return false;
        size_t pos=0;
        auto read=[&](DWORD& n){if(bytes.size()-pos<4)return false;std::memcpy(&n,bytes.data()+pos,4);pos+=4;return true;};
        DWORD count{};if(!read(count)||count>max_records)return false;
        std::vector<SecretRecord> next;next.reserve(count);
        for(DWORD i=0;i<count;++i){
            DWORD id{};if(!read(id))return false;
            next.emplace_back();auto& r=next.back();r.id=id;
            for(auto* field:{&r.title,&r.category,&r.username,&r.secret,&r.url,&r.notes}){
                DWORD n{};if(!read(n)||n>16384||size_t(n)*2>bytes.size()-pos)return false;
                field->resize(n);if(n)std::memcpy(field->data(),bytes.data()+pos,size_t(n)*2);pos+=size_t(n)*2;
            }
            if(!valid(r)||std::any_of(next.begin(),next.end()-1,[&](const auto& p){return p.id==id;}))return false;
        }
        if(pos!=bytes.size())return false;
        result=std::move(next);return true;
    }
    static bool encode_local_file(VaultMode mode,const Bytes& primary,const Bytes& recovery,const Bytes& cipher,UINT timeout,Bytes& encrypted){
        SecretBytes plain;put(plain,magic);put(plain,static_cast<DWORD>(mode));put(plain,timeout);
        blob(plain,primary);blob(plain,recovery);blob(plain,cipher);
        return vault_crypto::dpapi(true,plain,encrypted);
    }
    bool persist(VaultMode mode,const Bytes& primary,const Bytes& recovery,const Bytes& cipher,UINT timeout){
        Bytes encrypted;if(!encode_local_file(mode,primary,recovery,cipher,timeout,encrypted))return false;
        auto temp=path_;temp+=L".tmp";
        HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        bool ok=f!=INVALID_HANDLE_VALUE;DWORD n{};
        if(ok){ok=WriteFile(f,encrypted.data(),static_cast<DWORD>(encrypted.size()),&n,nullptr)&&n==encrypted.size()&&FlushFileBuffers(f);CloseHandle(f);}
        if(ok)ok=MoveFileExW(temp.c_str(),path_.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
        if(!ok)DeleteFileW(temp.c_str());return ok;
    }
    bool unlock_key(const SecretKey& candidate){
        SecretBytes plain;std::vector<SecretRecord> next;
        if(!vault_crypto::aead(false,candidate.value,cipher_.data(),cipher_.size(),plain,"RePaste vault records v1")||!decode(plain,next))return false;
        key_.value=candidate.value;records_=std::move(next);unlocked_=true;failures_=0;retry_at_=0;touch();return true;
    }
    bool failed(){
        failures_=std::min(failures_+1,12u);
        if(failures_>=3)retry_at_=GetTickCount64()+std::min(300000ull,1000ull<<(failures_-3));
        return false;
    }
public:
    ~VaultStore(){lock();vault_crypto::wipe(primary_);vault_crypto::wipe(recovery_);}
    // Only the UI thread owns this object; invoke expensive KDF/I/O off the input path.
    bool open_file(const std::filesystem::path& path){
        if(loaded_)return false;path_=path;
        HANDLE f=CreateFileW(path_.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(f==INVALID_HANDLE_VALUE){loaded_=GetLastError()==ERROR_FILE_NOT_FOUND;return loaded_;}
        LARGE_INTEGER size{};
        if(!GetFileSizeEx(f,&size)||size.QuadPart<=0||size.QuadPart>9*1024*1024){CloseHandle(f);return false;}
        Bytes encrypted(static_cast<size_t>(size.QuadPart));DWORD n{};
        const bool ok=ReadFile(f,encrypted.data(),static_cast<DWORD>(encrypted.size()),&n,nullptr)&&n==encrypted.size();CloseHandle(f);if(!ok)return false;
        SecretBytes plain;if(!vault_crypto::dpapi(false,encrypted,plain))return false;
        size_t pos=0;
        auto read=[&](DWORD& v){if(plain.size()-pos<4)return false;std::memcpy(&v,plain.data()+pos,4);pos+=4;return true;};
        auto get=[&](Bytes& b,size_t max){DWORD len{};if(!read(len)||len>max||len>plain.size()-pos)return false;b.assign(plain.begin()+pos,plain.begin()+pos+len);pos+=len;return true;};
        DWORD m{},mode{},timeout{};SecretBytes primary;Bytes recovery,cipher;
        if(!read(m)||m!=magic||!read(mode)||(mode!=1&&mode!=2&&mode!=3)||!read(timeout)||timeout<10||timeout>3600||
            !get(primary,hello::envelope_size)||!get(recovery,76)||!get(cipher,limit+28)||pos!=plain.size()||cipher.size()<28)return false;
        if((mode==1&&(primary.size()!=32||!recovery.empty()))||(mode==2&&(primary.size()!=76||recovery.size()!=76))||(mode==3&&(!hello::valid(primary)||recovery.size()!=76)))return false;
        mode_=static_cast<VaultMode>(mode);timeout_=timeout;primary_.assign(primary.begin(),primary.end());recovery_=std::move(recovery);cipher_=std::move(cipher);
        loaded_=exists_=true;return true;
    }
    bool open_local(){
        PWSTR folder{};if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&folder)))return false;
        auto path=std::filesystem::path(folder)/L"RePaste";CoTaskMemFree(folder);
        std::error_code ec;std::filesystem::create_directories(path,ec);return !ec&&open_file(path/L"vault.dpapi");
    }
    bool exists() const{return exists_;}
    bool unlocked() const{return unlocked_;}
    VaultMode mode() const{return mode_;}
    UINT timeout() const{return timeout_;}
    void touch(){if(unlocked_)last_activity_=GetTickCount64();}
    bool expired() const{return unlocked_&&mode_!=VaultMode::open&&GetTickCount64()-last_activity_>=uint64_t(timeout_)*1000;}
    void lock(){records_.clear();vault_crypto::wipe(key_.value);unlocked_=false;last_activity_=0;}
    Bytes hello_envelope() const {return mode_==VaultMode::hello?primary_:Bytes{};}
    bool unlock_hello(const SecretKey& proof){return loaded_&&exists_&&mode_==VaultMode::hello&&GetTickCount64()>=retry_at_&&unlock_key(proof);}
    bool unlock(std::wstring_view credential={},bool recovery=false){
        if(!loaded_||!exists_||GetTickCount64()<retry_at_)return false;
        SecretKey candidate;
        if(mode_==VaultMode::open){
            if(recovery||primary_.size()!=32)return false;
            std::memcpy(candidate.value.data(),primary_.data(),32);
        }else if(mode_==VaultMode::pin||(mode_==VaultMode::hello&&recovery)){
            if(!vault_crypto::unwrap(credential,recovery?recovery_:primary_,candidate,recovery?"RePaste recovery v1":"RePaste PIN v1"))return failed();
        }else return false; // No fallback from Hello.
        return unlock_key(candidate)||failed();
    }
    // Require the current PIN again before changing or weakening an existing protected mode.
    // Recovery can unlock but cannot silently change the policy.
    bool configure(VaultMode mode,std::wstring_view pin,std::wstring_view recovery,UINT timeout,std::wstring_view current={},bool current_recovery=false,const SecretKey* hello_proof=nullptr,hello::Enrollment* enrollment=nullptr){
        if(!loaded_||(mode!=VaultMode::open&&mode!=VaultMode::pin&&mode!=VaultMode::hello)||timeout<10||timeout>3600)return false;
        if(exists_&&(!unlocked_||expired()))return false;
        if(exists_&&mode_!=VaultMode::open){
            if(current_recovery&&mode==VaultMode::open)return false;
            SecretKey verified;
            if(GetTickCount64()<retry_at_)return false;
            if(mode_==VaultMode::hello&&!current_recovery){if(!hello_proof||hello_proof->value!=key_.value)return failed();}
            else if(!vault_crypto::unwrap(current,current_recovery?recovery_:primary_,verified,current_recovery?"RePaste recovery v1":"RePaste PIN v1")||verified.value!=key_.value)return failed();
        }else if(current_recovery)return false;
        if(mode==VaultMode::pin&&(pin.size()<6||pin.size()>12||pin.find_first_not_of(L"0123456789")!=std::wstring_view::npos))return false;
        if(mode!=VaultMode::open&&(recovery.size()<12||recovery.size()>256))return false;
        if(mode==VaultMode::hello&&(!enrollment||enrollment->committed||!hello::valid(enrollment->envelope)))return false;
        SecretKey next_key;SecretBytes plain,primary;Bytes recovery_wrap,cipher;
        // Rotate the data key when changing access policy.
        if(mode==VaultMode::hello)next_key.value=enrollment->key.value;
        else if(!vault_crypto::random(next_key.value.data(),32))return false;
        if(!encode(records_,plain)||
            !vault_crypto::aead(true,next_key.value,plain.data(),plain.size(),cipher,"RePaste vault records v1"))return false;
        if(mode==VaultMode::open)primary.assign(next_key.value.begin(),next_key.value.end());
        else {
            if(mode==VaultMode::hello)primary.assign(enrollment->envelope.begin(),enrollment->envelope.end());
            else if(!vault_crypto::wrap(pin,next_key.value,primary,"RePaste PIN v1"))return false;
            if(!vault_crypto::wrap(recovery,next_key.value,recovery_wrap,"RePaste recovery v1"))return false;
        }
        if(!persist(mode,primary,recovery_wrap,cipher,timeout))return false;
        if(mode==VaultMode::hello)enrollment->committed=true;
        if(mode_==VaultMode::hello)hello::revoke(primary_);
        vault_crypto::wipe(primary_);primary_.assign(primary.begin(),primary.end());recovery_=std::move(recovery_wrap);cipher_=std::move(cipher);
        key_.value=next_key.value;mode_=mode;timeout_=timeout;exists_=unlocked_=true;failures_=0;retry_at_=0;touch();return true;
    }
    bool export_records(Bytes& bytes) const{
        if(!unlocked_||expired())return false;
        vault_crypto::wipe(bytes);bytes.clear();return encode(records_,bytes);
    }
    static bool import_records(const Bytes& bytes,std::vector<SecretRecord>& records){return decode(bytes,records);}
    // Restore preparation only. Do not import foreign envelopes, credentials or
    // authentication state. A protected source requires the corresponding local
    // policy to be configured and authenticated before staging.
    bool stage_restore_file(const std::vector<SecretRecord>& next,VaultMode source_mode,UINT source_timeout,Bytes& encrypted) const{
        if(!loaded_||source_timeout<10||source_timeout>3600||
            (source_mode!=VaultMode::open&&source_mode!=VaultMode::pin&&source_mode!=VaultMode::hello))return false;
        if(!exists_){
            if(source_mode!=VaultMode::open)return false;
            SecretKey key;SecretBytes plain,primary;Bytes cipher,file;
            if(!vault_crypto::random(key.value.data(),32)||!encode(next,plain)||
                !vault_crypto::aead(true,key.value,plain.data(),plain.size(),cipher,"RePaste vault records v1"))return false;
            primary.assign(key.value.begin(),key.value.end());
            if(!encode_local_file(VaultMode::open,primary,{},cipher,source_timeout,file))return false;
            encrypted.swap(file);return true;
        }
        if(!unlocked_||expired()||(source_mode!=VaultMode::open&&source_mode!=mode_))return false;
        SecretBytes plain;Bytes cipher,file;
        if(!encode(next,plain)||
            !vault_crypto::aead(true,key_.value,plain.data(),plain.size(),cipher,"RePaste vault records v1"))return false;
        const auto timeout=source_mode==VaultMode::open?timeout_:std::min(timeout_,source_timeout);
        if(!encode_local_file(mode_,primary_,recovery_,cipher,timeout,file))return false;
        encrypted.swap(file);return true;
    }
    const std::vector<SecretRecord>& records() const{return records_;}
    bool save(const std::vector<SecretRecord>& next){
        if(!unlocked_||expired())return false;
        SecretBytes plain;Bytes cipher;
        if(!encode(next,plain)||!vault_crypto::aead(true,key_.value,plain.data(),plain.size(),cipher,"RePaste vault records v1")||
           !persist(mode_,primary_,recovery_,cipher,timeout_))return false;
        records_=next;cipher_=std::move(cipher);touch();return true;
    }
};
}
