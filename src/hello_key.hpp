#pragma once
#include "vault_crypto.hpp"
#include <ncrypt.h>
#include <sddl.h>
#include <string>
#include <algorithm>

namespace repaste::hello {
using namespace vault_crypto;
constexpr size_t envelope_size=273; // algorithm + random key identifier + RSA ciphertext
enum class Padding : BYTE { oaep256=1,oaep1=2,pkcs1=3 };
inline bool valid(const Bytes& e){
    return e.size()==envelope_size&&e[0]>=1&&e[0]<=3&&
        std::any_of(e.begin()+1,e.begin()+17,[](BYTE b){return b!=0;});
}
struct Handle {
    NCRYPT_HANDLE value{};
    Handle()=default;Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;
    ~Handle(){if(value)NCryptFreeObject(value);}
};
inline std::wstring name(const Bytes& e){
    if(!valid(e))return {};
    HANDLE token{};
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return {};
    DWORD count{};GetTokenInformation(token,TokenUser,nullptr,0,&count);
    if(!count||count>65536){CloseHandle(token);return {};}
    Bytes user(count);
    const BOOL ok=GetTokenInformation(token,TokenUser,user.data(),count,&count);
    CloseHandle(token);if(!ok)return {};
    LPWSTR sid{};
    if(!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid,&sid))return {};
    std::wstring result(sid);LocalFree(sid);result+=L"//RePaste/Vault/";
    constexpr wchar_t hex[]=L"0123456789abcdef";
    for(size_t i=1;i<17;++i){result+=hex[e[i]>>4];result+=hex[e[i]&15];}
    return result;
}
inline bool provider(Handle& h){
    return NCryptOpenStorageProvider(&h.value,L"Microsoft Passport Key Storage Provider",0)==ERROR_SUCCESS;
}
inline bool set(NCRYPT_HANDLE h,LPCWSTR prop,DWORD value){
    return NCryptSetProperty(h,prop,reinterpret_cast<PBYTE>(&value),sizeof(value),0)==ERROR_SUCCESS;
}
inline bool get(NCRYPT_HANDLE h,LPCWSTR prop,DWORD& value){
    DWORD size{};
    return NCryptGetProperty(h,prop,reinterpret_cast<PBYTE>(&value),sizeof(value),&size,0)==ERROR_SUCCESS&&size==sizeof(value);
}
inline bool verified(NCRYPT_KEY_HANDLE key){
    DWORD length{},usage{},export_policy{},cache{};
    wchar_t algorithm[32]{};DWORD n{};
    if(NCryptGetProperty(key,NCRYPT_ALGORITHM_PROPERTY,reinterpret_cast<PBYTE>(algorithm),sizeof(algorithm),&n,0)!=ERROR_SUCCESS||
        n!=sizeof(L"RSA")||std::memcmp(algorithm,L"RSA",sizeof(L"RSA"))!=0)return false;
    return get(key,NCRYPT_LENGTH_PROPERTY,length)&&length==2048&&
        get(key,NCRYPT_KEY_USAGE_PROPERTY,usage)&&usage==NCRYPT_ALLOW_DECRYPT_FLAG&&
        get(key,NCRYPT_EXPORT_POLICY_PROPERTY,export_policy)&&export_policy==0&&
        (get(key,L"NgcCacheType",cache)||get(key,L"NgcCacheTypeProperty",cache))&&cache==1;
}
inline bool parent_window(NCRYPT_KEY_HANDLE key,HWND window){
    return window&&NCryptSetProperty(key,NCRYPT_WINDOW_HANDLE_PROPERTY,reinterpret_cast<PBYTE>(&window),sizeof(window),0)==ERROR_SUCCESS;
}
inline bool require_gesture(NCRYPT_KEY_HANDLE key,HWND window){
    wchar_t context[]=L"Unlock RePaste Secrets";
    return verified(key)&&parent_window(key,window)&&
        NCryptSetProperty(key,NCRYPT_USE_CONTEXT_PROPERTY,reinterpret_cast<PBYTE>(context),sizeof(context),0)==ERROR_SUCCESS&&
        set(key,L"PinCacheIsGestureRequired",1);
}
inline bool unsupported(SECURITY_STATUS s){
    return s==NTE_INVALID_PARAMETER||s==NTE_NOT_SUPPORTED||s==NTE_BAD_ALGID||s==ERROR_INVALID_PARAMETER;
}
inline bool must_prompt(SECURITY_STATUS s){return s==NTE_SILENT_CONTEXT;}
inline SECURITY_STATUS rsa(NCRYPT_KEY_HANDLE key,bool encrypt,Padding padding,bool silent,
    const BYTE* input,DWORD length,BYTE* output,DWORD capacity,DWORD& written){
    BCRYPT_OAEP_PADDING_INFO oaep{padding==Padding::oaep256?BCRYPT_SHA256_ALGORITHM:BCRYPT_SHA1_ALGORITHM,nullptr,0};
    void* info=padding==Padding::pkcs1?nullptr:&oaep;
    DWORD flags=padding==Padding::pkcs1?NCRYPT_PAD_PKCS1_FLAG:NCRYPT_PAD_OAEP_FLAG;
    if(silent)flags|=NCRYPT_SILENT_FLAG;
    if(encrypt&&padding==Padding::pkcs1){
        DWORD required{};
        const auto status=NCryptEncrypt(key,const_cast<PBYTE>(input),length,info,nullptr,0,&required,flags);
        if(status!=ERROR_SUCCESS)return status;
        if(required!=capacity)return NTE_BAD_LEN;
    }
    return encrypt?NCryptEncrypt(key,const_cast<PBYTE>(input),length,info,output,capacity,&written,flags):
        NCryptDecrypt(key,const_cast<PBYTE>(input),length,info,output,capacity,&written,flags);
}
inline bool open(const Bytes& envelope,Handle& p,Handle& key){
    const auto id=name(envelope);
    return !id.empty()&&provider(p)&&NCryptOpenKey(p.value,&key.value,id.c_str(),0,0)==ERROR_SUCCESS;
}
inline bool unwrap(const Bytes& e,HWND window,SecretKey& output){
    if(!valid(e))return false;
    Handle p,key;
    if(!open(e,p,key)||!require_gesture(key.value,window))return false;
    const auto padding=static_cast<Padding>(e[0]);
    SecretBytes buffer(512);DWORD written{};
    auto decrypt=[&](bool silent){written=0;return rsa(key.value,false,padding,silent,e.data()+17,256,buffer.data(),static_cast<DWORD>(buffer.size()),written);};
    const auto before=decrypt(true);wipe(buffer);
    if(!must_prompt(before))return false;
    if(decrypt(false)!=ERROR_SUCCESS||written!=32)return false;
    SecretKey candidate;std::memcpy(candidate.value.data(),buffer.data(),32);wipe(buffer);
    if(!must_prompt(decrypt(true)))return false;
    output.value=candidate.value;return true;
}
inline void revoke(const Bytes& e){
    if(!valid(e))return;
    Handle p,key;const auto id=name(e);
    if(!id.empty()&&provider(p)&&NCryptOpenKey(p.value,&key.value,id.c_str(),0,NCRYPT_SILENT_FLAG)==ERROR_SUCCESS)
        if(NCryptDeleteKey(key.value,NCRYPT_SILENT_FLAG)==ERROR_SUCCESS)key.value=0;
}
struct Enrollment {
    SecretKey key;
    Bytes envelope;
    bool committed{};
    ~Enrollment(){if(!committed)revoke(envelope);}
};
inline bool enroll(HWND window,Enrollment& result){
    // Probe only synthetic samples. A fresh random identifier avoids overwriting a prior vault key.
    Bytes e(envelope_size);e[0]=1;
    if(!random(e.data()+1,16)||!valid(e)||!random(result.key.value.data(),32))return false;
    const auto id=name(e);Handle p,key;
    if(id.empty()||!provider(p)||NCryptCreatePersistedKey(p.value,&key.value,NCRYPT_RSA_ALGORITHM,id.c_str(),0,0)!=ERROR_SUCCESS)return false;
    if(!parent_window(key.value,window)||!set(key.value,NCRYPT_LENGTH_PROPERTY,2048)||
        !set(key.value,NCRYPT_KEY_USAGE_PROPERTY,NCRYPT_ALLOW_DECRYPT_FLAG)||!set(key.value,NCRYPT_EXPORT_POLICY_PROPERTY,0)||
        !set(key.value,L"NgcCacheType",1)||NCryptFinalizeKey(key.value,0)!=ERROR_SUCCESS){
        if(NCryptDeleteKey(key.value,0)==ERROR_SUCCESS)key.value=0;return false;
    }
    result.envelope=e; // RAII removes the new key unless publication succeeds.
    Padding chosen{};SecretKey sample;
    if(!random(sample.value.data(),32))return false;
    for(auto pad:{Padding::oaep256,Padding::oaep1,Padding::pkcs1}){
        Handle probe;
        if(NCryptOpenKey(p.value,&probe.value,id.c_str(),0,0)!=ERROR_SUCCESS||!require_gesture(probe.value,window))return false;
        std::array<BYTE,256> cipher{};SecretBytes buffer(512);DWORD n{};
        const auto enc=rsa(probe.value,true,pad,false,sample.value.data(),32,cipher.data(),256,n);
        if(enc!=ERROR_SUCCESS){if(unsupported(enc))continue;return false;}
        if(n!=256)return false;
        const auto dec=rsa(probe.value,false,pad,true,cipher.data(),256,buffer.data(),static_cast<DWORD>(buffer.size()),n);
        if(must_prompt(dec)){chosen=pad;break;}
        if(!unsupported(dec))return false;
    }
    if(static_cast<BYTE>(chosen)==0)return false;
    result.envelope[0]=static_cast<BYTE>(chosen);
    DWORD n{};
    if(rsa(key.value,true,chosen,false,result.key.value.data(),32,result.envelope.data()+17,256,n)!=ERROR_SUCCESS||n!=256)return false;
    SecretKey check;
    return unwrap(result.envelope,window,check)&&check.value==result.key.value;
}
}
