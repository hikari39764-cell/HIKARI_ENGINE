#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <json.hpp>

namespace HIKARI::EDITOR {

// 特効プレビューの数値化。同じ時刻・同じ機位・同じ乱数の種で、背景だけ黒と白にした 2 枚の画像から、
// 効果が画面をどれだけ占めるか・どれだけ明るいかを CPU で数える。画像の読み書きも GPU も使わない純関数で、
// authoring.preview（後台撮影）とエディタのプレビュー窓が同じものを使う。
//
// 画素は撮影した PNG の表示値（sRGB 符号化のまま）。輝度は表示値の 0.2126 R + 0.7152 G + 0.0722 B（0〜1）。
// 不透明度 α は 1 − (白背景の輝度 − 黒背景の輝度) / backdropContrast を 0〜1 に切ったもの。
// 加算合成の発光は白背景でトーンマップに頭打ちされるので、α はおよそ発光の輝度になる（光る面も「覆っている」）。
enum class PreviewAnalysisPixelOrder : uint8_t { Rgba, Bgra };

struct PreviewAnalysisImage {
    uint32_t width = 0;
    uint32_t height = 0;
    const uint8_t* pixels = nullptr; // 1 画素 4 バイト
    size_t rowPitchBytes = 0;        // 0 は width * 4
    PreviewAnalysisPixelOrder order = PreviewAnalysisPixelOrder::Bgra;
};

struct PreviewAnalysisOptions {
    // α がこれを超えた画素を「効果が覆っている」とする。
    float coverageThreshold = 0.02f;
    // 黒背景画像の輝度がこれを超えた画素を「明るい面」とする（LDR での泛光領域の近似。HDR の値ではない）。
    float brightThreshold = 0.9f;
    // 何も描かれていない画素で、白背景と黒背景の輝度が表示値でどれだけ離れるか（MeasureBackdropContrast で測った値。
    // 既定の 1.0 は背景がそのまま表示される理想の場合）。
    float backdropContrast = 1.0f;
    bool produceAlphaImage = false;
    bool produceLuminanceImage = false;
};

struct PreviewAnalysisBounds {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct PreviewAnalysisMetrics {
    uint32_t imageWidth = 0;
    uint32_t imageHeight = 0;
    // α > coverageThreshold の画素が全体に占める割合（0〜1）。
    float coverage = 0.0f;
    // 黒背景画像の輝度 > brightThreshold の画素が全体に占める割合（0〜1）。
    float brightArea = 0.0f;
    // 黒背景画像の最大輝度（0〜1）。
    float peakLuminance = 0.0f;
    // 黒背景画像の輝度を、覆っている画素の中だけで平均したもの。覆う画素が無ければ 0。
    float meanLuminanceCovered = 0.0f;
    // 覆っている画素の外接矩形。覆う画素が無ければ空。
    std::optional<PreviewAnalysisBounds> boundsPx;
};

struct PreviewAnalysisResult {
    PreviewAnalysisMetrics metrics;
    // 画素ごとの 8 ビット灰度（width * height）。要求したときだけ入る。α は 0〜255、輝度は黒背景の輝度。
    std::vector<uint8_t> alphaImage;
    std::vector<uint8_t> luminanceImage;
};

// 何も描かれていない画面を黒背景と白背景で撮った 2 枚から、背景の黒と白が表示値の輝度でどれだけ離れるかを測る
// （PreviewAnalysisOptions::backdropContrast に渡す値）。背景の「白」は 1.0 を指定しても、トーンマップを通って
// 表示値ではそのまま 1.0 にならない（例：約 0.79）ので、数える前に実際に測る。0.1 未満・大きさ違い・画素無しは false と理由。
bool MeasureBackdropContrast(const PreviewAnalysisImage& emptyBlack, const PreviewAnalysisImage& emptyWhite,
                             float& contrast, std::string& error);

// 黒背景と白背景の画像を比べる。大きさが違う・空・画素が無いなら false と理由。
bool AnalyzePreviewBackdrops(const PreviewAnalysisImage& black, const PreviewAnalysisImage& white,
                             const PreviewAnalysisOptions& options, PreviewAnalysisResult& result, std::string& error);

// authoring.preview の metrics の形。割合は 0〜1、boundsPx は無ければ null。
nlohmann::json PreviewAnalysisMetricsToJson(const PreviewAnalysisMetrics& metrics);

} // namespace HIKARI::EDITOR
