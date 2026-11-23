#pragma once

#include <cstdint>

#include "Render3D/Vfx/HIKARI_GpuParticleParameterPacking.h"

namespace HIKARI::RENDER3D::PARTICLES::INTERNAL {

struct alignas(16) GpuParticle {
    GpuParticleFloat4 positionAge{};
    GpuParticleFloat4 velocityLifetime{};
    GpuParticleFloat4 physicsPositionSeed{};
    GpuParticleFloat4 scaleRotation{};
    GpuParticleFloat4 orientation{};
    GpuParticleFloat4 color{};
    GpuParticleFloat4 birthRotation{};
    GpuParticleFloat4 birthScale{};
};

struct GpuParticleSimulationConstants {
    uint32_t particleOffset = 0u;
    uint32_t particleCapacity = 0u;
    uint32_t emitterIndex = 0u;
    uint32_t spawnCursor = 0u;
    uint32_t spawnCount = 0u;
    uint32_t randomSeed = 0u;
    float deltaSeconds = 0.0f;
    uint32_t flags = 0u;
};

// GpuParticleSimulationConstants::flags：bit 0 は直接の形、bit 8..10 は粒子が乗る流体の域の数（Render3D_ParticleSimulation.hlsl）。
inline constexpr uint32_t kGpuParticleFluidFlowShift = 8u;

inline constexpr uint32_t kGpuParticleFlipbookDimensionMask = 0xffu;
inline constexpr uint32_t kGpuParticleFlipbookRowShift = 8u;
inline constexpr uint32_t kGpuParticleFlipbookFrameMask = 0xffffu;
inline constexpr uint32_t kGpuParticleFlipbookFlagsShift = 16u;

constexpr uint32_t PackGpuParticleFlipbookGrid(uint32_t columns, uint32_t rows) noexcept {
    return (columns & kGpuParticleFlipbookDimensionMask) |
           ((rows & kGpuParticleFlipbookDimensionMask) << kGpuParticleFlipbookRowShift);
}

constexpr uint32_t PackGpuParticleFlipbookPlayback(uint32_t frameCount, uint32_t flags) noexcept {
    return (frameCount & kGpuParticleFlipbookFrameMask) | (flags << kGpuParticleFlipbookFlagsShift);
}

struct GpuParticleDrawConstants {
    uint32_t aliveIndexBase = 0u;
    uint32_t billboardMode = static_cast<uint32_t>(ParticleBillboardMode::RotatedBillboard);
    uint32_t renderShapeMode = 0u;
    uint32_t segmentCount = 1u;
    GpuParticleFloat4 renderShapeParamsB{};
    uint32_t depthMode = static_cast<uint32_t>(ParticleDepthMode::WorldOccluded);
    uint32_t materialFlags = 0u;
    uint32_t sceneDepthAvailable = 0u;
    uint32_t reserved = 0u;
    // x=soft intersection distance, y=NDC contact bias,
    // z/w=形状パラメータ 0/1 での幅倍率。
    GpuParticleFloat4 depthParams{};
};

// 発射器ごとの網格シェーダーの派発引数（uint3 と詰め物）。
inline constexpr uint32_t kGpuParticleDrawArgumentStride = 16u;

struct GpuParticleCompactConstants {
    uint32_t particleOffset = 0u;
    uint32_t particleCapacity = 0u;
    uint32_t drawIndex = 0u;
    uint32_t aliveIndexBase = 0u;
};

static_assert(sizeof(GpuParticle) == 128u);
static_assert(sizeof(GpuParticleSimulationConstants) == 32u);
static_assert(sizeof(GpuParticleDrawConstants) == 64u);
static_assert(sizeof(GpuParticleCompactConstants) == 16u);

} // namespace HIKARI::RENDER3D::PARTICLES::INTERNAL
