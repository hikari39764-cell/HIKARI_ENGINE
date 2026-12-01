#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Scene/Sequencer/HIKARI_SequenceBinding.h"

namespace HIKARI::SEQUENCER {
// 动画轨：結んだ物体の Animator に、時間轴の片段で動画（模型資産の動画片段）を重ねる。引擎が Play と編集器の
// プレビューで同じように動かす（遮罩姿勢層を毎フレーム置き直す）。片段の外ではその層を外す。
// 一つの結び先に動画轨は一本だけ。同じ轨の片段は重ならない。
struct AnimationTrackClip {
    uint64_t id = 1;
    // 模型資産の動画片段の名前。
    std::string clipName;
    // 演出の時刻（資産時間）での置き場所。
    float startSeconds = 0.0f;
    float durationSeconds = 1.0f;
    // 素材の中の起点（秒）。片段の左端を切ると、内容が滑らないようにこれも動く。
    float clipStartSeconds = 0.0f;
    // 素材を進める速さ（演出の 1 秒で素材を何秒進めるか）。
    float playRate = 1.0f;
    // 素材の終わりで頭へ戻る。偽なら最後の姿勢のまま。
    bool loop = false;
    // 重ねる骨の根。空なら骨格全体（模型の根）。
    std::string maskRoot;
    float weight = 1.0f;
    // 片段の頭と尾で重みを 0 から上げる・0 へ下げる時間（線形）。
    float blendInSeconds = 0.0f;
    float blendOutSeconds = 0.0f;
};

struct AnimationTrack {
    uint64_t id = 1;
    std::string name = "Animation";
    bool enabled = true;
    SequenceBindingId targetBinding{};
    // 止まった時に層を外す。偽なら Play では最後の姿勢の層を残す（編集器のプレビューは常に外す）。
    bool restoreOnStop = true;
    std::vector<AnimationTrackClip> clips;
};

inline constexpr size_t kMaximumAnimationTracks = 64u;
inline constexpr size_t kMaximumAnimationTrackClips = 256u;
inline constexpr float kMinimumAnimationPlayRate = 0.01f;
inline constexpr float kMaximumAnimationPlayRate = 16.0f;
inline constexpr size_t kMaximumAnimationNameBytes = 255u;

// 片段を開始の順に並べる。
void NormalizeAnimationTracks(std::vector<AnimationTrack>& tracks);
// 欄の範囲、id の重複、結び先（bindings にあること・一本だけ）、同じ轨の片段の重なりを調べる。
bool ValidateAnimationTracks(const std::vector<AnimationTrack>& tracks, const SequenceBindingTable& bindings,
                             std::string& error);
float GetAnimationTracksContentEnd(const std::vector<AnimationTrack>& tracks) noexcept;
// 資産時刻 seconds を含む片段（[start, start+duration)）。無ければ null。
const AnimationTrackClip* FindAnimationTrackClip(const AnimationTrack& track, float seconds) noexcept;
// 片段の素材の中の時刻（秒）。clipLengthSeconds が 0 以下なら折り返し・丸めをしない。
float AnimationClipSourceSeconds(const AnimationTrackClip& clip, float seconds, float clipLengthSeconds) noexcept;
// 片段の重み（weight × 混入・混出の線形の斜面）。
float AnimationClipWeight(const AnimationTrackClip& clip, float seconds) noexcept;
} // namespace HIKARI::SEQUENCER
