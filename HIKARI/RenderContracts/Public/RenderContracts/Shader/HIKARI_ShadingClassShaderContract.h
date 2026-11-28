#pragma once

#include <array>
#include <cstddef>

namespace HIKARI::ASSETS::SHADER {

// 着色の類（HIKARI/ShadingClass.hlsli）の前向きの PS の変体。類の原文は引擎がこれらの宏で編む（原文では決めない）。
// 光の分割は HIKARI_SURFACE_LIGHTING（0 探針、2 光照贴图、4 頂点の環境光）、捕获は HIKARI_FORWARD_REFLECTION_CAPTURE。
inline constexpr std::array<const wchar_t*, 7u> kShadingClassBaseDefines{
    L"HIKARI_BINDLESS_MESH_PASS=1",
    L"HIKARI_MATERIAL_CLASS=3",
    L"HIKARI_SURFACE_PARTITION=1",
    L"HIKARI_FORWARD_COST_MODE_STATIC=0",
    L"HIKARI_FORWARD_ENABLE_MATERIAL_FX=1",
    L"HIKARI_FORWARD_MESHLET_SURFACE_FEATURES=1",
    L"HIKARI_FORCE_SURFACE_GPU_SCENE_PIXEL=1",
};

enum class ShadingClassPixelVariant : size_t {
    Forward,
    Lightmap,
    VertexGi,
    Capture,
    CaptureLightmap,
    CaptureVertexGi,
    Count,
};
inline constexpr size_t kShadingClassPixelVariantCount = static_cast<size_t>(ShadingClassPixelVariant::Count);

// 変体ごとに基本の宏へ足す宏（無い所は nullptr）。
struct ShadingClassPixelVariantDefines {
    const wchar_t* lighting;
    const wchar_t* capture;
};
inline constexpr std::array<ShadingClassPixelVariantDefines, kShadingClassPixelVariantCount>
    kShadingClassVariantDefines{{
        {L"HIKARI_SURFACE_LIGHTING=0", nullptr},
        {L"HIKARI_SURFACE_LIGHTING=2", nullptr},
        {L"HIKARI_SURFACE_LIGHTING=4", nullptr},
        {L"HIKARI_SURFACE_LIGHTING=0", L"HIKARI_FORWARD_REFLECTION_CAPTURE=1"},
        {L"HIKARI_SURFACE_LIGHTING=2", L"HIKARI_FORWARD_REFLECTION_CAPTURE=1"},
        {L"HIKARI_SURFACE_LIGHTING=4", L"HIKARI_FORWARD_REFLECTION_CAPTURE=1"},
    }};

} // namespace HIKARI::ASSETS::SHADER
