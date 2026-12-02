#pragma once
#include <optional>
#include <string>
#include <vector>

#include "Scene/HIKARI_CinematicSequence.h"
#include "Scene/Sequencer/Tracks/HIKARI_ShotKeyReduction.h"

namespace HIKARI::EDITOR {
// UI と操作入口が使う素材編集。分割は評価曲線を変更せず、同一素材の再生区間だけを分ける。
// 解決済みの曲線を同じ参照原本へ戻す。非対象軸と回転は保持する。
void ApplyResolvedShotPoseCurves(SEQUENCER::ShotCamera& camera, const SEQUENCER::ShotCamera& resolved,
                                 const std::array<ScalarCurve, 4>& curves);
uint64_t SplitSequenceShot(CinematicSequence& sequence, uint64_t shotId, float sequenceTime);
uint64_t DuplicateSequenceShot(CinematicSequence& sequence, uint64_t shotId);

// 镜头の姿勢键の精簡（编辑器の按钮と cinematics.edit の reduce_keys が同じ入口）。shotId を省くと全镜头。
struct ShotKeyReductionEntry {
    uint64_t shotId = 0;
    std::string name;
    SEQUENCER::ShotKeyReduction reduction;
};
struct SequenceKeyReduction {
    std::vector<ShotKeyReductionEntry> shots;
    size_t keysBefore = 0;
    size_t keysAfter = 0;
    SEQUENCER::ShotPoseError error{};
    bool found = true; // shotId を指定した時、その镜头があったか
};
SequenceKeyReduction ReduceSequenceShotKeys(CinematicSequence& sequence, std::optional<uint64_t> shotId,
                                            const SEQUENCER::ShotKeyTolerance& tolerance);
// 「299 → 23 个关键帧，最大误差 1.2 mm / 0.03° / 0.00°」の一行（全镜头なら镜头ごとの前後の数を並べる）。
std::string DescribeSequenceKeyReduction(const SequenceKeyReduction& reduction);
} // namespace HIKARI::EDITOR
