#pragma once

#include <cstdint>

namespace HIKARI::MESHRENDERER {

// 網格の通路の資源の索引表（b13）。各欄は着色器から見える CBV/SRV/UAV 記述子の堆の番号で、着色器は
// ResourceDescriptorHeap[] で引く。並びは HLSL の HikariMeshPassResources
// （HIKARI/Shaders/Include/Render3D/HIKARI_MeshPassResources.hlsli）と同じ。変えたら両方を直す。
struct MeshPassResourceTable {
    uint32_t shadowMap = 0u;
    uint32_t skyCube = 0u;
    uint32_t sceneDepth = 0u;
    uint32_t sceneColor = 0u;
    uint32_t iblIrradiance = 0u;
    uint32_t iblPrefiltered = 0u;
    uint32_t iblBrdfLut = 0u;
    uint32_t reflectionProbe0 = 0u;
    uint32_t reflectionProbe1 = 0u;
    uint32_t ssao = 0u;
    // 光探針の SH 係数の Texture3D 9 枚の先頭（連続）。
    uint32_t lightProbeSh0 = 0u;
    uint32_t lightProbeSh1 = 0u;
    uint32_t objectData = 0u;
    uint32_t materialData = 0u;
    uint32_t screenSpaceDepthPyramid = 0u;
    uint32_t screenSpacePackedSurface = 0u;
    uint32_t rayTracedShadow = 0u;
    // 海の周波数の 6 連続：変位 3 段、傾き 3 段。
    uint32_t oceanSpectrum = 0u;
    uint32_t screenSpaceTraceFlags = 0u;
    uint32_t screenSpaceDepthPyramidMipCount = 0u;
    uint32_t oceanSpectrumValid = 0u;
    uint32_t oceanSpectrumResolution = 0u;
    // 以下は buffer の SRV（通路の束縛の時に一フレームだけの記述子の区画へ作る）。
    uint32_t localLights = 0u;
    uint32_t localLightClusterHeaders = 0u;
    uint32_t localLightClusterIndices = 0u;
    uint32_t materialProgramParameters = 0u;
    uint32_t materialProgramResources = 0u;
    uint32_t surfaceFeatureData = 0u;
    uint32_t surfaceFeatureFloats = 0u;
    // 変形の調色板（ByteAddressBuffer）。
    uint32_t deformationPalettes = 0u;
    // 着色の類の屏幕深度层（RGBA16F、各通道 = 層の最も近い面の 1/視深度）。screenLayersValid = 0 の時は読まない。
    uint32_t screenLayers = 0u;
    uint32_t screenLayersValid = 0u;
};

static_assert(sizeof(MeshPassResourceTable) == 32u * sizeof(uint32_t));

} // namespace HIKARI::MESHRENDERER
