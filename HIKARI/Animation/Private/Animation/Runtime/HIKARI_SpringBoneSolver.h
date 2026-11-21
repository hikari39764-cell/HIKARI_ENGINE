#pragma once

#include <cstdint>
#include <vector>

#include "Core/Math/HIKARI_Math3D.h"
#include "RenderContracts/Model/HIKARI_AnimationPose.h"

namespace HIKARI {
class ModelAsset;
}

namespace HIKARI::ANIMATION {

// 物体 1 つ分の摆動骨の状態。尾の位置は鎖の center の空間（center が無ければ世界空間）で持つ。模型が替わったら作り直す。
struct SpringBoneState {
    const ModelAsset* model = nullptr;
    uint64_t modelRevision = 0u;
    // 関節ごと（鎖の関節を順に並べた番号。各鎖の最後の関節の分は使わない）。
    std::vector<MATH::Vec3> currentTails{};
    std::vector<MATH::Vec3> previousTails{};
    float accumulatedSeconds = 0.0f;
};

// VRM 1.0 の摆動骨を固定歩み（1/60 秒、1 フレームに最大 4 歩。余りは次のフレームへ）で進め、関節の局所回転を
// inOutPose に書く。歩みの無いフレームも今の尾に合わせた回転を書く（止めても形は保つ）。objectWorld は物体の世界行列で、
// 重力・碰撞は世界空間で解く。摆動骨の無い模型や姿勢の節点数が合わない時は何もせず false。
bool SolveSpringBones(const ModelAsset& model, const MATH::Mat4& objectWorld, float deltaSeconds,
                      AnimationLocalPose& inOutPose, SpringBoneState& state);

} // namespace HIKARI::ANIMATION
