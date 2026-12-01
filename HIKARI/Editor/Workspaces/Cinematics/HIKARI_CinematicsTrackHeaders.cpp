#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Style/HIKARI_EditorWidgets.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Scene/HIKARI_GameObject.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string_view>

#if defined(HIKARI_WITH_EDITOR)
#include "imgui.h"
#endif

namespace HIKARI::EDITOR {
namespace {
bool StartsWith(const std::string& text, std::string_view prefix) { return text.starts_with(prefix); }

// 静音が資産の enabled に書かれる行（镜头轨・物体轨・动画轨・画面效果）。残りは編集器の状態で、预览だけに効く。
bool MuteWritesAsset(const std::string& key) {
    return key == "shot" || StartsWith(key, "object/") || StartsWith(key, "anim/") || StartsWith(key, "effect/");
}

uint64_t LaneId(const std::string& key) {
    const auto slash = key.find('/');
    if (slash == std::string::npos)
        return 0;
    return std::strtoull(key.c_str() + slash + 1, nullptr, 10);
}

std::string Lower(std::string_view text) {
    std::string result(text);
    for (auto& c : result)
        if (static_cast<unsigned char>(c) < 128u)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return result;
}
} // namespace

std::string CinematicsWorkspaceController::LaneKey(const char* kind, uint64_t id) {
    return std::string(kind) + "/" + std::to_string(id);
}

CinematicsWorkspaceController::LaneCategory CinematicsWorkspaceController::CategoryOfLane(const std::string& key) {
    if (key == "shot")
        return LaneCategory::Shot;
    if (key == "speed")
        return LaneCategory::Speed;
    if (key == "text")
        return LaneCategory::Text;
    if (StartsWith(key, "object/"))
        return LaneCategory::Object;
    if (StartsWith(key, "anim/"))
        return LaneCategory::Animation;
    if (StartsWith(key, "cue/"))
        return LaneCategory::Cue;
    if (StartsWith(key, "effect/"))
        return LaneCategory::Effect;
    if (StartsWith(key, "event/"))
        return LaneCategory::Event;
    return LaneCategory::None;
}

bool CinematicsWorkspaceController::MatchesLaneFilter(std::string_view first, std::string_view second) const {
    if (laneFilter_[0] == '\0')
        return true;
    const std::string filter = Lower(laneFilter_.data());
    return Lower(first).find(filter) != std::string::npos || Lower(second).find(filter) != std::string::npos;
}

std::vector<CinematicsWorkspaceController::EventGroup>
CinematicsWorkspaceController::BuildEventGroups(const CinematicSequence& sequence) const {
    std::vector<EventGroup> groups;
    for (const auto& event : sequence.eventTrack.clips) {
        std::string key = event.name;
        const auto* entry = eventCatalog_.Find(event.name);
        if (entry != nullptr && !entry->prefix.empty())
            key = entry->prefix;
        else if (const auto dot = event.name.find('.'); dot != std::string::npos && dot > 0 && dot + 1 < event.name.size())
            key = event.name.substr(0, dot + 1);
        auto group = std::find_if(groups.begin(), groups.end(), [&](const EventGroup& g) { return g.key == key; });
        if (group == groups.end()) {
            groups.push_back({key, {}});
            group = std::prev(groups.end());
        }
        if (std::find(group->lanes.begin(), group->lanes.end(), event.name) == group->lanes.end())
            group->lanes.push_back(event.name);
    }
    return groups;
}

bool CinematicsWorkspaceController::IsLaneMuted(const CinematicSequence& sequence, const std::string& key) const {
    if (key == "shot")
        return !sequence.cameraCutTrack.enabled;
    if (StartsWith(key, "object/")) {
        const auto found = std::find_if(sequence.objectTracks.begin(), sequence.objectTracks.end(),
                                        [&](const auto& track) { return track.id == LaneId(key); });
        return found != sequence.objectTracks.end() && !found->enabled;
    }
    if (StartsWith(key, "anim/")) {
        const auto found = std::find_if(sequence.animationTracks.begin(), sequence.animationTracks.end(),
                                        [&](const auto& track) { return track.id == LaneId(key); });
        return found != sequence.animationTracks.end() && !found->enabled;
    }
    if (StartsWith(key, "effect/")) {
        const auto found = std::find_if(sequence.screenEffects.begin(), sequence.screenEffects.end(),
                                        [&](const auto& effect) { return effect.id == LaneId(key); });
        return found != sequence.screenEffects.end() && !found->enabled;
    }
    return mutedLanes_.contains(key);
}

bool CinematicsWorkspaceController::IsLaneSilencedBySolo(const std::string& key) const {
    if (soloLanes_.empty() || soloLanes_.contains(key))
        return false;
    const auto category = CategoryOfLane(key);
    if (category == LaneCategory::None)
        return false;
    return std::any_of(soloLanes_.begin(), soloLanes_.end(),
                       [&](const std::string& other) { return CategoryOfLane(other) == category; });
}

bool CinematicsWorkspaceController::ToggleLaneMute(CinematicSequence& sequence, const std::vector<std::string>& keys) {
    if (keys.empty())
        return false;
    // 全部が静音なら解除、そうでなければ全部を静音にする（グループの一括も同じ）。
    const bool allMuted = std::all_of(keys.begin(), keys.end(), [&](const auto& key) { return IsLaneMuted(sequence, key); });
    const bool mute = !allMuted;
    bool assetChanged = false;
    for (const auto& key : keys) {
        if (!MuteWritesAsset(key)) {
            if (mute)
                mutedLanes_.insert(key);
            else
                mutedLanes_.erase(key);
            continue;
        }
        const bool enabled = !mute;
        if (key == "shot")
            assetChanged |= std::exchange(sequence.cameraCutTrack.enabled, enabled) != enabled;
        else if (StartsWith(key, "object/")) {
            for (auto& track : sequence.objectTracks)
                if (track.id == LaneId(key))
                    assetChanged |= std::exchange(track.enabled, enabled) != enabled;
        } else if (StartsWith(key, "anim/")) {
            for (auto& track : sequence.animationTracks)
                if (track.id == LaneId(key))
                    assetChanged |= std::exchange(track.enabled, enabled) != enabled;
        } else if (StartsWith(key, "effect/")) {
            for (auto& effect : sequence.screenEffects)
                if (effect.id == LaneId(key))
                    assetChanged |= std::exchange(effect.enabled, enabled) != enabled;
        }
    }
    previewChanged_ = true;
    return assetChanged;
}

void CinematicsWorkspaceController::ToggleLaneSolo(const std::vector<std::string>& keys) {
    if (keys.empty())
        return;
    const bool all = std::all_of(keys.begin(), keys.end(), [&](const auto& key) { return soloLanes_.contains(key); });
    for (const auto& key : keys) {
        if (all)
            soloLanes_.erase(key);
        else
            soloLanes_.insert(key);
    }
    previewChanged_ = true;
}

void CinematicsWorkspaceController::ToggleLaneLock(const std::vector<std::string>& keys) {
    if (keys.empty())
        return;
    const bool all = std::all_of(keys.begin(), keys.end(), [&](const auto& key) { return lockedLanes_.contains(key); });
    for (const auto& key : keys) {
        if (all)
            lockedLanes_.erase(key);
        else
            lockedLanes_.insert(key);
    }
}

bool CinematicsWorkspaceController::PreviewOnlyMasksActive() const noexcept {
    return !mutedLanes_.empty() || !soloLanes_.empty();
}

const CinematicSequence& CinematicsWorkspaceController::PreviewSequenceView(const CinematicSequence& sequence) {
    if (!PreviewOnlyMasksActive()) {
        previewView_.reset();
        return sequence;
    }
    // 内容が変わった時（previewChanged_）だけ作り直す。预览の再生は作った時の写しを使うので、資産自身は変わらない。
    if (previewChanged_ || !previewView_) {
        CinematicSequence view = sequence;
        const auto silenced = [&](const std::string& key) { return mutedLanes_.contains(key) || IsLaneSilencedBySolo(key); };
        if (silenced("speed"))
            view.speedTrack = {};
        if (silenced("text"))
            view.textTrack.clips.clear();
        std::erase_if(view.eventTrack.clips, [&](const auto& event) { return silenced(EventLaneKey(event.name)); });
        std::erase_if(view.presentationCueTrack.clips,
                      [&](const auto& cue) { return silenced(LaneKey("cue", cue.id)); });
        for (auto& track : view.objectTracks)
            if (IsLaneSilencedBySolo(LaneKey("object", track.id)))
                track.enabled = false;
        for (auto& track : view.animationTracks)
            if (IsLaneSilencedBySolo(LaneKey("anim", track.id)))
                track.enabled = false;
        for (auto& effect : view.screenEffects)
            if (IsLaneSilencedBySolo(LaneKey("effect", effect.id)))
                effect.enabled = false;
        previewView_ = std::move(view);
    }
    return *previewView_;
}

std::string CinematicsWorkspaceController::SelectedLaneKey(const CinematicSequence& sequence) const {
    switch (selectionKind_) {
    case SelectionKind::Shot: return selectedId_ != 0 ? "shot" : std::string{};
    case SelectionKind::Cue: return LaneKey("cue", selectedId_);
    case SelectionKind::Effect: return LaneKey("effect", selectedId_);
    case SelectionKind::Text: return "text";
    case SelectionKind::Speed:
    case SelectionKind::Hold: return "speed";
    case SelectionKind::Object: return LaneKey("object", selectedId_);
    case SelectionKind::AnimationTrack: return LaneKey("anim", selectedId_);
    case SelectionKind::Event:
        for (const auto& event : sequence.eventTrack.clips)
            if (event.id == selectedId_)
                return EventLaneKey(event.name);
        break;
    case SelectionKind::Animation:
        for (const auto& track : sequence.animationTracks)
            for (const auto& clip : track.clips)
                if (clip.id == selectedId_)
                    return LaneKey("anim", track.id);
        break;
    }
    return {};
}

bool CinematicsWorkspaceController::SelectionLocked(const CinematicSequence& sequence) const {
    const auto key = SelectedLaneKey(sequence);
    return !key.empty() && lockedLanes_.contains(key);
}

bool CinematicsWorkspaceController::SelectLane(const CinematicSequence& sequence, const std::string& key) {
    (void)sequence;
    const uint64_t id = LaneId(key);
    if (StartsWith(key, "object/")) {
        selectionKind_ = SelectionKind::Object;
        selectedObjectKey_ = -1;
    } else if (StartsWith(key, "anim/"))
        selectionKind_ = SelectionKind::AnimationTrack;
    else if (StartsWith(key, "effect/"))
        selectionKind_ = SelectionKind::Effect;
    else if (StartsWith(key, "cue/"))
        selectionKind_ = SelectionKind::Cue;
    else
        return false;
    selectedId_ = id;
    curveView_.editing.selection.clear();
    return true;
}

void CinematicsWorkspaceController::SubmitLaneHeader(CinematicSequence& sequence, LaneHeader& header, float pinnedX,
                                                     float labelWidth, float rowHeight, bool& changed) {
#if defined(HIKARI_WITH_EDITOR)
    constexpr float kButton = 16.0f, kGap = 3.0f;
    const float firstX = pinnedX + labelWidth - 6.0f - 3.0f * kButton - 2.0f * kGap;
    const float buttonY = header.y + (rowHeight - kButton) * 0.5f;
    const std::vector<std::string> targets = header.group ? header.keys : std::vector<std::string>{header.key};
    ImGui::PushID(header.key.c_str());
    // 名前の欄：押すと軌を選ぶ（グループの行は開閉）。
    ImGui::SetCursorScreenPos({pinnedX, header.y});
    ImGui::InvisibleButton("label", {firstX - 3.0f - pinnedX, rowHeight});
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        if (header.group) {
            if (!collapsedEventGroups_.erase(header.key.substr(6)))
                collapsedEventGroups_.insert(header.key.substr(6));
        } else
            SelectLane(sequence, header.key);
    }
    if (ImGui::IsItemHovered() && !header.label.empty())
        ImGui::SetTooltip("%s%s", header.label.c_str(),
                          header.group ? ("\n" + TEXT::Localize("cine.laneGroupToggleTip")).c_str() : "");
    const auto place = [&](int index, const char* id, bool visible) {
        ImGui::SetCursorScreenPos({firstX + static_cast<float>(index) * (kButton + kGap), buttonY});
        if (!visible) {
            ImGui::Dummy({kButton, kButton});
            return std::pair{false, false};
        }
        ImGui::InvisibleButton(id, {kButton, kButton});
        return std::pair{ImGui::IsItemClicked(ImGuiMouseButton_Left), ImGui::IsItemHovered()};
    };
    const bool writesAsset = std::all_of(targets.begin(), targets.end(), [](const auto& key) { return MuteWritesAsset(key); });
    const auto [muteClicked, muteHovered] = place(0, "mute", true);
    if (muteHovered)
        ImGui::SetTooltip("%s", TEXT::Localize(writesAsset ? "cine.muteTipAsset" : "cine.muteTipPreview").c_str());
    const auto [soloClicked, soloHovered] = place(1, "solo", header.solo);
    if (soloHovered)
        ImGui::SetTooltip("%s", TEXT::Localize("cine.soloTip").c_str());
    const auto [lockClicked, lockHovered] = place(2, "lock", true);
    if (lockHovered)
        ImGui::SetTooltip("%s", TEXT::Localize("cine.lockTip").c_str());
    header.hoverMute = muteHovered;
    header.hoverSolo = soloHovered;
    header.hoverLock = lockHovered;
    if (muteClicked)
        changed |= ToggleLaneMute(sequence, targets);
    if (soloClicked)
        ToggleLaneSolo(targets);
    if (lockClicked)
        ToggleLaneLock(targets);
    ImGui::PopID();
#else
    (void)sequence;
    (void)header;
    (void)pinnedX;
    (void)labelWidth;
    (void)rowHeight;
    (void)changed;
#endif
}

