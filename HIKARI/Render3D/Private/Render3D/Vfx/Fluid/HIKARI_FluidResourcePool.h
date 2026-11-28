#pragma once

#include <cstdint>
#include <vector>

#include <d3d12.h>

#include "Gfx/HIKARI_GfxContext.h"
#include "Render3D/Vfx/Fluid/HIKARI_FluidResidency.h"
#include "Render3D/Vfx/Fluid/HIKARI_FluidSolver.h"

// 流体の域の GPU 資源（体積とその記述子、統計、回読）を格子の形ごとに預かり、同じ形の次の域へ渡す。技の弾のように
// 同じ特效が出ては消える時、毎回の作成と遅れての解放（体積ごとに SRV と UAV）をしない。
// 疎な域（予約資源）は預からない：分块の割り当てが資源に残るので、次の域が書くと他の域の分块を壊す。
namespace HIKARI::RENDER3D::FLUID::INTERNAL {

struct FluidDomainPoolStats {
    uint32_t idleDomains = 0u;
    uint64_t idleBytes = 0u;
    uint32_t idleDescriptors = 0u;
    uint64_t reused = 0u;
    uint64_t created = 0u;
    uint64_t evicted = 0u;
};

// 域の資源が持つ長期領域の記述子の数（体積ごとの SRV と UAV）。
uint32_t CountFluidDomainDescriptors(const FluidDomainResources& resources) noexcept;

class FluidDomainResourcePool final {
public:
    // 預かる上限：数、密な部分の記憶（denseBytes の合計）、使われないまま預かるフレーム数。超えたら古い順に退役する。
    static constexpr uint32_t kMaximumIdleDomains = 6u;
    static constexpr uint64_t kMaximumIdleBytes = 128ull * 1024ull * 1024ull;
    static constexpr uint64_t kIdleFrames = 180u;

    // layout と sparse が同じ預かり物があれば渡し（reused が真。中身は前の域のまま、呼ぶ側が needsClear で消す）、
    // 無ければ作る。作れなければ偽（out は作りかけのまま。呼ぶ側が退役する）。
    bool Acquire(ID3D12Device* device, const FluidGridLayout& layout, bool sparse, FluidDomainResources& out,
                 bool& reused);
    // 域が要らなくなった時。分块は tiles へ返す。密な域は預かり（粒子の注入の緩衝は退役：次の域が 0 から作る）、
    // 疎な域と作れていない域は退役する。resources は空になる。
    void Release(const GFX::Context& context, FluidTilePool& tiles, FluidDomainResources& resources, uint64_t frame);
    // kIdleFrames を超えて使われない預かり物を退役する。
    void Trim(const GFX::Context& context, uint64_t frame);
    // 全部退役する（終了と device の切り替え）。
    void Clear(const GFX::Context& context);
    FluidDomainPoolStats GetStats() const noexcept;

private:
    struct Entry {
        FluidDomainResources resources{};
        uint64_t releasedFrame = 0u;
    };
    void Evict(const GFX::Context& context, size_t index);
    uint64_t IdleBytes() const noexcept;

    std::vector<Entry> idle_{};
    uint64_t reused_ = 0u;
    uint64_t created_ = 0u;
    uint64_t evicted_ = 0u;
};

} // namespace HIKARI::RENDER3D::FLUID::INTERNAL
