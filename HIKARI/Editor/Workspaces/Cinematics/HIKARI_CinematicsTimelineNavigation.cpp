#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Commands/HIKARI_EditorCommandRouter.h"
#include "Editor/Style/HIKARI_EditorWidgets.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "Scene/Sequencer/Tracks/HIKARI_SequenceSpeedTrack.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#if defined(HIKARI_WITH_EDITOR)
#include "imgui.h"
#endif

namespace HIKARI::EDITOR {

std::vector<float> CinematicsWorkspaceController::CollectCutPoints(const CinematicSequence& sequence) const {
    std::vector<float> points;
    const auto add = [&](float seconds) {
        if (std::isfinite(seconds) && seconds >= 0.0f)
            points.push_back(seconds);
    };
    const auto range = [&](float start, float duration) {
        add(start);
        add(start + duration);
    };
    for (const auto& shot : sequence.cameraCutTrack.clips)
        range(shot.startTimeSeconds, shot.durationSeconds);
    for (const auto& cue : sequence.presentationCueTrack.clips)
        range(cue.startSeconds, cue.durationSeconds);
    for (const auto& effect : sequence.screenEffects)
        range(effect.start, effect.duration);
    for (const auto& event : sequence.eventTrack.clips)
        add(event.startSeconds);
    for (const auto& text : sequence.textTrack.clips)
        range(text.startSeconds, text.durationSeconds);
    for (const auto& track : sequence.animationTracks)
        for (const auto& clip : track.clips)
            range(clip.startSeconds, clip.durationSeconds);
    for (const auto& segment : sequence.speedTrack.segments)
        range(segment.startSeconds, segment.durationSeconds);
    for (const auto& hold : sequence.speedTrack.holds)
        add(hold.atSeconds);
    for (const auto& track : sequence.objectTracks)
        if (!track.keys.empty()) {
            add(track.keys.front().time);
            add(track.keys.back().time);
        }
    std::sort(points.begin(), points.end());
    // 1/10000 秒より近い点は同じ点（片段が接している所で二度止まらない）。
    points.erase(std::unique(points.begin(), points.end(), [](float a, float b) { return std::abs(a - b) < 1.0e-4f; }),
                 points.end());
    return points;
}

bool CinematicsWorkspaceController::SeekCutPoint(const CinematicSequence& sequence, int direction) {
    const float now = cursor_.GetTimeSeconds();
    const auto points = CollectCutPoints(sequence);
    std::optional<float> found;
    for (const float point : points) {
        if (point > sequence.durationSeconds + 1.0e-4f)
            continue;
        if (direction > 0 && point > now + 1.0e-3f) {
            found = point;
            break;
        }
        if (direction < 0 && point < now - 1.0e-3f)
            found = point;
    }
    if (!found)
        return false;
    cursor_.Pause();
    cursor_.Seek(std::clamp(*found, 0.0f, sequence.durationSeconds));
    previewEnabled_ = true;
    return true;
}

void CinematicsWorkspaceController::StepTimelineFrame(const CinematicSequence& sequence, int frames) {
    // 演出に固有のフレームレートは無いので、編集 fps（既定 60）の刻みで進める。刻みの上にいなければ次の刻みへ寄せる。
    const float fps = (std::max)(1.0f, curveView_.fps);
    const float position = cursor_.GetTimeSeconds() * fps;
    const float rounded = std::round(position);
    const float base = std::abs(position - rounded) < 1.0e-3f ? rounded : (frames > 0 ? std::floor(position) : std::ceil(position));
    cursor_.Pause();
    cursor_.Seek(std::clamp((base + static_cast<float>(frames)) / fps, 0.0f, sequence.durationSeconds));
    previewEnabled_ = true;
}

bool CinematicsWorkspaceController::SelectedClipRange(const CinematicSequence& sequence, float& start,
                                                      float& end) const {
    const auto set = [&](float from, float duration) {
        start = from;
        end = from + duration;
        return true;
    };
    switch (selectionKind_) {
    case SelectionKind::Shot:
        for (const auto& shot : sequence.cameraCutTrack.clips)
            if (shot.id == selectedId_)
                return set(shot.startTimeSeconds, shot.durationSeconds);
        break;
    case SelectionKind::Cue:
        for (const auto& cue : sequence.presentationCueTrack.clips)
            if (cue.id == selectedId_)
                return set(cue.startSeconds, cue.durationSeconds);
        break;
    case SelectionKind::Effect:
        for (const auto& effect : sequence.screenEffects)
            if (effect.id == selectedId_)
                return set(effect.start, effect.duration);
        break;
    case SelectionKind::Event:
        for (const auto& event : sequence.eventTrack.clips)
            if (event.id == selectedId_)
                return set(event.startSeconds, event.durationSeconds);
        break;
    case SelectionKind::Text:
        for (const auto& text : sequence.textTrack.clips)
            if (text.id == selectedId_)
                return set(text.startSeconds, text.durationSeconds);
        break;
    case SelectionKind::Animation:
        for (const auto& track : sequence.animationTracks)
            for (const auto& clip : track.clips)
                if (clip.id == selectedId_)
                    return set(clip.startSeconds, clip.durationSeconds);
        break;
    case SelectionKind::AnimationTrack:
        for (const auto& track : sequence.animationTracks)
            if (track.id == selectedId_ && !track.clips.empty()) {
                start = track.clips.front().startSeconds;
                end = start;
                for (const auto& clip : track.clips) {
                    start = (std::min)(start, clip.startSeconds);
                    end = (std::max)(end, clip.startSeconds + clip.durationSeconds);
                }
                return true;
            }
        break;
    case SelectionKind::Speed:
        for (const auto& segment : sequence.speedTrack.segments)
            if (segment.id == selectedId_)
                return set(segment.startSeconds, segment.durationSeconds);
        break;
    case SelectionKind::Hold:
        for (const auto& hold : sequence.speedTrack.holds)
            if (hold.id == selectedId_)
                return set(hold.atSeconds, 0.0f);
        break;
    case SelectionKind::Object:
        for (const auto& track : sequence.objectTracks)
            if (track.id == selectedId_ && !track.keys.empty())
                return set(track.keys.front().time, track.keys.back().time - track.keys.front().time);
        break;
    }
    return false;
}

void CinematicsWorkspaceController::RequestTimelineRange(float start, float end) {
    pendingTimelineRange_ = std::pair{start, end};
}

void CinematicsWorkspaceController::HandleTimelineNavigationKeys(const CinematicSequence& sequence, bool focused) {
#if defined(HIKARI_WITH_EDITOR)
    const bool shift = ImGui::GetIO().KeyShift;
    const auto pressed = [&](int key, bool repeat) {
        return ConsumeEditorShortcut(EditorShortcutScope::Editing, key, focused, repeat);
    };
    // ← →：1 コマ（編集 fps）。Shift で前後の剪辑点。
    if (pressed(ImGuiKey_LeftArrow, true)) {
        if (shift)
            SeekCutPoint(sequence, -1);
        else
            StepTimelineFrame(sequence, -1);
    }
    if (pressed(ImGuiKey_RightArrow, true)) {
        if (shift)
            SeekCutPoint(sequence, 1);
        else
            StepTimelineFrame(sequence, 1);
    }
    if (pressed(ImGuiKey_Home, false)) {
        cursor_.Pause();
        cursor_.Seek(0.0f);
        previewEnabled_ = true;
    }
    if (pressed(ImGuiKey_End, false)) {
        cursor_.Pause();
        cursor_.Seek(sequence.durationSeconds);
        previewEnabled_ = true;
    }
    // F：全体を映す。Shift+F：選んだ片段を映す。
    if (pressed(ImGuiKey_F, false)) {
        float start = 0.0f, end = 0.0f;
        if (shift && SelectedClipRange(sequence, start, end))
            RequestTimelineRange(start, end);
        else
            fitTimelineRequested_ = true;
    }
#else
    (void)sequence;
    (void)focused;
#endif
}

std::string CinematicsWorkspaceController::FormatTimelineTime(float seconds) const {
    char text[48];
    if (timecodeDisplay_) {
        const int rate = (std::max)(1, static_cast<int>(std::lround(curveView_.fps)));
        const int frames = static_cast<int>(std::lround((std::max)(0.0f, seconds) * static_cast<float>(rate)));
        std::snprintf(text, sizeof(text), "%d:%02d", frames / rate, frames % rate);
    } else
        std::snprintf(text, sizeof(text), "%.2f s", static_cast<double>(seconds));
    return text;
}

void CinematicsWorkspaceController::DrawTimelineViewBar(const CinematicSequence& sequence) {
#if defined(HIKARI_WITH_EDITOR)
    if (ToggleButton(TEXT::Localize(timecodeDisplay_ ? "cine.timecode" : "cine.seconds").c_str(), "timelineTimeMode",
                     timecodeDisplay_, {}, TEXT::Localize("cine.timeDisplayTip").c_str())) {
        timecodeDisplay_ = !timecodeDisplay_;
    }
    ImGui::SameLine();
    SearchField("timelineLaneFilter", TEXT::Localize("cine.laneFilterHint").c_str(), laneFilter_.data(),
                laneFilter_.size(), 220.0f);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", TEXT::Localize("cine.laneFilterTip").c_str());
    // 事件が多い時：グループの一括開閉。
    const auto groups = BuildEventGroups(sequence);
    const bool anyGroup = std::any_of(groups.begin(), groups.end(), [](const auto& group) { return group.lanes.size() > 1; });
    if (anyGroup) {
        ImGui::SameLine();
        if (ImGui::SmallButton(TEXT::Localize("cine.collapseEventGroups").c_str()))
            for (const auto& group : groups)
                if (group.lanes.size() > 1)
                    collapsedEventGroups_.insert(group.key);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", TEXT::Localize("cine.collapseEventGroupsTip").c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(TEXT::Localize("cine.expandEventGroups").c_str()))
            collapsedEventGroups_.clear();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", TEXT::Localize("cine.timelineNavHint").c_str());
#else
    (void)sequence;
#endif
}

void CinematicsWorkspaceController::DrawTimelinePlayheadTag(ImDrawList& draw, const CinematicSequence& sequence,
                                                            float playheadX, float originY, float pinnedX) {
#if defined(HIKARI_WITH_EDITOR)
    // 再生位置の上の時刻。右端に近ければ左側へ出す。
    const std::string time = FormatTimelineTime(cursor_.GetTimeSeconds());
    const ImVec2 size = ImGui::CalcTextSize(time.c_str());
    const float windowRight = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    float x = playheadX + 9.0f;
    if (x + size.x + 8.0f > windowRight)
        x = playheadX - 9.0f - size.x - 8.0f;
    draw.AddRectFilled({x, originY + 2.0f}, {x + size.x + 8.0f, originY + size.y + 6.0f}, IM_COL32(22, 52, 60, 245), 3.0f);
    draw.AddText({x + 4.0f, originY + 4.0f}, IM_COL32(150, 240, 248, 255), time.c_str());
    // 左上：今の镜头の名前（ラベル欄の上の空き）。
    const auto evaluation = SEQUENCER::EvaluateCameraCutTrack(sequence.cameraCutTrack, cursor_.GetTimeSeconds());
    std::string shotName = TEXT::Localize("cine.noShot");
    if (evaluation.IsValid())
        for (const auto& shot : sequence.cameraCutTrack.clips)
            if (shot.id == evaluation.clipId)
                shotName = shot.camera.name;
    draw.PushClipRect({pinnedX + 4.0f, originY}, {pinnedX + kTimelineLabelWidth - 4.0f, originY + 26.0f}, true);
    draw.AddText({pinnedX + 10.0f, originY + 5.0f}, IM_COL32(255, 214, 128, 255), (TEXT::Localize("cine.shot") + "  " + shotName).c_str());
    draw.PopClipRect();
#else
    (void)draw;
    (void)sequence;
    (void)playheadX;
    (void)originY;
    (void)pinnedX;
#endif
}

} // namespace HIKARI::EDITOR
