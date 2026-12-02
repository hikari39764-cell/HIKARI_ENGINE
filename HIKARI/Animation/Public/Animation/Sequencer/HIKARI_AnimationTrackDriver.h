#pragma once

#include <string>
#include <vector>

#include <json.hpp>

#include "Scene/HIKARI_SceneObjectId.h"
#include "Scene/Sequencer/Runtime/HIKARI_SequenceTrackDriver.h"

namespace HIKARI {
class World;
class ModelAsset;
} // namespace HIKARI

namespace HIKARI::SEQUENCER {
// 动画轨を動かす：時刻の片段の動画を、結んだ物体の Animator の遮罩姿勢層として毎フレーム置き直す（混合時間は 0）。
// 片段の外では層を外す。Play と編集器のプレビューで同じ駆動器を使う。
// 編集器のプレビューでは、触った Animator の評価を開き、下層に再生中の片段が無ければ今の片段を止めた下層として
// 置く（下層が無いと遮罩層は効かない）。止まったら評価の開閉と下層を触る前の状態へ戻す。Play では下層に触らない。
class AnimationTrackDriver final : public ISequenceTrackDriver {
public:
    explicit AnimationTrackDriver(World& world);
    std::string_view GetDriverId() const noexcept override { return "AnimationTrack"; }
    void OnSequenceStarted(const SequencePlaybackInstanceView& instance) override;
    void Validate(const SequencePlaybackInstanceView& instance,
                  std::vector<SequencePlaybackDiagnostic>& diagnostics) const override;
    void Evaluate(const SequencePlaybackInstanceView& instance, const SequenceEvaluationContext& context) override;
    void OnSequenceStopped(SequencePlaybackHandle handle, SequenceStopReason reason) override;
    void Reset() override;

private:
    struct Touched {
        SceneObjectId object{};
        uint64_t trackId = 0;
        bool restore = true;
        // 最後に置いた層の片段名（空なら層を置いていない）。戻す時、別の仕組みが置き替えた層には触らない。
        std::string layerClip;
        // プレビューで評価・下層を変えた時の元の状態。
        bool previewPrepared = false;
        bool originalEvaluation = true;
        bool baseReplaced = false;
        nlohmann::json originalAnimator;
    };
    struct InstanceState {
        SequencePlaybackHandle handle{};
        bool preview = false;
        std::vector<Touched> touched;
        // 一度だけ警告した片段（轨 id << 32 | 片段 id）。
        std::vector<uint64_t> warned;
    };
    void Restore(InstanceState& state);
    World& world_;
    std::vector<InstanceState> states_;
};
} // namespace HIKARI::SEQUENCER
