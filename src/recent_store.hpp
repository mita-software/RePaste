#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <filesystem>
#include <vector>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <thread>
#include <mutex>
#include <condition_variable>

namespace repaste {
// No content copies: only typed references and timestamps. No secret kind.
enum class RecentKind : uint64_t { clipboard=1,prompt=2,emoji=3,kaomoji=4,symbol=5 };
struct RecentRef {
    RecentKind kind{};
    uint64_t id{}, generation{}, used{};
};
class RecentStore {
    static constexpr DWORD magic=0x31434552;
    static constexpr size_t cap=200;
    std::filesystem::path path_;
    std::vector<RecentRef> entries_,pending_;
    bool opened_{}, writable_{}, dirty_{}, stopping_{};
    std::mutex mutex_;
    std::condition_variable cv_;
    std::thread worker_;
    bool write(const std::vector<RecentRef>& entries) {
        std::vector<BYTE> data(8+entries.size()*32);
        const DWORD count=static_cast<DWORD>(entries.size());
        std::memcpy(data.data(),&magic,4);std::memcpy(data.data()+4,&count,4);
        size_t pos=8;
        for(const auto& e:entries){
            uint64_t fields[]{static_cast<uint64_t>(e.kind),e.id,e.generation,e.used};
            std::memcpy(data.data()+pos,fields,32);pos+=32;
        }
        DATA_BLOB input{static_cast<DWORD>(data.size()),data.data()},output{};
        const BOOL ok=CryptProtectData(&input,L"RePaste recent",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output);
        SecureZeroMemory(data.data(),data.size());if(!ok)return false;
        auto temp=path_;temp+=L".tmp";
        HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        bool saved=f!=INVALID_HANDLE_VALUE;DWORD n{};
        if(saved){saved=WriteFile(f,output.pbData,output.cbData,&n,nullptr)&&n==output.cbData&&FlushFileBuffers(f);CloseHandle(f);}
        LocalFree(output.pbData);
        if(saved)saved=MoveFileExW(temp.c_str(),path_.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
        if(!saved)DeleteFileW(temp.c_str());return saved;
    }
    void run() {
        for(;;){
            std::vector<RecentRef> batch;
            {std::unique_lock lock(mutex_);cv_.wait(lock,[&]{return dirty_||stopping_;});
                if(!dirty_&&stopping_)return;batch.swap(pending_);dirty_=false;}
            try{write(batch);}catch(...){}
        }
    }
public:
    ~RecentStore(){stop();}
    void open() {
        if(opened_)return;opened_=true;
        PWSTR folder{};if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&folder)))return;
        path_=std::filesystem::path(folder)/L"RePaste";CoTaskMemFree(folder);
        std::error_code ec;std::filesystem::create_directories(path_,ec);if(ec)return;
        path_/=L"recent.dpapi";
        HANDLE f=CreateFileW(path_.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(f==INVALID_HANDLE_VALUE){writable_=GetLastError()==ERROR_FILE_NOT_FOUND;return;}
        LARGE_INTEGER size{};if(!GetFileSizeEx(f,&size)||size.QuadPart<=0||size.QuadPart>128*1024){CloseHandle(f);return;}
        std::vector<BYTE> data(static_cast<size_t>(size.QuadPart));DWORD n{};
        const bool ok=ReadFile(f,data.data(),static_cast<DWORD>(data.size()),&n,nullptr)&&n==data.size();CloseHandle(f);if(!ok)return;
        DATA_BLOB in{static_cast<DWORD>(data.size()),data.data()},out{};
        if(!CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))return;
        if(out.cbData>=8){
            DWORD m{},count{};std::memcpy(&m,out.pbData,4);std::memcpy(&count,out.pbData+4,4);
            if(m==magic&&count<=cap&&out.cbData==8+count*32){
                bool valid=true;
                for(DWORD i=0;i<count;++i){
                    uint64_t fields[4]{};std::memcpy(fields,out.pbData+8+i*32,32);
                    if(fields[0]<1||fields[0]>5||!fields[1]||!fields[3]){valid=false;break;}
                    entries_.push_back({static_cast<RecentKind>(fields[0]),fields[1],fields[2],fields[3]});
                }
                if(valid)writable_=true;else entries_.clear();
            }
        }
        if(out.cbData)SecureZeroMemory(out.pbData,out.cbData);LocalFree(out.pbData);
    }
    const std::vector<RecentRef>& entries(){open();return entries_;}
    void record(RecentKind kind,uint64_t id,uint64_t generation=0) {
        if(!id)return;open();
        entries_.erase(std::remove_if(entries_.begin(),entries_.end(),[&](const auto& e){return e.kind==kind&&e.id==id;}),entries_.end());
        FILETIME ft{};GetSystemTimeAsFileTime(&ft);
        entries_.insert(entries_.begin(),{kind,id,generation,(uint64_t(ft.dwHighDateTime)<<32)|ft.dwLowDateTime});
        if(entries_.size()>cap)entries_.resize(cap);
        if(!writable_)return;
        try {
            if(!worker_.joinable())worker_=std::thread([this]{run();});
            {std::lock_guard lock(mutex_);pending_=entries_;dirty_=true;}cv_.notify_one();
        }catch(...){}
    }
    void stop(){
        {std::lock_guard lock(mutex_);stopping_=true;}cv_.notify_one();
        if(worker_.joinable())worker_.join();
    }
};
}
