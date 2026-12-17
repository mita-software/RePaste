#pragma once
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>
#include "history_store.hpp"

namespace repaste {
struct Thumbnail {
    uint64_t id{};
    UINT width{}, height{};
    std::vector<BYTE> pixels; // top-down BGRX
};
class ThumbnailWorker {
    struct Job { uint64_t id; size_t format; std::vector<BYTE> data; };
    std::mutex mutex_;
    std::condition_variable cv_;
    std::optional<Job> job_;
    std::optional<Thumbnail> result_;
    std::thread thread_;
    bool busy_{}, stopping_{};
    HWND receiver_{};
    UINT message_{};
    static constexpr UINT edge = 96;
    static void fit(UINT w, UINT h, Thumbnail& out) {
        if (w >= h) { out.width = std::min(w, edge); out.height = std::max(1u, static_cast<UINT>(uint64_t(h) * out.width / w)); }
        else { out.height = std::min(h, edge); out.width = std::max(1u, static_cast<UINT>(uint64_t(w) * out.height / h)); }
    }
    static void decode_png(Job& job, Thumbnail& out) {
        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICFormatConverter> converter;
        UINT w{}, h{};
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(factory.GetAddressOf()))) ||
            FAILED(factory->CreateStream(stream.GetAddressOf())) ||
            FAILED(stream->InitializeFromMemory(job.data.data(), static_cast<DWORD>(job.data.size()))) ||
            FAILED(factory->CreateDecoderFromStream(stream.Get(), &GUID_VendorMicrosoft,
                         WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) ||
            FAILED(decoder->GetFrame(0, frame.GetAddressOf())) ||
            FAILED(frame->GetSize(&w, &h)) || !w || !h || w > 8192 || h > 8192 ||
            uint64_t(w) * h > 32000000) return;
        fit(w, h, out);
        if (FAILED(factory->CreateBitmapScaler(scaler.GetAddressOf())) ||
            FAILED(scaler->Initialize(frame.Get(), out.width, out.height, WICBitmapInterpolationModeFant)) ||
            FAILED(factory->CreateFormatConverter(converter.GetAddressOf())) ||
            FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGRA,
                    WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return;
        out.pixels.resize(size_t(out.width) * out.height * 4);
        if (FAILED(converter->CopyPixels(nullptr, out.width * 4, static_cast<UINT>(out.pixels.size()), out.pixels.data()))) {
            out.pixels.clear(); return;
        }
        for (size_t i = 0; i < out.pixels.size(); i += 4) {
            const unsigned alpha = out.pixels[i + 3];
            for (size_t c = 0; c < 3; ++c)
                out.pixels[i+c] = static_cast<BYTE>((out.pixels[i+c]*alpha + 255*(255-alpha))/255);
            out.pixels[i+3] = 0;
        }
    }
    static void decode_dib(const Job& job, Thumbnail& out) {
        BITMAPINFOHEADER header{};
        if (job.data.size() < sizeof(header)) return;
        std::memcpy(&header, job.data.data(), sizeof(header));
        if ((header.biSize != 40 && header.biSize != 108 && header.biSize != 124) ||
            header.biSize > job.data.size() || header.biWidth <= 0 || !header.biHeight ||
            header.biHeight == LONG_MIN || header.biPlanes != 1 ||
            (header.biBitCount != 24 && header.biBitCount != 32) || header.biClrUsed ||
            (header.biCompression != BI_RGB && header.biCompression != BI_BITFIELDS)) return;
        const UINT w = static_cast<UINT>(header.biWidth);
        const UINT h = static_cast<UINT>(header.biHeight < 0 ? -header.biHeight : header.biHeight);
        if (w > 8192 || h > 8192 || uint64_t(w)*h > 32000000) return;
        size_t offset = header.biSize;
        if (header.biSize == 124) {
            BITMAPV5HEADER v5{};
            std::memcpy(&v5, job.data.data(), sizeof(v5));
            if (v5.bV5ProfileSize) return; // no embedded color profiles in the simple DIB path
        }
        if (header.biCompression == BI_BITFIELDS) {
            if (job.data.size() < 52) return;
            DWORD masks[3]{};
            std::memcpy(masks, job.data.data() + 40, sizeof(masks));
            if (masks[0] != 0x00ff0000 || masks[1] != 0x0000ff00 || masks[2] != 0x000000ff) return;
            if (header.biSize == 40) offset += 12;
        }
        const size_t stride = (size_t(w) * header.biBitCount + 31) / 32 * 4;
        if (offset > job.data.size() || stride * h > job.data.size() - offset) return;
        fit(w,h,out);
        out.pixels.resize(size_t(out.width) * out.height * 4);
        for (UINT y = 0; y < out.height; ++y) {
            UINT sy = static_cast<UINT>(uint64_t(y)*h/out.height);
            if (header.biHeight > 0) sy = h - 1 - sy;
            for (UINT x = 0; x < out.width; ++x) {
                const UINT sx = static_cast<UINT>(uint64_t(x)*w/out.width);
                const BYTE* pixel = job.data.data() + offset + size_t(sy)*stride + size_t(sx)*(header.biBitCount/8);
                BYTE* dest = out.pixels.data() + (size_t(y)*out.width+x)*4;
                std::memcpy(dest,pixel,3);
                dest[3] = 0;
            }
        }
    }
    void run() {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            Job job{};
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock,[&]{ return stopping_ || job_.has_value(); });
                if (stopping_) break;
                job = std::move(*job_); job_.reset();
            }
            Thumbnail image{}; image.id = job.id;
            if (job.format == png) { if (SUCCEEDED(com)) decode_png(job,image); }
            else decode_dib(job,image);
            if (!job.data.empty()) SecureZeroMemory(job.data.data(),job.data.size());
            {
                std::lock_guard lock(mutex_);
                result_ = std::move(image);
            }
            PostMessageW(receiver_,message_,0,0);
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }
public:
    ~ThumbnailWorker() { stop(); }
    void request(const Item& item, HWND receiver, UINT message) {
        std::lock_guard lock(mutex_);
        if (busy_ || stopping_) return;
        size_t format = png;
        if (item.formats[format].empty()) format = dibv5;
        if (item.formats[format].empty()) format = dib;
        if (item.formats[format].empty()) return;
        if (!thread_.joinable()) {
            receiver_=receiver; message_=message;
            try { thread_ = std::thread([this]{ run(); }); }
            catch (...) { return; }
        }
        job_ = Job{item.id, format, item.formats[format]};
        busy_ = true;
        cv_.notify_one();
    }
    std::optional<Thumbnail> take() {
        std::lock_guard lock(mutex_);
        if (!result_) return {};
        auto result = std::move(result_);
        result_.reset(); busy_=false;
        return result;
    }
    void stop() {
        { std::lock_guard lock(mutex_); stopping_=true; if (job_) { SecureZeroMemory(job_->data.data(),job_->data.size()); job_.reset(); } }
        cv_.notify_one();
        if (thread_.joinable()) thread_.join();
        if (result_ && !result_->pixels.empty()) SecureZeroMemory(result_->pixels.data(),result_->pixels.size());
        result_.reset();
    }
};
}
