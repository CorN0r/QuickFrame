#include "gif_encoder.hpp"

using Microsoft::WRL::ComPtr;

namespace qf {
bool GifEncoder::open(const fs::path& file) {
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory_))) ||
        FAILED(factory_->CreateStream(&stream_)) ||
        FAILED(stream_->InitializeFromFilename(file.c_str(),GENERIC_WRITE)) ||
        FAILED(factory_->CreateEncoder(GUID_ContainerFormatGif,nullptr,&encoder_)) ||
        FAILED(encoder_->Initialize(stream_.Get(),WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICMetadataQueryWriter> metadata;
    if (FAILED(encoder_->GetMetadataQueryWriter(&metadata))) return false;
    // A zero loop count makes the animation repeat in GIF viewers.
    BYTE application[]={'N','E','T','S','C','A','P','E','2','.','0'};
    BYTE loop[]={3,1,0,0};
    PROPVARIANT bytes{};
    bytes.vt=VT_VECTOR|VT_UI1;
    bytes.caub={static_cast<ULONG>(std::size(application)),application};
    if (FAILED(metadata->SetMetadataByName(L"/appext/Application",&bytes))) return false;
    bytes.caub={static_cast<ULONG>(std::size(loop)),loop};
    return SUCCEEDED(metadata->SetMetadataByName(L"/appext/Data",&bytes));
}

bool GifEncoder::add(const Image& image,uint64_t delay) {
    delay=std::max<uint64_t>(2,delay);
    while (delay>65535) {
        if (!frame(image,65535)) return false;
        delay-=65535;
    }
    return frame(image,static_cast<uint16_t>(std::max<uint64_t>(2,delay)));
}

bool GifEncoder::frame(const Image& image,uint16_t delay) {
    if (!encoder_) return false;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<IWICPalette> palette;
    ComPtr<IWICFormatConverter> indexed;
    if (FAILED(factory_->CreateBitmapFromMemory(image.width(),image.height(),GUID_WICPixelFormat32bppBGR,
            image.width()*4,static_cast<UINT>(image.count()*4),reinterpret_cast<BYTE*>(image.pixels()),&bitmap)) ||
        FAILED(factory_->CreatePalette(&palette)) || FAILED(palette->InitializeFromBitmap(bitmap.Get(),256,FALSE)) ||
        FAILED(factory_->CreateFormatConverter(&indexed)) ||
        FAILED(indexed->Initialize(bitmap.Get(),GUID_WICPixelFormat8bppIndexed,WICBitmapDitherTypeErrorDiffusion,
            palette.Get(),0,WICBitmapPaletteTypeCustom))) return false;

    ComPtr<IWICBitmapFrameEncode> output;
    if (FAILED(encoder_->CreateNewFrame(&output,nullptr)) || FAILED(output->Initialize(nullptr)) ||
        FAILED(output->SetSize(image.width(),image.height()))) return false;
    WICPixelFormatGUID format=GUID_WICPixelFormat8bppIndexed;
    if (FAILED(output->SetPixelFormat(&format)) || format!=GUID_WICPixelFormat8bppIndexed ||
        FAILED(output->SetPalette(palette.Get()))) return false;

    ComPtr<IWICMetadataQueryWriter> metadata;
    PROPVARIANT value{};
    value.vt=VT_UI2;
    value.uiVal=delay;
    if (FAILED(output->GetMetadataQueryWriter(&metadata)) ||
        FAILED(metadata->SetMetadataByName(L"/grctlext/Delay",&value)) ||
        FAILED(output->WriteSource(indexed.Get(),nullptr))) return false;
    return SUCCEEDED(output->Commit());
}

bool GifEncoder::finish() {
    if (!encoder_) return false;
    bool ok=SUCCEEDED(encoder_->Commit());
    encoder_.Reset();
    stream_.Reset();
    return ok;
}

bool publishGif(const fs::path& source,const fs::path& destination) {
    if (lower(destination.extension().wstring())!=L".gif") return false;
    constexpr DWORD replace=MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH;
    if (MoveFileExW(source.c_str(),destination.c_str(),replace)) return true;
    if (GetLastError()!=ERROR_NOT_SAME_DEVICE) return false;
    auto staging=destination;
    staging+=L"."+uniqueName()+L".tmp";
    bool copied=CopyFileW(source.c_str(),staging.c_str(),TRUE)!=FALSE;
    bool moved=copied && MoveFileExW(staging.c_str(),destination.c_str(),replace);
    if (!moved) { if (copied) DeleteFileW(staging.c_str()); return false; }
    DeleteFileW(source.c_str());
    return true;
}
}
