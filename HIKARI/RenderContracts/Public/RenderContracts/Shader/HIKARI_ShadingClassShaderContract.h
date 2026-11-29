#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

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
    // 屏幕深度层（類が層を書くと登記した時だけ）：前向きの本体が法線まで求めて類の HikariShadeClassScreenLayers を呼び、
    // 層の通道へ 1/視深度を返す。
    ScreenLayers,
    // 重ね（類が重ねを描くと登記した時だけ）：前向き不透明の後、手前の面に隠れた類の面で類の HikariShadeClassOverlay を
    // 呼び、表示参照の色と不透明度を前乗算で返す（眉眼を前髪に透かすなど）。
    Overlay,
    // 描線の色（類が描線の色を決めると登記した時だけ）：引擎の幾何の描線（裏面の殻、材質の描線の節点が太さを決める）を
    // 描いた後、類の面の殻をもう一度描き、類の HikariShadeClassOutline の色で塗り替える。
    Outline,
    Count,
};
inline constexpr size_t kShadingClassPixelVariantCount = static_cast<size_t>(ShadingClassPixelVariant::Count);

// 変体ごとに基本の宏へ足す宏（無い所は nullptr）。
struct ShadingClassPixelVariantDefines {
    const wchar_t* lighting;
    const wchar_t* capture;
    const wchar_t* pass;
};
inline constexpr std::array<ShadingClassPixelVariantDefines, kShadingClassPixelVariantCount>
    kShadingClassVariantDefines{{
        {L"HIKARI_SURFACE_LIGHTING=0", nullptr, nullptr},
        {L"HIKARI_SURFACE_LIGHTING=2", nullptr, nullptr},
        {L"HIKARI_SURFACE_LIGHTING=4", nullptr, nullptr},
        {L"HIKARI_SURFACE_LIGHTING=0", L"HIKARI_FORWARD_REFLECTION_CAPTURE=1", nullptr},
        {L"HIKARI_SURFACE_LIGHTING=2", L"HIKARI_FORWARD_REFLECTION_CAPTURE=1", nullptr},
        {L"HIKARI_SURFACE_LIGHTING=4", L"HIKARI_FORWARD_REFLECTION_CAPTURE=1", nullptr},
        {L"HIKARI_SURFACE_LIGHTING=0", nullptr, L"HIKARI_SHADING_CLASS_SCREEN_LAYERS_PASS=1"},
        {L"HIKARI_SURFACE_LIGHTING=0", nullptr, L"HIKARI_SHADING_CLASS_OVERLAY_PASS=1"},
        {L"HIKARI_SURFACE_LIGHTING=0", nullptr, L"HIKARI_SHADING_CLASS_OUTLINE_PASS=1"},
    }};
// 屏幕深度层の目标の通道の数（層の数）。
inline constexpr uint32_t kShadingClassScreenLayerCount = 4u;

// 変体を編む時の宏の全部（基本の宏、続けてその変体の光・捕获・段の宏）。実行時の編訳と遊戯の書き出しの事前の編訳が
// 同じ並びで渡す（宏の並びも編訳結果の鍵に入る）。
inline std::vector<const wchar_t*> ShadingClassPixelVariantDefineList(ShadingClassPixelVariant variant) {
    std::vector<const wchar_t*> defines(kShadingClassBaseDefines.begin(), kShadingClassBaseDefines.end());
    const ShadingClassPixelVariantDefines& extra = kShadingClassVariantDefines[static_cast<size_t>(variant)];
    for (const wchar_t* define : {extra.lighting, extra.capture, extra.pass}) {
        if (define != nullptr)
            defines.push_back(define);
    }
    return defines;
}

// 類の登記（層・重ね・描線を持つか）から見て、その変体を使うか。引擎の側の段が揃っているかは実行時が別に見る。
inline constexpr bool ShadingClassUsesPixelVariant(ShadingClassPixelVariant variant, bool screenLayers, bool overlay,
                                                   bool outline) noexcept {
    switch (variant) {
    case ShadingClassPixelVariant::ScreenLayers: return screenLayers;
    case ShadingClassPixelVariant::Overlay: return overlay;
    case ShadingClassPixelVariant::Outline: return outline;
    default: return variant != ShadingClassPixelVariant::Count;
    }
}

} // namespace HIKARI::ASSETS::SHADER
