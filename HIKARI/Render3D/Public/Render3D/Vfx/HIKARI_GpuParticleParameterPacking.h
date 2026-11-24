#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "Render3D/Vfx/HIKARI_ParticleRenderInput.h"

namespace HIKARI::RENDER3D::PARTICLES::INTERNAL {

#define HIKARI_PARTICLE_LAYOUT(name, value) inline constexpr uint32_t name = value;
#include "Include/Vfx/HIKARI_ParticleEmitterLayout.hlsli"
#undef HIKARI_PARTICLE_LAYOUT
inline constexpr uint32_t kGpuParticleEmitterValueCount = HIKARI_PARTICLE_EMITTER_VALUE_COUNT;
static_assert(HIKARI_PARTICLE_CURVE_KEYS == kMaxParticleCurveKeys);
static_assert(HIKARI_PARTICLE_COLOR_STOPS == kMaxParticleColorStops);
inline constexpr uint32_t kGpuParticleEmitterUploadPageCount =
    kMaximumParticleEmitterSubmissionsPerFrame / kDefaultParticleEmitterUploadPageCapacity;

static_assert(kMaximumParticleEmitterSubmissionsPerFrame % kDefaultParticleEmitterUploadPageCapacity == 0u);

struct GpuParticleEmitterUploadAddress {
    uint32_t pageIndex = 0u;
    uint32_t elementIndex = 0u;
    bool valid = false;
};

inline GpuParticleEmitterUploadAddress ResolveGpuParticleEmitterUploadAddress(
    uint32_t linearIndex, uint32_t pageCapacity, uint32_t pageCount = kGpuParticleEmitterUploadPageCount) noexcept {
    if (pageCapacity == 0u || pageCount == 0u || linearIndex / pageCapacity >= pageCount) {
        return {};
    }
    return {linearIndex / pageCapacity, linearIndex % pageCapacity, true};
}

struct alignas(16) GpuParticleFloat4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

// 形状（ジオメトリ）段だけが読む per-draw パラメータ。ルート定数の
// コスト上限が厳しいため、伸びる余地のあるバッファ側に置く。
struct alignas(16) GpuParticleSpatialEffect {
    GpuParticleFloat4 metadata{}, parameters{}, parameters2{}, maskParameters{}, origin{}, rotation{}, scale{};
};
struct alignas(16) GpuParticleShapeState {
    GpuParticleFloat4 renderShapeParamsA{};
    GpuParticleFloat4 renderUvParams{};
    GpuParticleFloat4 renderAnchor{};
    uint32_t renderUvMode = 0u;
    uint32_t shapeParam0 = 0u;
    uint32_t shapeParam1 = 0u;
    uint32_t shapeParam2 = 0u;
    // 長さ軸を持つ形状の変形。bend は無次元、twist はラジアン。
    float bendAmount = 0.0f;
    float twistRadians = 0.0f;
    // 3=トーラ主半径, 4=トーラ副半径, 5=カプセル半径。
    float shapeParam3 = 0.4f;
    float shapeParam4 = 0.12f;
    float shapeParam5 = 0.35f;
    // 軸固定ビルボードが固定するローカル軸（0=X, 1=Y, 2=Z）。
    float billboardAxis = 0.0f;
    uint32_t spatialCount = 0;
    uint32_t spatialReserved = 0;
    std::array<GpuParticleSpatialEffect, kMaximumParticleSpatialEffects> spatialEffects{};
    // 網格出力（Model 形状）の模型の簇（HLSL の GpuParticleShapeState の末尾と同じ並び）。記述子は堆の絶対番号
    // （無ければ UINT32_MAX）、簇は最も細かい LOD の区間：i 番目は modelSpanFirst[i] から、通し番号で modelSpanEnd[i]
    // まで。半径は模型原点からの包囲半径（模型の単位）。
    uint32_t modelDescriptorIndex = UINT32_MAX;
    uint32_t modelClusterCount = 0u;
    uint32_t modelSpanCount = 0u;
    float modelRadius = 0.0f;
    std::array<uint32_t, kMaximumParticleModelClusterSpans> modelSpanFirst{};
    std::array<uint32_t, kMaximumParticleModelClusterSpans> modelSpanEnd{};
};

struct alignas(16) GpuParticleEmitterParameters {
    std::array<GpuParticleFloat4, kGpuParticleEmitterValueCount> values{};
};

inline GpuParticleFloat4 MakeGpuParticleFloat4(float x, float y, float z, float w) noexcept { return {x, y, z, w}; }

GpuParticleEmitterParameters BuildGpuParticleEmitterParameters(const ParticleEmitterSubmission& submission);
// このフレームの事件の区（producer はこの層が書く区、consumer はこの層を生成する事件の区、無ければ UINT32_MAX）と、
// 事件で生成する層の GPU の游標の番号を書き込む。
void SetGpuParticleEventRegions(GpuParticleEmitterParameters& parameters, uint32_t producerRegion,
                                uint32_t consumerRegion, uint32_t cursor) noexcept;

static_assert(sizeof(GpuParticleSpatialEffect) == 112u);
static_assert(sizeof(GpuParticleShapeState) == 96u + 112u * kMaximumParticleSpatialEffects + 48u);
static_assert(offsetof(GpuParticleShapeState, modelDescriptorIndex) == 96u + 112u * kMaximumParticleSpatialEffects);
static_assert(kMaximumParticleModelClusterSpans == 4u); // HLSL 側は uint4
static_assert(sizeof(GpuParticleFloat4) == 16u);
static_assert(sizeof(GpuParticleEmitterParameters) == kGpuParticleEmitterValueCount * sizeof(GpuParticleFloat4));

} // namespace HIKARI::RENDER3D::PARTICLES::INTERNAL
