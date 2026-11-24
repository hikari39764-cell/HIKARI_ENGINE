#include "Scene/Vfx/HIKARI_ActionPostReactionService.h"

#include <cmath>
#include <utility>

namespace HIKARI::VFX {

void ActionPostReactionService::Tick(float /*unscaledDeltaSeconds*/, uint64_t frameIndex) noexcept {
    // 投稿が無いフレームでは前フレームの候補を保持しない（サービス消失や非表示にも対応）。
    if (postProfile_ && postProfile_->frameIndex != frameIndex)
        postProfile_.reset();
}

bool ActionPostReactionService::SubmitPostProfile(std::string_view profileId,
                                                  const GameProjectActionPostFrameRequest& request,
                                                  uint64_t frameIndex) {
    if (request.structSize < sizeof(request) || request.version != 1u || request.reserved != 0u ||
        request.sourceId == 0u || profileId.empty() || profileId.size() > 128u ||
        profileId.find('\0') != std::string_view::npos || frameIndex == postProfileFrozenFrame_)
        return false;
    for (uint32_t slot = 0u; slot < kGameProjectActionPostSlotCount; ++slot) {
        const auto mask = request.channelMasks[slot];
        if ((mask & ~15u) != 0u)
            return false;
        const auto& value = request.values[slot];
        const float channels[]{value.x, value.y, value.z, value.w};
        for (uint32_t channel = 0; channel < 4u; ++channel)
            if ((mask & (1u << channel)) && !std::isfinite(channels[channel]))
                return false;
    }
    if (!postProfile_ || postProfile_->frameIndex != frameIndex || request.priority > postProfile_->request.priority ||
        (request.priority == postProfile_->request.priority && request.sourceId <= postProfile_->request.sourceId))
        postProfile_ = PostProfileFrame{std::string(profileId), request, frameIndex};
    return true;
}

bool ActionPostReactionService::ClearPostProfile(uint64_t sourceId, uint64_t frameIndex) noexcept {
    if (sourceId == 0u || frameIndex == postProfileFrozenFrame_)
        return false;
    if (postProfile_ && (postProfile_->frameIndex != frameIndex || postProfile_->request.sourceId == sourceId))
        postProfile_.reset();
    return true;
}

bool ActionPostReactionService::FreezePostProfile(uint64_t frameIndex,
                                                  std::optional<PostProfileFrame>& winner) noexcept {
    if (postProfileFrozenFrame_ == frameIndex)
        return false;
    postProfileFrozenFrame_ = frameIndex;
    winner.reset();
    if (postProfile_ && postProfile_->frameIndex == frameIndex)
        winner = std::move(postProfile_);
    postProfile_.reset();
    return true;
}

void ActionPostReactionService::Reset() noexcept {
    postProfile_.reset();
    postProfileFrozenFrame_ = (std::numeric_limits<uint64_t>::max)();
}

} // namespace HIKARI::VFX
