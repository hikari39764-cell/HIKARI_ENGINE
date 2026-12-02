#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Style/HIKARI_EditorGlyphs.h"
#include "Editor/Style/HIKARI_EditorWidgets.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Scene/Components/Rendering/Model/HIKARI_ModelComponent.h"
#include "Scene/HIKARI_GameObject.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#if defined(HIKARI_WITH_EDITOR)
#include "imgui.h"
#endif

namespace HIKARI::EDITOR {
namespace {
#if defined(HIKARI_WITH_EDITOR)
bool InputString(const char* label, std::string& value, size_t maximumBytes, const char* hint = nullptr) {
    std::array<char, 256> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%s", value.c_str());
    const bool edited = hint ? ImGui::InputTextWithHint(label, hint, buffer.data(), buffer.size())
                             : ImGui::InputText(label, buffer.data(), buffer.size());
    if (!edited)
        return false;
    value = buffer.data();
    if (value.size() > maximumBytes)
        value.resize(maximumBytes);
    return true;
}

// 翻訳した表示名に ## 以降の識別子を付ける（同じ表示名の部品を区別する）。
std::string IdLabel(const char* key, const char* id) {
    return TEXT::Localize(key) + "##" + id;
}

// 場面の物体が Animator を持つか（場面の文書の部品の種類で見る）。
bool HasAnimator(const SceneObjectData& object) {
    return std::any_of(object.components.begin(), object.components.end(),
                       [](const SceneComponentData& component) { return component.type == "AnimatorComponent"; });
}
#endif

uint64_t NextAnimationClipId(const CinematicSequence& sequence) {
    // 片段の id は轨の中で一意なら良いが、時間轴の選択は id で見るので全ての轨で重ならないように振る。
    uint64_t id = 1;
    for (const auto& track : sequence.animationTracks)
        for (const auto& clip : track.clips)
            id = (std::max)(id, clip.id + 1);
    return id;
}

float SourceLength(const ModelAsset* model, const std::string& clipName) {
    const AnimationClip* clip = model ? model->FindAnimationClip(clipName) : nullptr;
    return clip && clip->durationSec > 0.0f ? clip->durationSec : 0.0f;
}
} // namespace

const ModelAsset* CinematicsWorkspaceController::BoundModelAsset(DocumentSceneBase& scene,
                                                                 const CinematicSequence& sequence,
                                                                 SEQUENCER::SequenceBindingId binding) const {
    SceneObjectId objectId;
    if (!previewBindings_.Resolve(sequence.bindings, binding, objectId))
        return nullptr;
    const GameObject* object = scene.GetWorld().FindObject(objectId);
    const ModelComponent* model = object ? object->GetComponent<ModelComponent>() : nullptr;
    return model ? model->GetModelAsset() : nullptr;
}

SEQUENCER::AnimationTrackClip* CinematicsWorkspaceController::SelectedAnimationClip(
    CinematicSequence& sequence, SEQUENCER::AnimationTrack** outTrack) {
    if (selectionKind_ != SelectionKind::Animation)
        return nullptr;
    for (auto& track : sequence.animationTracks)
        for (auto& clip : track.clips)
            if (clip.id == selectedId_) {
                if (outTrack)
                    *outTrack = &track;
                return &clip;
            }
    return nullptr;
}

bool CinematicsWorkspaceController::DrawAnimationTrackMenu(DocumentSceneBase& scene, CinematicSequence& sequence) {
    bool changed = false;
#if defined(HIKARI_WITH_EDITOR)
    if (IconTextButton(EditorGlyph::Add, TEXT::Localize("cine.animationTrack").c_str(), "addAnimationTrack"))
        ImGui::OpenPopup("animationTrackMenu");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", TEXT::Localize("cine.animationTrackAddTip").c_str());
    if (!ImGui::BeginPopup("animationTrackMenu"))
        return false;
    const auto create = [&](SEQUENCER::SequenceBindingId binding, const std::string& name) {
        for (const auto& track : sequence.animationTracks)
            if (track.targetBinding.value == binding.value) {
                // 一つの結び先に动画轨は一本だけ：既にあれば選ぶ。
                selectionKind_ = SelectionKind::AnimationTrack;
                selectedId_ = track.id;
                return;
            }
        if (sequence.animationTracks.size() >= SEQUENCER::kMaximumAnimationTracks)
            return;
        SEQUENCER::AnimationTrack track;
        for (const auto& other : sequence.animationTracks)
            track.id = (std::max)(track.id, other.id + 1);
        track.name = name.empty() ? "Animation" : name;
        track.targetBinding = binding;
        sequence.animationTracks.push_back(std::move(track));
        selectionKind_ = SelectionKind::AnimationTrack;
        selectedId_ = sequence.animationTracks.back().id;
        previewEnabled_ = true;
        changed = true;
    };
    static ImGuiTextFilter filter;
    if (ImGui::IsWindowAppearing()) {
        filter.Clear();
        ImGui::SetKeyboardFocusHere();
    }
    filter.Draw(TEXT::Localize("uix.search").c_str());
    if (!sequence.bindings.empty()) {
        ImGui::TextDisabled("%s", TEXT::Localize("cine.existingBindings").c_str());
        for (const auto& binding : sequence.bindings) {
            if (!filter.PassFilter(binding.name.c_str()))
                continue;
            const std::string label =
                (binding.targetKind == SEQUENCER::SequenceBindingTargetKind::Slot ? TEXT::Localize("cine.slotPrefix")
                                                                                   : std::string{}) +
                binding.name + "##binding" + std::to_string(binding.id.value);
            if (ImGui::Selectable(label.c_str())) {
                create(binding.id, binding.name);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::Separator();
    }
    ImGui::TextDisabled("%s", TEXT::Localize("cine.animatedSceneObjects").c_str());
    if (ImGui::BeginChild("animatedObjects", {280.0f, 220.0f})) {
        for (const auto& object : scene.GetSceneDocument().objects) {
            if (!HasAnimator(object) || !filter.PassFilter(object.name.c_str()))
                continue;
            const std::string label =
                (object.id == activeSceneObject_ ? "● " : "") + object.name + "##" + std::to_string(object.id.value);
            if (ImGui::Selectable(label.c_str())) {
                create(SEQUENCER::FindOrCreateSceneObjectBinding(sequence.bindings, object.id, object.name),
                       object.name);
                ImGui::CloseCurrentPopup();
            }
        }
    }
    ImGui::EndChild();
    ImGui::EndPopup();
#else
    (void)scene;
    (void)sequence;
#endif
    return changed;
}

void CinematicsWorkspaceController::DrawAnimationClipDecorations(ImDrawList& draw, const ModelAsset* model,
                                                                 const SEQUENCER::AnimationTrackClip& clip,
                                                                 float timeOriginX, float y, float rowHeight) const {
#if defined(HIKARI_WITH_EDITOR)
    const float x0 = timeOriginX + clip.startSeconds * zoom_;
    const float x1 = x0 + (std::max)(10.0f, clip.durationSeconds * zoom_);
    const float top = y + 3.0f, bottom = y + rowHeight - 3.0f;
    // 混入・混出の斜面。
    const ImU32 ramp = IM_COL32(220, 236, 255, 200), shade = IM_COL32(8, 14, 24, 120);
    if (clip.blendInSeconds > 0.0f) {
        const float inX = x0 + clip.blendInSeconds * zoom_;
        draw.AddTriangleFilled({x0, top}, {inX, top}, {x0, bottom}, shade);
        draw.AddLine({x0, bottom}, {inX, top}, ramp, 1.5f);
    }
    if (clip.blendOutSeconds > 0.0f) {
        const float outX = x1 - clip.blendOutSeconds * zoom_;
        draw.AddTriangleFilled({outX, top}, {x1, top}, {x1, bottom}, shade);
        draw.AddLine({outX, top}, {x1, bottom}, ramp, 1.5f);
    }
    const float length = SourceLength(model, clip.clipName);
    if (length <= 0.0f || clip.playRate <= 0.0f)
        return;
    // 素材の終わり（ループする時は折り返す所ごと）に細い線。ループしない時は越えた部分を暗くして斜線を引く。
    const float span = length / clip.playRate;
    float end = clip.startSeconds + (length - clip.clipStartSeconds) / clip.playRate;
    const float clipEnd = clip.startSeconds + clip.durationSeconds;
    for (int wrap = 0; end < clipEnd && wrap < 64; ++wrap, end += span) {
        const float x = timeOriginX + end * zoom_;
        draw.AddLine({x, top}, {x, bottom}, IM_COL32(255, 236, 170, 230), 1.0f);
        if (!clip.loop) {
            draw.AddRectFilled({x, top}, {x1, bottom}, IM_COL32(0, 0, 0, 110), 0.0f);
            draw.PushClipRect({x, top}, {x1, bottom}, true);
            for (float hx = x - (bottom - top); hx < x1; hx += 7.0f)
                draw.AddLine({hx, bottom}, {hx + (bottom - top), top}, IM_COL32(255, 255, 255, 40), 1.0f);
            draw.PopClipRect();
            break;
        }
    }
#else
    (void)draw;
    (void)model;
    (void)clip;
    (void)timeOriginX;
    (void)y;
    (void)rowHeight;
#endif
}

void CinematicsWorkspaceController::OpenAnimationClipPicker(uint64_t trackId, uint64_t clipId, float time) {
    animationPickerTrack_ = trackId;
    animationPickerClip_ = clipId;
    animationPickerTime_ = time;
    animationPickerOpenRequested_ = true;
}

bool CinematicsWorkspaceController::DrawAnimationClipPicker(DocumentSceneBase& scene, CinematicSequence& sequence) {
    bool changed = false;
#if defined(HIKARI_WITH_EDITOR)
    if (animationPickerOpenRequested_) {
        ImGui::OpenPopup("animationClipPicker");
        animationPickerOpenRequested_ = false;
    }
    if (!ImGui::BeginPopup("animationClipPicker"))
        return false;
    auto track = std::find_if(sequence.animationTracks.begin(), sequence.animationTracks.end(),
                              [&](const auto& t) { return t.id == animationPickerTrack_; });
    if (track == sequence.animationTracks.end()) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return false;
    }
    const ModelAsset* model = BoundModelAsset(scene, sequence, track->targetBinding);
    if (!model || model->animations.empty()) {
        ImGui::TextDisabled("%s", TEXT::Localize(model ? "cine.modelNoAnimations" : "cine.boundNoModelCheck").c_str());
        ImGui::EndPopup();
        return false;
    }
    static ImGuiTextFilter filter;
    if (ImGui::IsWindowAppearing()) {
        filter.Clear();
        ImGui::SetKeyboardFocusHere();
    }
    filter.Draw(TEXT::Localize("uix.search").c_str());
    if (ImGui::BeginChild("clips", {300.0f, 260.0f})) {
        for (size_t index = 0; index < model->animations.size(); ++index) {
            const auto& animation = model->animations[index];
            if (!filter.PassFilter(animation.name.c_str()))
                continue;
            char label[320];
            std::snprintf(label, sizeof(label), "%s  (%.2fs)##%zu", animation.name.c_str(),
                          static_cast<double>(animation.durationSec), index);
            if (!ImGui::Selectable(label))
                continue;
            if (animationPickerClip_ != 0) {
                for (auto& clip : track->clips)
                    if (clip.id == animationPickerClip_ && clip.clipName != animation.name) {
                        clip.clipName = animation.name;
                        changed = true;
                    }
            } else if (track->clips.size() < SEQUENCER::kMaximumAnimationTrackClips) {
                // 新しい片段は素材の長さぶん。次の片段の手前で止める（同じ轨の片段は重ねない）。
                const float start = animationPickerTime_;
                float limit = SEQUENCER::kMaxSequenceDurationSeconds;
                bool inside = false;
                for (const auto& other : track->clips) {
                    if (other.startSeconds >= start)
                        limit = (std::min)(limit, other.startSeconds);
                    if (start >= other.startSeconds && start < other.startSeconds + other.durationSeconds)
                        inside = true;
                }
                const float duration =
                    (std::min)(animation.durationSec > 0.0f ? animation.durationSec : 1.0f, limit - start);
                if (inside || duration < 0.05f) {
                    pendingStatusMessage_ = TEXT::Localize("cine.animationClipOverlap");
                } else {
                    SEQUENCER::AnimationTrackClip clip;
                    clip.id = NextAnimationClipId(sequence);
                    clip.clipName = animation.name;
                    clip.startSeconds = start;
                    clip.durationSeconds = duration;
                    track->clips.push_back(clip);
                    SEQUENCER::NormalizeAnimationTracks(sequence.animationTracks);
                    selectionKind_ = SelectionKind::Animation;
                    selectedId_ = clip.id;
                    previewEnabled_ = true;
                    changed = true;
                }
            }
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndChild();
    ImGui::EndPopup();
#else
    (void)scene;
    (void)sequence;
#endif
    return changed;
}

bool CinematicsWorkspaceController::DrawAnimationInspector(DocumentSceneBase& scene, CinematicSequence& sequence) {
    bool changed = false;
#if defined(HIKARI_WITH_EDITOR)
    SEQUENCER::AnimationTrack* track = nullptr;
    SEQUENCER::AnimationTrackClip* clip = SelectedAnimationClip(sequence, &track);
    if (!clip && selectionKind_ == SelectionKind::AnimationTrack)
        for (auto& candidate : sequence.animationTracks)
            if (candidate.id == selectedId_)
                track = &candidate;
    if (!track)
        return false;
    const ModelAsset* model = BoundModelAsset(scene, sequence, track->targetBinding);
    const auto* binding = SEQUENCER::FindSequenceBinding(sequence.bindings, track->targetBinding);
    PanelTitle(TEXT::Localize("cine.animationTrack").c_str(),
               binding ? binding->name.c_str() : TEXT::Localize("cine.unbound").c_str());
    if (!model)
        ImGui::TextWrapped("%s", TEXT::Localize("cine.boundNoModelNoPreview").c_str());
    changed |= InputString(IdLabel("cine.trackName", "animTrack").c_str(), track->name,
                           SEQUENCER::kMaximumAnimationNameBytes);
    changed |= ImGui::Checkbox(IdLabel("ui.vfx.text.Enabled", "animTrack").c_str(), &track->enabled);
    changed |= ImGui::Checkbox(IdLabel("cine.animationRemoveOnStop", "animTrack").c_str(), &track->restoreOnStop);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", TEXT::Localize("cine.animationRemoveOnStopTip").c_str());
    if (clip) {
        ImGui::Separator();
        // 片段名：模型的动画片段一覧から選ぶか、名前を直接書く。
        if (ImGui::BeginCombo(IdLabel("cine.animationClip", "animClip").c_str(), clip->clipName.c_str())) {
            if (model)
                for (size_t index = 0; index < model->animations.size(); ++index) {
                    const auto& animation = model->animations[index];
                    char label[320];
                    std::snprintf(label, sizeof(label), "%s  (%.2fs)##%zu", animation.name.c_str(),
                                  static_cast<double>(animation.durationSec), index);
                    if (ImGui::Selectable(label, animation.name == clip->clipName)) {
                        clip->clipName = animation.name;
                        changed = true;
                    }
                }
            ImGui::EndCombo();
        }
        const float length = SourceLength(model, clip->clipName);
        if (length > 0.0f)
            ImGui::TextDisabled(TEXT::Localize("cine.soundLength").c_str(), static_cast<double>(length));
        else
            ImGui::TextColored({1.0f, 0.55f, 0.45f, 1.0f}, "%s", TEXT::Localize("cine.animationClipMissing").c_str());
        // 時刻は同じ轨の前後の片段に重ならない範囲に収める。
        float lower = 0.0f, upper = SEQUENCER::kMaxSequenceDurationSeconds;
        for (const auto& other : track->clips) {
            if (other.id == clip->id)
                continue;
            if (other.startSeconds + other.durationSeconds <= clip->startSeconds + 1.0e-4f)
                lower = (std::max)(lower, other.startSeconds + other.durationSeconds);
            else
                upper = (std::min)(upper, other.startSeconds);
        }
        float start = clip->startSeconds, duration = clip->durationSeconds;
        if (ImGui::DragFloat(IdLabel("ui.vfx.text.Start", "animClip").c_str(), &start, 0.02f, lower,
                             (std::max)(lower, upper - duration), "%.3f s")) {
            clip->startSeconds = std::clamp(start, lower, (std::max)(lower, upper - duration));
            changed = true;
        }
        if (ImGui::DragFloat(IdLabel("cine.duration", "animClip").c_str(), &duration, 0.02f, 0.05f,
                             (std::max)(0.05f, upper - clip->startSeconds), "%.3f s")) {
            clip->durationSeconds = std::clamp(duration, 0.05f, (std::max)(0.05f, upper - clip->startSeconds));
            changed = true;
        }
        if (ImGui::DragFloat(IdLabel("cine.sourceOffset", "animClip").c_str(), &clip->clipStartSeconds, 0.01f, 0.0f,
                             3600.0f, "%.3f s")) {
            clip->clipStartSeconds = (std::max)(0.0f, clip->clipStartSeconds);
            changed = true;
        }
        if (ImGui::DragFloat(IdLabel("cine.playRate", "animClip").c_str(), &clip->playRate, 0.01f,
                             SEQUENCER::kMinimumAnimationPlayRate, SEQUENCER::kMaximumAnimationPlayRate, "×%.2f")) {
            clip->playRate =
                std::clamp(clip->playRate, SEQUENCER::kMinimumAnimationPlayRate, SEQUENCER::kMaximumAnimationPlayRate);
            changed = true;
        }
        changed |= ImGui::Checkbox(IdLabel("ui.vfx.text.Loop", "animClip").c_str(), &clip->loop);
        if (length > 0.0f && !clip->loop) {
            ImGui::SameLine();
            if (ImGui::SmallButton(TEXT::Localize("cine.fitDurationToSource").c_str())) {
                const float fit = (length - clip->clipStartSeconds) / clip->playRate;
                if (fit > 0.05f) {
                    clip->durationSeconds = (std::min)(fit, (std::max)(0.05f, upper - clip->startSeconds));
                    changed = true;
                }
            }
        }
        changed |= InputString(IdLabel("cine.maskRoot", "animClip").c_str(), clip->maskRoot,
                               SEQUENCER::kMaximumAnimationNameBytes, TEXT::Localize("cine.maskRootHint").c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", TEXT::Localize("cine.maskRootTip").c_str());
        changed |= ImGui::SliderFloat(IdLabel("cine.weight", "animClip").c_str(), &clip->weight, 0.0f, 1.0f, "%.2f");
        if (ImGui::DragFloat(IdLabel("cine.fadeIn", "animClip").c_str(), &clip->blendInSeconds, 0.01f, 0.0f,
                             clip->durationSeconds, "%.2f s")) {
            clip->blendInSeconds =
                std::clamp(clip->blendInSeconds, 0.0f, clip->durationSeconds - clip->blendOutSeconds);
            changed = true;
        }
        if (ImGui::DragFloat(IdLabel("cine.fadeOut", "animClip").c_str(), &clip->blendOutSeconds, 0.01f, 0.0f,
                             clip->durationSeconds, "%.2f s")) {
            clip->blendOutSeconds =
                std::clamp(clip->blendOutSeconds, 0.0f, clip->durationSeconds - clip->blendInSeconds);
            changed = true;
        }
        if (ImGui::Button(TEXT::Localize("cine.deleteClip").c_str()))
            return DeleteSelectedClip(sequence);
        ImGui::SameLine();
    } else {
        ImGui::TextDisabled(TEXT::Localize("cine.animationClipCount").c_str(), static_cast<int>(track->clips.size()));
    }
    if (ImGui::Button(TEXT::Localize("cine.deleteAnimationTrack").c_str())) {
        selectionKind_ = SelectionKind::AnimationTrack;
        selectedId_ = track->id;
        return DeleteSelectedClip(sequence);
    }
#else
    (void)scene;
    (void)sequence;
#endif
    return changed;
}

bool CinematicsWorkspaceController::AddSpeedSegment(CinematicSequence& sequence, float time) {
    auto& segments = sequence.speedTrack.segments;
    if (segments.size() >= SEQUENCER::kMaximumSequenceSpeedSegments)
        return false;
    SEQUENCER::SequenceSpeedSegment segment;
    for (const auto& other : segments)
        segment.id = (std::max)(segment.id, other.id + 1);
    segment.startSeconds = (std::max)(0.0f, time);
    segment.durationSeconds = 1.0f;
    segment.rate = 0.5f;
    segment.easeInSeconds = 0.15f;
    segment.easeOutSeconds = 0.15f;
    segments.push_back(segment);
    SEQUENCER::NormalizeSequenceSpeedTrack(sequence.speedTrack);
    selectionKind_ = SelectionKind::Speed;
    selectedId_ = segment.id;
    return true;
}

bool CinematicsWorkspaceController::AddSpeedHold(CinematicSequence& sequence, float time) {
    auto& holds = sequence.speedTrack.holds;
    if (holds.size() >= SEQUENCER::kMaximumSequenceSpeedHolds)
        return false;
    SEQUENCER::SequenceSpeedHold hold;
    for (const auto& other : holds)
        hold.id = (std::max)(hold.id, other.id + 1);
    hold.atSeconds = (std::max)(0.0f, time);
    holds.push_back(hold);
    SEQUENCER::NormalizeSequenceSpeedTrack(sequence.speedTrack);
    selectionKind_ = SelectionKind::Hold;
    selectedId_ = hold.id;
    return true;
}

bool CinematicsWorkspaceController::DrawSpeedInspector(CinematicSequence& sequence) {
    bool changed = false;
#if defined(HIKARI_WITH_EDITOR)
    if (selectionKind_ == SelectionKind::Speed) {
        for (auto& segment : sequence.speedTrack.segments) {
            if (segment.id != selectedId_)
                continue;
            PanelTitle(TEXT::Localize("cine.speedSegment").c_str(), TEXT::Localize("cine.speedClockTip").c_str());
            if (ImGui::DragFloat(IdLabel("ui.vfx.text.Start", "speed").c_str(), &segment.startSeconds, 0.02f, 0.0f,
                                 3600.0f, "%.3f s")) {
                segment.startSeconds = (std::max)(0.0f, segment.startSeconds);
                changed = true;
            }
            if (ImGui::DragFloat(IdLabel("cine.duration", "speed").c_str(), &segment.durationSeconds, 0.02f, 0.05f, 3600.0f,
                                 "%.3f s")) {
                segment.durationSeconds = (std::max)(0.05f, segment.durationSeconds);
                const float sum = segment.easeInSeconds + segment.easeOutSeconds;
                if (sum > segment.durationSeconds && sum > 0.0f) {
                    segment.easeInSeconds *= segment.durationSeconds / sum;
                    segment.easeOutSeconds *= segment.durationSeconds / sum;
                }
                changed = true;
            }
            if (ImGui::DragFloat(IdLabel("cine.speedRate", "speed").c_str(), &segment.rate, 0.01f,
                                 SEQUENCER::kMinimumSequenceSpeedRate, SEQUENCER::kMaximumSequenceSpeedRate,
                                 "×%.2f")) {
                segment.rate = std::clamp(segment.rate, SEQUENCER::kMinimumSequenceSpeedRate,
                                          SEQUENCER::kMaximumSequenceSpeedRate);
                changed = true;
            }
            if (ImGui::DragFloat(IdLabel("ui.vfx.text.EaseIn", "speed").c_str(), &segment.easeInSeconds, 0.01f, 0.0f,
                                 segment.durationSeconds, "%.2f s")) {
                segment.easeInSeconds =
                    std::clamp(segment.easeInSeconds, 0.0f, segment.durationSeconds - segment.easeOutSeconds);
                changed = true;
            }
            if (ImGui::DragFloat(IdLabel("ui.vfx.text.EaseOut", "speed").c_str(), &segment.easeOutSeconds, 0.01f, 0.0f,
                                 segment.durationSeconds, "%.2f s")) {
                segment.easeOutSeconds =
                    std::clamp(segment.easeOutSeconds, 0.0f, segment.durationSeconds - segment.easeInSeconds);
                changed = true;
            }
            const float real = SEQUENCER::SequenceSpeedRealSeconds(sequence.speedTrack, segment.startSeconds,
                                                                   segment.startSeconds + segment.durationSeconds);
            ImGui::TextDisabled(TEXT::Localize("cine.speedAssetToReal").c_str(),
                                static_cast<double>(segment.durationSeconds), static_cast<double>(real));
            if (ImGui::Button(TEXT::Localize("cine.deleteClip").c_str()))
                return DeleteSelectedClip(sequence);
            break;
        }
    } else if (selectionKind_ == SelectionKind::Hold) {
        for (auto& hold : sequence.speedTrack.holds) {
            if (hold.id != selectedId_)
                continue;
            PanelTitle(TEXT::Localize("cine.speedHold").c_str(), TEXT::Localize("cine.speedHoldTip").c_str());
            if (ImGui::DragFloat(IdLabel("cine.keyTime", "hold").c_str(), &hold.atSeconds, 0.01f, 0.0f, 3600.0f,
                                 "%.3f s")) {
                hold.atSeconds = (std::max)(0.0f, hold.atSeconds);
                changed = true;
            }
            if (ImGui::DragFloat(IdLabel("cine.holdSeconds", "hold").c_str(), &hold.holdSeconds, 0.005f, 0.01f,
                                 SEQUENCER::kMaximumSequenceSpeedHoldSeconds, "%.3f s")) {
                hold.holdSeconds = std::clamp(hold.holdSeconds, 0.01f, SEQUENCER::kMaximumSequenceSpeedHoldSeconds);
                changed = true;
            }
            if (ImGui::Button(TEXT::Localize("cine.deleteClip").c_str()))
                return DeleteSelectedClip(sequence);
            break;
        }
    }
#else
    (void)sequence;
#endif
    return changed;
}

void CinematicsWorkspaceController::OpenEventNamePicker(uint64_t renameId, float time, const std::string& current) {
    eventPickerRenameId_ = renameId;
    eventPickerTime_ = time;
    eventPickerName_ = current;
    eventPickerOpenRequested_ = true;
}

bool CinematicsWorkspaceController::DrawEventNamePicker(CinematicSequence& sequence) {
    bool changed = false;
#if defined(HIKARI_WITH_EDITOR)
    if (eventPickerOpenRequested_) {
        ImGui::OpenPopup("eventNamePicker");
        eventPickerOpenRequested_ = false;
    }
    if (!ImGui::BeginPopup("eventNamePicker"))
        return false;
    const auto apply = [&](std::string name) {
        if (name.empty())
            return;
        if (name.size() > SEQUENCER::kMaximumSequenceEventNameBytes)
            name.resize(SEQUENCER::kMaximumSequenceEventNameBytes);
        if (eventPickerRenameId_ != 0) {
            for (auto& event : sequence.eventTrack.clips)
                if (event.id == eventPickerRenameId_ && event.name != name) {
                    event.name = name;
                    changed = true;
                }
        } else if (sequence.eventTrack.clips.size() < SEQUENCER::kMaximumSequenceEvents) {
            SEQUENCER::SequenceEventClip event;
            for (const auto& e : sequence.eventTrack.clips)
                event.id = (std::max)(event.id, e.id + 1);
            event.name = std::move(name);
            event.startSeconds = eventPickerTime_;
            sequence.eventTrack.clips.push_back(event);
            selectionKind_ = SelectionKind::Event;
            selectedId_ = event.id;
            changed = true;
        }
        ImGui::CloseCurrentPopup();
    };
    ImGui::TextDisabled("%s", TEXT::Localize(eventPickerRenameId_ != 0 ? "cine.eventRename" : "cine.eventAddHint").c_str());
    if (eventCatalog_.Empty()) {
        ImGui::TextWrapped("%s", TEXT::Localize("cine.eventCatalogMissing").c_str());
    } else if (ImGui::BeginChild("catalog", {320.0f, 220.0f})) {
        for (const auto& entry : eventCatalog_.Entries()) {
            const std::string key = entry.name.empty() ? entry.prefix + "…" : entry.name;
            const std::string label = (entry.label.empty() ? key : entry.label + "  " + key) + "##" + key;
            if (entry.color != 0u) {
                ImGui::ColorButton(("##color" + key).c_str(), ImGui::ColorConvertU32ToFloat4(entry.color),
                                   ImGuiColorEditFlags_NoTooltip, {10.0f, 10.0f});
                ImGui::SameLine();
            }
            if (ImGui::Selectable(label.c_str())) {
                // 接頭辞の登記は残りを書いてもらう（自由な名前の欄へ入れる）。
                if (entry.name.empty())
                    eventPickerName_ = entry.prefix;
                else
                    apply(entry.name);
            }
            if (ImGui::IsItemHovered() && !entry.description.empty())
                ImGui::SetTooltip("%s\n%s", entry.description.c_str(),
                                  TEXT::Localize(entry.previewInEditor ? "cine.eventPreviewGame" : "cine.eventRuntimeOnly")
                                      .c_str());
        }
    }
    if (!eventCatalog_.Empty())
        ImGui::EndChild();
    if (!eventCatalog_.Error().empty())
        ImGui::TextColored({1.0f, 0.55f, 0.45f, 1.0f}, "%s", eventCatalog_.Error().c_str());
    ImGui::Separator();
    std::array<char, 128> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%s", eventPickerName_.c_str());
    ImGui::SetNextItemWidth(220.0f);
    const bool entered = ImGui::InputTextWithHint("##customEventName", TEXT::Localize("cine.eventCustomName").c_str(), buffer.data(),
                                                  buffer.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    eventPickerName_ = buffer.data();
    ImGui::SameLine();
    if (ImGui::Button(TEXT::Localize("cine.confirm").c_str()) || entered)
        apply(eventPickerName_);
    if (!eventPickerName_.empty() && !eventCatalog_.Empty() && !eventCatalog_.Find(eventPickerName_))
        ImGui::TextColored({1.0f, 0.55f, 0.45f, 1.0f}, "%s", TEXT::Localize("cine.eventUnregistered").c_str());
    ImGui::EndPopup();
#else
    (void)sequence;
#endif
    return changed;
}

uint32_t CinematicsWorkspaceController::EventColor(const std::string& name) const {
#if defined(HIKARI_WITH_EDITOR)
    const auto* entry = eventCatalog_.Find(name);
    return entry && entry->color != 0u ? entry->color : IM_COL32(46, 120, 128, 255);
#else
    (void)name;
    return 0u;
#endif
}

void CinematicsWorkspaceController::DrawEventTooltip(const SEQUENCER::SequenceEventClip& event) const {
#if defined(HIKARI_WITH_EDITOR)
    const auto* entry = eventCatalog_.Find(event.name);
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(eventCatalog_.DisplayLabel(event.name).c_str());
    ImGui::TextDisabled("%s   %.2f – %.2f s", event.name.c_str(), static_cast<double>(event.startSeconds),
                        static_cast<double>(event.startSeconds + event.durationSeconds));
    if (entry) {
        if (!entry->description.empty()) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
            ImGui::TextUnformatted(entry->description.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::TextDisabled("%s", TEXT::Localize(entry->previewInEditor ? "cine.eventPreviewGame" : "cine.eventRuntimeOnly")
                                         .c_str());
    } else if (!eventCatalog_.Empty()) {
        ImGui::TextColored({1.0f, 0.45f, 0.40f, 1.0f}, "%s", TEXT::Localize("cine.eventUnregistered").c_str());
    }
    ImGui::TextDisabled("%s", TEXT::Localize("cine.eventDoubleClickRename").c_str());
    ImGui::EndTooltip();
#else
    (void)event;
#endif
}

void CinematicsWorkspaceController::DrawPreviewCompleteness(const CinematicSequence& sequence, float x, float y) {
#if defined(HIKARI_WITH_EDITOR)
    const float now = cursor_.GetTimeSeconds();
    std::vector<const SEQUENCER::SequenceEventClip*> runtimeOnly;
    for (const auto& event : sequence.eventTrack.clips)
        if (now >= event.startSeconds && now < event.startSeconds + event.durationSeconds &&
            eventCatalog_.IsRuntimeOnly(event.name))
            runtimeOnly.push_back(&event);
    char label[160];
    if (runtimeOnly.empty())
        std::snprintf(label, sizeof(label), "%s", TEXT::Localize("cine.previewComplete").c_str());
    else
        std::snprintf(label, sizeof(label), TEXT::Localize("cine.previewRuntimeOnlyCount").c_str(),
                      static_cast<int>(runtimeOnly.size()));
    ImGui::SetCursorScreenPos({x, y});
    ImGui::PushStyleColor(ImGuiCol_Button, runtimeOnly.empty() ? ImVec4(0.10f, 0.28f, 0.20f, 0.85f)
                                                               : ImVec4(0.45f, 0.26f, 0.08f, 0.90f));
    if (ImGui::SmallButton((std::string(label) + "##previewCompleteness").c_str()))
        ImGui::OpenPopup("previewCompletenessList");
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", TEXT::Localize("cine.previewCompletenessTip").c_str());
    if (ImGui::BeginPopup("previewCompletenessList")) {
        if (runtimeOnly.empty())
            ImGui::TextDisabled("%s", TEXT::Localize("cine.previewNoRuntimeOnly").c_str());
        for (const auto* event : runtimeOnly)
            ImGui::Text("%s   %.2f – %.2f s%s", eventCatalog_.DisplayLabel(event->name).c_str(),
                        static_cast<double>(event->startSeconds),
                        static_cast<double>(event->startSeconds + event->durationSeconds),
                        (eventCatalog_.Find(event->name) ? std::string{}
                                                         : "   " + TEXT::Localize("cine.unregisteredTag"))
                            .c_str());
        ImGui::EndPopup();
    }
#else
    (void)sequence;
    (void)x;
    (void)y;
#endif
}
} // namespace HIKARI::EDITOR
