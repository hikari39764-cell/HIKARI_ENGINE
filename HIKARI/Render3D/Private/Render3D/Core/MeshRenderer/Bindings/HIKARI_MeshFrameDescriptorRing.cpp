#include "Render3D/Core/MeshRenderer/Bindings/HIKARI_MeshFrameDescriptorRing.h"

#include <string>

#include "Core/HIKARI_Logger.h"
#include "Gfx/D3D12/HIKARI_D3D12BufferAlignment.h"
#include "Gfx/HIKARI_DescriptorHeapLayout.h"

namespace HIKARI::MESHRENDERER {

namespace {
// 同じ範囲の CBV と SRV を取り違えない印（SRV の stride は 0 か要素の大きさ）。
constexpr uint32_t kCbvStride = UINT32_MAX;
} // namespace

void MeshFrameDescriptorRing::Initialize(uint32_t begin, uint32_t capacity) {
    begin_ = begin;
    capacity_ = capacity;
    Reset();
}

void MeshFrameDescriptorRing::Reset() {
    used_ = 0u;
    entries_.clear();
}

bool MeshFrameDescriptorRing::Reserve(const GFX::Context& graphics, uint32_t& outIndex,
                                      D3D12_CPU_DESCRIPTOR_HANDLE& outCpu) {
    if (graphics.device == nullptr || graphics.srvHeap == nullptr) {
        return false;
    }
    if (used_ >= capacity_) {
        if (!overflowReported_) {
            overflowReported_ = true;
            HIKARI_LOG_ERROR("[MeshRenderer] per-frame descriptor ring is full (" + std::to_string(capacity_) +
                             "); raise GFX::DESCRIPTOR::kMeshFrameDescriptorCount.");
        }
        return false;
    }
    outIndex = begin_ + used_++;
    const UINT descriptorSize =
        graphics.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    outCpu = GFX::DESCRIPTOR::CpuAt(graphics.srvHeap, descriptorSize, outIndex);
    return true;
}

uint32_t MeshFrameDescriptorRing::Srv(const GFX::Context& graphics, const GFX::GpuBufferRange& range) {
    if (!range.IsValid()) {
        return UINT32_MAX;
    }
    for (const Entry& entry : entries_) {
        if (entry.resource == range.resource && entry.address == range.address && entry.bytes == range.bytes &&
            entry.stride == range.stride) {
            return entry.index;
        }
    }
    const uint32_t elementBytes = range.stride != 0u ? range.stride : 4u;
    const uint64_t offset = range.address - range.resource->GetGPUVirtualAddress();
    if (offset % elementBytes != 0u) {
        HIKARI_LOG_ERROR("[MeshRenderer] buffer view offset is not a multiple of its element size.");
        return UINT32_MAX;
    }
    uint32_t index = 0u;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    if (!Reserve(graphics, index, cpu)) {
        return UINT32_MAX;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
    desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    desc.Buffer.FirstElement = offset / elementBytes;
    desc.Buffer.NumElements = range.bytes / elementBytes;
    if (range.stride != 0u) {
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.Buffer.StructureByteStride = range.stride;
    } else {
        desc.Format = DXGI_FORMAT_R32_TYPELESS;
        desc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
    }
    graphics.device->CreateShaderResourceView(range.resource, &desc, cpu);
    entries_.push_back({range.resource, range.address, range.bytes, range.stride, index});
    return index;
}

uint32_t MeshFrameDescriptorRing::Cbv(const GFX::Context& graphics, D3D12_GPU_VIRTUAL_ADDRESS address, uint32_t bytes) {
    if (address == 0u || bytes == 0u) {
        return UINT32_MAX;
    }
    const uint32_t alignedBytes = GFX::AlignD3D12ConstantBufferByteSize(bytes);
    for (const Entry& entry : entries_) {
        if (entry.resource == nullptr && entry.address == address && entry.bytes == alignedBytes &&
            entry.stride == kCbvStride) {
            return entry.index;
        }
    }
    uint32_t index = 0u;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    if (!Reserve(graphics, index, cpu)) {
        return UINT32_MAX;
    }
    const D3D12_CONSTANT_BUFFER_VIEW_DESC desc{address, alignedBytes};
    graphics.device->CreateConstantBufferView(&desc, cpu);
    entries_.push_back({nullptr, address, alignedBytes, kCbvStride, index});
    return index;
}

} // namespace HIKARI::MESHRENDERER
