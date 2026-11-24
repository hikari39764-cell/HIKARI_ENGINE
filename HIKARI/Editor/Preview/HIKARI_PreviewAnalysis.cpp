#include "Editor/Preview/HIKARI_PreviewAnalysis.h"

#include <algorithm>
#include <cmath>

namespace HIKARI::EDITOR {
namespace {
constexpr float kInverse255 = 1.0f / 255.0f;
// 背景の白と黒の差がこれより小さいと、不透明度を測る物差しにならない。
constexpr float kMinimumBackdropContrast = 0.1f;

// 表示値（0〜255 の符号化のまま）の輝度を 0〜1 で。
float PixelLuminance(const uint8_t* pixel, PreviewAnalysisPixelOrder order) {
    const float first = static_cast<float>(pixel[0]);
    const float second = static_cast<float>(pixel[1]);
    const float third = static_cast<float>(pixel[2]);
    const float red = order == PreviewAnalysisPixelOrder::Bgra ? third : first;
    const float blue = order == PreviewAnalysisPixelOrder::Bgra ? first : third;
    return (0.2126f * red + 0.7152f * second + 0.0722f * blue) * kInverse255;
}

uint8_t ToByte(float value) { return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f)); }

size_t RowPitch(const PreviewAnalysisImage& image) {
    return image.rowPitchBytes != 0u ? image.rowPitchBytes : static_cast<size_t>(image.width) * 4u;
}

bool UsableImage(const PreviewAnalysisImage& image) {
    return image.pixels != nullptr && image.width != 0u && image.height != 0u &&
           RowPitch(image) >= static_cast<size_t>(image.width) * 4u;
}
} // namespace

bool MeasureBackdropContrast(const PreviewAnalysisImage& emptyBlack, const PreviewAnalysisImage& emptyWhite,
                             float& contrast, std::string& error) {
    contrast = 0.0f;
    if (!UsableImage(emptyBlack) || !UsableImage(emptyWhite)) {
        error = "The empty black and white backdrop images must both have pixels.";
        return false;
    }
    if (emptyBlack.width != emptyWhite.width || emptyBlack.height != emptyWhite.height) {
        error = "The empty black and white backdrop images differ in size.";
        return false;
    }
    double sum = 0.0;
    const size_t blackPitch = RowPitch(emptyBlack);
    const size_t whitePitch = RowPitch(emptyWhite);
    for (uint32_t y = 0u; y < emptyBlack.height; ++y) {
        const uint8_t* blackRow = emptyBlack.pixels + static_cast<size_t>(y) * blackPitch;
        const uint8_t* whiteRow = emptyWhite.pixels + static_cast<size_t>(y) * whitePitch;
        for (uint32_t x = 0u; x < emptyBlack.width; ++x)
            sum += static_cast<double>(PixelLuminance(whiteRow + static_cast<size_t>(x) * 4u, emptyWhite.order) -
                                       PixelLuminance(blackRow + static_cast<size_t>(x) * 4u, emptyBlack.order));
    }
    const float measured =
        static_cast<float>(sum / (static_cast<double>(emptyBlack.width) * static_cast<double>(emptyBlack.height)));
    if (!(measured >= kMinimumBackdropContrast)) {
        error = "The white and black backdrops look almost the same on screen; the opacity cannot be measured.";
        return false;
    }
    contrast = measured;
    return true;
}

