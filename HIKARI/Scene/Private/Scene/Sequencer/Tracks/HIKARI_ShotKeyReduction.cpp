#include "Scene/Sequencer/Tracks/HIKARI_ShotKeyReduction.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>
#include <vector>

namespace HIKARI::SEQUENCER {
namespace {
constexpr float kDegrees = 180.0f / std::numbers::pi_v<float>;

struct Sample {
    float time = 0.0f;
    ShotPose reference;
};

struct Entry {
    ShotPose pose;
    // 首尾と Hold の点（跳びの前後）。消さない。
    bool forced = false;
};

float Ratio(const ShotPoseError& error, const ShotKeyTolerance& tolerance) {
    return (std::max)({error.positionMillimeters / (std::max)(tolerance.positionMillimeters, 1.0e-4f),
                       error.angleDegrees / (std::max)(tolerance.angleDegrees, 1.0e-5f),
                       error.fovDegrees / (std::max)(tolerance.fovDegrees, 1.0e-5f)});
}

ShotPoseError Maximum(const ShotPoseError& a, const ShotPoseError& b) {
    return {(std::max)(a.positionMillimeters, b.positionMillimeters), (std::max)(a.angleDegrees, b.angleDegrees),
            (std::max)(a.fovDegrees, b.fovDegrees)};
}

// 参照サンプル：元の键の時刻と、隣り合う键の間を 4 等分した点（中点と 1/4、3/4）。足した键が元の键の中点に乗ると、
// 中点だけでは键と键の間の食い違い（接線のはみ出し）を見逃す。键の間が 1/30 秒より長い（焼いていない）所は 1/60 秒刻み。
std::vector<float> SampleTimes(const std::vector<ShotPose>& keys) {
    std::vector<float> times;
    for (size_t i = 0; i < keys.size(); ++i) {
        times.push_back(keys[i].time);
        if (i + 1 == keys.size())
            break;
        const float from = keys[i].time, span = keys[i + 1].time - from;
        const int parts = span > 1.0f / 30.0f ? std::clamp(static_cast<int>(std::ceil(span * 60.0f)), 4, 32) : 4;
        for (int part = 1; part < parts; ++part)
            times.push_back(from + span * static_cast<float>(part) / static_cast<float>(parts));
    }
    return times;
}

void SetKeys(ShotCamera& work, const std::vector<Entry>& entries) {
    work.keys.clear();
    work.keys.reserve(entries.size());
    for (const auto& entry : entries)
        work.keys.push_back(entry.pose);
}

struct Evaluation {
    ShotPoseError maximum{};
    size_t worst = static_cast<size_t>(-1);
    float worstRatio = 1.0f;
};

// 今の键での全サンプルの誤差。worst は上限を越えた中で最も大きい比のサンプル（無ければ npos）。键の時刻のすぐ近くの
// サンプルは足しても同じ键になるので除く。
Evaluation Evaluate(const ShotCamera& work, const std::vector<Sample>& samples, const ShotKeyTolerance& tolerance) {
    Evaluation result;
    for (size_t index = 0; index < samples.size(); ++index) {
        const auto error = ShotPoseDifference(samples[index].reference, EvaluateShotPose(work, samples[index].time));
        result.maximum = Maximum(result.maximum, error);
        const float ratio = Ratio(error, tolerance);
        if (ratio <= result.worstRatio)
            continue;
        const auto next = std::lower_bound(work.keys.begin(), work.keys.end(), samples[index].time,
                                           [](const ShotPose& key, float time) { return key.time < time; });
        const bool nearKey = (next != work.keys.end() && std::abs(next->time - samples[index].time) <
                                                             kShotPoseKeyEpsilon * 2.0f) ||
                             (next != work.keys.begin() &&
                              std::abs(std::prev(next)->time - samples[index].time) < kShotPoseKeyEpsilon * 2.0f);
        if (nearKey)
            continue;
        result.worst = index;
        result.worstRatio = ratio;
    }
    return result;
}

// 足す键：その時刻の元の姿勢をそのまま（接線や曲線の形は持たせない）。
ShotPose InsertedKey(const Sample& sample, ShotInterpolation interpolation) {
    ShotPose key = sample.reference;
    key.time = sample.time;
    key.rotation = MATH::NormalizeQ(key.rotation);
    key.reference = {};
    key.inTangent = {};
    key.outTangent = {};
    key.inFovTangent = 0.0f;
    key.outFovTangent = 0.0f;
    key.customTangents = 0;
    key.curveShapes = {};
    key.curveInterpolations = {};
    key.interpolation = interpolation;
    return key;
}

// 一つの足し方（insertedMode が null なら元の補間を引き継ぐ）で精簡した键。減らせなければ空。
std::vector<ShotPose> ReduceWith(const ShotCamera& source, const std::vector<Sample>& samples,
                                 const ShotKeyTolerance& tolerance, const ShotInterpolation* insertedMode,
                                 ShotPoseError& outError) {
    const auto& keys = source.keys;
    std::vector<Entry> entries;
    for (size_t i = 0; i < keys.size(); ++i) {
        const bool afterHold = i > 0 && keys[i - 1].interpolation == ShotInterpolation::Hold;
        if (i == 0 || i + 1 == keys.size() || keys[i].interpolation == ShotInterpolation::Hold || afterHold)
            entries.push_back({keys[i], true});
    }
    ShotCamera work = source;
    work.timing = {};
    work.motion.clear();
    SetKeys(work, entries);
    // 足す：最も誤差の大きいサンプルの時刻に、元の曲線の値を持つ键を置く。
    for (;;) {
        const auto evaluation = Evaluate(work, samples, tolerance);
        if (evaluation.worst == static_cast<size_t>(-1)) {
            outError = evaluation.maximum;
            break;
        }
        if (entries.size() >= keys.size())
            return {};
        const Sample& sample = samples[evaluation.worst];
        ShotInterpolation mode = ShotInterpolation::Spline;
        if (insertedMode != nullptr)
            mode = *insertedMode;
        else {
            const auto original = std::upper_bound(keys.begin(), keys.end(), sample.time,
                                                   [](float time, const ShotPose& key) { return time < key.time; });
            mode = original == keys.begin() ? keys.front().interpolation : std::prev(original)->interpolation;
            if (mode == ShotInterpolation::Hold)
                mode = ShotInterpolation::Linear;
        }
        const auto at = std::upper_bound(entries.begin(), entries.end(), sample.time,
                                         [](float time, const Entry& entry) { return time < entry.pose.time; });
        // Hold の键の手前は直線でつなぐ（Spline の接線は隣の键の差で決まり、跳びの大きさを拾ってはみ出す）。
        if (at != entries.end() && at->pose.interpolation == ShotInterpolation::Hold)
            mode = ShotInterpolation::Linear;
        entries.insert(at, Entry{InsertedKey(sample, mode), false});
        SetKeys(work, entries);
    }
    // 引く：足したことで要らなくなった键を、全サンプルが上限に収まるうちに外す（DP の貪欲な足し方が残す余り）。
    for (bool removed = true; removed;) {
        removed = false;
        for (size_t i = 1; i + 1 < entries.size(); ++i) {
            if (entries[i].forced)
                continue;
            auto trial = entries;
            trial.erase(trial.begin() + static_cast<ptrdiff_t>(i));
            SetKeys(work, trial);
            const auto check = Evaluate(work, samples, tolerance);
            if (check.worst == static_cast<size_t>(-1) && check.maximum.Within(tolerance)) {
                entries = std::move(trial);
                outError = check.maximum;
                removed = true;
                --i;
            }
        }
        SetKeys(work, entries);
    }
    std::vector<ShotPose> result;
    result.reserve(entries.size());
    for (const auto& entry : entries)
        result.push_back(entry.pose);
    return result;
}
} // namespace

const char* ToString(ShotKeyReductionSkip skip) noexcept {
    switch (skip) {
    case ShotKeyReductionSkip::TooFewKeys: return "too_few_keys";
    case ShotKeyReductionSkip::SharedReference: return "shared_reference";
    case ShotKeyReductionSkip::NoGain: return "no_gain";
    case ShotKeyReductionSkip::OverTolerance: return "over_tolerance";
    case ShotKeyReductionSkip::None: break;
    }
    return "none";
}

ShotPoseError ShotPoseDifference(const ShotPose& a, const ShotPose& b) noexcept {
    ShotPoseError error;
    error.positionMillimeters = MATH::Length(a.position - b.position) * 1000.0f;
    // 角度は b * a⁻¹ の ベクトル部と w から atan2 で求める（acos は微小な角度で float の桁が足りない）。
    const MATH::Quat relative = MATH::MultiplyQ(b.rotation, {-a.rotation.x, -a.rotation.y, -a.rotation.z, a.rotation.w});
    const float vector = std::sqrt(relative.x * relative.x + relative.y * relative.y + relative.z * relative.z);
    error.angleDegrees = 2.0f * std::atan2(vector, std::abs(relative.w)) * kDegrees;
    error.fovDegrees = std::abs(a.fov - b.fov);
    return error;
}

ShotPoseError MeasureShotPoseError(const ShotCamera& original, const ShotCamera& reduced, float fromSeconds,
                                   float toSeconds, float stepSeconds) {
    ShotPoseError maximum;
    const float span = (std::max)(0.0f, toSeconds - fromSeconds);
    const int count = stepSeconds > 0.0f ? static_cast<int>(std::ceil(span / stepSeconds)) : 0;
    for (int index = 0; index <= count; ++index) {
        const float time = index == count ? toSeconds : fromSeconds + stepSeconds * static_cast<float>(index);
        maximum = Maximum(maximum, ShotPoseDifference(EvaluateShotPose(original, time), EvaluateShotPose(reduced, time)));
    }
    return maximum;
}

ShotKeyReduction ReduceShotPoseKeys(ShotCamera& shot, const ShotKeyTolerance& tolerance) {
    ShotKeyReduction result;
    result.keysBefore = result.keysAfter = shot.keys.size();
    if (shot.keys.size() < 3) {
        result.skipped = ShotKeyReductionSkip::TooFewKeys;
        return result;
    }
    for (const auto& key : shot.keys)
        if (key.reference.IsValid()) {
            result.skipped = ShotKeyReductionSkip::SharedReference;
            return result;
        }
    // 整えた写しで精簡し、できた時だけ書き戻す（減らせない镜头を整え直して変えない）。
    ShotCamera source = shot;
    NormalizeShotCamera(source);
    // 参照サンプル（元の姿勢）。
    std::vector<Sample> samples;
    for (const float time : SampleTimes(source.keys))
        samples.push_back({time, EvaluateShotPose(source, time)});
    const ShotInterpolation spline = ShotInterpolation::Spline;
    ShotPoseError splineError, inheritedError;
    auto withSpline = ReduceWith(source, samples, tolerance, &spline, splineError);
    auto inherited = ReduceWith(source, samples, tolerance, nullptr, inheritedError);
    const bool useSpline = !withSpline.empty() && (inherited.empty() || withSpline.size() <= inherited.size());
    auto& best = useSpline ? withSpline : inherited;
    const ShotPoseError error = useSpline ? splineError : inheritedError;
    if (best.empty() || best.size() >= source.keys.size()) {
        result.skipped = ShotKeyReductionSkip::NoGain;
        return result;
    }
    if (!error.Within(tolerance)) {
        result.skipped = ShotKeyReductionSkip::OverTolerance;
        return result;
    }
    shot.keys = std::move(best);
    NormalizeShotCamera(shot);
    result.keysAfter = shot.keys.size();
    result.error = error;
    return result;
}

} // namespace HIKARI::SEQUENCER
