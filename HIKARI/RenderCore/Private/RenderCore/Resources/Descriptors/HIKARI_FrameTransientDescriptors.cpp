#include "RenderCore/Resources/Descriptors/HIKARI_FrameTransientDescriptors.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_RateLimitedReport.h"
#include "Gfx/HIKARI_DescriptorHeapLayout.h"

namespace HIKARI::RENDER3D {

namespace {

constexpr uint32_t kCapacity = GFX::DESCRIPTOR::kFrameTransientDescriptorCountPerFrame;

struct Slot {
    // この枠を最後に使ったフレームの退役 fence の序号（そのフレームの終わりに signal される値）。
    uint64_t serial = 0u;
    uint32_t used = 0u;
};

struct BufferEntry {
    ID3D12Resource* resource = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS address = 0u;
    uint32_t bytes = 0u;
    uint32_t stride = 0u;
    uint32_t index = 0u;
};

struct State {
    std::mutex mutex{};
    ID3D12Device* device = nullptr;
    ID3D12DescriptorHeap* heap = nullptr;
    UINT descriptorSize = 0u;
    std::array<Slot, GFX::kFrameResourceCount> slots{};
    uint64_t currentSerial = 0u;
    uint32_t currentSlot = 0u;
    bool currentBlocked = false;
    std::vector<BufferEntry> buffers{};
    FrameTransientDescriptorStats stats{};
    CORE::RateLimitedReport fullReport{};
    CORE::RateLimitedReport blockedReport{};
};

State& Transient() {
    static State state{};
    return state;
}

bool IsCritical(FrameTransientDescriptorUser user) noexcept {
    return user == FrameTransientDescriptorUser::ToneMapping || user == FrameTransientDescriptorUser::PostChain;
}

void LogSafely(CORE::LogLevel level, const std::string& message) noexcept {
    try {
        CORE::Log(level, message);
    } catch (...) {
    }
}

void ResetAll(State& state) noexcept {
    state.slots = {};
    state.currentSerial = 0u;
    state.currentSlot = 0u;
    state.currentBlocked = false;
    state.buffers.clear();
    state.stats = {};
}

// 堆が全体の配置（固定の番号と各区画）を収める着色器から見える堆か確かめ、device か堆が替われば区画を全部空にする。
bool BindHeap(State& state, const GFX::Context& graphics) noexcept {
    if (graphics.device == nullptr || graphics.srvHeap == nullptr) {
        return false;
    }
    if (state.device == graphics.device && state.heap == graphics.srvHeap) {
        return true;
    }
    const D3D12_DESCRIPTOR_HEAP_DESC heap = graphics.srvHeap->GetDesc();
    if (heap.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
        (heap.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) == 0 ||
        heap.NumDescriptors < GFX::DESCRIPTOR::kSrvHeapCapacity) {
        return false;
    }
    ResetAll(state);
    state.device = graphics.device;
    state.heap = graphics.srvHeap;
    state.descriptorSize = graphics.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    return true;
}

void BeginLocked(State& state, const GFX::Context& graphics) noexcept {
    const uint64_t serial = graphics.currentFrameRetireFenceValue;
    if (serial == 0u || serial <= state.currentSerial) {
        return;
    }
    if (state.currentSerial != 0u) {
        state.stats.lastFrameUsed = state.currentBlocked ? 0u : state.slots[state.currentSlot].used;
        state.stats.lastFrameFailed = state.stats.failedThisFrame;
        state.stats.lastFrameUsedByUser = state.stats.usedByUser;
    }
    state.stats.failedThisFrame = 0u;
    state.stats.usedByUser = {};
    state.buffers.clear();

    const uint32_t slotIndex = graphics.frameIndex % GFX::kFrameResourceCount;
    Slot& slot = state.slots[slotIndex];
    state.currentSerial = serial;
    state.currentSlot = slotIndex;
    // Dx12Core は新しいフレームの枠を前に使ったフレームの fence を待ってから文脈を出す。念のため fence で確かめ、
    // まだ終わっていなければこのフレームはこの枠を書き直さない（GPU が読んでいる記述子を壊さない）。
    const bool pending =
        slot.serial != 0u && graphics.frameFence != nullptr && graphics.frameFence->GetCompletedValue() < slot.serial;
    if (pending) {
        state.currentBlocked = true;
        ++state.stats.blockedResets;
        uint32_t suppressed = 0u;
        if (state.blockedReport.Allow(suppressed)) {
            LogSafely(CORE::LogLevel::Error,
                      "[FrameTransientDescriptors] slot reset blocked: slot=" + std::to_string(slotIndex) +
                          " previous serial " + std::to_string(slot.serial) + " is not complete (completed " +
                          std::to_string(graphics.frameFence->GetCompletedValue()) + ", new serial " +
                          std::to_string(serial) + ", suppressed " + std::to_string(suppressed) + ")");
        }
        return;
    }
    state.currentBlocked = false;
    slot.serial = serial;
    slot.used = 0u;
}

FrameTransientDescriptorSpan AllocateLocked(State& state, const GFX::Context& graphics, uint32_t count,
                                            FrameTransientDescriptorUser user) noexcept {
    if (count == 0u || !BindHeap(state, graphics)) {
        return {};
    }
    BeginLocked(state, graphics);
    if (graphics.currentFrameRetireFenceValue < state.currentSerial) {
        ++state.stats.staleRequests;
    }
    const uint32_t limit = IsCritical(user) ? kCapacity : kCapacity - kFrameTransientCriticalReserve;
    Slot& slot = state.slots[state.currentSlot];
    if (state.currentSerial == 0u || state.currentBlocked || slot.used + count > limit) {
        ++state.stats.failedThisFrame;
        ++state.stats.failedTotal;
        uint32_t suppressed = 0u;
        if (!state.currentBlocked && state.currentSerial != 0u && state.fullReport.Allow(suppressed)) {
            LogSafely(CORE::LogLevel::Warn,
                      std::string("[FrameTransientDescriptors] frame region full: user=") +
                          FrameTransientDescriptorUserName(user) + " requested=" + std::to_string(count) +
                          " used=" + std::to_string(slot.used) + "/" + std::to_string(kCapacity) +
                          " serial=" + std::to_string(state.currentSerial) + " (suppressed " +
                          std::to_string(suppressed) + ")");
        }
        return {};
    }
    FrameTransientDescriptorSpan span{};
    span.first = GFX::DESCRIPTOR::kFrameTransientDescriptorBegin + state.currentSlot * kCapacity + slot.used;
    span.count = count;
    span.stride = state.descriptorSize;
    span.cpuFirst = GFX::DESCRIPTOR::CpuAt(state.heap, state.descriptorSize, span.first);
    span.gpuFirst = GFX::DESCRIPTOR::GpuAt(state.heap, state.descriptorSize, span.first);
    slot.used += count;
    state.stats.usedByUser[static_cast<size_t>(user)] += count;
    state.stats.peakUsed = (std::max)(state.stats.peakUsed, slot.used);
    return span;
}

} // namespace

const char* FrameTransientDescriptorUserName(FrameTransientDescriptorUser user) noexcept {
    switch (user) {
    case FrameTransientDescriptorUser::Mesh: return "Mesh";
    case FrameTransientDescriptorUser::ToneMapping: return "ToneMapping";
    case FrameTransientDescriptorUser::PostChain: return "PostChain";
    case FrameTransientDescriptorUser::MotionBlur: return "MotionBlur";
    case FrameTransientDescriptorUser::Fluid: return "Fluid";
    case FrameTransientDescriptorUser::Other:
    case FrameTransientDescriptorUser::Count: break;
    }
    return "Other";
}

void BeginFrameTransientDescriptors(const GFX::Context& graphics) noexcept {
    State& state = Transient();
    std::scoped_lock lock(state.mutex);
    if (BindHeap(state, graphics)) {
        BeginLocked(state, graphics);
    }
}

FrameTransientDescriptorSpan AllocateFrameTransientDescriptors(const GFX::Context& graphics, uint32_t count,
                                                               FrameTransientDescriptorUser user) noexcept {
    State& state = Transient();
    std::scoped_lock lock(state.mutex);
    return AllocateLocked(state, graphics, count, user);
}

uint32_t AcquireFrameTransientBufferSrv(const GFX::Context& graphics, const GFX::GpuBufferRange& range,
                                        FrameTransientDescriptorUser user) noexcept {
    if (!range.IsValid()) {
        return UINT32_MAX;
    }
    State& state = Transient();
    std::scoped_lock lock(state.mutex);
    if (!BindHeap(state, graphics)) {
        return UINT32_MAX;
    }
    BeginLocked(state, graphics);
    for (const BufferEntry& entry : state.buffers) {
        if (entry.resource == range.resource && entry.address == range.address && entry.bytes == range.bytes &&
            entry.stride == range.stride) {
            return entry.index;
        }
    }
    const uint32_t elementBytes = range.stride != 0u ? range.stride : 4u;
    const uint64_t offset = range.address - range.resource->GetGPUVirtualAddress();
    if (offset % elementBytes != 0u) {
        LogSafely(CORE::LogLevel::Error,
                  "[FrameTransientDescriptors] buffer view offset is not a multiple of its element size.");
        return UINT32_MAX;
    }
    const FrameTransientDescriptorSpan span = AllocateLocked(state, graphics, 1u, user);
    if (!span) {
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
    graphics.device->CreateShaderResourceView(range.resource, &desc, span.cpuFirst);
    try {
        state.buffers.push_back({range.resource, range.address, range.bytes, range.stride, span.first});
    } catch (...) {
        // 覚えられなくても SRV は使える（同じ範囲をもう一度頼まれた時に二つ目を作るだけ）。
    }
    return span.first;
}

FrameTransientDescriptorStats GetFrameTransientDescriptorStats() noexcept {
    State& state = Transient();
    std::scoped_lock lock(state.mutex);
    FrameTransientDescriptorStats stats = state.stats;
    stats.ready = state.heap != nullptr && state.currentSerial != 0u && !state.currentBlocked;
    stats.frameSerial = state.currentSerial;
    stats.frameSlot = state.currentSlot;
    stats.capacityPerFrame = kCapacity;
    stats.criticalReserve = kFrameTransientCriticalReserve;
    stats.used = state.currentBlocked ? 0u : state.slots[state.currentSlot].used;
    return stats;
}

void ShutdownFrameTransientDescriptors() noexcept {
    State& state = Transient();
    std::scoped_lock lock(state.mutex);
    ResetAll(state);
    state.device = nullptr;
    state.heap = nullptr;
    state.descriptorSize = 0u;
    state.fullReport = CORE::RateLimitedReport{};
    state.blockedReport = CORE::RateLimitedReport{};
}

} // namespace HIKARI::RENDER3D
