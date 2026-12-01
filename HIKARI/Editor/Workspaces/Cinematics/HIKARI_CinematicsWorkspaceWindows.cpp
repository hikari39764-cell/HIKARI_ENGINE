#include "Editor/Shell/HIKARI_EditorDockLayout.h"
#include "Core/Text/HIKARI_Localization.h"
#include "Core/HIKARI_TimeService.h"
#include "Project/HIKARI_ProjectContext.h"
#include "Editor/HIKARI_EditorContext.h"
#include "Editor/Style/HIKARI_EditorGlyphs.h"
#include "Editor/Style/HIKARI_EditorWidgets.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "Render3D/Views/HIKARI_EditorInteractiveViewRenderer.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"
#include <algorithm>
#if defined(HIKARI_WITH_EDITOR)
#include "imgui.h"
#include "imgui_internal.h"
#endif

namespace HIKARI::EDITOR {
void CinematicsWorkspaceController::DrawDockSpace(bool reset) const {
#if defined(HIKARI_WITH_EDITOR)
    if (!(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable))
        return;
    const auto* viewport = ImGui::GetMainViewport();
    // 二画面を既定配置に追加。安定 ID は言語を変更しても共通。
    const auto id = ImGui::GetID("HIKARI_CinematicsDockSpace_v10");
    // 「镜头 | 舞台 | 并排」の切り替え：その並べ方で作り直す。镜头と舞台は同じ節の分頁、並排は左右（か上下）。
    ViewLayout layout = ViewLayout::SideBySide;
    if (pendingDockLayout_) {
        layout = *pendingDockLayout_;
        pendingDockLayout_.reset();
        viewFocusLayout_ = layout;
        viewFocusFrames_ = 3;
        reset = true;
    }
    if (reset || !ImGui::DockBuilderGetNode(id)) {
        ImGui::DockBuilderRemoveNode(id);
        ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodePos(id, viewport->WorkPos);
        ImGui::DockBuilderSetNodeSize(id, viewport->WorkSize);
        ImGuiID center = id, timeline = 0, left = 0, right = 0, monitor = 0;
        // 时间轴は行が増えても読める高さ、左の镜头と素材は页签の名前が省略されない幅。
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.30f, &timeline, &center);
        const float scale = ImGui::GetFontSize() / 16.0f;
        const float width = (std::max)(1.0f, viewport->WorkSize.x);
        const float leftWidth = std::clamp(280.0f * scale, width * 0.13f, width * 0.22f);
        const float rightWidth = std::clamp(340.0f * scale, width * 0.17f, width * 0.26f);
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, leftWidth / width, &left, &center);
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, rightWidth / (width - leftWidth), &right, &center);
        // 空間视图と画面は、16:9 の画が大きく出る方の並べ方にする（縦長の中央に横に並べると上下が空く）。
        const float centerWidth = width - leftWidth - rightWidth;
        const float centerHeight = viewport->WorkSize.y * 0.70f;
        const float sideBySide = (std::min)(centerWidth * 0.5f, centerHeight * 16.0f / 9.0f);
        const float stacked = (std::min)(centerWidth, centerHeight * 0.5f * 16.0f / 9.0f);
        const bool stackViews = stacked > sideBySide;
        if (layout == ViewLayout::SideBySide)
            ImGui::DockBuilderSplitNode(center, stackViews ? ImGuiDir_Down : ImGuiDir_Right, 0.48f, &monitor, &center);
        else
            monitor = center;
        ImGui::DockBuilderDockWindow("###Cinematics/Space", center);
        ImGui::DockBuilderDockWindow("素材与镜头###Cinematics/Resources", left);
        ImGui::DockBuilderDockWindow("画面###Cinematics/Monitor", monitor);
        ImGui::DockBuilderDockWindow("属性与效果###Cinematics/Inspector", right);
        ImGui::DockBuilderDockWindow("演出时间轴###Cinematics/Timeline", timeline);
        ImGui::DockBuilderFinish(id);
    }
    HIKARI::EDITOR::DrawWorkspaceDockSpace(id, viewport);
#endif
}

