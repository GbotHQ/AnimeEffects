#include "anie_thumbnail_wic.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

namespace anie {
namespace {

template <typename T>
class ComRef {
    T* mPtr = nullptr;

public:
    ComRef() = default;
    ComRef(const ComRef&) = delete;
    ComRef& operator=(const ComRef&) = delete;
    ~ComRef() { reset(); }

    void reset() {
        if (mPtr) {
            mPtr->Release();
            mPtr = nullptr;
        }
    }
    T** addr() {
        reset();
        return &mPtr;
    }
    T* get() const { return mPtr; }
    T* operator->() const { return mPtr; }
};

struct ComInit {
    HRESULT hr = E_FAIL;
    bool uninit = false;

    ComInit() {
        hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        uninit = (hr == S_OK || hr == S_FALSE);
    }
    ~ComInit() {
        if (uninit)
            CoUninitialize();
    }
    bool usable() const { return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
};

bool RoundSize(UINT aWidth, UINT aHeight, int aMaxSize, UINT& aOutWidth, UINT& aOutHeight) {
    const UINT longest = std::max(aWidth, aHeight);
    if (longest == 0)
        return false;
    const double scale = double(aMaxSize) / double(longest);
    const double w = double(aWidth) * scale;
    const double h = double(aHeight) * scale;
    if (!std::isfinite(w) || !std::isfinite(h) || w < 1.0 || h < 1.0)
        return false;
    if (w > double(kMaxThumbnailSide) || h > double(kMaxThumbnailSide))
        return false;
    aOutWidth = static_cast<UINT>(std::max(1L, std::lround(w)));
    aOutHeight = static_cast<UINT>(std::max(1L, std::lround(h)));
    return aOutWidth > 0 && aOutHeight > 0 && aOutWidth <= kMaxThumbnailSide &&
           aOutHeight <= kMaxThumbnailSide;
}

} // namespace

bool DecodeThumbnailPngToBgra(
    const EmbeddedThumbnail& aThumbnail,
    int aMaxSize,
    std::vector<std::uint8_t>& aBgra,
    int& aWidth,
    int& aHeight
) noexcept {
    aBgra.clear();
    aWidth = 0;
    aHeight = 0;
    try {
        if (aThumbnail.png.empty() || aThumbnail.png.size() > 0xffffffffu)
            return false;
        const int maxSide = std::clamp(aMaxSize, 1, int(kMaxThumbnailSide));
        ComInit com;
        if (!com.usable())
            return false;

        ComRef<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(
                CLSID_WICImagingFactory,
                nullptr,
                CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(factory.addr())
            ))) {
            return false;
        }

        ComRef<IWICStream> stream;
        if (FAILED(factory->CreateStream(stream.addr())))
            return false;
        if (FAILED(stream->InitializeFromMemory(
                const_cast<BYTE*>(aThumbnail.png.data()),
                static_cast<DWORD>(aThumbnail.png.size())
            ))) {
            return false;
        }

        ComRef<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromStream(
                stream.get(),
                nullptr,
                WICDecodeMetadataCacheOnLoad,
                decoder.addr()
            ))) {
            return false;
        }

        ComRef<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.addr())))
            return false;

        UINT sourceWidth = 0;
        UINT sourceHeight = 0;
        if (FAILED(frame->GetSize(&sourceWidth, &sourceHeight)))
            return false;
        if (sourceWidth == 0 || sourceHeight == 0 || sourceWidth > 32768u || sourceHeight > 32768u ||
            std::uint64_t(sourceWidth) * sourceHeight > 64ull * 1024ull * 1024ull) {
            return false;
        }

        UINT targetWidth = 0;
        UINT targetHeight = 0;
        if (!RoundSize(sourceWidth, sourceHeight, maxSide, targetWidth, targetHeight))
            return false;

        ComRef<IWICBitmapScaler> scaler;
        if (FAILED(factory->CreateBitmapScaler(scaler.addr())))
            return false;
        if (FAILED(scaler->Initialize(
                frame.get(),
                targetWidth,
                targetHeight,
                WICBitmapInterpolationModeFant
            ))) {
            return false;
        }

        ComRef<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(converter.addr())))
            return false;
        if (FAILED(converter->Initialize(
                scaler.get(),
                GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone,
                nullptr,
                0.0,
                WICBitmapPaletteTypeCustom
            ))) {
            return false;
        }

        const std::size_t stride = std::size_t(targetWidth) * 4u;
        const std::size_t byteCount = stride * std::size_t(targetHeight);
        if (byteCount > 64ull * 1024ull * 1024ull)
            return false;
        aBgra.resize(byteCount);
        if (FAILED(converter->CopyPixels(
                nullptr,
                static_cast<UINT>(stride),
                static_cast<UINT>(byteCount),
                aBgra.data()
            ))) {
            aBgra.clear();
            return false;
        }
        aWidth = int(targetWidth);
        aHeight = int(targetHeight);
        return true;
    } catch (...) {
        aBgra.clear();
        aWidth = 0;
        aHeight = 0;
        return false;
    }
}

} // namespace anie
