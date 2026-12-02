#pragma once

#include <cstddef>

#include "Scene/Sequencer/Tracks/HIKARI_ShotPresentation.h"

namespace HIKARI::SEQUENCER {

// 姿勢键の精簡（UE Sequencer の Reduce Keys、Maya の Simplify Curve に当たる）。逐フレームで焼いた键を、誤差の上限の中で
// 人が触れる少数の键に置き換える。評価は EvaluateShotPose そのもので、補間は別に書かない。
struct ShotKeyTolerance {
    float positionMillimeters = 2.0f;
    float angleDegrees = 0.05f;
    float fovDegrees = 0.05f;
};

// 二つの镜头の姿勢の差（位置はメートルの値を mm にして、向きは回転の角度、画角は縦の度数）。
struct ShotPoseError {
    float positionMillimeters = 0.0f;
    float angleDegrees = 0.0f;
    float fovDegrees = 0.0f;
    bool Within(const ShotKeyTolerance& tolerance) const noexcept {
        return positionMillimeters <= tolerance.positionMillimeters && angleDegrees <= tolerance.angleDegrees &&
               fovDegrees <= tolerance.fovDegrees;
    }
};

// 精簡しなかった理由。
enum class ShotKeyReductionSkip {
    None,
    TooFewKeys,      // 键が 3 つ未満
    SharedReference, // 共有機位（reference）を持つ键がある
    NoGain,          // 上限の中では键を減らせない
    OverTolerance,   // 近すぎる键の組があり、上限に収められない
};
const char* ToString(ShotKeyReductionSkip skip) noexcept;

struct ShotKeyReduction {
    size_t keysBefore = 0;
    size_t keysAfter = 0;
    // 参照サンプル（元の键の時刻と、その間の中点など）での最大誤差。
    ShotPoseError error{};
    ShotKeyReductionSkip skipped = ShotKeyReductionSkip::None;
    bool Changed() const noexcept { return keysAfter != keysBefore; }
};

// shot.keys を精簡する。首尾と Hold（跳びの点）は残し、残りは「今の結果で最も誤差の大きい参照サンプルに键を足す」ことを
// 全サンプルが上限に収まるまで繰り返す。足した键は Spline か元の補間（少なく済む方）。減らせなければ変えない。
// 共有機位（reference）を持つ键がある镜头は触らない。
ShotKeyReduction ReduceShotPoseKeys(ShotCamera& shot, const ShotKeyTolerance& tolerance = {});

// 二つの镜头の姿勢の差の最大値（EvaluateShotPose で [fromSeconds, toSeconds] を stepSeconds ごと、終点も含めて測る）。
ShotPoseError MeasureShotPoseError(const ShotCamera& original, const ShotCamera& reduced, float fromSeconds,
                                   float toSeconds, float stepSeconds);

// 二つの姿勢の差。
ShotPoseError ShotPoseDifference(const ShotPose& a, const ShotPose& b) noexcept;

} // namespace HIKARI::SEQUENCER
