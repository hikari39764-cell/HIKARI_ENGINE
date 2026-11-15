#pragma once

#include <algorithm>

#include "Core/Math/HIKARI_MathValidation.h"

namespace HIKARI::SEQUENCER {

// startSeconds / durationSeconds を持つクリップ列の終端（秒）。開始と長さが有限なクリップだけ数え、空なら 0。
template <typename ClipRange>
float ClipsContentEnd(const ClipRange& clips) noexcept {
    float end = 0.0f;
    for (const auto& clip : clips)
        if (MATH::IsFinite(clip.startSeconds) && MATH::IsFinite(clip.durationSeconds))
            end = (std::max)(end, clip.startSeconds + clip.durationSeconds);
    return end;
}

} // namespace HIKARI::SEQUENCER
