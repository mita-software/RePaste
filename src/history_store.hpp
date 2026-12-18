#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <array>
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace repaste {
// Stable on-disk order, independent of session-specific registered format IDs.
enum FormatSlot : size_t { html, rtf, png, dibv5, dib, format_count };
struct Item {
    uint64_t id{};
    std::wstring text;
    bool pinned{};
    std::array<std::vector<BYTE>, format_count> formats;
    size_t bytes() const {
        size_t total = text.size() * sizeof(wchar_t);
        for (const auto& data : formats) total += data.size();
        return total;
    }
    bool image() const { return !formats[png].empty() || !formats[dibv5].empty() || !formats[dib].empty(); }
    bool rich() const { return !formats[html].empty() || !formats[rtf].empty(); }
    void wipe() {
        if (!text.empty()) SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t));
        for (auto& data : formats) if (!data.empty()) SecureZeroMemory(data.data(), data.size());
    }
};
inline constexpr size_t max_items = 200, max_item_bytes = 256 * 1024,
    max_format_bytes = 8 * 1024 * 1024, max_record_bytes = 16 * 1024 * 1024,
    max_history_bytes = 32 * 1024 * 1024;

class HistoryStore {
    static constexpr DWORD old_magic = 0x31504852; // RHP1
    static constexpr DWORD rich_magic = 0x32504852; // RHP2
    static constexpr DWORD magic = 0x33504852; // RHP3
    static constexpr size_t max_plain = max_history_bytes + 8 + max_items * (16 + format_count * 4);
    static constexpr size_t max_cipher = max_plain + 64 * 1024;
    std::filesystem::path path_;
    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<BYTE> pending_;
    bool stopping_{}, ready_{};
    HWND receiver_{};
    UINT message_{};

