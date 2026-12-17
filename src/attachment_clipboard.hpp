#pragma once
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <ole2.h>
#include <wrl.h>
#include "prompt_store.hpp"

namespace repaste {
// Virtual file transfer: no plaintext staging on disk.
class AttachmentData final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDataObject> {
    Attachment attachment_;
    CLIPFORMAT descriptor_{},contents_{};
public:
    HRESULT RuntimeClassInitialize(const Attachment& a) {
        attachment_=a;
        descriptor_=static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW));
        contents_=static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILECONTENTS));
        return descriptor_&&contents_&&a.data?S_OK:E_FAIL;
    }
    IFACEMETHODIMP QueryGetData(FORMATETC* f) override {
        if(!f)return E_POINTER;
        if(f->dwAspect!=DVASPECT_CONTENT)return DV_E_DVASPECT;
        if(f->cfFormat==descriptor_&&f->lindex==-1)return f->tymed&TYMED_HGLOBAL?S_OK:DV_E_TYMED;
        if(f->cfFormat==contents_&&f->lindex==0)return f->tymed&TYMED_ISTREAM?S_OK:DV_E_TYMED;
        return DV_E_FORMATETC;
    }
    IFACEMETHODIMP GetData(FORMATETC* f,STGMEDIUM* m) override {
        if(!m)return E_POINTER;*m={};
        const auto hr=QueryGetData(f);if(FAILED(hr))return hr;
        if(f->cfFormat==descriptor_){
            HGLOBAL h=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,sizeof(FILEGROUPDESCRIPTORW));
            if(!h)return E_OUTOFMEMORY;
            auto* group=static_cast<FILEGROUPDESCRIPTORW*>(GlobalLock(h));
            if(!group){GlobalFree(h);return E_OUTOFMEMORY;}
            group->cItems=1;auto& d=group->fgd[0];d.dwFlags=FD_ATTRIBUTES|FD_FILESIZE|FD_UNICODE;
            d.dwFileAttributes=FILE_ATTRIBUTE_NORMAL;d.nFileSizeLow=static_cast<DWORD>(attachment_.data->size());
            lstrcpynW(d.cFileName,attachment_.name.c_str(),MAX_PATH);
            GlobalUnlock(h);m->tymed=TYMED_HGLOBAL;m->hGlobal=h;return S_OK;
        }
        IStream* stream=SHCreateMemStream(attachment_.data->empty()?nullptr:attachment_.data->data(),static_cast<UINT>(attachment_.data->size()));
        if(!stream)return E_OUTOFMEMORY;
        m->tymed=TYMED_ISTREAM;m->pstm=stream;return S_OK;
    }
    IFACEMETHODIMP GetDataHere(FORMATETC*,STGMEDIUM*) override {return DATA_E_FORMATETC;}
    IFACEMETHODIMP GetCanonicalFormatEtc(FORMATETC*,FORMATETC* out) override {
        if(!out)return E_POINTER;out->ptd=nullptr;return DATA_S_SAMEFORMATETC;
    }
    IFACEMETHODIMP SetData(FORMATETC*,STGMEDIUM*,BOOL) override {return E_NOTIMPL;}
    IFACEMETHODIMP EnumFormatEtc(DWORD direction,IEnumFORMATETC** out) override {
        if(!out)return E_POINTER;*out=nullptr;if(direction!=DATADIR_GET)return E_NOTIMPL;
        FORMATETC formats[]{{descriptor_,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL},{contents_,nullptr,DVASPECT_CONTENT,0,TYMED_ISTREAM}};
        return SHCreateStdEnumFmtEtc(2,formats,out);
    }
    IFACEMETHODIMP DAdvise(FORMATETC*,DWORD,IAdviseSink*,DWORD*) override {return OLE_E_ADVISENOTSUPPORTED;}
    IFACEMETHODIMP DUnadvise(DWORD) override {return OLE_E_ADVISENOTSUPPORTED;}
    IFACEMETHODIMP EnumDAdvise(IEnumSTATDATA**) override {return OLE_E_ADVISENOTSUPPORTED;}
};
class AttachmentClipboard {
    Microsoft::WRL::ComPtr<IDataObject> current_;
    bool initialized_{};
public:
    bool copy(const Attachment& a) {
        if(!initialized_){if(FAILED(OleInitialize(nullptr)))return false;initialized_=true;}
        Microsoft::WRL::ComPtr<AttachmentData> object;
        if(FAILED(Microsoft::WRL::MakeAndInitialize<AttachmentData>(&object,a)))return false;
        if(FAILED(OleSetClipboard(object.Get())))return false;
        current_=object;return true;
    }
    void close() {
        if(!initialized_)return;
        if(current_&&OleIsCurrentClipboard(current_.Get())==S_OK)OleSetClipboard(nullptr);
        current_.Reset();OleUninitialize();initialized_=false;
    }
    ~AttachmentClipboard(){close();}
};
inline bool read_attachment(const wchar_t* path,Attachment& result,size_t max_bytes=attachment_limit) {
    const auto name=std::filesystem::path(path).filename().wstring();
    if(!valid_attachment_name(name))return false;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    LARGE_INTEGER size{};
    if(GetFileType(file)!=FILE_TYPE_DISK||!GetFileSizeEx(file,&size)||size.QuadPart<0||size.QuadPart>static_cast<LONGLONG>(std::min(max_bytes,attachment_limit))){
        CloseHandle(file);return false;
    }
    auto bytes=std::make_shared<std::vector<BYTE>>(static_cast<size_t>(size.QuadPart));
    DWORD read{};const bool ok=bytes->empty()||(ReadFile(file,bytes->data(),static_cast<DWORD>(bytes->size()),&read,nullptr)&&read==bytes->size());
    CloseHandle(file);if(!ok)return false;
    result={name,std::move(bytes)};return true;
}
}