void CinematicsWorkspaceController::DrawLaneHeaderVisuals(ImDrawList& draw, const CinematicSequence& sequence,
                                                          const std::vector<LaneHeader>& headers, float pinnedX,
                                                          float labelWidth, float rowHeight, float contentX,
                                                          float contentWidth) const {
#if defined(HIKARI_WITH_EDITOR)
    constexpr float kButton = 16.0f, kGap = 3.0f;
    const float firstX = pinnedX + labelWidth - 6.0f - 3.0f * kButton - 2.0f * kGap;
    const std::string selected = SelectedLaneKey(sequence);
    for (const auto& header : headers) {
        const std::vector<std::string> targets = header.group ? header.keys : std::vector<std::string>{header.key};
        const auto all = [&](auto&& predicate) {
            return !targets.empty() && std::all_of(targets.begin(), targets.end(), predicate);
        };
        const bool muted = all([&](const auto& key) { return IsLaneMuted(sequence, key); });
        const bool silenced = !muted && all([&](const auto& key) { return IsLaneSilencedBySolo(key); });
        const bool soloed = all([&](const auto& key) { return IsLaneSolo(key); });
        const bool locked = all([&](const auto& key) { return IsLaneLocked(key); });
        const float y = header.y;
        if (!header.group && header.key == selected)
            draw.AddRectFilled({contentX, y}, {contentX + contentWidth, y + rowHeight}, IM_COL32(90, 150, 220, 34));
        if (muted)
            draw.AddRectFilled({contentX, y}, {contentX + contentWidth, y + rowHeight}, IM_COL32(6, 8, 12, 135));
        else if (silenced)
            draw.AddRectFilled({contentX, y}, {contentX + contentWidth, y + rowHeight}, IM_COL32(6, 8, 12, 90));
        if (locked)
            draw.AddRectFilled({pinnedX, y + 2.0f}, {pinnedX + 3.0f, y + rowHeight - 2.0f}, IM_COL32(230, 160, 60, 255));
        // 名前（グループの行は開閉の三角を前に）。
        float textX = pinnedX + 10.0f;
        if (header.group) {
            const float cx = pinnedX + 14.0f, cy = y + rowHeight * 0.5f;
            if (header.collapsed)
                draw.AddTriangleFilled({cx - 3.0f, cy - 5.0f}, {cx - 3.0f, cy + 5.0f}, {cx + 4.0f, cy}, IM_COL32(190, 205, 224, 255));
            else
                draw.AddTriangleFilled({cx - 5.0f, cy - 3.0f}, {cx + 5.0f, cy - 3.0f}, {cx, cy + 4.0f}, IM_COL32(190, 205, 224, 255));
            textX += 14.0f;
        }
        const ImU32 textColor = muted || silenced ? IM_COL32(100, 112, 128, 255)
                                : header.key == selected ? IM_COL32(235, 245, 255, 255)
                                                         : IM_COL32(155, 172, 192, 255);
        draw.PushClipRect({pinnedX + 4.0f, y}, {firstX - 3.0f, y + rowHeight}, true);
        draw.AddText({textX, y + 7.0f}, textColor, header.label.c_str());
        draw.PopClipRect();
        const auto box = [&](int index, const char* letter, bool active, bool hovered, ImU32 onColor) {
            const float x = firstX + static_cast<float>(index) * (kButton + kGap), top = y + (rowHeight - kButton) * 0.5f;
            const ImU32 fill = active ? onColor : hovered ? IM_COL32(66, 80, 98, 255) : IM_COL32(38, 47, 58, 255);
            draw.AddRectFilled({x, top}, {x + kButton, top + kButton}, fill, 3.0f);
            const ImVec2 size = ImGui::CalcTextSize(letter);
            draw.AddText({x + (kButton - size.x) * 0.5f, top + (kButton - size.y) * 0.5f},
                         active ? IM_COL32(18, 22, 28, 255) : IM_COL32(150, 166, 186, 255), letter);
        };
        box(0, "M", muted, header.hoverMute, IM_COL32(210, 84, 76, 255));
        if (header.solo)
            box(1, "S", soloed, header.hoverSolo, IM_COL32(222, 184, 66, 255));
        box(2, "L", locked, header.hoverLock, IM_COL32(230, 140, 54, 255));
    }
#else
    (void)draw;
    (void)sequence;
    (void)headers;
    (void)pinnedX;
    (void)labelWidth;
    (void)rowHeight;
    (void)contentX;
    (void)contentWidth;
#endif
}

