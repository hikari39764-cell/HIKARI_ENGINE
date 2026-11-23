#include "Render3D/GpuDriven/HIKARI_GpuDrivenDrawCommandStream.h"

namespace HIKARI::RENDER3D::GPUDRIVEN {

void GpuDrivenDrawCommandRange::Reset() {
    const GpuDrivenPassKind oldPass = pass;
    *this = {};
    pass = oldPass;
    sourcePass = oldPass;
}

bool GpuDrivenDrawCommandRange::IsActive() const { return consumable && commandCount != 0; }

bool GpuDrivenDrawCommandRange::HasGpuCommandLayout() const {
    return gpuCommandLayout != nullptr && argumentBuffer != nullptr && commandSignature != nullptr && commandCount != 0;
}

void GpuDrivenDrawCommandStream::Reset() {
    for (size_t i = 0; i < passes.size(); ++i) {
        passes[i] = {};
        passes[i].pass = static_cast<GpuDrivenPassKind>(i);
        passes[i].sourcePass = passes[i].pass;
    }
}

GpuDrivenDrawCommandRange& GpuDrivenDrawCommandStream::SetRange(const GpuDrivenDrawCommandRange& range) {
    GpuDrivenDrawCommandRange& target = passes[ToPassIndex(range.pass)];
    target = range;
    return target;
}

const GpuDrivenDrawCommandRange* GpuDrivenDrawCommandStream::FindRange(GpuDrivenPassKind pass) const {
    const GpuDrivenDrawCommandRange& range = passes[ToPassIndex(pass)];
    return range.IsActive() ? &range : nullptr;
}

size_t GpuDrivenDrawCommandStream::CountCommands() const {
    size_t count = 0;
    for (const GpuDrivenDrawCommandRange& range : passes) {
        if (range.IsActive()) {
            count += range.commandCount;
        }
    }
    return count;
}

} // namespace HIKARI::RENDER3D::GPUDRIVEN
