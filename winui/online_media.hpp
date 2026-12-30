#pragma once
#include <windows.h>
#include <winhttp.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <wrl.h>
#include <winrt/Windows.Data.Json.h>
#include <vector>
#include <string>
#include <string_view>
#include <algorithm>
#include <cstring>
#include <shlobj.h>
namespace repaste::online {
using Bytes=std::vector<BYTE>;
constexpr size_t media_limit=4*1024*1024;
struct Handle { HINTERNET h{}; ~Handle(){if(h)WinHttpCloseHandle(h);} };
inline Bytes fetch(const std::wstring& host,const std::wstring& path,size_t limit){
    if(host!=L"commons.wikimedia.org"&&host!=L"upload.wikimedia.org"&&host!=L"cdn.jsdelivr.net")return {};
    if(path.empty()||path.front()!=L'/'||path.size()>4096||path.find_first_of(L"\r\n#\\")!=std::wstring::npos)return {};
    Handle session,connection,request;
    session.h=WinHttpOpen(L"RePaste/0.0.16 (https://github.com/mita-software/RePaste)",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!session.h||!WinHttpSetTimeouts(session.h,4000,4000,4000,4000))return {};
    connection.h=WinHttpConnect(session.h,host.c_str(),INTERNET_DEFAULT_HTTPS_PORT,0);
    if(!connection.h)return {};
    request.h=WinHttpOpenRequest(connection.h,L"GET",path.c_str(),nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE);
    DWORD redirect=WINHTTP_OPTION_REDIRECT_POLICY_NEVER,disable=WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
    if(!request.h||!WinHttpSetOption(request.h,WINHTTP_OPTION_REDIRECT_POLICY,&redirect,sizeof(redirect))||
       !WinHttpSetOption(request.h,WINHTTP_OPTION_DISABLE_FEATURE,&disable,sizeof(disable)))return {};
    const auto start=GetTickCount64();
    if(!WinHttpSendRequest(request.h,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)||!WinHttpReceiveResponse(request.h,nullptr))return {};
    DWORD status{},size=sizeof(status);
    if(!WinHttpQueryHeaders(request.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,&size,WINHTTP_NO_HEADER_INDEX)||status!=200)return {};
    Bytes bytes;BYTE chunk[16384];
    for(;;){
        if(GetTickCount64()-start>15000)return {};
        DWORD read{};if(!WinHttpReadData(request.h,chunk,sizeof(chunk),&read))return {};
        if(!read)break;
        if(read>limit-bytes.size())return {};
        bytes.insert(bytes.end(),chunk,chunk+read);
    }
    return bytes;
}
inline std::wstring escape(std::wstring_view text){
    auto utf8=winrt::to_string(winrt::hstring(text));
    constexpr wchar_t hex[]=L"0123456789ABCDEF";std::wstring out;
    for(unsigned char c:utf8){
        if((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.')out+=wchar_t(c);
        else {out+=L'%';out+=hex[c>>4];out+=hex[c&15];}
    }
    return out;
}
struct Gif { std::wstring title,path,source,license; };
inline std::vector<Gif> search_gifs(const std::wstring& query){
    using namespace winrt::Windows::Data::Json;
    std::vector<Gif> result;if(query.empty()||query.size()>120)return result;
    auto data=fetch(L"commons.wikimedia.org",L"/w/api.php?action=query&format=json&formatversion=2&generator=search&gsrnamespace=6&gsrlimit=30&gsrsearch="+
        escape(query+L" filemime:\"image/gif\"")+L"&prop=imageinfo&iiprop=url%7Csize%7Cmime%7Cextmetadata&iiextmetadatafilter=LicenseShortName%7CAttributionRequired",512*1024);
    if(data.empty())return result;
    auto json=JsonObject::Parse(winrt::to_hstring(std::string_view(reinterpret_cast<const char*>(data.data()),data.size())));
    if(!json.HasKey(L"query"))return result;
    for(auto const& value:json.GetNamedObject(L"query").GetNamedArray(L"pages")){
        try{
            auto p=value.GetObject();auto info=p.GetNamedArray(L"imageinfo").GetObjectAt(0);
            if(info.GetNamedString(L"mime")!=L"image/gif"||info.GetNamedNumber(L"size")>media_limit||info.GetNamedNumber(L"width")>512||info.GetNamedNumber(L"height")>512)continue;
            auto meta=info.GetNamedObject(L"extmetadata");
            auto license=meta.GetNamedObject(L"LicenseShortName").GetNamedString(L"value");
            if(license!=L"Public domain"&&license!=L"CC0"&&license!=L"CC0 1.0")continue;
            if(meta.HasKey(L"AttributionRequired")&&meta.GetNamedObject(L"AttributionRequired").GetNamedString(L"value")!=L"false")continue;
            std::wstring url=info.GetNamedString(L"url").c_str(),source=info.GetNamedString(L"descriptionurl").c_str();
            constexpr std::wstring_view prefix=L"https://upload.wikimedia.org";
            if(url.compare(0,prefix.size(),prefix)!=0||url.size()<=prefix.size()||url[prefix.size()]!=L'/'||
               source.rfind(L"https://commons.wikimedia.org/wiki/",0)!=0)continue;
            std::wstring title=p.GetNamedString(L"title").c_str();if(title.rfind(L"File:",0)==0)title.erase(0,5);
            result.push_back({title.substr(0,200),url.substr(prefix.size()),source,license.c_str()});
            if(result.size()>=12)break;
        }catch(...){}
    }
    return result;
}
inline std::wstring emoji_path(std::wstring_view value){
    std::wstring code;constexpr wchar_t hex[]=L"0123456789abcdef";
    for(size_t i=0;i<value.size();++i){
        uint32_t n=value[i];
        if(n>=0xd800&&n<=0xdbff&&i+1<value.size()&&value[i+1]>=0xdc00&&value[i+1]<=0xdfff)n=0x10000+((n-0xd800)<<10)+(value[++i]-0xdc00);
        if(n==0xfe0f&&value.find(L'\u200d')==std::wstring_view::npos)continue;
        if(!code.empty())code+=L'-';wchar_t buf[8];int k=0;do{buf[k++]=hex[n&15];n>>=4;}while(n);while(k)code+=buf[--k];
    }
    return L"/gh/jdecked/twemoji@v15.1.0/assets/72x72/"+code+L".png";
}
struct Media { Bytes png,gif; };
inline Media decode_media(Bytes data,bool gif){
    if(data.size()<16)return {};
    UINT cw{},ch{};
    if(gif){
        if(std::memcmp(data.data(),"GIF87a",6)&&std::memcmp(data.data(),"GIF89a",6))return {};
        cw=data[6]|(UINT(data[7])<<8);ch=data[8]|(UINT(data[9])<<8);
        if(!cw||!ch||cw>512||ch>512)return {};
    }else{const BYTE signature[]{137,80,78,71,13,10,26,10};if(std::memcmp(data.data(),signature,8))return {};}
    using Microsoft::WRL::ComPtr;
    ComPtr<IStream> stream;stream.Attach(SHCreateMemStream(data.data(),static_cast<UINT>(data.size())));
    ComPtr<IWICImagingFactory> factory;ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;
    UINT count{},w{},h{};GUID format{};
    if(!stream||FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.GetAddressOf())))||
        FAILED(factory->CreateDecoderFromStream(stream.Get(),&GUID_VendorMicrosoft,WICDecodeMetadataCacheOnDemand,decoder.GetAddressOf()))||
        FAILED(decoder->GetContainerFormat(&format))||format!=(gif?GUID_ContainerFormatGif:GUID_ContainerFormatPng)||
        FAILED(decoder->GetFrameCount(&count))||!count||count>120)return {};
    if(gif){
        if(uint64_t(cw)*ch*count*4>64*1024*1024||count<2)return {};
        for(UINT i=0;i<count;++i){ComPtr<IWICBitmapFrameDecode> check;UINT fw{},fh{};
            if(FAILED(decoder->GetFrame(i,check.GetAddressOf()))||FAILED(check->GetSize(&fw,&fh))||!fw||!fh||fw>cw||fh>ch)return {};}
    }
    if(FAILED(decoder->GetFrame(0,frame.GetAddressOf()))||FAILED(frame->GetSize(&w,&h))||!w||!h||w>512||h>512)return {};
    if(!gif){if(count!=1||w!=72||h!=72)return {};return {std::move(data),{}};}
    ComPtr<IWICFormatConverter> converter;ComPtr<IWICBitmapEncoder> encoder;ComPtr<IWICBitmapFrameEncode> encoded;ComPtr<IStream> output;
    if(FAILED(factory->CreateFormatConverter(converter.GetAddressOf()))||
        FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))||
        FAILED(CreateStreamOnHGlobal(nullptr,TRUE,output.GetAddressOf()))||FAILED(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,encoder.GetAddressOf()))||
        FAILED(encoder->Initialize(output.Get(),WICBitmapEncoderNoCache))||FAILED(encoder->CreateNewFrame(encoded.GetAddressOf(),nullptr))||
        FAILED(encoded->Initialize(nullptr))||FAILED(encoded->SetSize(w,h)))return {};
    WICPixelFormatGUID pixels=GUID_WICPixelFormat32bppBGRA;
    if(FAILED(encoded->SetPixelFormat(&pixels))||FAILED(encoded->WriteSource(converter.Get(),nullptr))||
        FAILED(encoded->Commit())||FAILED(encoder->Commit()))return {};
    STATSTG stat{};HGLOBAL mem{};
    if(FAILED(output->Stat(&stat,STATFLAG_NONAME))||!stat.cbSize.QuadPart||stat.cbSize.QuadPart>media_limit||FAILED(GetHGlobalFromStream(output.Get(),&mem)))return {};
    const auto p=static_cast<const BYTE*>(GlobalLock(mem));if(!p)return {};
    Bytes png(p,p+static_cast<size_t>(stat.cbSize.QuadPart));GlobalUnlock(mem);
    return {std::move(png),std::move(data)};
}

