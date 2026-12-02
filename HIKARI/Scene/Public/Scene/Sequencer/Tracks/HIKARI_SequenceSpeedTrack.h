#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace HIKARI::SEQUENCER {
// 变速轨：演出の時計そのものの速さ。Play でも編集器のプレビューでも同じ時計（SequencePlaybackCursor）が使う。
// 変速段：資産時間の [start, start+duration] で倍率 rate へ寄せる（前後 easeIn / easeOut 秒で smoothstep）。
//   重なった段の倍率は掛け合わせる。
// 停顿：時計が atSeconds に来たら実時間で holdSeconds だけ止まって（打撃の止め）から進む。
struct SequenceSpeedSegment {
    uint64_t id = 1;
    float startSeconds = 0.0f;
    float durationSeconds = 1.0f;
    float rate = 0.5f;
    float easeInSeconds = 0.0f;
    float easeOutSeconds = 0.0f;
};

struct SequenceSpeedHold {
    uint64_t id = 1;
    float atSeconds = 0.0f;
    float holdSeconds = 0.06f;
};

struct SequenceSpeedTrack {
    std::vector<SequenceSpeedSegment> segments;
    std::vector<SequenceSpeedHold> holds;
    bool Empty() const noexcept { return segments.empty() && holds.empty(); }
};

inline constexpr size_t kMaximumSequenceSpeedSegments = 128u;
inline constexpr size_t kMaximumSequenceSpeedHolds = 128u;
inline constexpr float kMinimumSequenceSpeedRate = 0.05f;
inline constexpr float kMaximumSequenceSpeedRate = 8.0f;
inline constexpr float kMaximumSequenceSpeedHoldSeconds = 10.0f;

// 段を開始の順、停顿を時刻の順に並べる。
void NormalizeSequenceSpeedTrack(SequenceSpeedTrack& track);
bool ValidateSequenceSpeedTrack(const SequenceSpeedTrack& track, std::string& error);
float GetSequenceSpeedContentEnd(const SequenceSpeedTrack& track) noexcept;
// 資産時刻 seconds の倍率（段が無ければ 1）。停顿は含まない。
float EvaluateSequenceSpeedRate(const SequenceSpeedTrack& track, float seconds) noexcept;
// 資産時間 [fromSeconds, toSeconds) を流すのにかかる実時間（変速と、その間の停顿を含む）。
float SequenceSpeedRealSeconds(const SequenceSpeedTrack& track, float fromSeconds, float toSeconds) noexcept;
} // namespace HIKARI::SEQUENCER
