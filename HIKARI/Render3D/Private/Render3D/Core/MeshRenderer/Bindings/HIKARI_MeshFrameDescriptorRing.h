#pragma once

#include <cstdint>
#include <vector>

#include <d3d12.h>

#include "Gfx/HIKARI_GfxContext.h"
#include "Gfx/HIKARI_GpuBufferRange.h"

namespace HIKARI::MESHRENDERER {

// 網格の通路が一フレームで作る記述子（根から外した buffer の SRV と CBV）を置く、着色器から見える堆の一区画。
// フレームの枠ごとに一つ持ち、その枠を使い直す時（GPU が前の使用を終えた後）に空にする。後ろへ足すだけなので、
// 同じフレームの先の命令が読む記述子を書き換えない。同じ範囲を同じフレームで何度束縛しても一つだけ作る。
class MeshFrameDescriptorRing final {
public:
    void Initialize(uint32_t begin, uint32_t capacity);
    void Reset();

    // range の SRV（stride 0 は ByteAddressBuffer）の堆の番号。作れなければ UINT32_MAX。
    uint32_t Srv(const GFX::Context& graphics, const GFX::GpuBufferRange& range);
    // address から bytes（256 の倍数に切り上げる）の CBV の堆の番号。作れなければ UINT32_MAX。
    uint32_t Cbv(const GFX::Context& graphics, D3D12_GPU_VIRTUAL_ADDRESS address, uint32_t bytes);

private:
    struct Entry {
        ID3D12Resource* resource = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS address = 0u;
        uint32_t bytes = 0u;
        uint32_t stride = 0u;
        uint32_t index = 0u;
    };
    bool Reserve(const GFX::Context& graphics, uint32_t& outIndex, D3D12_CPU_DESCRIPTOR_HANDLE& outCpu);

    uint32_t begin_ = 0u;
    uint32_t capacity_ = 0u;
    uint32_t used_ = 0u;
    bool overflowReported_ = false;
    std::vector<Entry> entries_{};
};

} // namespace HIKARI::MESHRENDERER
