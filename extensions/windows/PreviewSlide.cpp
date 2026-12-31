#include "PreviewSlide.h"

#include <propidl.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <string_view>

namespace slides {

using Microsoft::WRL::ComPtr;

Kind kindOf(const std::wstring& name) {
    constexpr const wchar_t* images[]{L".png", L".jpg", L".jpeg", L".jpe", L".jfif", L".gif", L".bmp", L".dib", L".ico",
        L".tif", L".tiff", L".webp", L".heic", L".heif", L".avif", L".jxr", L".wdp", L".dng"};
    constexpr const wchar_t* texts[]{L".txt", L".md", L".markdown", L".log", L".csv", L".tsv", L".json", L".xml", L".html",
        L".htm", L".css", L".js", L".ts", L".tsx", L".jsx", L".c", L".cc", L".cpp", L".cxx", L".h", L".hpp", L".m", L".mm",
        L".cs", L".java", L".kt", L".swift", L".go", L".rs", L".py", L".rb", L".php", L".lua", L".sql", L".sh", L".ps1",
        L".bat", L".cmd", L".ini", L".cfg", L".conf", L".toml", L".yaml", L".yml", L".cmake", L".srt", L".svg"};
    const wchar_t* suffix = PathFindExtensionW(name.c_str());
    const auto matches = [suffix](const wchar_t* item) { return _wcsicmp(suffix, item) == 0; };
    if (matches(L".pdf")) return Kind::Pdf;
    if (std::any_of(std::begin(images), std::end(images), matches)) return Kind::Image;
    if (std::any_of(std::begin(texts), std::end(texts), matches)) return Kind::Text;
    return Kind::None;
}

Outcome readPicture(std::vector<std::uint8_t>& bytes, COLORREF background, Picture& picture) {
    constexpr UINT longestSide = 1600;
    constexpr std::uint64_t maxPixels = 200'000'000;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0;
    UINT height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || !width || !height) return Outcome::Unreadable;
    if (static_cast<std::uint64_t>(width) * height > maxPixels) return Outcome::TooLarge;

    UINT turn = WICBitmapTransformRotate0;
    ComPtr<IWICMetadataQueryReader> metadata;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&metadata))) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(metadata->GetMetadataByName(L"System.Photo.Orientation", &value)) && value.vt == VT_UI2) {
            constexpr UINT turns[]{WICBitmapTransformRotate0, WICBitmapTransformRotate0, WICBitmapTransformFlipHorizontal,
                WICBitmapTransformRotate180, WICBitmapTransformFlipVertical,
                WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate90,
                WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate270};
            if (value.uiVal < std::size(turns)) turn = turns[value.uiVal];
        }
        PropVariantClear(&value);
    }

    const double scale = (std::min)(1.0, static_cast<double>(longestSide) / (std::max)(width, height));
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<IWICBitmapFlipRotator> rotator;
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), (std::max)(1u, static_cast<UINT>(width * scale)),
                                  (std::max)(1u, static_cast<UINT>(height * scale)), WICBitmapInterpolationModeFant)) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)) ||
        FAILED(factory->CreateBitmapFromSource(converter.Get(), WICBitmapCacheOnLoad, &bitmap)) ||
        FAILED(factory->CreateBitmapFlipRotator(&rotator)) ||
        FAILED(rotator->Initialize(bitmap.Get(), static_cast<WICBitmapTransformOptions>(turn))) ||
        FAILED(rotator->GetSize(&width, &height))) return Outcome::Unreadable;
    picture.width = static_cast<int>(width);
    picture.height = static_cast<int>(height);
    picture.pixels.resize(static_cast<size_t>(width) * height);
    if (FAILED(rotator->CopyPixels(nullptr, width * 4, width * height * 4,
                                   reinterpret_cast<BYTE*>(picture.pixels.data())))) return Outcome::Unreadable;
    // Clear areas show the background of the preview.
    for (auto& pixel : picture.pixels) {
        const std::uint32_t rest = 255 - (pixel >> 24);
        if (!rest) continue;
        const auto blend = [&](int shift, BYTE base) {
            return (std::min)(255u, ((pixel >> shift) & 255) + base * rest / 255) << shift;
        };
        pixel = blend(16, GetRValue(background)) | blend(8, GetGValue(background)) | blend(0, GetBValue(background));
    }
    return Outcome::Ready;
}

bool readText(const std::vector<std::uint8_t>& bytes, bool cut, std::wstring& text) {
    text.clear();
    if (bytes.size() >= 2 && ((bytes[0] == 0xFF && bytes[1] == 0xFE) || (bytes[0] == 0xFE && bytes[1] == 0xFF))) {
        const bool little = bytes[0] == 0xFF;
        for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
            text += static_cast<wchar_t>(little ? bytes[i] | bytes[i + 1] << 8 : bytes[i] << 8 | bytes[i + 1]);
        }
    } else if (!bytes.empty()) {
        std::string_view source(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (source.starts_with("\xEF\xBB\xBF")) source.remove_prefix(3);
        if (source.find('\0') != source.npos) return false;
        // The cut can fall inside a character.
        for (int i = 0; cut && i < 4 && !source.empty() && (source.back() & 0x80); ++i) source.remove_suffix(1);
        UINT page = CP_UTF8;
        const auto size = static_cast<int>(source.size());
        int length = size ? MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, source.data(), size, nullptr, 0) : 0;
        if (!length && size) length = MultiByteToWideChar(page = CP_ACP, 0, source.data(), size, nullptr, 0);
        text.resize(length);
        MultiByteToWideChar(page, 0, source.data(), size, text.data(), length);
    }
    // Text boxes only break lines at CR LF.
    std::wstring lines;
    lines.reserve(text.size() + text.size() / 16);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\0') return false;
        if (text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') continue;
        if (text[i] == L'\n' || text[i] == L'\r') lines += L"\r\n";
        else lines += text[i];
    }
    if (cut) lines += L"\r\n…";
    text = std::move(lines);
    return true;
}

} // namespace slides