SceneObjectId CinematicsWorkspaceController::SelectedTrackObject(const CinematicSequence& sequence) const {
    SEQUENCER::SequenceBindingId binding{};
    if (selectionKind_ == SelectionKind::Object) {
        for (const auto& track : sequence.objectTracks)
            if (track.id == selectedId_)
                binding = track.target;
    } else if (selectionKind_ == SelectionKind::AnimationTrack) {
        for (const auto& track : sequence.animationTracks)
            if (track.id == selectedId_)
                binding = track.targetBinding;
    } else if (selectionKind_ == SelectionKind::Animation) {
        for (const auto& track : sequence.animationTracks)
            for (const auto& clip : track.clips)
                if (clip.id == selectedId_)
                    binding = track.targetBinding;
    }
    SceneObjectId object;
    if (!binding.IsValid() || !previewBindings_.Resolve(sequence.bindings, binding, object))
        return {};
    return object;
}

void CinematicsWorkspaceController::LinkSceneSelectionToTracks(CinematicSequence& sequence, SceneObjectId active) {
    if (active == linkedObject_)
        return;
    linkedObject_ = active;
    if (active.value == 0)
        return;
    // 場面で選んだ物体を結んだ軌があれば、その軌を選んで時間軸をそこへ送る（物体軌を先に、無ければ动画轨）。
    const auto bound = [&](SEQUENCER::SequenceBindingId binding) {
        SceneObjectId object;
        return binding.IsValid() && previewBindings_.Resolve(sequence.bindings, binding, object) && object == active;
    };
    for (const auto& track : sequence.objectTracks)
        if (bound(track.target)) {
            selectionKind_ = SelectionKind::Object;
            selectedId_ = track.id;
            selectedObjectKey_ = -1;
            scrollToLane_ = LaneKey("object", track.id);
            return;
        }
    for (const auto& track : sequence.animationTracks)
        if (bound(track.targetBinding)) {
            selectionKind_ = SelectionKind::AnimationTrack;
            selectedId_ = track.id;
            scrollToLane_ = LaneKey("anim", track.id);
            return;
        }
}

