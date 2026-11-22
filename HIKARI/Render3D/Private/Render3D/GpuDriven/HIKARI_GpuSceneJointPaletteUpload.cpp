#include "Render3D/GpuDriven/HIKARI_GpuSceneJointPaletteUpload.h"

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <vector>

#include "Gfx/D3D12/HIKARI_D3D12BufferFactory.h"
#include "Gfx/HIKARI_DynamicUploadBuffer.h"
#include "Gfx/HIKARI_GpuDeferredReleaseQueue.h"

namespace HIKARI::RENDER3D::GPUDRIVEN {
namespace {

constexpr size_t kDefaultJointPaletteUploadPageSize = 64u * 1024u;

struct CachedSnapshotUpload {
    GpuSceneJointPaletteSnapshotPtr snapshot{};
    GFX::GpuBufferRange range{};
};

struct FrameUploadSlot {
    DX::DynamicUploadBuffer uploads{};
    std::vector<CachedSnapshotUpload> cachedSnapshots{};
    GpuSceneJointPaletteUploadStats stats{};
    GFX::Context lastContext{};
    uint64_t frameSerial = 0u;
    uint64_t retireFenceValue = 0u;
    bool active = false;
};

struct UploadOwner {
    std::array<FrameUploadSlot, GFX::kFrameResourceCount> frames{};
    // 蒙皮が無い時に束縛する単位行列。デバイスごとに一度だけ書く（毎フレーム upload しない）。
    Microsoft::WRL::ComPtr<ID3D12Resource> identity{};
    ID3D12Device* ownerDevice = nullptr;
    uint64_t ownerDeviceGeneration = 0u;
};

UploadOwner gOwner{};

void FinalizeOwner(const GFX::Context* graphics) {
    const bool explicitContextMatchesOwner = graphics != nullptr && graphics->device == gOwner.ownerDevice &&
                                             graphics->deviceGeneration == gOwner.ownerDeviceGeneration;
    for (FrameUploadSlot& frame : gOwner.frames) {
        const GFX::Context* retireContext = nullptr;
        if (explicitContextMatchesOwner) {
            retireContext = graphics;
        } else if (frame.lastContext.device == gOwner.ownerDevice &&
                   frame.lastContext.deviceGeneration == gOwner.ownerDeviceGeneration) {
            retireContext = &frame.lastContext;
        }
        frame.uploads.Finalize(retireContext);
        if (retireContext != nullptr && gOwner.identity) {
            GFX::RetireD3D12ObjectForFrame(gOwner.identity, *retireContext, "JointPalette.Identity");
            gOwner.identity.Reset();
        }
        frame.cachedSnapshots.clear();
        frame.stats = {};
        frame.lastContext = {};
        frame.frameSerial = 0u;
        frame.retireFenceValue = 0u;
        frame.active = false;
    }
    gOwner.identity.Reset();
    gOwner.ownerDevice = nullptr;
    gOwner.ownerDeviceGeneration = 0u;
}

bool ActivateFrameSlot(FrameUploadSlot& frame, const GFX::Context& graphics) {
    const uint64_t frameSerial = graphics.currentFrameRetireFenceValue;
    if (graphics.device == nullptr || graphics.frameFence == nullptr || frameSerial == 0u ||
        graphics.frameIndex >= GFX::kFrameResourceCount) {
        return false;
    }

    if (!frame.active || frame.frameSerial != frameSerial) {
        if (frame.active) {
            const uint64_t completedFence = graphics.frameFence->GetCompletedValue();
            if (completedFence == (std::numeric_limits<uint64_t>::max)() || completedFence < frame.retireFenceValue) {
                return false;
            }
            frame.cachedSnapshots.clear();
            frame.stats = {};
        }
        if (!frame.uploads.IsInitialized() && !frame.uploads.Init(graphics.device, kDefaultJointPaletteUploadPageSize,
                                                                  GFX::UPLOAD_TRAFFIC::Owner::JointPalettes)) {
            return false;
        }
        frame.uploads.ResetForFrame(frameSerial);
        frame.frameSerial = frameSerial;
        frame.retireFenceValue = frameSerial;
        frame.active = true;
    }
    frame.lastContext = graphics;
    return true;
}

} // namespace

GFX::GpuBufferRange UploadGpuSceneJointPaletteSnapshot(const GFX::Context& graphics,
                                                       const GpuSceneJointPaletteSnapshotPtr& snapshot) {
    if (graphics.device == nullptr) {
        return {};
    }
    if (gOwner.ownerDevice != graphics.device || gOwner.ownerDeviceGeneration != graphics.deviceGeneration) {
        FinalizeOwner(nullptr);
        gOwner.ownerDevice = graphics.device;
        gOwner.ownerDeviceGeneration = graphics.deviceGeneration;
    }

    if (snapshot == nullptr || snapshot->matrices.empty()) {
        if (!gOwner.identity) {
            void* mapped = nullptr;
            if (!GFX::D3D12_BUFFER::CreateMappedUploadBuffer(graphics.device, sizeof(MATH::Mat4), gOwner.identity,
                                                             &mapped))
                return {};
            *static_cast<MATH::Mat4*>(mapped) = MATH::Mat4::Identity();
            gOwner.identity->Unmap(0, nullptr);
            GFX::UPLOAD_TRAFFIC::Record(GFX::UPLOAD_TRAFFIC::Owner::JointPalettes, sizeof(MATH::Mat4));
        }
        return {gOwner.identity.Get(), gOwner.identity->GetGPUVirtualAddress(), sizeof(MATH::Mat4), 0u};
    }
    if (snapshot->matrices.size() > kMaxGpuSceneJointPaletteMatrixCount) {
        return {};
    }

    FrameUploadSlot& frame = gOwner.frames[graphics.frameIndex % GFX::kFrameResourceCount];
    if (!ActivateFrameSlot(frame, graphics)) {
        return {};
    }
    const auto cached =
        std::find_if(frame.cachedSnapshots.begin(), frame.cachedSnapshots.end(),
                     [&](const CachedSnapshotUpload& entry) { return entry.snapshot.get() == snapshot.get(); });
    if (cached != frame.cachedSnapshots.end()) {
        ++frame.stats.snapshotReuseCount;
        return cached->range;
    }

    const size_t bytes = snapshot->matrices.size() * sizeof(MATH::Mat4);
    const DX::UploadAllocation allocation = frame.uploads.Allocate(bytes);
    if (!allocation) {
        return {};
    }
    std::copy(snapshot->matrices.begin(), snapshot->matrices.end(), static_cast<MATH::Mat4*>(allocation.cpuAddress));
    frame.stats.matrixPayloadBytes += static_cast<uint64_t>(snapshot->matrices.size() * sizeof(MATH::Mat4));
    const GFX::GpuBufferRange range{allocation.resource, allocation.gpuAddress, static_cast<uint32_t>(bytes), 0u};
    try {
        frame.cachedSnapshots.push_back({snapshot, range});
    } catch (...) {
        return {};
    }
    ++frame.stats.snapshotUploadCount;
    return range;
}

GpuSceneJointPaletteUploadStats GetGpuSceneJointPaletteUploadStats(const GFX::Context& graphics) {
    if (graphics.frameIndex >= GFX::kFrameResourceCount) {
        return {};
    }
    const FrameUploadSlot& frame = gOwner.frames[graphics.frameIndex];
    return frame.active && frame.frameSerial == graphics.currentFrameRetireFenceValue
               ? frame.stats
               : GpuSceneJointPaletteUploadStats{};
}

void FinalizeGpuSceneJointPaletteUploads(const GFX::Context& graphics) { FinalizeOwner(&graphics); }

} // namespace HIKARI::RENDER3D::GPUDRIVEN
