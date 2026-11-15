#include "Render3D/Core/HIKARI_RenderFrameToken.h"

#include <atomic>

#include "Core/Numeric/HIKARI_NonZeroCounter.h"

namespace HIKARI::RENDER3D {
namespace {

std::atomic<uint64_t> gNextRenderFrameGeneration{1u};

} // namespace

RenderFrameToken AllocateRenderFrameToken(uint64_t frameIndex, RenderViewId viewId) noexcept {
    if (viewId.value == 0u) {
        return {};
    }
    return RenderFrameToken{frameIndex, viewId, NUMERIC::AllocateNonZero(gNextRenderFrameGeneration)};
}

} // namespace HIKARI::RENDER3D
