#pragma once

#include <cstdint>

#include <d3d12.h>

namespace HIKARI::GFX {

// buffer の一部分。根の SRV なら address だけで足りるが、記述子（ResourceDescriptorHeap で引く SRV）を作るには
// 資源と長さと要素の大きさが要る。stride 0 は ByteAddressBuffer（生の view）。address は resource の中の先頭で、
// 先頭からの距離は stride（生なら 4）の倍数。
struct GpuBufferRange {
    ID3D12Resource* resource = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS address = 0u;
    uint32_t bytes = 0u;
    uint32_t stride = 0u;

    bool IsValid() const noexcept { return resource != nullptr && address != 0u && bytes != 0u; }
};

// buffer 全体の範囲。
inline GpuBufferRange WholeBufferRange(ID3D12Resource* resource, uint32_t stride) {
    if (resource == nullptr) {
        return {};
    }
    return {resource, resource->GetGPUVirtualAddress(), static_cast<uint32_t>(resource->GetDesc().Width), stride};
}

} // namespace HIKARI::GFX
