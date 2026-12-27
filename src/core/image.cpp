#include "core/image.h"

#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>

namespace velin {

using Microsoft::WRL::ComPtr;

namespace {
ComPtr<IWICImagingFactory> Factory() {
    ComPtr<IWICImagingFactory> f;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}


WICBitmapTransformOptions Orientation(IWICBitmapFrameDecode* frame) {
    ComPtr<IWICMetadataQueryReader> meta;
    if (FAILED(frame->GetMetadataQueryReader(&meta)))
        return WICBitmapTransformRotate0;
    PROPVARIANT v;
    PropVariantInit(&v);
    int o = 1;
    if (SUCCEEDED(meta->GetMetadataByName(L"/app1/ifd/{ushort=274}", &v)) && v.vt == VT_UI2)
        o = v.uiVal;
    PropVariantClear(&v);
    switch (o) {
    case 2: return WICBitmapTransformFlipHorizontal;
    case 3: return WICBitmapTransformRotate180;
    case 4: return WICBitmapTransformFlipVertical;
    case 5: return WICBitmapTransformOptions(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
    case 6: return WICBitmapTransformRotate90;
    case 7: return WICBitmapTransformOptions(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
    case 8: return WICBitmapTransformRotate270;
    default: return WICBitmapTransformRotate0;
    }
}

std::string Encode(const Image& image, const GUID& format, float quality) {
    auto wic = Factory();
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (!wic || image.w <= 0 || image.h <= 0 || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(wic->CreateEncoder(format, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, &options)))
        return {};
    if (format == GUID_ContainerFormatJpeg) {
        PROPBAG2 name{};
        name.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value;
        VariantInit(&value);
        value.vt = VT_R4;
        value.fltVal = quality;
        options->Write(1, &name, &value);
    }
    WICPixelFormatGUID pixels = GUID_WICPixelFormat24bppBGR;
    if (FAILED(frame->Initialize(options.Get())) || FAILED(frame->SetSize(UINT(image.w), UINT(image.h))) ||
        FAILED(frame->SetPixelFormat(&pixels)) || pixels != GUID_WICPixelFormat24bppBGR ||
        FAILED(frame->WritePixels(UINT(image.h), UINT(image.w) * 3, UINT(image.bgr.size()),
                                  const_cast<BYTE*>(image.bgr.data()))) ||
        FAILED(frame->Commit()) || FAILED(encoder->Commit()))
        return {};
    STATSTG stat{};
    stream->Stat(&stat, STATFLAG_NONAME);
    std::string out(size_t(stat.cbSize.QuadPart), '\0');
    LARGE_INTEGER zero{};
    ULONG read = 0;
    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    if (FAILED(stream->Read(out.data(), ULONG(out.size()), &read)) || read != out.size())
        return {};
    return out;
}
} // namespace

bool DecodeStream(IStream* stream, int maxW, int maxH, Image& out) {
    auto wic = Factory();
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (!wic || FAILED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)))
        return false;
    ComPtr<IWICFormatConverter> convert;
    if (FAILED(wic->CreateFormatConverter(&convert)) ||
        FAILED(convert->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom)))
        return false;
    ComPtr<IWICBitmapSource> source = convert;
    auto turn = Orientation(frame.Get());
    if (turn != WICBitmapTransformRotate0) {
        ComPtr<IWICBitmapFlipRotator> rotate;
        ComPtr<IWICBitmap> cached; // la rotation lit dans le désordre
        if (SUCCEEDED(wic->CreateBitmapFromSource(source.Get(), WICBitmapCacheOnLoad, &cached)) &&
            SUCCEEDED(wic->CreateBitmapFlipRotator(&rotate)) && SUCCEEDED(rotate->Initialize(cached.Get(), turn)))
            source = rotate;
    }
    UINT w = 0, h = 0;
    source->GetSize(&w, &h);
    if (!w || !h || uint64_t(w) * h > 400'000'000)
        return false;
    double scale = std::min({1.0, double(maxW) / w, double(maxH) / h});
    if (scale < 1) {
        ComPtr<IWICBitmapScaler> scaler;
        w = std::max(1u, UINT(w * scale + 0.5));
        h = std::max(1u, UINT(h * scale + 0.5));
        if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source.Get(), w, h, WICBitmapInterpolationModeFant)))
            return false;
        source = scaler;
    }
    std::vector<uint8_t> px(size_t(w) * h * 4);
    if (FAILED(source->CopyPixels(nullptr, w * 4, UINT(px.size()), px.data())))
        return false;
    out.w = int(w);
    out.h = int(h);
    out.bgr.resize(size_t(w) * h * 3);
    for (size_t i = 0, n = size_t(w) * h; i < n; ++i) {
        unsigned white = 255u - px[i * 4 + 3];
        for (size_t c = 0; c < 3; ++c)
            out.bgr[i * 3 + c] = uint8_t(std::min(255u, px[i * 4 + c] + white));
    }
    return true;
}

bool DecodeImage(std::string_view bytes, int maxW, int maxH, Image& out) {
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()), UINT(bytes.size())));
    return stream && DecodeStream(stream.Get(), maxW, maxH, out);
}

std::string EncodeJpeg(const Image& image, float quality) {
    return Encode(image, GUID_ContainerFormatJpeg, quality);
}
std::string EncodePng(const Image& image) {
    return Encode(image, GUID_ContainerFormatPng, 1);
}

Image Crop(const Image& image, int x, int y, int w, int h) {
    x = std::clamp(x, 0, image.w);
    y = std::clamp(y, 0, image.h);
    Image out;
    out.w = std::clamp(w, 0, image.w - x);
    out.h = std::clamp(h, 0, image.h - y);
    for (int row = 0; row < out.h; ++row) {
        auto from = image.bgr.begin() + (ptrdiff_t(y + row) * image.w + x) * 3;
        out.bgr.insert(out.bgr.end(), from, from + ptrdiff_t(out.w) * 3);
    }
    return out;
}

} // namespace velin
