#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include "HIKARI/Project/ActionTypes.h"

namespace HIKARI::VFX {

// Scene-owned, presentation-time action post-profile arbitration. It owns no
// GPU resources and never changes gameplay or time scale.
// 完全防御の衝撃波・エフェクトの画面波・演出の調色は 2026-11-24 に廃止した（描画側が無く、画面には出ていなかった）。
class ActionPostReactionService final {
public:
    ActionPostReactionService() = default;
    ~ActionPostReactionService() = default;

    ActionPostReactionService(const ActionPostReactionService&) = delete;
    ActionPostReactionService& operator=(const ActionPostReactionService&) = delete;

    struct PostProfileFrame {
        std::string profileId;
        GameProjectActionPostFrameRequest request{};
        uint64_t frameIndex = 0u;
    };
    bool SubmitPostProfile(std::string_view profileId, const GameProjectActionPostFrameRequest& request,
                           uint64_t frameIndex);
    bool ClearPostProfile(uint64_t sourceId, uint64_t frameIndex) noexcept;
    // Seals even an empty frame. Moves the winner out so no CPU request survives
    // preparation; a repeated freeze is rejected without replacing render state.
    bool FreezePostProfile(uint64_t frameIndex, std::optional<PostProfileFrame>& winner) noexcept;

    // 前のフレームの候補を持ち越さない。時間は使わない（ヒットストップでも画面の反応は止まらない）。
    void Tick(float unscaledDeltaSeconds, uint64_t frameIndex) noexcept;

    void Reset() noexcept;

private:
    std::optional<PostProfileFrame> postProfile_;
    uint64_t postProfileFrozenFrame_ = (std::numeric_limits<uint64_t>::max)();
};

} // namespace HIKARI::VFX
