#include "Scene/Sequencer/Tracks/HIKARI_AnimationTrack.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

#include "Scene/Sequencer/HIKARI_SequenceTrack.h"
#include "Scene/Sequencer/Tracks/HIKARI_ClipsContentEnd.h"

namespace HIKARI::SEQUENCER {
void NormalizeAnimationTracks(std::vector<AnimationTrack>& tracks) {
    for (auto& track : tracks)
        std::stable_sort(
            track.clips.begin(), track.clips.end(),
            [](const AnimationTrackClip& a, const AnimationTrackClip& b) { return a.startSeconds < b.startSeconds; });
}

bool ValidateAnimationTracks(const std::vector<AnimationTrack>& tracks, const SequenceBindingTable& bindings,
                             std::string& error) {
    error.clear();
    if (tracks.size() > kMaximumAnimationTracks) {
        error = "Animation tracks exceed 64";
        return false;
    }
    std::unordered_set<uint64_t> trackIds;
    std::unordered_set<uint64_t> targets;
    for (const auto& track : tracks) {
        const auto invalid = [&](const std::string& message) {
            error = "Animation track " + std::to_string(track.id) + ": " + message;
            return false;
        };
        if (track.id == 0u || !trackIds.insert(track.id).second)
            return invalid("duplicate or empty id");
        if (track.name.size() > kMaximumAnimationNameBytes)
            return invalid("name is longer than 255 bytes");
        if (!track.targetBinding.IsValid() || FindSequenceBinding(bindings, track.targetBinding) == nullptr)
            return invalid("targetBinding must name a binding of this sequence");
        if (!targets.insert(track.targetBinding.value).second)
            return invalid("another animation track already drives this binding (one track per binding)");
        if (track.clips.size() > kMaximumAnimationTrackClips)
            return invalid("too many clips (256)");
        std::unordered_set<uint64_t> clipIds;
        for (const auto& clip : track.clips) {
            const std::string at = "clip " + std::to_string(clip.id) + ": ";
            if (clip.id == 0u || !clipIds.insert(clip.id).second)
                return invalid(at + "duplicate or empty id");
            if (clip.clipName.empty() || clip.clipName.size() > kMaximumAnimationNameBytes)
                return invalid(at + "clipName must be 1..255 bytes");
            if (clip.maskRoot.size() > kMaximumAnimationNameBytes)
                return invalid(at + "maskRoot is longer than 255 bytes");
            if (!std::isfinite(clip.startSeconds) || !std::isfinite(clip.durationSeconds) || clip.startSeconds < 0.0f ||
                clip.durationSeconds <= 0.0f || clip.startSeconds + clip.durationSeconds > kMaxSequenceDurationSeconds)
                return invalid(at + "invalid interval");
            if (!std::isfinite(clip.clipStartSeconds) || clip.clipStartSeconds < 0.0f)
                return invalid(at + "clipStartSeconds must be >= 0");
            if (!std::isfinite(clip.playRate) || clip.playRate < kMinimumAnimationPlayRate ||
                clip.playRate > kMaximumAnimationPlayRate)
                return invalid(at + "playRate must be 0.01..16");
            if (!std::isfinite(clip.weight) || clip.weight < 0.0f || clip.weight > 1.0f)
                return invalid(at + "weight must be 0..1");
            if (!std::isfinite(clip.blendInSeconds) || !std::isfinite(clip.blendOutSeconds) ||
                clip.blendInSeconds < 0.0f || clip.blendOutSeconds < 0.0f ||
                clip.blendInSeconds + clip.blendOutSeconds > clip.durationSeconds + 1.0e-4f)
                return invalid(at + "blendInSeconds + blendOutSeconds must fit in durationSeconds");
        }
        // 重なり：開始の順に見て、前の片段の終わりより前に始まる片段があれば誤り。
        std::vector<const AnimationTrackClip*> ordered;
        for (const auto& clip : track.clips)
            ordered.push_back(&clip);
        std::sort(ordered.begin(), ordered.end(),
                  [](const auto* a, const auto* b) { return a->startSeconds < b->startSeconds; });
        for (size_t i = 1; i < ordered.size(); ++i)
            if (ordered[i]->startSeconds < ordered[i - 1]->startSeconds + ordered[i - 1]->durationSeconds - 1.0e-4f)
                return invalid("clips " + std::to_string(ordered[i - 1]->id) + " and " +
                               std::to_string(ordered[i]->id) + " overlap");
    }
    return true;
}

float GetAnimationTracksContentEnd(const std::vector<AnimationTrack>& tracks) noexcept {
    float end = 0.0f;
    for (const auto& track : tracks)
        end = (std::max)(end, ClipsContentEnd(track.clips));
    return end;
}

const AnimationTrackClip* FindAnimationTrackClip(const AnimationTrack& track, float seconds) noexcept {
    for (const auto& clip : track.clips)
        if (seconds >= clip.startSeconds && seconds < clip.startSeconds + clip.durationSeconds)
            return &clip;
    return nullptr;
}

float AnimationClipSourceSeconds(const AnimationTrackClip& clip, float seconds, float clipLengthSeconds) noexcept {
    const float local = clip.clipStartSeconds + (seconds - clip.startSeconds) * clip.playRate;
    if (!(clipLengthSeconds > 0.0f) || !std::isfinite(local))
        return (std::max)(0.0f, std::isfinite(local) ? local : 0.0f);
    if (clip.loop) {
        const float wrapped = std::fmod(local, clipLengthSeconds);
        return wrapped < 0.0f ? wrapped + clipLengthSeconds : wrapped;
    }
    return std::clamp(local, 0.0f, clipLengthSeconds);
}

float AnimationClipWeight(const AnimationTrackClip& clip, float seconds) noexcept {
    const float local = seconds - clip.startSeconds;
    float ramp = 1.0f;
    if (clip.blendInSeconds > 1.0e-5f)
        ramp = (std::min)(ramp, std::clamp(local / clip.blendInSeconds, 0.0f, 1.0f));
    if (clip.blendOutSeconds > 1.0e-5f)
        ramp = (std::min)(ramp, std::clamp((clip.durationSeconds - local) / clip.blendOutSeconds, 0.0f, 1.0f));
    return std::clamp(clip.weight * ramp, 0.0f, 1.0f);
}
} // namespace HIKARI::SEQUENCER
