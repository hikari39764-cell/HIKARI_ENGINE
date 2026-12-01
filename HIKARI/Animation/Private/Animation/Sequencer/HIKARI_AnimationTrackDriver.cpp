#include "Animation/Sequencer/HIKARI_AnimationTrackDriver.h"

#include <algorithm>
#include <cmath>

#include "Animation/Components/HIKARI_AnimatorComponent.h"
#include "Core/HIKARI_Logger.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "Scene/Animation/HIKARI_AnimationClipSampler.h"
#include "Scene/Components/Rendering/Model/HIKARI_ModelComponent.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"
#include "Scene/Sequencer/Tracks/HIKARI_AnimationTrack.h"

namespace HIKARI::SEQUENCER {
namespace {
// 骨格全体の根：親の無い節点のうち、下に最も多くの節点を持つもの。
std::string WholeSkeletonRoot(const ModelAsset& model) {
    const size_t count = model.nodes.size();
    std::vector<size_t> below(count, 0u);
    for (size_t index = 0; index < count; ++index) {
        int cursor = static_cast<int>(index);
        for (size_t step = 0; step <= count; ++step) {
            const int parent = model.nodes[static_cast<size_t>(cursor)].parent;
            if (parent < 0 || static_cast<size_t>(parent) >= count)
                break;
            cursor = parent;
        }
        ++below[static_cast<size_t>(cursor)];
    }
    size_t best = count;
    for (size_t index = 0; index < count; ++index)
        if (model.nodes[index].parent < 0 && (best == count || below[index] > below[best]))
            best = index;
    return best < count ? model.nodes[best].name : std::string{};
}

uint64_t WarnKey(uint64_t trackId, uint64_t clipId) noexcept { return (trackId << 32u) ^ clipId; }
} // namespace

AnimationTrackDriver::AnimationTrackDriver(World& world) : world_(world) {}

void AnimationTrackDriver::OnSequenceStarted(const SequencePlaybackInstanceView& instance) {
    InstanceState state;
    state.handle = instance.handle;
    states_.push_back(std::move(state));
}

void AnimationTrackDriver::Validate(const SequencePlaybackInstanceView& instance,
                                    std::vector<SequencePlaybackDiagnostic>& diagnostics) const {
    if (!instance.asset)
        return;
    const auto& sequence = instance.asset->sequence;
    std::string error;
    if (!ValidateAnimationTracks(sequence.animationTracks, sequence.bindings, error))
        diagnostics.push_back({SequenceDiagnosticSeverity::Error, "InvalidAnimationTrack", "AnimationTrack", error});
    for (const auto& track : sequence.animationTracks) {
        if (!track.enabled || track.clips.empty())
            continue;
        SceneObjectId objectId;
        const GameObject* object =
            instance.bindings && instance.bindings->Resolve(sequence.bindings, track.targetBinding, objectId)
                ? world_.FindObject(objectId)
                : nullptr;
        if (!object || !object->GetComponent<AnimatorComponent>() || !object->GetComponent<ModelComponent>())
            diagnostics.push_back({SequenceDiagnosticSeverity::Warning, "AnimationTrackTargetMissing", "AnimationTrack",
                                   "Animation track target has no Animator or model: " + track.name,
                                   track.targetBinding});
    }
}

void AnimationTrackDriver::Evaluate(const SequencePlaybackInstanceView& instance,
                                    const SequenceEvaluationContext& context) {
    const auto found = std::find_if(states_.begin(), states_.end(),
                                    [&](const InstanceState& state) { return state.handle == instance.handle; });
    if (found == states_.end() || !instance.asset || !instance.bindings)
        return;
    InstanceState& state = *found;
    state.preview = context.IsPreview();
    const auto& sequence = instance.asset->sequence;
    // 姿勢の層は引擎の動画の更新（world.Update）が次のフレームに読むので、再生中は一歩先の時刻で片段を求める
    // （镜头と同じフレームに姿勢を合わせる）。止まっている時と跳んだ時は今の時刻そのもの。
    const bool advancing = context.playing && !context.IsDiscontinuous();
    const float lookTime = advancing
                               ? context.currentTimeSeconds + (context.currentTimeSeconds - context.previousTimeSeconds)
                               : context.currentTimeSeconds;
    for (const auto& track : sequence.animationTracks) {
        SceneObjectId objectId;
        if (!instance.bindings->Resolve(sequence.bindings, track.targetBinding, objectId))
            continue;
        GameObject* object = world_.FindObject(objectId);
        AnimatorComponent* animator = object ? object->GetComponent<AnimatorComponent>() : nullptr;
        const ModelComponent* model = object ? object->GetComponent<ModelComponent>() : nullptr;
        const ModelAsset* asset = model ? model->GetModelAsset() : nullptr;
        if (!animator || !asset)
            continue;
        auto touched = std::find_if(state.touched.begin(), state.touched.end(),
                                    [&](const Touched& t) { return t.object == objectId; });
        if (touched == state.touched.end()) {
            Touched entry;
            entry.object = objectId;
            entry.trackId = track.id;
            state.touched.push_back(std::move(entry));
            touched = std::prev(state.touched.end());
        }
        touched->restore = track.restoreOnStop;
        if (state.preview && !touched->previewPrepared) {
            // 編集態の Animator は評価が閉じていることがある。プレビューの間だけ開く。
            touched->previewPrepared = true;
            touched->originalEvaluation = animator->IsRuntimeEvaluationEnabled();
            animator->SetRuntimeEvaluationEnabled(true);
        }
        const auto clearLayer = [&] {
            if (!touched->layerClip.empty() && animator->GetMaskedPoseLayer().active &&
                animator->GetMaskedPoseLayer().clip.fallbackName == touched->layerClip)
                animator->ClearMaskedPoseLayer(0.0f);
            touched->layerClip.clear();
        };
        const AnimationTrackClip* clip = track.enabled ? FindAnimationTrackClip(track, lookTime) : nullptr;
        if (!clip) {
            clearLayer();
            continue;
        }
        const AnimationClip* source = asset->FindAnimationClip(clip->clipName);
        const auto warnOnce = [&](const std::string& message) {
            const uint64_t key = WarnKey(track.id, clip->id);
            if (std::find(state.warned.begin(), state.warned.end(), key) != state.warned.end())
                return;
            state.warned.push_back(key);
            HIKARI_LOG_WARN("[Sequence][AnimationTrack] " + message);
        };
        if (!source || !(source->durationSec > 0.0f)) {
            warnOnce("clip not found on the model: " + clip->clipName + " (track " + track.name + ")");
            clearLayer();
            continue;
        }
        if (state.preview && !touched->baseReplaced &&
            ANIMATION::ResolveAnimationClip(*asset, animator->GetClipReference()) == nullptr) {
            // 下層に再生中の片段が無いと遮罩の層は効かない。今の片段を止めた下層として置き、終わったら元へ戻す。
            animator->Serialize(touched->originalAnimator);
            touched->baseReplaced = true;
            animator->Play(clip->clipName, false, true);
            animator->Pause();
        }
        const float length = source->durationSec;
        const float normalized = std::clamp(AnimationClipSourceSeconds(*clip, lookTime, length) / length, 0.0f, 1.0f);
        const float weight = AnimationClipWeight(*clip, lookTime);
        const std::string mask = clip->maskRoot.empty() ? WholeSkeletonRoot(*asset) : clip->maskRoot;
        // 毎フレーム置き直すので層の混合時間は 0（正にすると毎回 0 から混ぜ直して基準姿勢へ崩れる）。
        if (!animator->SetMaskedPoseLayerResolved(clip->clipName, mask, normalized, weight, 0.0f, *asset)) {
            warnOnce("mask root not found: " + mask + " (track " + track.name + ")");
            clearLayer();
            continue;
        }
        touched->layerClip = animator->GetMaskedPoseLayer().active ? clip->clipName : std::string{};
    }
}

void AnimationTrackDriver::Restore(InstanceState& state) {
    for (auto& touched : state.touched) {
        GameObject* object = world_.FindObject(touched.object);
        AnimatorComponent* animator = object ? object->GetComponent<AnimatorComponent>() : nullptr;
        if (!animator)
            continue;
        // Play で「最後の姿勢を残す」轨は層を外さない。編集器のプレビューは必ず外す。
        if ((touched.restore || state.preview) && !touched.layerClip.empty() && animator->GetMaskedPoseLayer().active &&
            animator->GetMaskedPoseLayer().clip.fallbackName == touched.layerClip)
            animator->ClearMaskedPoseLayer(0.0f);
        if (touched.baseReplaced)
            animator->Deserialize(touched.originalAnimator);
        if (touched.previewPrepared)
            animator->SetRuntimeEvaluationEnabled(touched.originalEvaluation);
    }
    state.touched.clear();
}

void AnimationTrackDriver::OnSequenceStopped(SequencePlaybackHandle handle, SequenceStopReason) {
    for (auto& state : states_)
        if (state.handle == handle)
            Restore(state);
    std::erase_if(states_, [&](const InstanceState& state) { return state.handle == handle; });
}

void AnimationTrackDriver::Reset() {
    for (auto& state : states_)
        Restore(state);
    states_.clear();
}
} // namespace HIKARI::SEQUENCER
