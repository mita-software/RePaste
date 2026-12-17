#include "vault_store.hpp"
#include <iostream>
int main(){
    wchar_t temp[MAX_PATH]{};
    if(!GetTempPathW(MAX_PATH,temp))return 1;
    wchar_t file[MAX_PATH]{};
    if(!GetTempFileNameW(temp,L"rvt",0,file))return 2;
    DeleteFileW(file);
    struct Cleanup{const wchar_t* p;~Cleanup(){DeleteFileW(p);}} cleanup{file};
    using namespace repaste;
    {
        VaultStore v;
        if(!v.open_file(file)||v.exists()||!v.configure(VaultMode::pin,L"123456",L"synthetic recovery password",60))return 3;
        SecretRecord item;item.id=1;item.title=L"Synthetic";item.secret=L"Test value";item.category=L"Test";
        if(!v.save({item}))return 4;
        v.lock();
        if(v.unlocked()||!v.records().empty()||v.unlock(L"000000")||!v.unlock(L"123456")||v.records().size()!=1||v.records()[0].secret!=L"Test value")return 5;
        if(v.configure(VaultMode::open,L"",L"",60,L"000000"))return 6;
    }
    {
        VaultStore v;
        if(!v.open_file(file)||v.mode()!=VaultMode::pin||!v.unlock(L"synthetic recovery password",true)||v.records().size()!=1)return 7;
        if(v.configure(VaultMode::open,L"",L"",60,L"synthetic recovery password",true))return 12;
        if(!v.configure(VaultMode::pin,L"654321",L"new synthetic recovery password",60,L"synthetic recovery password",true))return 13;
        v.lock();if(v.unlock(L"123456")||!v.unlock(L"654321"))return 14;
        if(!v.configure(VaultMode::open,L"",L"",60,L"654321"))return 8;
        v.lock();if(!v.unlock()||v.records().size()!=1)return 9;
    }
    vault_crypto::SecretKey key;vault_crypto::Bytes encrypted,plain;
    const BYTE data[]{1,2,3};
    if(!vault_crypto::random(key.value.data(),32)||!vault_crypto::aead(true,key.value,data,3,encrypted,"test"))return 10;
    encrypted.back()^=1;
    if(vault_crypto::aead(false,key.value,encrypted.data(),encrypted.size(),plain,"test"))return 11;
    // Synthetic envelope and failure policy checks, no real device key or prompt in CI.
    vault_crypto::Bytes e(hello::envelope_size);e[0]=1;e[1]=1;
    if(!hello::valid(e)||!hello::must_prompt(NTE_SILENT_CONTEXT)||hello::must_prompt(ERROR_SUCCESS)||hello::unsupported(NTE_SILENT_CONTEXT))return 15;
    e[0]=4;if(hello::valid(e))return 16;
    return 0;
}
