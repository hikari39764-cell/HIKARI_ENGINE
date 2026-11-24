#include "Editor/Preview/HIKARI_PreviewImageFile.h"

#include <algorithm>
#include <cstring>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <DirectXTex.h>

#include "Core/Text/HIKARI_UtfPath.h"

namespace HIKARI::EDITOR {
namespace {
constexpr DXGI_FORMAT kPixelFormat = DXGI_FORMAT_B8G8R8A8_UNORM;

// WIC を使う間だけ COM を初期化する。別のモードで初期化済みなら、そのまま使う。
class ComScope {
public:
    ComScope() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(result_))
            CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    bool Usable() const { return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE; }

private:
    HRESULT result_;
};
} // namespace

bool ReadPreviewPixelImage(const std::filesystem::path& path, PreviewPixelImage& image, std::string& error) {
    image = {};
    const ComScope com;
    if (!com.Usable()) {
        error = "COM could not be initialized for image decoding.";
        return false;
    }
    DirectX::ScratchImage loaded;
    if (FAILED(DirectX::LoadFromWICFile(path.c_str(), DirectX::WIC_FLAGS_IGNORE_SRGB, nullptr, loaded))) {
        error = "Could not read " + TEXT::PathToUtf8(path) + ".";
        return false;
    }
    const DirectX::Image* source = loaded.GetImage(0, 0, 0);
    DirectX::ScratchImage converted;
    if (source != nullptr && source->format != kPixelFormat) {
        if (FAILED(DirectX::Convert(*source, kPixelFormat, DirectX::TEX_FILTER_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT,
                                    converted))) {
            error = "Could not convert " + TEXT::PathToUtf8(path) + " to 8-bit colour.";
            return false;
        }
        source = converted.GetImage(0, 0, 0);
    }
    if (source == nullptr || source->width == 0u || source->height == 0u) {
        error = TEXT::PathToUtf8(path) + " has no pixels.";
        return false;
    }
    image.width = static_cast<uint32_t>(source->width);
    image.height = static_cast<uint32_t>(source->height);
    const size_t rowBytes = static_cast<size_t>(image.width) * 4u;
    image.bgra.resize(rowBytes * image.height);
    for (uint32_t row = 0u; row < image.height; ++row)
        std::memcpy(image.bgra.data() + static_cast<size_t>(row) * rowBytes,
                    source->pixels + static_cast<size_t>(row) * source->rowPitch, rowBytes);
    return true;
}

bool WritePreviewGrayImage(const std::filesystem::path& path, uint32_t width, uint32_t height,
                           const std::vector<uint8_t>& gray, std::string& error) {
    const size_t pixelCount = static_cast<size_t>(width) * height;
    if (width == 0u || height == 0u || gray.size() != pixelCount) {
        error = "The grey image size does not match its pixels.";
        return false;
    }
    const ComScope com;
    if (!com.Usable()) {
        error = "COM could not be initialized for image encoding.";
        return false;
    }
    std::vector<uint8_t> bgra(pixelCount * 4u);
    for (size_t index = 0u; index < pixelCount; ++index) {
        uint8_t* pixel = bgra.data() + index * 4u;
        pixel[0] = pixel[1] = pixel[2] = gray[index];
        pixel[3] = 0xFFu;
    }
    std::error_code directoryError;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), directoryError);
    if (directoryError) {
        error = "Could not create " + TEXT::PathToUtf8(path.parent_path()) + ": " + directoryError.message();
        return false;
    }
    const DirectX::Image output{static_cast<size_t>(width),
                                static_cast<size_t>(height),
                                kPixelFormat,
                                static_cast<size_t>(width) * 4u,
                                bgra.size(),
                                bgra.data()};
    if (FAILED(DirectX::SaveToWICFile(output, DirectX::WIC_FLAGS_FORCE_SRGB,
                                      DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG), path.c_str()))) {
        error = "Could not write " + TEXT::PathToUtf8(path) + ".";
        return false;
    }
    return true;
}

} // namespace HIKARI::EDITOR