    static void wipe(std::vector<BYTE>& data) {
        if (!data.empty()) SecureZeroMemory(data.data(), data.size());
        data.clear();
    }
    static void append(std::vector<BYTE>& data, DWORD value) {
        const auto* ptr = reinterpret_cast<const BYTE*>(&value);
        data.insert(data.end(), ptr, ptr + sizeof(value));
    }
    static std::vector<BYTE> encode(const std::vector<Item>& items) {
        size_t size = 8;
        for (const auto& item : items) size += 16 + format_count * 4 + item.bytes();
        std::vector<BYTE> data;
        data.reserve(size);
        append(data, magic);
        append(data, static_cast<DWORD>(items.size()));
        for (const auto& item : items) {
            append(data, static_cast<DWORD>(item.id));
            append(data, static_cast<DWORD>(item.id >> 32));
            append(data, item.pinned ? 1u : 0u);
            const auto bytes = static_cast<DWORD>(item.text.size() * sizeof(wchar_t));
            append(data, bytes);
            const auto* ptr = reinterpret_cast<const BYTE*>(item.text.data());
            data.insert(data.end(), ptr, ptr + bytes);
            for (const auto& format : item.formats) {
                append(data, static_cast<DWORD>(format.size()));
                data.insert(data.end(), format.begin(), format.end());
            }
        }
        return data;
    }
    static bool decode(const BYTE* data, size_t size, std::vector<Item>& items) {
        if (size > max_plain) return false;
        size_t pos = 0, total = 0;
        const auto read = [&](DWORD& value) {
            if (size - pos < sizeof(value)) return false;
            std::memcpy(&value, data + pos, sizeof(value));
            pos += sizeof(value);
            return true;
        };
        DWORD version{}, count{};
        if (!read(version) || (version != magic && version != rich_magic && version != old_magic) ||
            !read(count) || count > max_items) return false;
        std::vector<Item> result;
        result.reserve(count);
        const auto fail = [&]() {
            for (auto& item : result) item.wipe();
            return false;
        };
        for (DWORD i = 0; i < count; ++i) {
            DWORD pinned{}, bytes{}, low{}, high{};
            if (version == magic && (!read(low) || !read(high) || (!low && !high))) return fail();
            if (!read(pinned) || pinned > 1 || !read(bytes) ||
                bytes > max_item_bytes || bytes % sizeof(wchar_t) || bytes > size - pos ||
                (version == old_magic && !bytes)) return fail();
            result.emplace_back();
            auto& item = result.back();
            item.id = version == magic ? (uint64_t(high)<<32)|low : static_cast<uint64_t>(i) + 1;
            for (size_t j=0;j+1<result.size();++j) if (result[j].id==item.id) return fail();
            item.pinned = pinned != 0;
            item.text.resize(bytes / sizeof(wchar_t));
            if (bytes) std::memcpy(item.text.data(), data + pos, bytes);
            if (item.text.find(L'\0') != std::wstring::npos) return fail();
            pos += bytes;
            if (version != old_magic) {
                for (auto& format : item.formats) {
                    DWORD length{};
                    if (!read(length) || length > max_format_bytes || length > size - pos)
                        return fail();
                    if (length) format.assign(data + pos, data + pos + length);
                    pos += length;
                }
            }
            const size_t item_bytes = item.bytes();
            if (!item_bytes || item_bytes > max_record_bytes || total + item_bytes > max_history_bytes)
                return fail();
            total += item_bytes;
        }
        if (pos != size) return fail();
        items = std::move(result);
        return true;
    }
    bool save(std::vector<BYTE>& plain) {
        DATA_BLOB input{static_cast<DWORD>(plain.size()), plain.data()}, output{};
        const BOOL encrypted = CryptProtectData(&input, L"RePaste history", nullptr, nullptr,
            nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
        wipe(plain);
        if (!encrypted) return false;
        auto temp = path_;
        temp += L".tmp";
        const HANDLE f = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD written{};
        bool ok = f != INVALID_HANDLE_VALUE;
        if (ok) {
            ok = WriteFile(f, output.pbData, output.cbData, &written, nullptr) &&
                 written == output.cbData && FlushFileBuffers(f);
            CloseHandle(f);
        }
        LocalFree(output.pbData);
        if (ok) ok = MoveFileExW(temp.c_str(), path_.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        if (!ok) DeleteFileW(temp.c_str());
        return ok;
    }
    void run() {
        for (;;) {
            std::vector<BYTE> data;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [&] { return stopping_ || !pending_.empty(); });
                if (pending_.empty() && stopping_) return;
                data.swap(pending_);
            }
            const bool ok = save(data);
            PostMessageW(receiver_, message_, ok, 0);
        }
    }
public:
    static std::vector<BYTE> export_records(const std::vector<Item>& items){return encode(items);}
    static bool import_records(const BYTE* data,size_t size,std::vector<Item>& items){return decode(data,size,items);}
    ~HistoryStore() { stop(); }
    bool open(std::vector<Item>& items) {
        PWSTR local{};
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return false;
        path_ = std::filesystem::path(local) / L"RePaste";
        CoTaskMemFree(local);
        std::error_code ec;
        std::filesystem::create_directories(path_, ec);
        if (ec) return false;
        path_ /= L"history.dpapi";
        const HANDLE f = CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            ready_ = GetLastError() == ERROR_FILE_NOT_FOUND;
            return ready_;
        }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0 ||
            static_cast<unsigned long long>(size.QuadPart) > max_cipher) {
            CloseHandle(f); return false;
        }
        std::vector<BYTE> cipher(static_cast<size_t>(size.QuadPart));
        DWORD read{};
        const bool ok = ReadFile(f, cipher.data(), static_cast<DWORD>(cipher.size()), &read, nullptr) &&
                        read == cipher.size();
        CloseHandle(f);
        if (!ok) return false;
        DATA_BLOB input{static_cast<DWORD>(cipher.size()), cipher.data()}, output{};
        if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                CRYPTPROTECT_UI_FORBIDDEN, &output)) return false;
        ready_ = decode(output.pbData, output.cbData, items);
        if (output.cbData) SecureZeroMemory(output.pbData, output.cbData);
        LocalFree(output.pbData);
        return ready_;
    }
    bool start(HWND receiver, UINT message) {
        if (!ready_) return false;
        stopping_=false;
        receiver_ = receiver;
        message_ = message;
        try { worker_ = std::thread([this] { run(); }); }
        catch (...) { ready_ = false; }
        return ready_;
    }
    void queue(const std::vector<Item>& items) {
        if (!ready_ || !worker_.joinable()) return;
        auto data = encode(items);
        {
            std::lock_guard lock(mutex_);
            wipe(pending_);
            pending_.swap(data);
        }
        cv_.notify_one();
    }
    // Serialized on the UI owner thread. Drain older snapshots before publishing the replacement.
    bool replace_records(const std::vector<Item>& items){
        if(!ready_||!worker_.joinable())return false;
        auto data=encode(items);
        stop();
        const bool ok=save(data);
        if(!start(receiver_,message_))PostMessageW(receiver_,message_,FALSE,0);
        return ok;
    }
    void stop() {
        if (!worker_.joinable()) return;
        { std::lock_guard lock(mutex_); stopping_ = true; }
        cv_.notify_one();
        worker_.join();
        wipe(pending_);
    }
};
}
