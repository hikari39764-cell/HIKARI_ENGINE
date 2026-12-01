#include "Scene/Sequencer/Tracks/HIKARI_SequenceSpeedTrack.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

#include "Scene/Sequencer/HIKARI_SequenceTrack.h"

namespace HIKARI::SEQUENCER {
namespace {
float SmoothStep(float x) noexcept {
    const float c = std::clamp(x, 0.0f, 1.0f);
    return c * c * (3.0f - 2.0f * c);
}

// 段の中での寄せ具合 w（0 = 等速、1 = rate）。段の外は 0。
float SegmentWeight(const SequenceSpeedSegment& segment, float seconds) noexcept {
    const float end = segment.startSeconds + segment.durationSeconds;
    if (seconds < segment.startSeconds || seconds > end)
        return 0.0f;
    const float in =
        segment.easeInSeconds > 1.0e-5f ? SmoothStep((seconds - segment.startSeconds) / segment.easeInSeconds) : 1.0f;
    const float out = segment.easeOutSeconds > 1.0e-5f
                          ? 1.0f - SmoothStep((seconds - (end - segment.easeOutSeconds)) / segment.easeOutSeconds)
                          : 1.0f;
    return in * out;
}
} // namespace

void NormalizeSequenceSpeedTrack(SequenceSpeedTrack& track) {
    std::stable_sort(track.segments.begin(), track.segments.end(),
                     [](const auto& a, const auto& b) { return a.startSeconds < b.startSeconds; });
    std::stable_sort(track.holds.begin(), track.holds.end(),
                     [](const auto& a, const auto& b) { return a.atSeconds < b.atSeconds; });
}

bool ValidateSequenceSpeedTrack(const SequenceSpeedTrack& track, std::string& error) {
    error.clear();
    if (track.segments.size() > kMaximumSequenceSpeedSegments || track.holds.size() > kMaximumSequenceSpeedHolds) {
        error = "Speed track exceeds 128 segments or 128 holds";
        return false;
    }
    std::unordered_set<uint64_t> ids;
    for (const auto& segment : track.segments) {
        const auto invalid = [&](const char* message) {
            error = "Speed segment " + std::to_string(segment.id) + ": " + message;
            return false;
        };
        if (segment.id == 0u || !ids.insert(segment.id).second)
            return invalid("duplicate or empty id");
        if (!std::isfinite(segment.startSeconds) || !std::isfinite(segment.durationSeconds) ||
            segment.startSeconds < 0.0f || segment.durationSeconds <= 0.0f ||
            segment.startSeconds + segment.durationSeconds > kMaxSequenceDurationSeconds)
            return invalid("invalid interval");
        if (!std::isfinite(segment.rate) || segment.rate < kMinimumSequenceSpeedRate ||
            segment.rate > kMaximumSequenceSpeedRate)
            return invalid("rate must be 0.05..8");
        if (!std::isfinite(segment.easeInSeconds) || !std::isfinite(segment.easeOutSeconds) ||
            segment.easeInSeconds < 0.0f || segment.easeOutSeconds < 0.0f ||
            segment.easeInSeconds + segment.easeOutSeconds > segment.durationSeconds + 1.0e-4f)
            return invalid("easeInSeconds + easeOutSeconds must fit in durationSeconds");
    }
    ids.clear();
    for (const auto& hold : track.holds) {
        const auto invalid = [&](const char* message) {
            error = "Speed hold " + std::to_string(hold.id) + ": " + message;
            return false;
        };
        if (hold.id == 0u || !ids.insert(hold.id).second)
            return invalid("duplicate or empty id");
        if (!std::isfinite(hold.atSeconds) || hold.atSeconds < 0.0f || hold.atSeconds > kMaxSequenceDurationSeconds)
            return invalid("invalid atSeconds");
        if (!std::isfinite(hold.holdSeconds) || hold.holdSeconds <= 0.0f ||
            hold.holdSeconds > kMaximumSequenceSpeedHoldSeconds)
            return invalid("holdSeconds must be > 0 and <= 10");
    }
    return true;
}

float GetSequenceSpeedContentEnd(const SequenceSpeedTrack& track) noexcept {
    float end = 0.0f;
    for (const auto& segment : track.segments)
        if (std::isfinite(segment.startSeconds) && std::isfinite(segment.durationSeconds))
            end = (std::max)(end, segment.startSeconds + segment.durationSeconds);
    for (const auto& hold : track.holds)
        if (std::isfinite(hold.atSeconds))
            end = (std::max)(end, hold.atSeconds);
    return end;
}

float EvaluateSequenceSpeedRate(const SequenceSpeedTrack& track, float seconds) noexcept {
    float rate = 1.0f;
    for (const auto& segment : track.segments) {
        const float w = SegmentWeight(segment, seconds);
        if (w > 0.0f)
            rate *= 1.0f + (segment.rate - 1.0f) * w;
    }
    return std::clamp(rate, kMinimumSequenceSpeedRate * kMinimumSequenceSpeedRate,
                      kMaximumSequenceSpeedRate * kMaximumSequenceSpeedRate);
}

float SequenceSpeedRealSeconds(const SequenceSpeedTrack& track, float fromSeconds, float toSeconds) noexcept {
    if (!std::isfinite(fromSeconds) || !std::isfinite(toSeconds) || toSeconds <= fromSeconds)
        return 0.0f;
    // 段の端と寄せの境目で区切り、区間ごとに 1/倍率 を中点則で積む（区間の中は滑らか）。
    std::vector<float> marks{fromSeconds, toSeconds};
    for (const auto& segment : track.segments) {
        const float end = segment.startSeconds + segment.durationSeconds;
        for (const float mark :
             {segment.startSeconds, segment.startSeconds + segment.easeInSeconds, end - segment.easeOutSeconds, end})
            if (mark > fromSeconds && mark < toSeconds)
                marks.push_back(mark);
    }
    std::sort(marks.begin(), marks.end());
    float real = 0.0f;
    constexpr int kSteps = 32;
    for (size_t i = 0; i + 1 < marks.size(); ++i) {
        const float a = marks[i], b = marks[i + 1];
        if (b <= a)
            continue;
        const float h = (b - a) / kSteps;
        for (int step = 0; step < kSteps; ++step)
            real += h / EvaluateSequenceSpeedRate(track, a + (step + 0.5f) * h);
    }
    for (const auto& hold : track.holds)
        if (hold.atSeconds >= fromSeconds && hold.atSeconds < toSeconds)
            real += hold.holdSeconds;
    return real;
}
} // namespace HIKARI::SEQUENCER
