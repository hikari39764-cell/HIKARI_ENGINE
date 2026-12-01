#pragma once

#include "Core/Math/HIKARI_Affine2D.h"
#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include "RenderCore/Text/HIKARI_SdfTextLayout.h"

#include "HIKARI/Project/UiTypes.h"

namespace HIKARI::GAME_UI {

struct GameUiClipRect {
    bool enabled = false;
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    bool operator==(const GameUiClipRect&) const noexcept = default;
};

// 画像のどこを描くか（貼り図の UV、0..1）。既定は全体。
struct GameUiUvRect {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 1.0f;
    float v1 = 1.0f;
    bool operator==(const GameUiUvRect&) const noexcept = default;
};

struct GameUiTextEffectStyle {
    GameProjectUiColor glowColor{};
    float glowWidth = 0.0f;
    float glowIntensity = 0.0f;
    bool operator==(const GameUiTextEffectStyle&) const noexcept = default;
};

// 字の太らせと、縁取り（request.outlineWidth）の外のもう一重（基準画面の px）。細い字体を読ませる。
struct GameUiTextStroke {
    float weightPixels = 0.0f;
    float outerPixels = 0.0f;
    GameProjectUiColor outerColor{0.0f, 0.0f, 0.0f, 1.0f};
    bool operator==(const GameUiTextStroke&) const noexcept = default;
};

// GameProjectUiTextRequest::outlineWidth の 1 単位、字の光（GameUiTextEffectStyle::glowWidth）の 1 単位が、
// 字の貼り図（kSdfTextAtlasPixelHeight px の字）の上で何 px か。SDK の約束の単位なので距離場の刻みとは別に px で持ち、
// 刻みを変えても画面の太さは変わらない。
inline constexpr float kGameUiOutlineUnitAtlasPixels = 0.31875f;
inline constexpr float kGameUiGlowUnitAtlasPixels = 0.414375f;
// 一番外の縁が距離場の端（0）に着かないための最小値。縁取り・光・太らせの合計はここまで。
inline constexpr float kGameUiTextFieldMinimumEdge = 0.02f;
inline constexpr float kGameUiMaximumOutlineUnits =
    (0.5f - kGameUiTextFieldMinimumEdge) / (kGameUiOutlineUnitAtlasPixels * TEXT_RENDERING::kSdfTextFieldPerAtlasPixel);
inline constexpr float kGameUiMaximumGlowUnits =
    (0.5f - kGameUiTextFieldMinimumEdge) / (kGameUiGlowUnitAtlasPixels * TEXT_RENDERING::kSdfTextFieldPerAtlasPixel);

// 基準画面の px を、pixelHeight の字の貼り図の px に直す（影のずれ GameProjectUiTextRequest::shadowOffsetX/Y の単位）。
inline float GameUiAtlasPixelsForPixels(float pixels, float pixelHeight) noexcept {
    return pixelHeight > 0.0f ? pixels * TEXT_RENDERING::kSdfTextAtlasPixelHeight / pixelHeight : 0.0f;
}
// 基準画面の px を、pixelHeight の字の距離場の差に直す。
inline float GameUiTextFieldForPixels(float pixels, float pixelHeight) noexcept {
    return GameUiAtlasPixelsForPixels(pixels, pixelHeight) * TEXT_RENDERING::kSdfTextFieldPerAtlasPixel;
}
// 基準画面の px を、GameProjectUiTextRequest::outlineWidth の単位に直す。
inline float GameUiOutlineUnitsForPixels(float pixels, float pixelHeight) noexcept {
    return GameUiAtlasPixelsForPixels(pixels, pixelHeight) / kGameUiOutlineUnitAtlasPixels;
}

// Render 側の実測配置のみを共有する。Component を render thread に渡さない。
struct GameUiTextLayoutFeedback {
    std::mutex mutex;
    TEXT_RENDERING::SdfTextLayoutRequest expected;
    std::vector<TEXT_RENDERING::SdfTextCaretStop> stops;
    bool ready = false;
};

struct GameUiTextEditing {
    std::shared_ptr<GameUiTextLayoutFeedback> feedback;
    size_t caret = 0, selectionStart = 0, selectionEnd = 0, compositionStart = 0, compositionEnd = 0;
    bool focused = false;
    bool operator==(const GameUiTextEditing&) const noexcept = default;
};

struct GameUiSpriteDraw {
    std::string absoluteAssetPath{};
    GameProjectUiSpriteRequest request{};
    Affine2D transform{};
    GameUiClipRect clip{};
    GameUiUvRect uv{};
    uint64_t submissionSequence = 0u;
};

struct GameUiTextDraw {
    std::string absoluteFontAssetPath{};
    uint64_t fontRevision = 0;
    std::string utf8Text{};
    GameProjectUiTextRequest request{};
    Affine2D transform{};
    GameUiClipRect clip{};
    GameUiTextEffectStyle style{};
    GameUiTextStroke stroke{};
    GameUiTextEditing editing{};
    uint64_t submissionSequence = 0u;
};

struct GameUiBackdropDraw {
    GameProjectUiBackdropRequest request{};
    uint64_t submissionSequence = 0u;
};

struct GameUiFrameSource {
    std::vector<GameUiSpriteDraw> sprites{};
    std::vector<GameUiTextDraw> texts{};
    GameUiBackdropDraw backdrop{};
    bool hasBackdrop = false;
    uint64_t frameIndex = 0u;
    uint64_t revision = 0u;

    bool HasDraws() const noexcept { return frameIndex != 0u && (!sprites.empty() || !texts.empty()); }
};

} // namespace HIKARI::GAME_UI