bool AnalyzePreviewBackdrops(const PreviewAnalysisImage& black, const PreviewAnalysisImage& white,
                             const PreviewAnalysisOptions& options, PreviewAnalysisResult& result, std::string& error) {
    result = {};
    if (!UsableImage(black) || !UsableImage(white)) {
        error = "The black and white backdrop images must both have pixels.";
        return false;
    }
    if (black.width != white.width || black.height != white.height) {
        error = "The black and white backdrop images differ in size.";
        return false;
    }
    if (!(options.backdropContrast > 0.0f) || !std::isfinite(options.backdropContrast)) {
        error = "backdropContrast must be a positive number.";
        return false;
    }
    const uint32_t width = black.width;
    const uint32_t height = black.height;
    const size_t pixelCount = static_cast<size_t>(width) * height;
    if (options.produceAlphaImage)
        result.alphaImage.assign(pixelCount, 0u);
    if (options.produceLuminanceImage)
        result.luminanceImage.assign(pixelCount, 0u);

    const float inverseContrast = 1.0f / options.backdropContrast;
    const size_t blackPitch = RowPitch(black);
    const size_t whitePitch = RowPitch(white);
    uint64_t covered = 0u;
    uint64_t bright = 0u;
    double luminanceSum = 0.0;
    float peak = 0.0f;
    uint32_t minX = width, minY = height, maxX = 0u, maxY = 0u;
    for (uint32_t y = 0u; y < height; ++y) {
        const uint8_t* blackRow = black.pixels + static_cast<size_t>(y) * blackPitch;
        const uint8_t* whiteRow = white.pixels + static_cast<size_t>(y) * whitePitch;
        for (uint32_t x = 0u; x < width; ++x) {
            const float blackLuminance = PixelLuminance(blackRow + static_cast<size_t>(x) * 4u, black.order);
            const float whiteLuminance = PixelLuminance(whiteRow + static_cast<size_t>(x) * 4u, white.order);
            const float alpha = std::clamp(1.0f - (whiteLuminance - blackLuminance) * inverseContrast, 0.0f, 1.0f);
            peak = (std::max)(peak, blackLuminance);
            if (blackLuminance > options.brightThreshold)
                ++bright;
            if (alpha > options.coverageThreshold) {
                ++covered;
                luminanceSum += static_cast<double>(blackLuminance);
                minX = (std::min)(minX, x);
                minY = (std::min)(minY, y);
                maxX = (std::max)(maxX, x);
                maxY = (std::max)(maxY, y);
            }
            const size_t index = static_cast<size_t>(y) * width + x;
            if (options.produceAlphaImage)
                result.alphaImage[index] = ToByte(alpha);
            if (options.produceLuminanceImage)
                result.luminanceImage[index] = ToByte(blackLuminance);
        }
    }

    PreviewAnalysisMetrics& metrics = result.metrics;
    metrics.imageWidth = width;
    metrics.imageHeight = height;
    const double total = static_cast<double>(pixelCount);
    metrics.coverage = static_cast<float>(static_cast<double>(covered) / total);
    metrics.brightArea = static_cast<float>(static_cast<double>(bright) / total);
    metrics.peakLuminance = peak;
    metrics.meanLuminanceCovered =
        covered != 0u ? static_cast<float>(luminanceSum / static_cast<double>(covered)) : 0.0f;
    if (covered != 0u)
        metrics.boundsPx = PreviewAnalysisBounds{minX, minY, maxX - minX + 1u, maxY - minY + 1u};
    return true;
}

nlohmann::json PreviewAnalysisMetricsToJson(const PreviewAnalysisMetrics& metrics) {
    // 割合は 0.0001 刻みに丸める（読む側の桁数を揃える）。
    const auto rounded = [](float value) { return std::round(static_cast<double>(value) * 10000.0) / 10000.0; };
    nlohmann::json json{{"coverage", rounded(metrics.coverage)},
                        {"brightArea", rounded(metrics.brightArea)},
                        {"peakLuminance", rounded(metrics.peakLuminance)},
                        {"meanLuminanceCovered", rounded(metrics.meanLuminanceCovered)},
                        {"imageSize", {{"width", metrics.imageWidth}, {"height", metrics.imageHeight}}}};
    if (metrics.boundsPx)
        json["boundsPx"] = {{"x", metrics.boundsPx->x},
                            {"y", metrics.boundsPx->y},
                            {"width", metrics.boundsPx->width},
                            {"height", metrics.boundsPx->height}};
    else
        json["boundsPx"] = nullptr;
    return json;
}

} // namespace HIKARI::EDITOR
