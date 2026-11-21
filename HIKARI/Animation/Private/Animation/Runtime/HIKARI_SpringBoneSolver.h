#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "Core/Math/HIKARI_Math3D.h"
#include "RenderContracts/Model/HIKARI_AnimationPose.h"

namespace HIKARI {
class ModelAsset;
}

namespace HIKARI::ANIMATION {

// 鎖ごとの実行時の調整（作者・項目コードの設定と、節点の表示から決まる）。止めた鎖は動画の姿勢のまま。
struct SpringChainControl {
    bool active = true;
    float stiffnessScale = 1.0f;
    float dragScale = 1.0f;
    float gravityScale = 1.0f;
};

// 物体 1 つ分の摆動骨の状態。尾の位置は鎖の center の空間（center が無ければ世界空間）で持つ。模型が替わった時、
// resetRevision が変わった時は作り直す。止めていた鎖は動き出す時に今の姿勢から始める。
struct SpringBoneState {
    const ModelAsset* model = nullptr;
    uint64_t modelRevision = 0u;
    uint64_t resetRevision = 0u;
    std::vector<uint8_t> chainActive{};
    // 関節ごと（鎖の関節を順に並べた番号。各鎖の最後の関節の分は使わない）。
    std::vector<MATH::Vec3> currentTails{};
    std::vector<MATH::Vec3> previousTails{};
    float accumulatedSeconds = 0.0f;
};

// VRM 1.0 の摆動骨を固定歩み（1/60 秒、1 フレームに最大 4 歩。余りは次のフレームへ）で進め、関節の局所回転を
// inOutPose に書く。歩みの無いフレームも今の尾に合わせた回転を書く（止めても形は保つ）。objectWorld は物体の世界行列で、
// 重力・碰撞は世界空間で解く。controls は鎖の並び（足りない鎖は既定）。resetRevision が前回と違えば尾を作り直す。
// 摆動骨の無い模型や姿勢の節点数が合わない時は何もせず false。
bool SolveSpringBones(const ModelAsset& model, const MATH::Mat4& objectWorld, float deltaSeconds,
                      std::span<const SpringChainControl> controls, uint64_t resetRevision,
                      AnimationLocalPose& inOutPose, SpringBoneState& state);

} // namespace HIKARI::ANIMATION