CinematicsWorkspaceResult CinematicsWorkspaceController::Draw(DocumentSceneBase& scene, EditorContext& context,
                                                              EditorWorkspaceHost& workspaceHost,
                                                              EditorOperationRegistry& operations) {
    CinematicsWorkspaceResult result;
    result.statusMessage.swap(pendingStatusMessage_);
#if defined(HIKARI_WITH_EDITOR)
    if (sequenceDocumentController_.ConsumeTimelineResetRequested())
        ResetEditing(scene);
    auto& document = sequenceDocumentController_.GetDocument();
    // 「镜头 | 舞台 | 并排」の切り替えは、窓を始める前にドックへ反映する。
    ApplyRequestedViewLayout();
    // 游戏提示登記（項目の文件が変われば読み直す）。
    eventCatalog_.Refresh(GetProjectContext().GetRoot());
    bool enabled = !scene.IsRuntimePlayActive();
    activeSceneObject_ = context.selection.GetActiveObjectId();
    if (ImGui::Begin(TEXT::LocalizeWindow("cine.assetsShots", "Cinematics/Resources").c_str(), nullptr,
                     ImGuiWindowFlags_NoCollapse)) {
        auto toolbar =
            sequenceDocumentToolbar_.Draw(sequenceDocumentController_, scene.GetAssetDatabase(), &ActiveSequence(scene),
                                          scene.GetCurrentSceneDisplayName(), sequenceLibraryVisible_, enabled);
        result.saveSceneRequested = toolbar.saveEmbeddedSceneRequested;
        if (toolbar.toggleLibraryRequested)
            sequenceLibraryVisible_ = !sequenceLibraryVisible_;
        if (!toolbar.statusMessage.empty())
            result.statusMessage = toolbar.statusMessage;
        if (sequenceDocumentController_.ConsumeTimelineResetRequested())
            ResetEditing(scene);
        auto& settings = document.GetSettings(scene.GetSceneDocument().cinematics);
        if (settings.sequences.size() > 1 && ImGui::BeginCombo(TEXT::LocalizeWindow("cine.current", "当前演出").c_str(),
                                                               ActiveSequence(scene).name.c_str())) {
            for (const auto& item : settings.sequences) {
                ImGui::PushID(static_cast<int>(item.id.value));
                if (ImGui::Selectable(item.name.c_str(), item.id == activeSequenceId_)) {
                    ResetEditing(scene);
                    activeSequenceId_ = item.id;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (sequenceLibraryVisible_ &&
            ImGui::CollapsingHeader(TEXT::LocalizeWindow("cine.asset", "演出资产").c_str())) {
            auto library = sequenceLibraryPanel_.Draw(scene.GetAssetDatabase(), document.GetAssetGuid(), enabled);
            if (library.action == SequenceLibraryActionKind::OpenAsset)
                RequestOpenSequenceAsset(scene, library.assetGuid, result.statusMessage);
            if (library.action == SequenceLibraryActionKind::NewAsset)
                RequestNewSequenceAsset(scene, result.statusMessage);
        }
    }
    ImGui::End();
    auto before = document.GetSettings(scene.GetSceneDocument().cinematics);
    auto& sequence = ActiveSequence(scene);
    // 場面で選んだ物体を結んだ軌があれば、時間軸でその軌を選んで見える所へ送る。
    LinkSceneSelectionToTracks(sequence, activeSceneObject_);
    if (!cursor_.IsBound())
        cursor_.Bind(sequence.durationSeconds);
    cursor_.SetDuration(sequence.durationSeconds);
    if (requestedEndpoint_) {
        const float time = *requestedEndpoint_ ? sequence.durationSeconds : 0.f;
        cursor_.Pause();
        cursor_.Seek(time);
        for (const auto& shot : sequence.cameraCutTrack.clips)
            if (time >= shot.startTimeSeconds && time <= shot.startTimeSeconds + shot.durationSeconds) {
                selectedId_ = shot.id;
                selectionKind_ = SelectionKind::Shot;
                break;
            }
        stageInitialized_ = false;
        previewEnabled_ = true;
        previewChanged_ = true;
        requestedEndpoint_.reset();
    }
    if (autoPreview_ && enabled && !sequence.cameraCutTrack.clips.empty()) {
        previewEnabled_ = true;
        autoPreview_ = false;
    }
    bool changed = false;
    if (ImGui::Begin(TEXT::LocalizeWindow("cine.assetsShots", "Cinematics/Resources").c_str())) {
        ImGui::BeginDisabled(!enabled);
        changed |= DrawResources(scene, sequence, context, operations);
        ImGui::EndDisabled();
    }
    ImGui::End();
    if (ImGui::Begin(TEXT::LocalizeWindow("cine.timeline", "Cinematics/Timeline").c_str(), nullptr,
                     ImGuiWindowFlags_NoCollapse)) {
        ImGui::BeginDisabled(!enabled);
        changed |= DrawTransport(scene, sequence);
        changed |= DrawTimeline(scene, sequence);
        ImGui::EndDisabled();
    }
    ImGui::End();
    if (ImGui::Begin(TEXT::LocalizeWindow("cine.inspector", "Cinematics/Inspector").c_str(), nullptr,
                     ImGuiWindowFlags_NoCollapse)) {
        ImGui::BeginDisabled(!enabled);
        if (!previewDiagnostic_.empty())
            ImGui::TextWrapped("%s", previewDiagnostic_.c_str());
        changed |= DrawInspector(scene, sequence, operations);
        ImGui::EndDisabled();
    }
    ImGui::End();
    // 分頁にまとめた直後のフレームは、前面にしたい窓を先に始める（新しい節は最初に始めた窓の頁を開く）。
    if (viewFocusLayout_ && *viewFocusLayout_ == ViewLayout::Stage && viewFocusFrames_ >= 2) {
        changed |= DrawStage(scene, sequence, context, workspaceHost, enabled);
        DrawMonitor(scene, workspaceHost, result);
    } else {
        DrawMonitor(scene, workspaceHost, result);
        changed |= DrawStage(scene, sequence, context, workspaceHost, enabled);
    }
    // キーの投影だけでなく原本も戻し、キャンセルで自動補間や共有参照の状態を焼き込まない。
    if (curveView_.editing.Active() && !curveGestureBefore_)
        if (const auto* original = FindCinematicSequence(before, activeSequenceId_))
            curveGestureBefore_ = *original;
    if (curveView_.cancelled && curveGestureBefore_) {
        sequence = *curveGestureBefore_;
        changed = true;
        curveView_.cancelled = false;
    }
    if (!curveView_.editing.Active())
        curveGestureBefore_.reset();
    if (changed) {
        NormalizeCinematicSequence(sequence);
        previewChanged_ = true;
        if (document.IsEmbeddedScene())
            result.cinematicsChanged = true;
        else
            document.RecordApplied(std::move(before), mergeId_);
    }
    // 飛行録画の間は右ボタンを離しても一つの取り消しにまとめる。
    if (ImGui::IsAnyItemActive() || flight_ == FlightState::Recording)
        result.timelineEditMergeId = mergeId_;
    else {
        document.SealMerge();
        ++mergeId_;
    }
    if (enabled && previewEnabled_) {
        const bool wasPlaying = cursor_.IsPlaying();
        // 变速轨は Play と同じ時計で効かせる（演出は毎フレーム作り直されうるので、その都度渡す）。
        // 预览だけの静音・独奏で变速を止めた時は、写しの空の变速で時計を進める。
        const auto& previewView = PreviewSequenceView(sequence);
        cursor_.SetSpeedTrack(&previewView.speedTrack);
        auto evaluation = cursor_.Tick(ImGui::GetIO().DeltaTime, SEQUENCER::SequenceEvaluationMode::Preview);
        previewHolding_ = evaluation.holding;
        if (selectionPreviewRange_ && wasPlaying) {
            const auto [first, last] = *selectionPreviewRange_;
            const float time = cursor_.GetTimeSeconds();
            if ((previewRate_ > 0 && time >= last) || (previewRate_ < 0 && time <= first)) {
                cursor_.Seek(previewRate_ > 0 ? first : last);
                SEQUENCER::SequencePlaybackOptions options;
                options.playbackRate = previewRate_;
                options.holdAtEnd = true;
                cursor_.Play(options);
                evaluation = cursor_.Tick(0, SEQUENCER::SequenceEvaluationMode::Preview);
            }
        }
        // 預覧だけの静音・独奏があれば、それを反映した写しで流す（資産は変えない）。
        if (!scene.PreviewSequence(previewView, GetSequenceDocument().GetAssetGuid(),
                                   previewBindings_, evaluation, previewChanged_)) {
            pendingStatusMessage_ = TEXT::Localize("cine.previewNotReady");
            previewDiagnostic_ = "无法预览。请在“对象绑定”指定有效相机；缺失槽：";
            for (const auto& binding : sequence.bindings) {
                SceneObjectId object;
                if (binding.required && !previewBindings_.Resolve(sequence.bindings, binding.id, object))
                    previewDiagnostic_ += binding.slotName + " ";
            }
            previewEnabled_ = false;
            if (ownsPreview_) {
                scene.EndSequencePreview();
                ownsPreview_ = false;
            }
        } else
            previewDiagnostic_.clear();
        ownsPreview_ = previewEnabled_;
        previewChanged_ = false;
    } else if (ownsPreview_) {
        scene.EndSequencePreview();
        ownsPreview_ = false;
    }
    if (!result.statusMessage.empty()) {
        if (ImGui::Begin(TEXT::LocalizeWindow("cine.timeline", "Cinematics/Timeline").c_str()))
            ImGui::TextWrapped("%s", result.statusMessage.c_str());
        ImGui::End();
    }
    sequenceDocumentToolbar_.DrawPendingConfirmation(sequenceDocumentController_, scene.GetAssetDatabase(),
                                                     result.statusMessage);
    // 監視器と空間视图のクリックで拾った物体を、場面の選択にする（次のフレームで時間軸が連動する）。
    if (pickedObject_.value != 0) {
        if (GameObject* object = scene.GetWorld().FindObject(pickedObject_))
            context.selection.SelectObject(scene.GetWorld(), object);
        pickedObject_ = {};
    }
#endif
    return result;
}
} // namespace HIKARI::EDITOR
