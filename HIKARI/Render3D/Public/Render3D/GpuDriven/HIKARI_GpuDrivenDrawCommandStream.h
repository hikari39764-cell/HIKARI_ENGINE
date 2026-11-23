#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <d3d12.h>

#include "Render3D/GpuDriven/HIKARI_GpuCommandBuildResult.h"
#include "Render3D/GpuDriven/HIKARI_GpuDrivenPass.h"

namespace HIKARI::RENDER3D::GPUDRIVEN {

// 通路ごとの mesh shader の派発範囲（GPU が書いた可視 meshlet の派発引数）。
struct GpuDrivenDrawCommandRange {
    GpuDrivenPassKind pass = GpuDrivenPassKind::ForwardOpaque;
    GpuDrivenPassKind sourcePass = GpuDrivenPassKind::ForwardOpaque;
    const GpuDrivenCommandPassLayout* gpuCommandLayout = nullptr;
    ID3D12Resource* argumentBuffer = nullptr;
    ID3D12CommandSignature* commandSignature = nullptr;
    uint32_t gpuSceneBaseIndex = 0;
    size_t commandCount = 0;
    size_t visibleCommandCount = 0;
    size_t visibleCommandOverflowCount = 0;
    size_t commandBucketCapacity = 0;
    size_t instanceCount = 0;
    bool consumable = false;
    bool gpuCounterBacked = false;
    bool visibleCommandCountKnown = false;

    void Reset();
    bool IsActive() const;
    bool HasGpuCommandLayout() const;
};

struct GpuDrivenDrawCommandStream {
    std::array<GpuDrivenDrawCommandRange, kGpuDrivenPassCount> passes{};

    void Reset();
    GpuDrivenDrawCommandRange& SetRange(const GpuDrivenDrawCommandRange& range);
    const GpuDrivenDrawCommandRange* FindRange(GpuDrivenPassKind pass) const;
    size_t CountCommands() const;
};

} // namespace HIKARI::RENDER3D::GPUDRIVEN
