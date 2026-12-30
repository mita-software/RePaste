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
        SecretRecord restored;restored.id=2;restored.title=L"Restored synthetic";restored.secret=L"Replacement";
        vault_crypto::Bytes staged;
        if(v.stage_restore_file({restored},VaultMode::hello,60,staged)||!staged.empty())return 17;
        if(!v.stage_restore_file({restored},VaultMode::pin,30,staged)||staged.empty()||
            v.records().size()!=1||v.records()[0].id!=1||v.timeout()!=60)return 18;
        wchar_t staged_path[MAX_PATH]{};
        if(!GetTempFileNameW(temp,L"rvs",0,staged_path))return 19;
        Cleanup staged_cleanup{staged_path};
        HANDLE output=CreateFileW(staged_path,GENERIC_WRITE,0,nullptr,TRUNCATE_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(output==INVALID_HANDLE_VALUE)return 20;
        DWORD written{};
        const bool ok=WriteFile(output,staged.data(),static_cast<DWORD>(staged.size()),&written,nullptr)&&written==staged.size();
        CloseHandle(output);if(!ok)return 21;
        {
            VaultStore check;
            if(!check.open_file(staged_path)||check.mode()!=VaultMode::pin||check.timeout()!=30||
                check.unlock(L"000000")||!check.unlock(L"123456")||check.records().size()!=1||
                check.records()[0].id!=2||check.records()[0].secret!=L"Replacement")return 22;
        }
        {
            VaultStore original;
            if(!original.open_file(file)||!original.unlock(L"123456")||original.records().size()!=1||
                original.records()[0].id!=1)return 23;
        }
        if(!v.stage_restore_file({restored},VaultMode::open,60,staged))return 24;

        v.lock();
        if(v.stage_restore_file({restored},VaultMode::pin,30,staged))return 25;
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
        vault_crypto::Bytes blocked;
        if(v.stage_restore_file(v.records(),VaultMode::pin,60,blocked)||!blocked.empty())return 26;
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
