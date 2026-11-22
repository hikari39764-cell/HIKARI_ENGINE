#include "HIKARI_AgentCompare.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace HIKARI::AGENT_CLI {
namespace {

using Microsoft::WRL::ComPtr;

struct Image {
    uint32_t width = 0u;
    uint32_t height = 0u;
    std::vector<uint8_t> rgba{};
};

struct Lab {
    double l = 0.0;
    double a = 0.0;
    double b = 0.0;
};

std::string Utf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

bool ReadPng(IWICImagingFactory& factory, const std::filesystem::path& path, Image& outImage) {
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT width = 0u;
    UINT height = 0u;
    if (FAILED(factory.CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                 &decoder)) ||
        FAILED(decoder->GetFrame(0u, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        FAILED(factory.CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return false;
    }
    outImage.width = width;
    outImage.height = height;
    outImage.rgba.resize(static_cast<size_t>(width) * height * 4u);
    return SUCCEEDED(
        converter->CopyPixels(nullptr, width * 4u, static_cast<UINT>(outImage.rgba.size()), outImage.rgba.data()));
}

bool WritePng(IWICImagingFactory& factory, const std::filesystem::path& path, const Image& image) {
    // PNG の書き手が確実に受ける BGRA で渡す。
    std::vector<uint8_t> bgra = image.rgba;
    for (size_t offset = 0u; offset + 3u < bgra.size(); offset += 4u) {
        std::swap(bgra[offset], bgra[offset + 2u]);
    }
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    std::error_code error;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), error);
    }
    return SUCCEEDED(factory.CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
           SUCCEEDED(factory.CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
           SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
           SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
           SUCCEEDED(frame->SetSize(image.width, image.height)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
           IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA) &&
           SUCCEEDED(frame->WritePixels(image.height, image.width * 4u, static_cast<UINT>(bgra.size()), bgra.data())) &&
           SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

// sRGB（8 bit）→ D65 の CIE Lab。
Lab ToLab(const uint8_t* rgb) {
    const auto linear = [](uint8_t value) {
        const double c = value / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    const double r = linear(rgb[0]);
    const double g = linear(rgb[1]);
    const double b = linear(rgb[2]);
    const double x = (0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047;
    const double y = 0.2126729 * r + 0.7151522 * g + 0.0721750 * b;
    const double z = (0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883;
    const auto f = [](double t) { return t > 216.0 / 24389.0 ? std::cbrt(t) : (24389.0 / 27.0 * t + 16.0) / 116.0; };
    return {116.0 * f(y) - 16.0, 500.0 * (f(x) - f(y)), 200.0 * (f(y) - f(z))};
}

// CIEDE2000（Sharma, Wu, Dalal 2005 の式のまま）。
double DeltaE2000(const Lab& first, const Lab& second) {
    constexpr double kPi = 3.14159265358979323846;
    const auto degrees = [](double radians) { return radians * 180.0 / kPi; };
    const auto radians = [](double value) { return value * kPi / 180.0; };
    const double pow25_7 = 6103515625.0;
    const double c1 = std::hypot(first.a, first.b);
    const double c2 = std::hypot(second.a, second.b);
    const double cBar7 = std::pow((c1 + c2) * 0.5, 7.0);
    const double g = 0.5 * (1.0 - std::sqrt(cBar7 / (cBar7 + pow25_7)));
    const double a1 = (1.0 + g) * first.a;
    const double a2 = (1.0 + g) * second.a;
    const double c1p = std::hypot(a1, first.b);
    const double c2p = std::hypot(a2, second.b);
    const auto hue = [&](double b, double a) {
        if (a == 0.0 && b == 0.0) {
            return 0.0;
        }
        const double h = degrees(std::atan2(b, a));
        return h < 0.0 ? h + 360.0 : h;
    };
    const double h1 = hue(first.b, a1);
    const double h2 = hue(second.b, a2);
    const double deltaL = second.l - first.l;
    const double deltaC = c2p - c1p;
    double deltaH = 0.0;
    if (c1p * c2p != 0.0) {
        deltaH = h2 - h1;
        if (deltaH > 180.0) {
            deltaH -= 360.0;
        } else if (deltaH < -180.0) {
            deltaH += 360.0;
        }
    }
    const double deltaHp = 2.0 * std::sqrt(c1p * c2p) * std::sin(radians(deltaH) * 0.5);
    const double lBar = (first.l + second.l) * 0.5;
    const double cBarP = (c1p + c2p) * 0.5;
    double hBar = h1 + h2;
    if (c1p * c2p != 0.0) {
        if (std::abs(h1 - h2) <= 180.0) {
            hBar *= 0.5;
        } else {
            hBar = h1 + h2 < 360.0 ? (h1 + h2 + 360.0) * 0.5 : (h1 + h2 - 360.0) * 0.5;
        }
    }
    const double t = 1.0 - 0.17 * std::cos(radians(hBar - 30.0)) + 0.24 * std::cos(radians(2.0 * hBar)) +
                     0.32 * std::cos(radians(3.0 * hBar + 6.0)) - 0.20 * std::cos(radians(4.0 * hBar - 63.0));
    const double deltaTheta = 30.0 * std::exp(-std::pow((hBar - 275.0) / 25.0, 2.0));
    const double cBarP7 = std::pow(cBarP, 7.0);
    const double rc = 2.0 * std::sqrt(cBarP7 / (cBarP7 + pow25_7));
    const double lMinus50 = (lBar - 50.0) * (lBar - 50.0);
    const double sl = 1.0 + 0.015 * lMinus50 / std::sqrt(20.0 + lMinus50);
    const double sc = 1.0 + 0.045 * cBarP;
    const double sh = 1.0 + 0.015 * cBarP * t;
    const double rt = -std::sin(radians(2.0 * deltaTheta)) * rc;
    const double l = deltaL / sl;
    const double c = deltaC / sc;
    const double h = deltaHp / sh;
    return std::sqrt(l * l + c * c + h * h + rt * c * h);
}

// 熱図の色（0 は黒、そこから青→緑→黄→赤、scale 以上は赤）。
void Heat(double value, double scale, uint8_t* rgba) {
    const double t = std::clamp(value / scale, 0.0, 1.0);
    const auto channel = [t](double center) {
        return static_cast<uint8_t>(std::clamp(1.5 - std::abs(4.0 * t - center), 0.0, 1.0) * 255.0);
    };
    const double fade = std::min(1.0, t * 8.0);
    rgba[0] = static_cast<uint8_t>(channel(3.0) * fade);
    rgba[1] = static_cast<uint8_t>(channel(2.0) * fade);
    rgba[2] = static_cast<uint8_t>(channel(1.0) * fade);
    rgba[3] = 255u;
}

nlohmann::json Failure(const std::string& message) { return {{"ok", false}, {"message", message}}; }

// 組 1 つを比べる。
nlohmann::json ComparePair(IWICImagingFactory& factory, const std::filesystem::path& aPath,
                           const std::filesystem::path& bPath, const Image* mask, const ImageCompareOptions& options,
                           const std::filesystem::path& heatmapPath, std::vector<std::filesystem::path>& outHeatmaps) {
    Image a;
    Image b;
    if (!ReadPng(factory, aPath, a)) {
        return Failure("cannot read " + Utf8(aPath));
    }
    if (!ReadPng(factory, bPath, b)) {
        return Failure("cannot read " + Utf8(bPath));
    }
    if (a.width != b.width || a.height != b.height) {
        return Failure("size differs: " + std::to_string(a.width) + "x" + std::to_string(a.height) + " vs " +
                       std::to_string(b.width) + "x" + std::to_string(b.height));
    }
    if (mask != nullptr && (mask->width != a.width || mask->height != a.height)) {
        return Failure("mask size differs from the images");
    }
    uint32_t x0 = 0u;
    uint32_t y0 = 0u;
    uint32_t x1 = a.width;
    uint32_t y1 = a.height;
    if (options.rect) {
        const auto& [x, y, w, h] = *options.rect;
        x0 = (std::min)(x, a.width);
        y0 = (std::min)(y, a.height);
        x1 = (std::min)(x + w, a.width);
        y1 = (std::min)(y + h, a.height);
    }

    Image heat{a.width, a.height, std::vector<uint8_t>(b.rgba.size())};
    std::vector<double> deltas{};
    deltas.reserve(static_cast<size_t>(x1 - x0) * (y1 - y0));
    double sum = 0.0;
    int maxChannel = 0;
    size_t changed = 0u;
    uint32_t minX = UINT32_MAX;
    uint32_t minY = UINT32_MAX;
    uint32_t maxX = 0u;
    uint32_t maxY = 0u;
    for (uint32_t y = 0u; y < a.height; ++y) {
        for (uint32_t x = 0u; x < a.width; ++x) {
            const size_t offset = (static_cast<size_t>(y) * a.width + x) * 4u;
            const uint8_t* pa = &a.rgba[offset];
            const uint8_t* pb = &b.rgba[offset];
            bool counted = x >= x0 && x < x1 && y >= y0 && y < y1;
            if (counted && mask != nullptr) {
                const uint8_t* pm = &mask->rgba[offset];
                counted = pm[3] >= 128u && (pm[0] + pm[1] + pm[2]) >= 3 * 128;
            }
            if (!counted) {
                // 数えない所は b を暗くして見せる。
                for (int channel = 0; channel < 3; ++channel) {
                    heat.rgba[offset + channel] = static_cast<uint8_t>(pb[channel] / 4);
                }
                heat.rgba[offset + 3] = 255u;
                continue;
            }
            const double delta = DeltaE2000(ToLab(pa), ToLab(pb));
            deltas.push_back(delta);
            sum += delta;
            for (int channel = 0; channel < 3; ++channel) {
                maxChannel = (std::max)(maxChannel, std::abs(static_cast<int>(pa[channel]) - pb[channel]));
            }
            if (delta > options.threshold) {
                ++changed;
                minX = (std::min)(minX, x);
                minY = (std::min)(minY, y);
                maxX = (std::max)(maxX, x);
                maxY = (std::max)(maxY, y);
            }
            Heat(delta, 10.0, &heat.rgba[offset]);
        }
    }
    if (deltas.empty()) {
        return Failure("no pixel is inside the mask and the region");
    }
    std::vector<double> sorted = deltas;
    const size_t p95Index = static_cast<size_t>(std::ceil(0.95 * static_cast<double>(sorted.size()))) - 1u;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(p95Index), sorted.end());
    const double p95 = sorted[p95Index];
    const double maximum = *std::max_element(deltas.begin(), deltas.end());
    const auto round4 = [](double value) { return std::round(value * 10000.0) / 10000.0; };

    nlohmann::json result{
        {"ok", true},
        {"a", Utf8(aPath)},
        {"b", Utf8(bPath)},
        {"width", a.width},
        {"height", a.height},
        {"pixels", deltas.size()},
        {"deltaE2000",
         {{"mean", round4(sum / static_cast<double>(deltas.size()))}, {"p95", round4(p95)}, {"max", round4(maximum)}}},
        {"changed",
         {{"threshold", options.threshold},
          {"pixels", changed},
          {"ratio", round4(static_cast<double>(changed) / static_cast<double>(deltas.size()))},
          {"bounds",
           changed == 0u ? nlohmann::json(nullptr) : nlohmann::json::array({minX, minY, maxX + 1u - minX, maxY + 1u - minY})}}},
        {"maxChannelDifference", maxChannel}};
    if (WritePng(factory, heatmapPath, heat)) {
        result["heatmap"] = Utf8(heatmapPath);
        outHeatmaps.push_back(heatmapPath);
    } else {
        result["heatmap"] = nullptr;
    }
    return result;
}

std::filesystem::path DefaultHeatmap(const std::filesystem::path& b) {
    return b.parent_path() / (b.stem().wstring() + L".diff.png");
}

std::filesystem::path FromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

} // namespace

bool ParseImageCompareOptions(const std::string& a, const std::string& b, const std::string& mask,
                              const std::string& out, const std::string& threshold, const std::string& rect,
                              ImageCompareOptions& outOptions, std::string& outError) {
    outError.clear();
    if (a.empty() || b.empty()) {
        outError = "needs two images or two folders";
        return false;
    }
    outOptions = {};
    outOptions.a = FromUtf8(a);
    outOptions.b = FromUtf8(b);
    outOptions.mask = FromUtf8(mask);
    outOptions.out = FromUtf8(out);
    if (!threshold.empty()) {
        char* end = nullptr;
        outOptions.threshold = std::strtof(threshold.c_str(), &end);
        if (end == threshold.c_str() || *end != '\0' || !(outOptions.threshold >= 0.0f)) {
            outError = "--threshold must be a non-negative number";
            return false;
        }
    }
    if (!rect.empty()) {
        std::array<uint32_t, 4> values{};
        size_t start = 0u;
        for (size_t index = 0u; index < values.size(); ++index) {
            const size_t comma = rect.find(',', start);
            const std::string item = rect.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            char* end = nullptr;
            const unsigned long value = std::strtoul(item.c_str(), &end, 10);
            if (item.empty() || *end != '\0' || (index + 1u < values.size()) == (comma == std::string::npos)) {
                outError = "--rect must be x,y,width,height";
                return false;
            }
            values[index] = static_cast<uint32_t>(value);
            start = comma + 1u;
        }
        outOptions.rect = values;
    }
    return true;
}

nlohmann::json CompareImages(const ImageCompareOptions& options, std::vector<std::filesystem::path>& outHeatmaps) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    nlohmann::json result;
    {
        ComPtr<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
            result = Failure("WIC is unavailable");
        } else {
            Image mask;
            const bool hasMask = !options.mask.empty();
            std::error_code error;
            if (hasMask && !ReadPng(*factory.Get(), options.mask, mask)) {
                result = Failure("cannot read mask " + Utf8(options.mask));
            } else if (std::filesystem::is_directory(options.a, error) &&
                       std::filesystem::is_directory(options.b, error)) {
                // 同じ名前の PNG を組にする。片方にしか無い名前は missing に挙げる。
                std::map<std::string, std::filesystem::path> aFiles;
                std::map<std::string, std::filesystem::path> bFiles;
                for (const auto& [directory, files] : {std::pair{options.a, &aFiles}, std::pair{options.b, &bFiles}}) {
                    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
                        if (entry.is_regular_file() && entry.path().extension() == ".png" &&
                            entry.path().filename().wstring().find(L".diff.png") == std::wstring::npos) {
                            (*files)[Utf8(entry.path().filename())] = entry.path();
                        }
                    }
                }
                nlohmann::json pairs = nlohmann::json::array();
                nlohmann::json missing = nlohmann::json::array();
                double worst = -1.0;
                std::string worstName;
                bool ok = true;
                for (const auto& [name, aPath] : aFiles) {
                    const auto found = bFiles.find(name);
                    if (found == bFiles.end()) {
                        missing.push_back(name);
                        continue;
                    }
                    const std::filesystem::path heatmap =
                        options.out.empty() ? DefaultHeatmap(found->second)
                                            : options.out / (found->second.stem().wstring() + L".diff.png");
                    nlohmann::json pair = ComparePair(*factory.Get(), aPath, found->second, hasMask ? &mask : nullptr,
                                                      options, heatmap, outHeatmaps);
                    pair["name"] = name;
                    ok = ok && pair.value("ok", false);
                    if (pair.value("ok", false) && pair["deltaE2000"]["mean"].get<double>() > worst) {
                        worst = pair["deltaE2000"]["mean"].get<double>();
                        worstName = name;
                    }
                    pairs.push_back(std::move(pair));
                }
                for (const auto& [name, path] : bFiles) {
                    if (!aFiles.contains(name)) {
                        missing.push_back(name);
                    }
                }
                result = {{"ok", ok && !pairs.empty()},
                          {"pairs", std::move(pairs)},
                          {"missing", std::move(missing)},
                          {"worst", worstName.empty() ? nlohmann::json(nullptr) : nlohmann::json(worstName)}};
            } else {
                const std::filesystem::path heatmap = options.out.empty() ? DefaultHeatmap(options.b) : options.out;
                result = ComparePair(*factory.Get(), options.a, options.b, hasMask ? &mask : nullptr, options, heatmap,
                                     outHeatmaps);
            }
        }
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    return result;
}

} // namespace HIKARI::AGENT_CLI
