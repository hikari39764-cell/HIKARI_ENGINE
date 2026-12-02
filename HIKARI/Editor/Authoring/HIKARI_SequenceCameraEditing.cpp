#include "Editor/Authoring/HIKARI_SequenceCameraEditing.h"
#include "Core/Text/HIKARI_Localization.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace HIKARI::EDITOR {
void ApplyResolvedShotPoseCurves(SEQUENCER::ShotCamera& camera, const SEQUENCER::ShotCamera& resolved,
                                 const std::array<ScalarCurve, 4>& curves) {
    std::array<ScalarCurve, 4> before;
    for (unsigned c = 0; c < 4; ++c)
        before[c] = SEQUENCER::GetShotPoseCurve(resolved, c);
    auto edited = camera;
    edited.keys.clear();
    // 同時に編集した XYZ/FOV を一つの姿勢へ戻す。先に書いた軸で他軸のキーを再生成しない。
    for (size_t i = 0; i < curves[0].keys.size(); ++i) {
        const float time = curves[0].keys[i].time;
        size_t old = camera.keys.size();
        if (curves[0].keys.size() == camera.keys.size())
            old = i;
        else
            for (size_t j = 0; j < camera.keys.size(); ++j)
                if (std::abs(camera.keys[j].time - time) < SEQUENCER::kShotPoseKeyEpsilon) {
                    old = j;
                    break;
                }
        auto pose = old < camera.keys.size() ? camera.keys[old] : SEQUENCER::EvaluateShotPose(resolved, time);
        if (old == camera.keys.size())
            pose.reference = {};
        pose.time = time;
        for (unsigned c = 0; c < 4; ++c) {
            if (i >= curves[c].keys.size())
                continue;
            const auto& key = curves[c].keys[i];
            auto oldKey = old < before[c].keys.size() ? before[c].keys[old] : key;
            oldKey.time = key.time;
            if (old < camera.keys.size() && key == oldKey)
                continue;
            float& value = c == 0 ? pose.position.x : c == 1 ? pose.position.y : c == 2 ? pose.position.z : pose.fov;
            value = key.value + (pose.reference.IsValid() ? value - oldKey.value : 0);
            float& in = c == 0   ? pose.inTangent.x
                        : c == 1 ? pose.inTangent.y
                        : c == 2 ? pose.inTangent.z
                                 : pose.inFovTangent;
            float& out = c == 0   ? pose.outTangent.x
                         : c == 1 ? pose.outTangent.y
                         : c == 2 ? pose.outTangent.z
                                  : pose.outFovTangent;
            in = key.inSlope;
            out = key.outSlope;
            pose.customTangents |= 1u << c;
            pose.curveShapes[c] = key.shape;
            pose.curveInterpolations[c] = key.interpolation;
        }
        edited.keys.push_back(pose);
    }
    camera = std::move(edited);
    SEQUENCER::NormalizeShotCamera(camera);
}
uint64_t SplitSequenceShot(CinematicSequence& sequence, uint64_t shotId, float sequenceTime) {
    auto& clips = sequence.cameraCutTrack.clips;
    const auto found = std::find_if(clips.begin(), clips.end(), [=](const auto& clip) { return clip.id == shotId; });
    if (found == clips.end() || !std::isfinite(sequenceTime))
        return 0;
    const float at = sequenceTime - found->startTimeSeconds;
    if (at < SEQUENCER::kMinCameraCutClipDurationSeconds ||
        found->durationSeconds - at < SEQUENCER::kMinCameraCutClipDurationSeconds)
        return 0;
    // 遷移の途中では前片段の画を参照するため、そこで分割して境界を増やさない。
    if (found->transition.mode == SEQUENCER::CameraCutTransitionMode::EaseInOut &&
        at < found->transition.durationSeconds)
        return 0;
    auto second = *found;
    second.id = SEQUENCER::AllocateCameraCutClipId(sequence.cameraCutTrack);
    second.startTimeSeconds = sequenceTime;
    second.durationSeconds -= at;
    second.sourceOffsetSeconds += at;
    second.transition = {};
    second.camera.name += " 2";
    found->durationSeconds = at;
    const auto id = second.id;
    clips.push_back(std::move(second));
    return id;
}
uint64_t DuplicateSequenceShot(CinematicSequence& sequence, uint64_t shotId) {
    auto& clips = sequence.cameraCutTrack.clips;
    const auto found = std::find_if(clips.begin(), clips.end(), [=](const auto& clip) { return clip.id == shotId; });
    if (found == clips.end())
        return 0;
    auto copy = *found;
    copy.id = SEQUENCER::AllocateCameraCutClipId(sequence.cameraCutTrack);
    copy.camera.name += " Copy";
    const float end = found->startTimeSeconds + found->durationSeconds;
    float latest = 0;
    bool occupied = false;
    for (const auto& other : clips) {
        latest = (std::max)(latest, other.startTimeSeconds + other.durationSeconds);
        occupied |= other.id != found->id && other.startTimeSeconds < end + copy.durationSeconds &&
                    other.startTimeSeconds + other.durationSeconds > end;
    }
    copy.startTimeSeconds = occupied ? latest : end;
    sequence.durationSeconds = (std::max)(sequence.durationSeconds, copy.startTimeSeconds + copy.durationSeconds);
    const auto id = copy.id;
    clips.push_back(std::move(copy));
    return id;
}
SequenceKeyReduction ReduceSequenceShotKeys(CinematicSequence& sequence, std::optional<uint64_t> shotId,
                                            const SEQUENCER::ShotKeyTolerance& tolerance) {
    SequenceKeyReduction result;
    result.found = !shotId.has_value();
    for (auto& clip : sequence.cameraCutTrack.clips) {
        if (shotId && clip.id != *shotId)
            continue;
        result.found = true;
        ShotKeyReductionEntry entry;
        entry.shotId = clip.id;
        entry.name = clip.camera.name;
        entry.reduction = SEQUENCER::ReduceShotPoseKeys(clip.camera, tolerance);
        result.keysBefore += entry.reduction.keysBefore;
        result.keysAfter += entry.reduction.keysAfter;
        result.error.positionMillimeters =
            (std::max)(result.error.positionMillimeters, entry.reduction.error.positionMillimeters);
        result.error.angleDegrees = (std::max)(result.error.angleDegrees, entry.reduction.error.angleDegrees);
        result.error.fovDegrees = (std::max)(result.error.fovDegrees, entry.reduction.error.fovDegrees);
        result.shots.push_back(std::move(entry));
    }
    return result;
}

