#pragma once
#include "attachment_clipboard.hpp"
#include "thumbnail.hpp"

namespace repaste {
// Only decode bounded raster image previews, from memory. No shell launch or plaintext staging.
inline Thumbnail preview_attachment(const Attachment& a,UINT edge=480) {
    Thumbnail out;
    if(!a.data||a.data->empty()||a.data->size()>attachment_limit)return out;
    using Microsoft::WRL::ComPtr;
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(a.data->data(),static_cast<UINT>(a.data->size())));
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    GUID format{};
    UINT w{},h{};
    if(!stream||FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.GetAddressOf())))||
        FAILED(factory->CreateDecoderFromStream(stream.Get(),&GUID_VendorMicrosoft,WICDecodeMetadataCacheOnDemand,decoder.GetAddressOf()))||
        FAILED(decoder->GetContainerFormat(&format)))return out;
    if(format!=GUID_ContainerFormatPng&&format!=GUID_ContainerFormatJpeg&&format!=GUID_ContainerFormatBmp&&
       format!=GUID_ContainerFormatGif&&format!=GUID_ContainerFormatTiff)return out;
    if(FAILED(decoder->GetFrame(0,frame.GetAddressOf()))||FAILED(frame->GetSize(&w,&h))||
       !w||!h||w>8192||h>8192||uint64_t(w)*h>32000000)return out;
    if(!edge||edge>480)return {};
    if(w>=h){out.width=std::min(w,edge);out.height=std::max(1u,static_cast<UINT>(uint64_t(h)*out.width/w));}
    else {out.height=std::min(h,edge);out.width=std::max(1u,static_cast<UINT>(uint64_t(w)*out.height/h));}
    if(FAILED(factory->CreateBitmapScaler(scaler.GetAddressOf()))||
       FAILED(scaler->Initialize(frame.Get(),out.width,out.height,WICBitmapInterpolationModeFant))||
       FAILED(factory->CreateFormatConverter(converter.GetAddressOf()))||
       FAILED(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return {};
    out.pixels.resize(size_t(out.width)*out.height*4);
    if(FAILED(converter->CopyPixels(nullptr,out.width*4,static_cast<UINT>(out.pixels.size()),out.pixels.data())))return {};
    return out;
}
}
