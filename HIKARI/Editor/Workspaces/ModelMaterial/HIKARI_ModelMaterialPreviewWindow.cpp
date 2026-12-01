#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialWorkspaceController.h"
#include <algorithm>
#include "Core/HIKARI_TimeService.h"
#include "Editor/Preview/HIKARI_ModelPreviewPicking.h"
#include "Editor/Style/HIKARI_EditorGlyphs.h"
#include "Editor/Style/HIKARI_EditorWidgets.h"
#include "Editor/Views/HIKARI_EditorViewInputGate.h"
#include "Editor/Views/HIKARI_EditorViewImGuiInput.h"
#include "Editor/Workspaces/HIKARI_EditorWorkspaceHost.h"
#include "Render3D/Views/HIKARI_EditorInteractiveViewRenderer.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "imgui.h"
#include "imgui_internal.h"
namespace HIKARI::EDITOR {
namespace {
const char* DebugModeLabel(ModelMaterialWorkspaceController::PreviewDebugMode mode) noexcept {
    switch (mode) {
    case ModelMaterialWorkspaceController::PreviewDebugMode::Lit: return TEXT::Localize("ui.debugView.lit").c_str();
    case ModelMaterialWorkspaceController::PreviewDebugMode::Neutral: return TEXT::Localize("cine.neutral").c_str();
    case ModelMaterialWorkspaceController::PreviewDebugMode::Clay:
        return TEXT::Localize("editor.ui.clay.e00d56").c_str();
    case ModelMaterialWorkspaceController::PreviewDebugMode::Unlit:
        return TEXT::Localize("ui.assetInspector.unlit").c_str();
    }
    return TEXT::Localize("ui.debugView.lit").c_str();
}

} // namespace

void ModelMaterialWorkspaceController::DrawPreviewToolbar(DocumentSceneBase& scene,
                                                          ModelMaterialWorkspaceResult& result,
                                                          EditorCommandRouter& commandRouter) {
    if (!nodePreviewId_.empty()) {
        StatusBadge(TEXT::Localize("material.inspect.active").c_str(), EditorStatusTone::Warning);
        ImGui::SameLine();
        if (IconButton(EditorGlyph::Close, "##EndNodePreview", EditorButtonTone::Quiet, {},
                       TEXT::Localize("material.inspect.end").c_str())) {
            nodePreviewId_.clear();
            nodePreviewRefreshPending_ = true;
        }
    }
    constexpr ImVec2 kIconSize{28.0f, 28.0f};
    ToolbarLabel(authoringMode_ == AuthoringMode::MaterialAsset ? TEXT::Localize("material.preview.sphere").c_str()
                 : IsEditingModel()                             ? modelDisplayName_.c_str()
                                                                : TEXT::Localize("material.preview.noModel").c_str());
    ImGui::SameLine();
    if (authoringMode_ == AuthoringMode::MaterialAsset) {
        StatusBadge(TEXT::Localize("editor.ui.standalone.material.f1ffe4").c_str(), EditorStatusTone::Ready);
    } else {
        const size_t overrideCount =
            static_cast<size_t>(std::count_if(slots_.begin(), slots_.end(), [](const SlotState& slot) {
                return slot.view.overrideMaterialGuid.IsValid();
            }));
        const std::string bindingLabel =
            overrideCount == 0u ? TEXT::Localize("material.preview.imported")
                                : std::to_string(overrideCount) + " " + TEXT::Localize("material.preview.overrides");
        StatusBadge(bindingLabel.c_str(), overrideCount == 0u ? EditorStatusTone::Normal : EditorStatusTone::Ready);
        if (const ModelMaterialSlotView* selected = GetSelectedSlot()) {
            ImGui::SameLine();
            const std::string selectedLabel = TEXT::Localize("material.preview.part") + ": " + selected->displayName;
            StatusBadge(selectedLabel.c_str(), EditorStatusTone::Ready);
        }
    }
    // 見方：場面中で見る（主場面の完全な描画管線）か、工作室（隔離した簡化預覧）か。
    ImGui::SameLine(0.0f, 12.0f);
    if (ImGui::RadioButton(TEXT::Localize("material.view.scene").c_str(), previewViewMode_ == PreviewViewMode::Scene)) {
        previewViewMode_ = PreviewViewMode::Scene;
        scenePreviewFramePending_ = true;
        scenePreviewDefaultPending_ = false;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", TEXT::Localize("material.view.sceneTip").c_str());
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(TEXT::Localize("material.view.studio").c_str(),
                           previewViewMode_ == PreviewViewMode::Studio)) {
        previewViewMode_ = PreviewViewMode::Studio;
        scenePreviewDefaultPending_ = false;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", TEXT::Localize("material.view.studioTip").c_str());
    }
    const bool sceneView = previewViewMode_ == PreviewViewMode::Scene;
    ImGui::SameLine(0.0f, 12.0f);
    if (sceneView) {
        DrawScenePreviewTargetControls(scene);
    } else {
        if (ImGui::RadioButton(
                TEXT::LocalizeWindow("editor.ui.runtime.asset.lighting.d00c8b", "Runtime Asset Lighting").c_str(),
                previewEnvironmentMode_ == PreviewEnvironmentMode::RuntimeMatch)) {
            previewEnvironmentMode_ = PreviewEnvironmentMode::RuntimeMatch;
            previewDebugMode_ = PreviewDebugMode::Lit;
        }
        ImGui::SameLine();
        if (ImGui::RadioButton(TEXT::LocalizeWindow("editor.ui.scene.match.61e8fc", "Scene Match").c_str(),
                               previewEnvironmentMode_ == PreviewEnvironmentMode::SceneMatch)) {
            previewEnvironmentMode_ = PreviewEnvironmentMode::SceneMatch;
        }
        ImGui::SameLine();
        if (ImGui::RadioButton(TEXT::LocalizeWindow("editor.ui.studio.inspect.7ebcc0", "Studio Inspect").c_str(),
                               previewEnvironmentMode_ == PreviewEnvironmentMode::StudioInspect)) {
            previewEnvironmentMode_ = PreviewEnvironmentMode::StudioInspect;
        }

        const bool studioInspect = previewEnvironmentMode_ == PreviewEnvironmentMode::StudioInspect;
        ImGui::SameLine(0.0f, 6.0f);
        if (IconButton(EditorGlyph::Add, "ModelMaterialAddStudioLight",
                       studioInspect ? EditorButtonTone::Primary : EditorButtonTone::Quiet, kIconSize,
                       TEXT::Localize("editor.ui.create.a.studio.point.light").c_str())) {
            previewEnvironmentMode_ = PreviewEnvironmentMode::StudioInspect;
            AddPreviewLight();
        }
    }

    ImGui::SameLine(0.0f, 12.0f);
    ImGui::BeginDisabled(sceneView ? scenePreviewTarget_.value == 0u : !IsPreviewReady());
    if (IconButton(EditorGlyph::Focus, "ModelMaterialFit", EditorButtonTone::Quiet, kIconSize,
                   TEXT::Localize("editor.ui.frame.the.complete.model.f.3d80e0").c_str())) {
        if (commandRouter.CanExecute(EditorCommandId::FocusSelection)) {
            (void)commandRouter.Execute(EditorCommandId::FocusSelection);
        } else {
            FramePreviewCamera();
        }
    }
    ImGui::SameLine();
    if (IconButton(EditorGlyph::Revert, "ModelMaterialResetCamera", EditorButtonTone::Quiet, kIconSize,
                   TEXT::Localize("editor.ui.reset.the.saved.camera.for.this.model.b1fb04").c_str())) {
        if (sceneView) {
            scenePreviewOrbit_.valid = false;
            scenePreviewFramePending_ = true;
        } else {
            ResetPreviewCamera();
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(sceneView || authoringMode_ != AuthoringMode::ModelMaterials);
    if (ImGui::SmallButton(TEXT::LocalizeWindow("editor.ui.focus.slot.6ddaf0", "Focus Slot").c_str())) {
        FocusSelectedSlot();
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    // 並べて比較と預覧の灯は工作室の預覧のもの。
    ImGui::BeginDisabled(sceneView);
    ImGui::SameLine(0.0f, 8.0f);
    if (IconButton(EditorGlyph::Lens, "ModelMaterialCompare",
                   previewCompareEnabled_ ? EditorButtonTone::Primary : EditorButtonTone::Quiet, kIconSize,
                   TEXT::Localize("editor.ui.compare.studio.inspect.with.scene.match.side.by.side.98a215").c_str())) {
        previewCompareEnabled_ = !previewCompareEnabled_;
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (IconButton(EditorGlyph::Light, "ModelMaterialLightingPanel",
                   previewLightingPanelOpen_ ? EditorButtonTone::Primary : EditorButtonTone::Quiet, kIconSize,
                   TEXT::Localize("editor.ui.open.the.preview.lighting.panel.a68185").c_str())) {
        previewLightingPanelOpen_ = !previewLightingPanelOpen_;
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 8.0f);
    if (IconButton(EditorGlyph::More, "ModelMaterialPreviewControls", EditorButtonTone::Quiet, kIconSize,
                   TEXT::Localize("editor.ui.preview.controls.dbc3af").c_str())) {
        ImGui::OpenPopup("ModelMaterialPreviewControlsPopup");
    }
    if (ImGui::BeginPopup("ModelMaterialPreviewControlsPopup")) {
        ImGui::TextUnformatted(TEXT::Localize("editor.ui.preview.navigation.d261de").c_str());
        ImGui::Separator();
        ImGui::TextDisabled(TEXT::Localize("editor.ui.rmb.wasdqe.fly.301750").c_str());
        ImGui::TextDisabled(TEXT::Localize("editor.ui.alt.lmb.orbit.51038c").c_str());
        ImGui::TextDisabled(TEXT::Localize("editor.ui.mmb.pan.3cc4b0").c_str());
        ImGui::TextDisabled(TEXT::Localize("editor.ui.mouse.wheel.zoom.19f42b").c_str());
        ImGui::TextDisabled(TEXT::Localize("editor.ui.f.frame.model.a5fdeb").c_str());
        ImGui::Separator();
        ImGui::SeparatorText(TEXT::Localize("ui.inspector.category.camera").c_str());
        DrawPreviewCameraControls();
        ImGui::Separator();
        ImGui::TextWrapped(
            TEXT::Localize("editor.ui.camera.state.is.kept.per.model.and.per.workspace.for.this.editor.c218f9")
                .c_str());
        ImGui::SeparatorText(TEXT::Localize("editor.ui.preview.environment.b5a1c9").c_str());
        DrawPreviewEnvironmentControls();
        ImGui::Checkbox(
            TEXT::LocalizeWindow("editor.ui.preview.anti.aliasing.fxaa.74ba48", "Preview anti-aliasing (FXAA)").c_str(),
            &previewSpatialAaEnabled_);
        ImGui::SeparatorText(TEXT::Localize("ui.window.debugView").c_str());
        if (ImGui::BeginCombo("##MaterialPreviewDebugMode", DebugModeLabel(previewDebugMode_))) {
            for (PreviewDebugMode mode :
                 {PreviewDebugMode::Lit, PreviewDebugMode::Neutral, PreviewDebugMode::Clay, PreviewDebugMode::Unlit}) {
                if (ImGui::Selectable(DebugModeLabel(mode), previewDebugMode_ == mode)) {
                    previewDebugMode_ = mode;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndPopup();
    }

    ImGui::SameLine(0.0f, 12.0f);
    ToolbarDivider();
    ImGui::SameLine(0.0f, 12.0f);
    if (IconButton(EditorGlyph::Exit, "ModelMaterialExit", EditorButtonTone::Quiet, kIconSize,
                   TEXT::Localize("editor.ui.return.to.the.scene.workspace.7307cf").c_str())) {
        result.exitToSceneRequested = true;
    }
    ImGui::Separator();
}

void ModelMaterialWorkspaceController::DrawPreviewWindow(DocumentSceneBase& scene, EditorWorkspaceHost& workspaceHost,
                                                         ModelMaterialWorkspaceResult& result,
                                                         EditorCommandRouter& commandRouter) {
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse;
    EditorViewInstance& view = workspaceHost.GetModelMaterialPreviewView();
    EditorViewInstance& compareView = workspaceHost.GetModelMaterialCompareView();
    if (!ImGui::Begin(TEXT::LocalizeWindow("ui.vfx.text.Preview", "ModelMaterial/Preview").c_str(), nullptr, flags)) {
        view.extent = {};
        view.interaction = {};
        previewRequestSubmitted_ = false;
        previewOutputReady_ = false;
        RENDER3D::EDITORVIEW::ClearRequest(view.renderViewId);
        RENDER3D::EDITORVIEW::ClearRequest(compareView.renderViewId);
        ImGui::End();
        return;
    }

    UpdateScenePreviewTargets(scene);
    DrawPreviewToolbar(scene, result, commandRouter);
    if (previewViewMode_ == PreviewViewMode::Scene) {
        // 場面中で見る間は主場面の描画を貼る。隔離した預覧は描かせない（一回分の描画を省く）。
        view.extent = {};
        view.interaction = {};
        previewRequestSubmitted_ = false;
        previewOutputReady_ = false;
        RENDER3D::EDITORVIEW::ClearRequest(view.renderViewId);
        RENDER3D::EDITORVIEW::ClearRequest(compareView.renderViewId);
        DrawScenePreviewCanvas(scene, commandRouter);
        ImGui::End();
        return;
    }
    // 工作室の預覧にも場面の描画様式（標準の材質の光の受け方）を持ち込む。
    if (previewEnvironment_.styleShading != scene.GetSceneEnvironment().styleShading) {
        previewEnvironment_.styleShading = scene.GetSceneEnvironment().styleShading;
        MarkPreviewLightingChanged();
    }
    ImVec2 canvasSize = ImGui::GetContentRegionAvail();
    canvasSize.x = (std::max)(canvasSize.x, 160.0f);
    canvasSize.y = (std::max)(canvasSize.y, 160.0f);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(origin, {origin.x + canvasSize.x, origin.y + canvasSize.y}, IM_COL32(14, 18, 24, 255));

    view.extent.width = static_cast<uint32_t>(canvasSize.x);
    view.extent.height = static_cast<uint32_t>(canvasSize.y);
    const RENDER3D::EDITORVIEW::EditorInteractiveViewOutput output = RENDER3D::EDITORVIEW::GetOutput(view.renderViewId);
    previewOutputWidth_ = output.width;
    previewOutputHeight_ = output.height;
    previewOutputRevision_ = output.outputRevision;
    const ModelPreviewScene& activePreview = GetActivePreviewScene();
    // Interactive output is a receipt: sceneRevision is the last completed
    // frame, while a newer request may still be Pending. Keep displaying that
    // receipt until the renderer publishes its replacement.
    previewOutputReady_ = IsPreviewReady() && output.ready && output.colorSrv.ptr != 0u;
    const RENDER3D::EDITORVIEW::EditorInteractiveViewOutput compareOutput =
        RENDER3D::EDITORVIEW::GetOutput(compareView.renderViewId);
    const bool compareReady =
        previewCompareEnabled_ && IsPreviewReady() && compareOutput.ready && compareOutput.colorSrv.ptr != 0u;
    const auto environmentModeLabel = [](PreviewEnvironmentMode mode) {
        switch (mode) {
        case PreviewEnvironmentMode::RuntimeMatch: return "Runtime Asset Lighting";
        case PreviewEnvironmentMode::SceneMatch: return "Scene Match";
        case PreviewEnvironmentMode::StudioInspect: return "Studio Inspect";
        }
        return "";
    };

    ImGui::SetCursorScreenPos(origin);
    if (previewOutputReady_) {
        ImGui::Image(reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(output.colorSrv.ptr)),
                     compareReady ? ImVec2(canvasSize.x * 0.5f, canvasSize.y) : canvasSize);
        if (compareReady) {
            ImGui::SameLine(0.0f, 2.0f);
            ImGui::Image(reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(compareOutput.colorSrv.ptr)),
                         ImVec2(canvasSize.x * 0.5f, canvasSize.y));
            const bool compareStudio = previewEnvironmentMode_ != PreviewEnvironmentMode::StudioInspect;
            drawList->AddText({origin.x + 8.0f, origin.y + 8.0f}, IM_COL32(255, 255, 255, 235),
                              environmentModeLabel(previewEnvironmentMode_));
            drawList->AddText({origin.x + canvasSize.x * 0.5f + 10.0f, origin.y + 8.0f}, IM_COL32(255, 255, 255, 235),
                              environmentModeLabel(compareStudio ? PreviewEnvironmentMode::StudioInspect
                                                                 : PreviewEnvironmentMode::SceneMatch));
        }
    } else {
        ImGui::InvisibleButton("##ModelMaterialPreviewCanvas", canvasSize,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                   ImGuiButtonFlags_MouseButtonMiddle);
        const char* message = output.status == RENDER3D::EDITORVIEW::EditorInteractiveViewStatus::Failed
                                  ? RENDER3D::EDITORVIEW::GetEditorInteractiveViewFailureMessage(output.failure).data()
                              : IsPreviewReady() ? "Preparing runtime-sourced material preview..."
                              : authoringMode_ == AuthoringMode::MaterialAsset
                                  ? "Preparing the material sphere..."
                                  : "Choose a model from Materials & Parts";
        const ImVec2 textSize = ImGui::CalcTextSize(message);
        drawList->AddText(
            {origin.x + (canvasSize.x - textSize.x) * 0.5f, origin.y + (canvasSize.y - textSize.y) * 0.5f},
            IM_COL32(177, 191, 207, 255), message);
    }
    const bool canvasVisible = ImGui::IsItemVisible();
    const bool hovered = ImGui::IsItemHovered();
    const bool studioInspect = previewEnvironmentMode_ == PreviewEnvironmentMode::StudioInspect;
    const PreviewLightViewportInteraction lightInteraction =
        studioInspect && IsPreviewReady()
            ? DrawPreviewLightViewportInteraction(origin.x, origin.y, canvasSize.x, canvasSize.y)
            : PreviewLightViewportInteraction{};
    if (hovered) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY, ImGuiInputFlags_LockThisFrame);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX, ImGuiInputFlags_LockThisFrame);
    }
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const ImGuiIO& io = ImGui::GetIO();
    const EditorViewInputBlockState block = QueryEditorViewInputBlockState();
    EditorViewInputSubmission submission = BuildEditorViewInputSubmission(
        {origin.x, origin.y, canvasSize.x, canvasSize.y}, canvasVisible, focused, hovered, block);
    submission.pointerBlocked = block.pointer || lightInteraction.glyphHovered || lightInteraction.gizmoInteracting;
    inputRouter_.SetGizmoCapture(view.renderViewId, lightInteraction.gizmoInteracting);
    const EditorViewInputState& input = inputRouter_.Submit(view.renderViewId, submission);
    view.interaction.visible = canvasVisible;
    view.interaction.focused = focused;
    view.interaction.hovered = hovered;
    view.interaction.mouseCaptured = input.rightMouseCaptured || input.middleMouseCaptured || input.orbitMouseCaptured;
    view.interaction.keyboardActive = input.AcceptsKeyboard();
    view.interaction.gizmoCaptured = lightInteraction.gizmoInteracting;

    const EditorDirectorCameraInput cameraInput = BuildEditorViewCameraInput(input, 4.0f);
    const float aspect = (std::max)(0.05f, canvasSize.x / canvasSize.y);
    if (cameraController_.Update(cameraInput, TIME::GetFrameContext().unscaledDt, aspect)) {
        ++cameraRevision_;
        SaveActiveCameraState();
    }
    const bool requestSurfaceSelection = authoringMode_ == AuthoringMode::ModelMaterials && previewOutputReady_ &&
                                         hovered && submission.leftMouseClicked && !submission.pointerBlocked &&
                                         !io.KeyAlt && !input.rightMouseCaptured && !input.middleMouseCaptured &&
                                         !input.orbitMouseCaptured;
    if (requestSurfaceSelection) {
        EditorPointerRay ray{};
        const float normalizedX = (io.MousePos.x - origin.x) / canvasSize.x;
        const float normalizedY = (io.MousePos.y - origin.y) / canvasSize.y;
        if (BuildEditorPointerRay(cameraController_.GetCamera(), normalizedX, normalizedY, ray)) {
            const ModelPreviewSurfacePick pick = PickModelPreviewSurface(ray, previewScene_);
            if (pick.valid) {
                (void)SelectSlotForEditing(scene, pick.materialIndex, statusMessage_);
            }
        }
    }
    if (CanUseEditorShortcut(EditorShortcutScope::Viewport,
                             ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) {
        (void)commandRouter.ProcessViewportShortcuts(true);
    }

    SubmitPreviewRequests(workspaceHost, activePreview, canvasVisible);
    cameraCutPending_ = false;

    bool showingStaleCompile = false;
    if (previewOutputReady_ && authoringDocument_.HasMaterial()) {
        const MaterialCompileResult& compile = authoringDocument_.GetCompileResult();
        showingStaleCompile = !compile.success;
        if (showingStaleCompile) {
            const char* warning = "CURRENT MATERIAL V5 GRAPH IS INVALID - PREVIEW PAUSED";
            const ImVec2 warningSize = ImGui::CalcTextSize(warning);
            drawList->AddRectFilled(origin, {origin.x + canvasSize.x, origin.y + canvasSize.y},
                                    IM_COL32(18, 12, 10, 174));
            drawList->AddRectFilled({origin.x + 8.0f, origin.y + 8.0f},
                                    {origin.x + warningSize.x + 24.0f, origin.y + warningSize.y + 18.0f},
                                    IM_COL32(118, 58, 18, 238), 5.0f);
            drawList->AddText({origin.x + 16.0f, origin.y + 13.0f}, IM_COL32(255, 213, 133, 255), warning);
        }
    }
    if (authoringMode_ == AuthoringMode::ModelMaterials && previewOutputReady_ && hovered && !io.KeyAlt) {
        drawList->AddText({origin.x + 10.0f, origin.y + (showingStaleCompile ? 42.0f : 10.0f)},
                          IM_COL32(214, 228, 238, 220), "Click a visible surface to edit its material");
    }
    if (previewOutputReady_) {
        // 工作室は簡化した描画なので、最終の見た目は場面中で確かめるよう右下に書く。
        const std::string note = TEXT::Localize("material.view.studioNote");
        const ImVec2 noteSize = ImGui::CalcTextSize(note.c_str());
        const ImVec2 limit{origin.x + canvasSize.x, origin.y + canvasSize.y};
        const ImVec2 notePos{limit.x - noteSize.x - 10.0f, limit.y - noteSize.y - 8.0f};
        drawList->AddRectFilled({notePos.x - 6.0f, notePos.y - 3.0f}, {limit.x - 4.0f, limit.y - 4.0f},
                                IM_COL32(8, 10, 14, 170), 4.0f);
        drawList->AddText(notePos, IM_COL32(214, 228, 238, 210), note.c_str());
    }

    ImGui::SetCursorScreenPos({origin.x, origin.y + canvasSize.y});
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    ImGui::End();
    DrawPreviewLightingPanel();
}

} // namespace HIKARI::EDITOR