std::string DescribeSequenceKeyReduction(const SequenceKeyReduction& reduction) {
    using SEQUENCER::ShotKeyReductionSkip;
    // 編集器の状態欄とエージェントの回執が同じ文を使う。言語は編集器の表示言語に従う（cine.documentUpdated と同じ扱い）。
    const auto format = [](const char* key, auto... arguments) {
        char text[320];
        std::snprintf(text, sizeof(text), TEXT::Localize(key).c_str(), arguments...);
        return std::string(text);
    };
    const auto reason = [](ShotKeyReductionSkip skip) -> const std::string& {
        static const std::string none;
        switch (skip) {
        case ShotKeyReductionSkip::TooFewKeys: return TEXT::Localize("cine.reduceSkipTooFew");
        case ShotKeyReductionSkip::SharedReference: return TEXT::Localize("cine.reduceSkipShared");
        case ShotKeyReductionSkip::NoGain: return TEXT::Localize("cine.reduceSkipNoGain");
        case ShotKeyReductionSkip::OverTolerance: return TEXT::Localize("cine.reduceSkipOverTolerance");
        case ShotKeyReductionSkip::None: break;
        }
        return none;
    };
    const auto errorText = [&](const SEQUENCER::ShotPoseError& error) {
        return format("cine.reduceError", static_cast<double>(error.positionMillimeters),
                      static_cast<double>(error.angleDegrees), static_cast<double>(error.fovDegrees));
    };
    if (reduction.shots.empty())
        return TEXT::Localize(reduction.found ? "cine.reduceNoShots" : "cine.reduceShotNotFound");
    if (reduction.shots.size() == 1) {
        const auto& entry = reduction.shots.front();
        if (entry.reduction.skipped != ShotKeyReductionSkip::None)
            return format("cine.reduceSingleSkipped", static_cast<int>(entry.reduction.keysBefore),
                          reason(entry.reduction.skipped).c_str());
        return format("cine.reduceSingleDone", static_cast<int>(entry.reduction.keysBefore),
                      static_cast<int>(entry.reduction.keysAfter), errorText(entry.reduction.error).c_str());
    }
    std::string text = format("cine.reduceMultiHead", static_cast<int>(reduction.shots.size()));
    for (size_t i = 0; i < reduction.shots.size(); ++i) {
        const auto& entry = reduction.shots[i];
        if (i)
            text += TEXT::Localize("cine.reduceListSeparator");
        text += entry.name + " " + std::to_string(entry.reduction.keysBefore) + " → " +
                std::to_string(entry.reduction.keysAfter);
        if (entry.reduction.skipped != ShotKeyReductionSkip::None)
            text += format("cine.reduceEntrySkipped", reason(entry.reduction.skipped).c_str());
    }
    return text + format("cine.reduceMultiTotal", static_cast<int>(reduction.keysBefore),
                         static_cast<int>(reduction.keysAfter), errorText(reduction.error).c_str());
}
} // namespace HIKARI::EDITOR
