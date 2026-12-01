#pragma once

#include <cstdint>
#include <vector>

#include "Render3D/Ui/HIKARI_GameUiRenderData.h"
#include "RenderCore/Text/HIKARI_SdfTextLayout.h"

namespace HIKARI::GAME_UI {

// 字の距離場の上の縁の位置（0.5 が字そのものの縁）。CPU が px と SDK の単位から求め、描画の定数で渡す。
// 光（TextSdfGlow）は fill と outer だけを使う。
struct GameUiTextFieldEdges {
    float fill = 0.5f;    // 字（太らせ込み）
    float outline = 0.5f; // 縁取りの外側
    float outer = 0.5f;   // 二重目の縁取り（光）の外側
    GameProjectUiColor outerColor{0.0f, 0.0f, 0.0f, 0.0f};
};

struct GameUiTextGlyphDraw {
    int textureHandle = -1;
    GameProjectUiSpriteRequest request{};
    Affine2D transform{};
    GameUiClipRect clip{};
    GameUiTextFieldEdges edges{};
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 1.0f;
    float v1 = 1.0f;
    uint64_t submissionSequence = 0u;
    uint32_t glyphSequence = 0u;
};

TEXT_RENDERING::SdfTextLayoutRequest MakeGameUiTextLayoutRequest(const GameUiTextDraw& source);

bool BuildGameUiTextGlyphDraws(const std::vector<GameUiTextDraw>& texts, std::vector<GameUiTextGlyphDraw>& outDraws,
                               TEXT_RENDERING::SdfTextLayoutLease* outAtlasLease = nullptr,
                               uint32_t* failedRequests = nullptr) noexcept;
void ShutdownGameUiTextLayout() noexcept;

} // namespace HIKARI::GAME_UI