bool CinematicsWorkspaceController::DrawSelectionBreadcrumb(const CinematicSequence& sequence) {
    bool shown = false;
#if defined(HIKARI_WITH_EDITOR)
    std::string type, track, clip;
    float start = 0.0f, end = 0.0f;
    if (!SelectedClipRange(sequence, start, end))
        return false;
    char number[48];
    switch (selectionKind_) {
    case SelectionKind::Shot:
        type = TEXT::Localize("cine.shotTrack");
        track = TEXT::Localize("cine.shot");
        for (const auto& shot : sequence.cameraCutTrack.clips)
            if (shot.id == selectedId_)
                clip = shot.camera.name;
        break;
    case SelectionKind::Cue:
        type = TEXT::Localize("cine.cueTrack");
        for (const auto& cue : sequence.presentationCueTrack.clips)
            if (cue.id == selectedId_) {
                track = TEXT::Localize(cue.kind == SEQUENCER::PresentationCueKind::Vfx ? "cine.vfx" : "cine.audio");
                clip = cue.name;
            }
        break;
    case SelectionKind::Effect:
        type = TEXT::Localize("cine.screenFx");
        for (const auto& effect : sequence.screenEffects)
            if (effect.id == selectedId_) {
                track = TEXT::Localize("cine.screenFx");
                clip = effect.name;
            }
        break;
    case SelectionKind::Event:
        type = TEXT::Localize("cine.eventTrack");
        for (const auto& event : sequence.eventTrack.clips)
            if (event.id == selectedId_) {
                for (const auto& group : BuildEventGroups(sequence))
                    if (std::find(group.lanes.begin(), group.lanes.end(), event.name) != group.lanes.end())
                        track = group.key.ends_with('.') ? group.key + "*" : group.key;
                clip = eventCatalog_.DisplayLabel(event.name);
            }
        break;
    case SelectionKind::Text:
        type = TEXT::Localize("cine.textTrackKind");
        track = TEXT::Localize("cine.textTrack");
        for (const auto& text : sequence.textTrack.clips)
            if (text.id == selectedId_)
                clip = SEQUENCER::GetSequenceTextLabel(text);
        break;
    case SelectionKind::Animation:
        type = TEXT::Localize("cine.animationTrack");
        for (const auto& animation : sequence.animationTracks)
            for (const auto& item : animation.clips)
                if (item.id == selectedId_) {
                    track = animation.name;
                    clip = item.clipName;
                }
        break;
    case SelectionKind::AnimationTrack:
        type = TEXT::Localize("cine.animationTrack");
        for (const auto& animation : sequence.animationTracks)
            if (animation.id == selectedId_)
                track = animation.name;
        break;
    case SelectionKind::Speed:
        type = TEXT::Localize("cine.speedTrack");
        track = TEXT::Localize("cine.speed");
        for (const auto& segment : sequence.speedTrack.segments)
            if (segment.id == selectedId_) {
                std::snprintf(number, sizeof(number), "×%.2f", static_cast<double>(segment.rate));
                clip = number;
            }
        break;
    case SelectionKind::Hold:
        type = TEXT::Localize("cine.speedTrack");
        track = TEXT::Localize("cine.speedHold");
        for (const auto& hold : sequence.speedTrack.holds)
            if (hold.id == selectedId_) {
                std::snprintf(number, sizeof(number), "%.2f s", static_cast<double>(hold.holdSeconds));
                clip = number;
            }
        break;
    case SelectionKind::Object:
        type = TEXT::Localize("cine.objectTrack");
        for (const auto& object : sequence.objectTracks)
            if (object.id == selectedId_)
                track = object.name;
        break;
    }
    std::string line = type;
    if (!track.empty())
        line += " › " + track;
    if (!clip.empty())
        line += " › " + clip;
    ImGui::TextDisabled("%s", line.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton(TEXT::Localize("cine.playheadToSelection").c_str())) {
        cursor_.Pause();
        cursor_.Seek(std::clamp(start, 0.0f, sequence.durationSeconds));
        previewEnabled_ = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", TEXT::Localize("cine.playheadToSelectionTip").c_str());
    ImGui::Separator();
    shown = true;
#else
    (void)sequence;
#endif
    return shown;
}

} // namespace HIKARI::EDITOR