// Public, versioned artwork only. The fixed local catalog bounds the cache.
// Construct the path directly with Win32, avoiding the filesystem/string
// temporary construction implicated by the non-AVX compatibility crash.
inline bool emoji_cache_file(const std::wstring& path,wchar_t (&file)[MAX_PATH],size_t& separator){
    constexpr wchar_t prefix[]=L"/gh/jdecked/twemoji@v15.1.0/assets/72x72/";
    constexpr size_t prefix_len=sizeof(prefix)/sizeof(wchar_t)-1;
    constexpr wchar_t suffix[]=L"\\RePaste\\cache\\twemoji-v15.1.0";
    constexpr size_t suffix_len=sizeof(suffix)/sizeof(wchar_t)-1;
    if(path.size()<prefix_len+5||path.size()>prefix_len+128)return false;
    for(size_t i=0;i<prefix_len;++i)if(path[i]!=prefix[i])return false;
    const size_t end=path.size()-4;
    if(path[end]!=L'.'||path[end+1]!=L'p'||path[end+2]!=L'n'||path[end+3]!=L'g')return false;
    for(size_t i=prefix_len;i<end;++i){
        const wchar_t ch=path[i];
        if(!((ch>=L'0'&&ch<=L'9')||(ch>=L'a'&&ch<=L'f')||ch==L'-'))return false;
    }
    if(FAILED(SHGetFolderPathW(nullptr,CSIDL_LOCAL_APPDATA,nullptr,SHGFP_TYPE_CURRENT,file)))return false;
    const size_t base_len=static_cast<size_t>(lstrlenW(file));
    const size_t name_len=path.size()-prefix_len;
    if(base_len+suffix_len+1+name_len>=MAX_PATH)return false;
    lstrcpyW(file+base_len,suffix);
    separator=base_len+suffix_len;
    file[separator]=L'\\';
    lstrcpyW(file+separator+1,path.c_str()+prefix_len);
    return true;
}
constexpr DWORD emoji_png_limit=128*1024;
struct CacheFileHandle{
    HANDLE h;
    ~CacheFileHandle(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
};
inline Media read_emoji_cache(const wchar_t* file){
    CacheFileHandle input{CreateFileW(file,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr)};
    if(input.h==INVALID_HANDLE_VALUE)return {};
    LARGE_INTEGER length;
    if(!GetFileSizeEx(input.h,&length)||length.QuadPart<16||length.QuadPart>emoji_png_limit)return {};
    const auto size=static_cast<DWORD>(length.QuadPart);
    Bytes bytes(size);
    DWORD read=0;
    if(!ReadFile(input.h,bytes.data(),size,&read,nullptr)||read!=size)return {};
    return decode_media(std::move(bytes),false);
}
inline void write_emoji_cache(wchar_t* file,size_t separator,const Bytes& png){
    file[separator]=L'\0';
    const int status=SHCreateDirectoryExW(nullptr,file,nullptr);
    file[separator]=L'\\';
    if(status!=ERROR_SUCCESS&&status!=ERROR_ALREADY_EXISTS&&status!=ERROR_FILE_EXISTS)return;
    CacheFileHandle output{CreateFileW(file,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr)};
    if(output.h==INVALID_HANDLE_VALUE)return;
    DWORD written=0;
    const DWORD size=static_cast<DWORD>(png.size());
    // This is replaceable public artwork, not user data. A partial cache
    // entry is rejected by the normal decoder on the next read.
    WriteFile(output.h,png.data(),size,&written,nullptr);
}
inline Media load(const std::wstring& path,bool gif){
    if(gif)return decode_media(fetch(L"upload.wikimedia.org",path,media_limit),true);
    wchar_t file[MAX_PATH];
    size_t separator=0;
    const bool cacheable=emoji_cache_file(path,file,separator);
    if(cacheable){
        auto cached=read_emoji_cache(file);
        if(!cached.png.empty())return cached;
    }
    auto result=decode_media(fetch(L"cdn.jsdelivr.net",path,emoji_png_limit),false);
    if(cacheable&&!result.png.empty())write_emoji_cache(file,separator,result.png);
    return result;
}
}
