#pragma once

#include <cstdint>

namespace HIKARI {

inline constexpr const char* kGameProjectSpriteShaderEngineInterfaceId = "HIKARI.Project.SpriteShader";
inline constexpr uint32_t kGameProjectSpriteShaderEngineInterfaceVersion = 2u;
// SHA-256 of the canonical EngineSdk/HIKARI/Sprite.hlsli source (LF, pinned by .gitattributes).
inline constexpr const char* kGameProjectSpriteShaderEngineInterfaceHash =
    "ae5cf65de3e17dbb63ec941ba5a2e782c8e58884b1eaae636e725f8ef2669c2e";
inline constexpr const char* kGameProjectSpriteShaderRootLayoutId = "HIKARI.RenderGeometry.WorldSpriteDraw.Root";
inline constexpr uint32_t kGameProjectSpriteShaderRootLayoutVersion = 5u;
inline constexpr const char* kGameProjectSpriteShaderRootLayoutHash =
    "28b3180ebac7fb772905401be74bd0fed4dc99633fe26ce1b89d8f2e18801f8b";
inline constexpr const char* kGameProjectSpriteColorPixelEntryId = "SpriteColorPS";
inline constexpr const char* kGameProjectSpriteDepthOfFieldPixelEntryId = "SpriteDepthOfFieldPS";
inline constexpr uint32_t kGameProjectSpriteShaderParameterSlotCount = 16u;

} // namespace HIKARI
