#include "Core/Text/HIKARI_Localization.h"
#include "Editor/HIKARI_EditorViewportInput.h"
#include "Editor/Views/HIKARI_EditorViewInputGate.h"
#include "Editor/Style/HIKARI_EditorGlyphs.h"
#include "Editor/Style/HIKARI_EditorWidgets.h"
#include "Editor/Views/HIKARI_EditorViewportGeometry.h"
#include "Editor/Views/HIKARI_EditorViewGuides.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "Runtime/Presentation/HIKARI_FramePresentationService.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Vfx/Post/HIKARI_PostSystem.h"
#include "Scene/Sequencer/Tracks/HIKARI_SequenceSpeedTrack.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "imgui.h"
namespace HIKARI::EDITOR {
// 画面の左下に重ねる镜头の情報：镜头名、镜头内の時刻 / 全局の時刻、焦点距離（縦 24mm 判の換算）、变速の倍率、停顿。
// 編集器の画面にだけ描く（ゲームの出力には入らない）。bottom は情報を置く下端。
void CinematicsWorkspaceController::DrawMonitorInfo(const CinematicSequence& sequence, const Camera3D* camera, float x,
                                                    float bottom, float width) {
    const float time = cursor_.GetTimeSeconds();
    const auto evaluation = SEQUENCER::EvaluateCameraCutTrack(sequence.cameraCutTrack, time);
    std::string line = TEXT::Localize("cine.noShot");
    char text[160];
    if (evaluation.IsValid())
        for (const auto& shot : sequence.cameraCutTrack.clips)
            if (shot.id == evaluation.clipId) {
                std::snprintf(text, sizeof(text), TEXT::Localize("cine.monitorInShot").c_str(),
                              FormatTimelineTime(evaluation.localTimeSeconds).c_str(),
                              FormatTimelineTime(shot.durationSeconds).c_str());
                line = shot.camera.name + "   " + text;
            }
    std::snprintf(text, sizeof(text), TEXT::Localize("cine.monitorGlobal").c_str(), FormatTimelineTime(time).c_str());
    line += std::string("   ") + text;
    std::string lens;
    if (camera != nullptr) {
        const float fov = camera->GetFovYRad();
        std::snprintf(text, sizeof(text), TEXT::Localize("cine.monitorLens").c_str(),
                      static_cast<double>(12.0f / std::tan(fov * 0.5f)), static_cast<double>(fov * 180.0f / 3.14159265f));
        lens = text;
    }
    const float rate = SEQUENCER::EvaluateSequenceSpeedRate(sequence.speedTrack, time);
    if (std::abs(rate - 1.0f) > 0.005f) {
        std::snprintf(text, sizeof(text), TEXT::Localize("cine.monitorSpeed").c_str(), static_cast<double>(rate));
        lens += std::string("   ") + text;
    }
    const bool holding = previewHolding_ && cursor_.IsPlaying();
    if (holding)
        lens += "   " + TEXT::Localize("cine.monitorHolding");
    const ImVec2 first = ImGui::CalcTextSize(line.c_str()), second = ImGui::CalcTextSize(lens.c_str());
    const float lineHeight = ImGui::GetTextLineHeight();
    const float boxWidth = (std::min)(width, (std::max)(first.x, second.x) + 16.0f);
    const float boxHeight = lineHeight * (lens.empty() ? 1.0f : 2.0f) + 10.0f;
    auto* draw = ImGui::GetWindowDrawList();
    const float top = bottom - boxHeight;
    draw->PushClipRect({x, top}, {x + boxWidth, bottom}, true);
    draw->AddRectFilled({x, top}, {x + boxWidth, bottom}, IM_COL32(10, 14, 20, 170), 4.0f);
    draw->AddText({x + 8.0f, top + 5.0f}, IM_COL32(236, 242, 250, 255), line.c_str());
    if (!lens.empty())
        draw->AddText({x + 8.0f, top + 5.0f + lineHeight}, holding ? IM_COL32(255, 170, 120, 255) : IM_COL32(190, 206, 226, 255),
                      lens.c_str());
    draw->PopClipRect();
}


void CinematicsWorkspaceController::DrawMonitor(DocumentSceneBase& scene, EditorWorkspaceHost& host,
                                                CinematicsWorkspaceResult& result) {
    auto& view = host.GetCinematicsGameView();
    view.cameraBinding.kind = EditorViewCameraSourceKind::SceneDirector;
    if (!ImGui::Begin(TEXT::LocalizeWindow("cine.view", "Cinematics/Monitor").c_str(), nullptr,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse)) {
        view.extent = {};
        SERVICES::SetEditorGameViewportSize(0, 0, false);
        ClearGameViewportInputRect();
        ImGui::End();
        return;
    }
    if (IconToggleButton(EditorGlyph::WorldSpace, "spaceView", spaceView_, {26, 26},
                         TEXT::Localize("cine.stage").c_str())) {
        spaceView_ = !spaceView_;
        if (spaceView_)
            directorViewPanel_.FrameTargetCamera(scene, {});
    }
    NextToolbarItem(130);
    if (IconToggleButton(EditorGlyph::Keyframe, "autoKey", autoKey_, {26, 26}, TEXT::Localize("cine.autoKey").c_str()))
        autoKey_ = !autoKey_;
    NextToolbarItem(130);
    StatusBadge(scene.IsRuntimePlayActive() ? TEXT::Localize("cine.gameRunning").c_str()
                : previewEnabled_           ? TEXT::Localize("cine.previewing").c_str()
                                            : TEXT::Localize("cine.freeView").c_str(),
                previewEnabled_ ? EditorStatusTone::Ready : EditorStatusTone::Normal);
    NextToolbarItem(130);
    ImGui::TextDisabled("%s", autoKey_ ? TEXT::Localize("cine.recordKeys").c_str()
                                       : TEXT::Localize("cine.updateBase").c_str());
    // 構図補助は実際の画面にも提供する。設定はこの視口が持ち、演出資産やゲーム描画へ保存しない。
    const std::string& guidesLabel = TEXT::Localize("ui.viewGuides.title");
    NextToolbarItem(ImGui::CalcTextSize(guidesLabel.c_str()).x + ImGui::GetStyle().FramePadding.x * 2);
    if (ImGui::Button(guidesLabel.c_str()))
        ImGui::OpenPopup("cinematicsMonitorGuides");
    if (ImGui::BeginPopup("cinematicsMonitorGuides")) {
        DrawEditorViewGuidesMenu(view.visualization.guides);
        ImGui::Separator();
        ImGui::TextDisabled("%s", TEXT::Localize("cine.monitorGuidesNote").c_str());
        if (ImGui::Button(TEXT::Localize("cine.monitorGuidesClear").c_str()))
            view.visualization.guides = {};
        ImGui::EndPopup();
    }
    // 视图の切り替え（镜头 | 舞台 | 并排）と、画面の隅の情報（编辑器の画面だけで、実際の出力には入らない）。
    DrawViewLayoutSwitch();
    const std::string& infoLabel = TEXT::Localize("cine.monitorInfo");
    NextToolbarItem(ImGui::CalcTextSize(infoLabel.c_str()).x + ImGui::GetStyle().FramePadding.x * 2 + 6);
    if (ToggleButton(infoLabel.c_str(), "monitorInfo", monitorInfo_, {}, TEXT::Localize("cine.monitorInfoTip").c_str()))
        monitorInfo_ = !monitorInfo_;
    if (scene.IsRuntimePlayActive())
        ImGui::TextWrapped("%s", TEXT::Localize("cine.playInputHelp").c_str());
    auto size = ImGui::GetContentRegionAvail();
    size.x = (std::max)(size.x, 1.0f);
    size.y = (std::max)(size.y, 1.0f);
    const auto fit = FitEditorViewport(size.x, size.y, 16.0f / 9.0f);
    auto origin = ImGui::GetCursorScreenPos();
    origin.x += fit.offsetX;
    origin.y += fit.offsetY;
    ImGui::SetCursorScreenPos(origin);
    view.extent = {static_cast<uint32_t>(fit.width), static_cast<uint32_t>(fit.height)};
    view.interaction.visible = true;
    SERVICES::SetEditorGameViewportSize(static_cast<int>(fit.width), static_cast<int>(fit.height), true);
    const auto srv = POST::PostSystem::GetEditorViewportSrv();
    const bool ready = POST::PostSystem::IsEditorViewportReady() && srv.ptr;
    if (ready)
        ImGui::Image(reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(srv.ptr)), {fit.width, fit.height});
    else {
        ImGui::Dummy({fit.width, fit.height});
        ImGui::GetWindowDrawList()->AddText({origin.x + 20, origin.y + 20}, IM_COL32(170, 180, 190, 255),
                                            TEXT::Localize("cine.waitingFrame").c_str());
    }
    const bool imageHovered = ready && ImGui::IsItemHovered();
    // 画面の中の物体を押すと拾う（時間軸が、その物体を結んだ軌を選ぶ）。Play 中はゲームの入力なので拾わない。
    if (imageHovered && !scene.IsRuntimePlayActive() && !ImGui::GetIO().KeyAlt &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) && scene.GetResolvedCameraFrame().valid) {
        const auto mouse = ImGui::GetIO().MousePos;
        if (const SceneObjectId picked = viewportPicker_.PickObject(
                scene.GetResolvedCameraFrame().camera, {origin.x, origin.y, fit.width, fit.height}, {mouse.x, mouse.y});
            picked.value != 0)
            pickedObject_ = picked;
    }
    if (ready) {
        // Scene の自由視点ではなく、ゲーム／演出が解決した最終相機で水平線を投影する。
        const auto& cameraFrame = scene.GetResolvedCameraFrame();
        DrawEditorViewGuides(*ImGui::GetWindowDrawList(), origin.x, origin.y, fit.width, fit.height,
                             view.visualization.guides, cameraFrame.valid ? &cameraFrame.camera : nullptr);
    }
    if (scene.IsRuntimePlayActive() && ready) {
        SetGameViewportInputRect(origin.x, origin.y, fit.width, fit.height, ImGui::IsWindowFocused());
        SetGameViewportGizmoCapture(false);
        result.playViewport = {static_cast<int32_t>(std::lround(origin.x)), static_cast<int32_t>(std::lround(origin.y)),
                               static_cast<int32_t>(std::lround(origin.x + fit.width)),
                               static_cast<int32_t>(std::lround(origin.y + fit.height))};
        result.playViewportClicked = ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                                     !QueryEditorViewInputBlockState().pointer;
    } else
        ClearGameViewportInputRect();
    // 画面の左上：この時刻に実行時だけ出る提示（预览の完全さ）。左下：镜头の情報。
    if (!scene.IsRuntimePlayActive() && previewEnabled_)
        DrawPreviewCompleteness(ActiveSequence(scene), origin.x + 8.0f, origin.y + 8.0f);
    if (ready && monitorInfo_ && !scene.IsRuntimePlayActive()) {
        const auto& cameraFrame = scene.GetResolvedCameraFrame();
        DrawMonitorInfo(ActiveSequence(scene), cameraFrame.valid ? &cameraFrame.camera : nullptr, origin.x + 8.0f,
                        origin.y + fit.height - 8.0f, fit.width - 16.0f);
    }
    ImGui::End();
}
} // namespace HIKARI::EDITOR
