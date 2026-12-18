#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <array>
#include <vector>
#include <string_view>
#include <cstring>

namespace repaste::vault_crypto {
using Bytes=std::vector<BYTE>;
using Key=std::array<BYTE,32>;
template<class T> void wipe(T& data) {
    if(!data.empty())SecureZeroMemory(data.data(),data.size()*sizeof(typename T::value_type));
}
struct SecretBytes : Bytes {
    using Bytes::Bytes;
    ~SecretBytes(){wipe(*this);}
};
struct SecretKey {
    Key value{};
    ~SecretKey(){wipe(value);}
    SecretKey()=default;
    SecretKey(const SecretKey&)=delete;
    SecretKey& operator=(const SecretKey&)=delete;
};
struct Algorithm {
    BCRYPT_ALG_HANDLE h{};
    ~Algorithm(){if(h)BCryptCloseAlgorithmProvider(h,0);}
};
struct CipherKey {
    BCRYPT_KEY_HANDLE h{};
    ~CipherKey(){if(h)BCryptDestroyKey(h);}
};
inline bool random(BYTE* p,ULONG n){return BCryptGenRandom(nullptr,p,n,BCRYPT_USE_SYSTEM_PREFERRED_RNG)>=0;}
inline bool derive(std::wstring_view password,const BYTE* salt,SecretKey& key) {
    if(password.empty()||password.size()>256)return false;
    Algorithm alg;
    if(BCryptOpenAlgorithmProvider(&alg.h,BCRYPT_SHA256_ALGORITHM,nullptr,BCRYPT_ALG_HANDLE_HMAC_FLAG)<0)return false;
    return BCryptDeriveKeyPBKDF2(alg.h,reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(password.data())),
        static_cast<ULONG>(password.size()*sizeof(wchar_t)),const_cast<PUCHAR>(salt),16,600000,
        key.value.data(),static_cast<ULONG>(key.value.size()),0)>=0;
}
// Wire format: random 96-bit nonce, 128-bit authentication tag, ciphertext.
inline bool aead(bool encrypt,const Key& key,const BYTE* input,size_t size,Bytes& output,std::string_view purpose,size_t max_size=8*1024*1024) {
    if(max_size>80*1024*1024||size>max_size||(!encrypt&&size<28))return false;
    Algorithm alg;CipherKey handle;
    if(BCryptOpenAlgorithmProvider(&alg.h,BCRYPT_AES_ALGORITHM,nullptr,0)<0||
        BCryptSetProperty(alg.h,BCRYPT_CHAINING_MODE,reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
            sizeof(BCRYPT_CHAIN_MODE_GCM),0)<0)return false;
    DWORD object_size{},got{};
    if(BCryptGetProperty(alg.h,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&object_size),sizeof(object_size),&got,0)<0||object_size>65536)return false;
    SecretBytes object(object_size);
    // Destroy the CNG key before the backing object is wiped.
    CipherKey active;
    if(BCryptGenerateSymmetricKey(alg.h,&active.h,object.data(),object_size,const_cast<PUCHAR>(key.data()),static_cast<ULONG>(key.size()),0)<0)return false;
    std::array<BYTE,12> nonce{};std::array<BYTE,16> tag{};
    if(encrypt){if(!random(nonce.data(),12))return false;}
    else {std::memcpy(nonce.data(),input,12);std::memcpy(tag.data(),input+12,16);input+=28;size-=28;}
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce=nonce.data();info.cbNonce=12;info.pbTag=tag.data();info.cbTag=16;
    info.pbAuthData=reinterpret_cast<PUCHAR>(const_cast<char*>(purpose.data()));info.cbAuthData=static_cast<ULONG>(purpose.size());
    SecretBytes result(size+1);
    ULONG written{};
    const auto status=encrypt?
        BCryptEncrypt(active.h,const_cast<PUCHAR>(input),static_cast<ULONG>(size),&info,nullptr,0,result.data(),static_cast<ULONG>(result.size()),&written,0):
        BCryptDecrypt(active.h,const_cast<PUCHAR>(input),static_cast<ULONG>(size),&info,nullptr,0,result.data(),static_cast<ULONG>(result.size()),&written,0);
    if(status<0||written!=size)return false;
    wipe(output);output.clear();output.reserve(written+(encrypt?28:0));
    if(encrypt){output.insert(output.end(),nonce.begin(),nonce.end());output.insert(output.end(),tag.begin(),tag.end());}
    output.insert(output.end(),result.begin(),result.begin()+written);
    return true;
}
inline bool wrap(std::wstring_view password,const Key& data_key,Bytes& output,std::string_view purpose) {
    std::array<BYTE,16> salt{};SecretKey derived;Bytes encrypted;
    if(!random(salt.data(),16)||!derive(password,salt.data(),derived)||
        !aead(true,derived.value,data_key.data(),data_key.size(),encrypted,purpose))return false;
    output.assign(salt.begin(),salt.end());output.insert(output.end(),encrypted.begin(),encrypted.end());return true;
}
inline bool unwrap(std::wstring_view password,const Bytes& wrapped,SecretKey& key,std::string_view purpose) {
    if(wrapped.size()!=76)return false;
    SecretKey derived;SecretBytes result;
    if(!derive(password,wrapped.data(),derived)||!aead(false,derived.value,wrapped.data()+16,wrapped.size()-16,result,purpose)||result.size()!=32)return false;
    std::memcpy(key.value.data(),result.data(),32);return true;
}
inline bool dpapi(bool encrypt,const Bytes& input,Bytes& output) {
    if(input.empty()||input.size()>9*1024*1024)return false;
    DATA_BLOB in{static_cast<DWORD>(input.size()),const_cast<BYTE*>(input.data())},out{};
    const BOOL ok=encrypt?CryptProtectData(&in,L"RePaste vault",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out):
        CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out);
    if(!ok)return false;
    wipe(output);output.assign(out.pbData,out.pbData+out.cbData);
    SecureZeroMemory(out.pbData,out.cbData);LocalFree(out.pbData);return true;
}
}
