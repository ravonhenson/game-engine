#include <wincodec.h>

#include "common.h"
#include "platform/platform.h"

namespace platform {
namespace {
ComPtr<IWICImagingFactory> factory() {
    ComPtr<IWICImagingFactory> result;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&result));
    return result;
}
}  // namespace

bool load_image(const char* path, Pixels& pixels, bool data) {
    Apartment apartment;
    auto wic = factory();
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT w, h;
    if (!wic ||
        FAILED(wic->CreateDecoderFromFilename(wide(path).c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h ||
        w > 8192 || h > 8192 || FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(
            frame.Get(), data ? GUID_WICPixelFormat32bppRGBA : GUID_WICPixelFormat32bppPRGBA,
            WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return false;
    Pixels result{w, h};
    result.rgba.resize(w * h * 4);
    if (FAILED(converter->CopyPixels(nullptr, w * 4, w * h * 4, result.rgba.data()))) return false;
    pixels = std::move(result);
    return true;
}

bool save_bgra(const char* path, uint32_t width, uint32_t height, void* pixels) {
    if (!pixels || !width || !height || width > UINT_MAX / 4 / height) return false;
    Apartment apartment;
    auto wic = factory();
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IWICBitmap> bitmap;
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    return wic && SUCCEEDED(wic->CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromFilename(wide(path).c_str(), GENERIC_WRITE)) &&
           SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
           SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
           SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
           SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(width, height)) &&
           SUCCEEDED(frame->SetPixelFormat(&format)) &&
           SUCCEEDED(wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGR,
                                                 width * 4, width * height * 4,
                                                 static_cast<BYTE*>(pixels), &bitmap)) &&
           SUCCEEDED(frame->WriteSource(bitmap.Get(), nullptr)) && SUCCEEDED(frame->Commit()) &&
           SUCCEEDED(encoder->Commit());
}
}  // namespace platform
