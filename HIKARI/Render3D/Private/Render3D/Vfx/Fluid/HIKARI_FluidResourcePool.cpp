#include "Render3D/Vfx/Fluid/HIKARI_FluidResourcePool.h"

#include <algorithm>
#include <utility>

#include "Gfx/HIKARI_GpuDeferredReleaseQueue.h"

namespace HIKARI::RENDER3D::FLUID::INTERNAL {

namespace {

bool SameShape(const FluidGridLayout& a, const FluidGridLayout& b) noexcept {
    return a.cells[0] == b.cells[0] && a.cells[1] == b.cells[1] && a.cells[2] == b.cells[2] && a.levels == b.levels &&
           a.cellColor == b.cellColor && a.combustion == b.combustion;
}

uint32_t CountVolume(const FluidVolume& volume) noexcept {
    return (volume.srv.IsValid() ? 1u : 0u) + (volume.uav.IsValid() ? 1u : 0u);
}

} // namespace

uint32_t CountFluidDomainDescriptors(const FluidDomainResources& resources) noexcept {
    uint32_t count = CountVolume(resources.light);
    for (const FluidVolume& volume : resources.velocity)
        count += CountVolume(volume);
    for (const FluidVolume& volume : resources.density)
        count += CountVolume(volume);
    for (const FluidVolume& volume : resources.fuel)
        count += CountVolume(volume);
    for (const FluidVolume& volume : resources.pressure)
        count += CountVolume(volume);
    for (const FluidVolume& volume : resources.rhs)
        count += CountVolume(volume);
    return count;
}

bool FluidDomainResourcePool::Acquire(ID3D12Device* device, const FluidGridLayout& layout, bool sparse,
                                      FluidDomainResources& out, bool& reused) {
    reused = false;
    if (!sparse) {
        // 一番最近預かった物から探す（直前に消えた同じ技の弾の資源がまだ温かい）。
        for (size_t index = idle_.size(); index-- > 0u;) {
            Entry& entry = idle_[index];
            if (!SameShape(entry.resources.layout, layout))
                continue;
            out = std::move(entry.resources);
            idle_.erase(idle_.begin() + static_cast<std::ptrdiff_t>(index));
            // 格の大きさなど形以外の値は新しい域のもの。光照体積は入力が変わったとして描き直させる。
            out.layout = layout;
            out.lightKey = {};
            out.pressureWindow = {};
            out.shapeVolume = nullptr;
            out.bytes = out.denseBytes;
            reused = true;
            ++reused_;
            return true;
        }
    }
    ++created_;
    return CreateFluidDomainResources(device, layout, out, sparse);
}

void FluidDomainResourcePool::Release(const GFX::Context& context, FluidTilePool& tiles,
                                      FluidDomainResources& resources, uint64_t frame) {
    ReleaseFluidResidency(tiles, resources);
    if (!resources.stats || resources.residency.sparse) {
        RetireFluidDomainResources(context, resources);
        return;
    }
    // 粒子の注入の緩衝は前の域が書いた値を残すので退役する（次の域は作った時に 0 で埋める）。
    if (resources.injection) {
        const uint64_t injectionBytes = uint64_t{resources.InjectionWords()} * 4u;
        resources.denseBytes -= (std::min)(resources.denseBytes, injectionBytes);
        GFX::RetireD3D12ObjectForFrame(resources.injection, context, "FluidSolver.Injection");
        resources.injection.Reset();
        resources.injectionCells[0] = resources.injectionCells[1] = resources.injectionCells[2] = 0u;
    }
    resources.shapeVolume = nullptr;
    resources.lightKey = {};
    resources.bytes = resources.denseBytes;
    try {
        idle_.reserve(idle_.size() + 1u);
    } catch (...) {
        RetireFluidDomainResources(context, resources);
        return;
    }
    idle_.push_back({std::move(resources), frame});
    resources = {};
    while (!idle_.empty() && (idle_.size() > kMaximumIdleDomains || IdleBytes() > kMaximumIdleBytes)) {
        size_t oldest = 0u;
        for (size_t index = 1u; index < idle_.size(); ++index)
            if (idle_[index].releasedFrame < idle_[oldest].releasedFrame)
                oldest = index;
        Evict(context, oldest);
    }
}

void FluidDomainResourcePool::Trim(const GFX::Context& context, uint64_t frame) {
    for (size_t index = idle_.size(); index-- > 0u;)
        if (frame - idle_[index].releasedFrame >= kIdleFrames)
            Evict(context, index);
}

void FluidDomainResourcePool::Clear(const GFX::Context& context) {
    while (!idle_.empty())
        Evict(context, idle_.size() - 1u);
}

FluidDomainPoolStats FluidDomainResourcePool::GetStats() const noexcept {
    FluidDomainPoolStats stats{};
    stats.idleDomains = static_cast<uint32_t>(idle_.size());
    stats.idleBytes = IdleBytes();
    for (const Entry& entry : idle_)
        stats.idleDescriptors += CountFluidDomainDescriptors(entry.resources);
    stats.reused = reused_;
    stats.created = created_;
    stats.evicted = evicted_;
    return stats;
}

void FluidDomainResourcePool::Evict(const GFX::Context& context, size_t index) {
    RetireFluidDomainResources(context, idle_[index].resources);
    idle_.erase(idle_.begin() + static_cast<std::ptrdiff_t>(index));
    ++evicted_;
}

uint64_t FluidDomainResourcePool::IdleBytes() const noexcept {
    uint64_t bytes = 0u;
    for (const Entry& entry : idle_)
        bytes += entry.resources.denseBytes;
    return bytes;
}

} // namespace HIKARI::RENDER3D::FLUID::INTERNAL
