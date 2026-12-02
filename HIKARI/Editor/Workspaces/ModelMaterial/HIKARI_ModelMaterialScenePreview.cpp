#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialWorkspaceController.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Authoring/HIKARI_SceneObjectObservation.h"
#include "Editor/Style/HIKARI_EditorGlyphs.h"
#include "Editor/Style/HIKARI_EditorWidgets.h"
#include "Editor/Views/HIKARI_EditorViewInputGate.h"
#include "RenderContracts/Model/HIKARI_ModelBounds.h"
#include "Runtime/Presentation/HIKARI_FramePresentationService.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"
#include "Vfx/Post/HIKARI_PostSystem.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace HIKARI::EDITOR {
namespace {

constexpr float kOrbitRadiansPerPixel = 0.008f;
constexpr float kDollyStep = 0.85f;

MATH::Vec3 OrbitForward(float yaw, float pitch) noexcept {
    const float cp = std::cos(pitch);
    return MATH::Normalize({std::sin(yaw) * cp, std::sin(pitch), std::cos(yaw) * cp});
}

// 物体の外接箱。描画の外接箱が無い物体は位置の周り 1 m とみなす。
bool ResolveTargetBounds(const DocumentSceneBase& scene, SceneObjectId id, MATH::Vec3& outCenter, float& outRadius) {
    const Bounds bounds = ObserveSceneObjectBounds(scene, id);
    if (BOUNDS::IsUsable(bounds)) {
        outCenter = (bounds.min + bounds.max) * 0.5f;
        outRadius = (std::max)(MATH::Length(bounds.max - bounds.min) * 0.5f, 0.05f);
        return true;
    }
    const GameObject* object = scene.GetWorld().FindObject(id);
    if (object == nullptr) {
        return false;
    }
    const MATH::Mat4& world = object->GetTransform().GetWorldMatrix();
    outCenter = {world.m[3][0], world.m[3][1], world.m[3][2]};
    outRadius = 1.0f;
    return true;
}

std::string EnvironmentDisplayName(DocumentSceneBase& scene) {
    const std::string& profileId = scene.GetEnvironmentRuntime().GetBinding().profileId;
    if (const AssetRecord* record = scene.GetAssetDatabase().FindByGuid(AssetGuid{profileId})) {
        return GetAssetRecordDisplayName(*record);
    }
    return profileId;
}

} // namespace

void ModelMaterialWorkspaceController::UpdateScenePreviewTargets(DocumentSceneBase& scene) {
    const bool modelMode = authoringMode_ == AuthoringMode::ModelMaterials && modelGuid_.IsValid();
    const AssetGuid& materialGuid = authoringDocument_.GetMaterialAssetGuid();
    const bool materialUsable = authoringDocument_.HasMaterial() && materialGuid.IsValid() &&
                                IsRenderableMaterialAsset(authoringDocument_.GetMaterial().kind);
    const ModelMaterialSlotView* slot = modelMode ? GetSelectedSlot() : nullptr;
    const std::string documentKey = modelMode        ? "model:" + modelGuid_.value
                                    : materialUsable ? "material:" + materialGuid.value
                                                     : std::string{};
    // 使う物体がまだ無い間は（模型の読み込み待ちなど）、1 秒ほどおきに探し直す。
    const int retryBucket = scenePreviewTargets_.empty() ? ImGui::GetFrameCount() / 60 : 0;
    const std::string targetsKey =
        documentKey + "|" + (slot != nullptr ? std::to_string(slot->materialIndex) : "-") + "|" +
        authoringDocument_.GetBindingAssetGuid().value + "|" + std::to_string(scene.GetSceneDocumentRevision()) + "|" +
        std::to_string(scene.GetAssetDatabase().GetContentRevision()) + "|" + std::to_string(retryBucket);
    if (targetsKey == scenePreviewTargetsKey_) {
        return;
    }
    scenePreviewTargetsKey_ = targetsKey;

    // 模型の材質は「この模型を置いた物体のその槽」、材質資産は「その材質で描いている物体」。
    std::vector<SceneObjectId> ids{};
    if (modelMode) {
        ids = scene.FindModelMaterialSlotUsers(modelGuid_, authoringDocument_.GetBindingAssetGuid(),
                                               slot != nullptr ? slot->materialIndex
                                                               : (std::numeric_limits<uint32_t>::max)());
    } else if (materialUsable) {
        ids = scene.FindMaterialUsers(materialGuid);
    }
    scenePreviewTargets_.clear();
    scenePreviewTargets_.reserve(ids.size());
    for (SceneObjectId id : ids) {
        const GameObject* object = scene.GetWorld().FindObject(id);
        std::string label = object != nullptr ? object->GetName() : std::string{};
        if (label.empty()) {
            label = "Object #" + std::to_string(id.value);
        }
        scenePreviewTargets_.push_back({id, std::move(label)});
    }
    std::stable_sort(
        scenePreviewTargets_.begin(), scenePreviewTargets_.end(),
        [](const ScenePreviewTarget& left, const ScenePreviewTarget& right) { return left.label < right.label; });

    // 開いた文書が変わった時だけ既定の見方を決める（同じ文書の中で利用者が選んだ見方は保つ）。
    if (documentKey != scenePreviewDocumentKey_) {
        scenePreviewDocumentKey_ = documentKey;
        previewViewMode_ = scenePreviewTargets_.empty() ? PreviewViewMode::Studio : PreviewViewMode::Scene;
        scenePreviewDefaultPending_ = scenePreviewTargets_.empty() && !documentKey.empty();
        scenePreviewTarget_ = {};
    } else if (scenePreviewDefaultPending_ && !scenePreviewTargets_.empty()) {
        scenePreviewDefaultPending_ = false;
        previewViewMode_ = PreviewViewMode::Scene;
    }
    const bool targetListed =
        std::any_of(scenePreviewTargets_.begin(), scenePreviewTargets_.end(),
                    [this](const ScenePreviewTarget& target) { return target.id == scenePreviewTarget_; });
    if (targetListed || scenePreviewTargets_.empty()) {
        if (scenePreviewTargets_.empty()) {
            scenePreviewTarget_ = {};
        }
        return;
    }
    // 既定の目標は、工作区に入った時の場面相机に一番近い物体。
    const MATH::Vec3 eye = materialWorkspaceEnterCamera_.has_value() ? materialWorkspaceEnterCamera_->GetPosition()
                                                                     : scene.GetCamera().GetPosition();
    SceneObjectId nearest = scenePreviewTargets_.front().id;
    float nearestDistance = (std::numeric_limits<float>::max)();
    for (const ScenePreviewTarget& target : scenePreviewTargets_) {
        MATH::Vec3 center{};
        float radius = 0.0f;
        if (!ResolveTargetBounds(scene, target.id, center, radius)) {
            continue;
        }
        const float distance = MATH::Length(center - eye);
        if (distance < nearestDistance) {
            nearestDistance = distance;
            nearest = target.id;
        }
    }
    SelectScenePreviewTarget(scene, nearest);
}

void ModelMaterialWorkspaceController::SelectScenePreviewTarget(DocumentSceneBase& scene, SceneObjectId id) {
    (void)scene;
    scenePreviewTarget_ = id;
    scenePreviewFramePending_ = true;
}

void ModelMaterialWorkspaceController::FrameScenePreviewTarget(DocumentSceneBase& scene, float aspect) {
    MATH::Vec3 center{};
    float radius = 1.0f;
    if (scenePreviewTarget_.value == 0u || !ResolveTargetBounds(scene, scenePreviewTarget_, center, radius)) {
        return;
    }
    if (!scenePreviewOrbit_.valid) {
        // 初めて合わせる時は、工作区に入った時の場面相机の向きから見る。
        const Camera3D& reference =
            materialWorkspaceEnterCamera_.has_value() ? *materialWorkspaceEnterCamera_ : scene.GetCamera();
        const MATH::Vec3 direction = reference.GetTarget() - reference.GetPosition();
        if (MATH::Length(direction) > 1.0e-5f) {
            const MATH::Vec3 forward = MATH::Normalize(direction);
            scenePreviewOrbit_.yaw = std::atan2(forward.x, forward.z);
            scenePreviewOrbit_.pitch = std::asin(std::clamp(forward.y, -1.0f, 1.0f));
        }
    }
    const Camera3D& camera = scene.GetCamera();
    const float halfFov = std::atan(std::tan(camera.GetFovYRad() * 0.5f) * (std::min)(1.0f, (std::max)(0.01f, aspect)));
    scenePreviewOrbit_.center = center;
    scenePreviewOrbit_.radius = radius;
    scenePreviewOrbit_.distance =
        (std::max)(radius + camera.GetNearZ() * 2.0f, radius * 1.1f / (std::max)(0.01f, std::sin(halfFov)));
    scenePreviewOrbit_.valid = true;
}

void ModelMaterialWorkspaceController::ApplyScenePreviewCamera(DocumentSceneBase& scene) const {
    if (!scenePreviewOrbit_.valid) {
        return;
    }
    // 場面の編集相机は操作器の姿勢から毎フレーム作り直されるので、操作器と相机の両方へ書く。
    // 工作区を出ると、場面側が入る前の相机と操作器へ戻す（DocumentSceneEditorController の視点の控え）。
    DebugCameraController3D& controller = scene.GetDebugCamera();
    const float pitchLimit = controller.Settings().pitchLimitRad;
    const float pitch = std::clamp(scenePreviewOrbit_.pitch, -pitchLimit, pitchLimit);
    const MATH::Vec3 forward = OrbitForward(scenePreviewOrbit_.yaw, pitch);
    const MATH::Vec3 position = scenePreviewOrbit_.center - forward * scenePreviewOrbit_.distance;
    controller.SetPosition(position);
    controller.SetYaw(scenePreviewOrbit_.yaw);
    controller.SetPitch(pitch);
    scene.GetCamera().SetLookAt(position, position + forward);
}

void ModelMaterialWorkspaceController::DrawScenePreviewTargetControls(DocumentSceneBase& scene) {
    constexpr ImVec2 kIconSize{28.0f, 28.0f};
    const auto current =
        std::find_if(scenePreviewTargets_.begin(), scenePreviewTargets_.end(),
                     [this](const ScenePreviewTarget& target) { return target.id == scenePreviewTarget_; });
    ImGui::BeginDisabled(scenePreviewTargets_.empty());
    ImGui::SetNextItemWidth(200.0f);
    const std::string preview =
        current != scenePreviewTargets_.end()
            ? current->label + " (" + std::to_string(static_cast<size_t>(current - scenePreviewTargets_.begin()) + 1u) +
                  "/" + std::to_string(scenePreviewTargets_.size()) + ")"
            : std::string("-");
    if (ImGui::BeginCombo("##ScenePreviewTarget", preview.c_str())) {
        for (const ScenePreviewTarget& target : scenePreviewTargets_) {
            ImGui::PushID(static_cast<int>(target.id.value));
            if (ImGui::Selectable(target.label.c_str(), target.id == scenePreviewTarget_)) {
                SelectScenePreviewTarget(scene, target.id);
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", TEXT::Localize("material.view.target").c_str());
    }
    ImGui::SameLine();
    if (IconButton(EditorGlyph::StepForward, "ModelMaterialScenePreviewNext", EditorButtonTone::Quiet, kIconSize,
                   TEXT::Localize("material.view.next").c_str()) &&
        !scenePreviewTargets_.empty()) {
        const size_t index =
            current != scenePreviewTargets_.end()
                ? (static_cast<size_t>(current - scenePreviewTargets_.begin()) + 1u) % scenePreviewTargets_.size()
                : 0u;
        SelectScenePreviewTarget(scene, scenePreviewTargets_[index].id);
    }
    ImGui::EndDisabled();
}

void ModelMaterialWorkspaceController::DrawScenePreviewCanvas(DocumentSceneBase& scene,
                                                              EditorCommandRouter& commandRouter) {
    ImVec2 canvasSize = ImGui::GetContentRegionAvail();
    canvasSize.x = (std::max)(canvasSize.x, 160.0f);
    canvasSize.y = (std::max)(canvasSize.y, 160.0f);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 limit{origin.x + canvasSize.x, origin.y + canvasSize.y};
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(origin, limit, IM_COL32(14, 18, 24, 255));

    if (scenePreviewTargets_.empty() || scenePreviewTarget_.value == 0u) {
        // 使う物体が無い：説明と工作室への切り替え。
        const std::string message = TEXT::Localize("material.view.empty");
        const ImVec2 textSize = ImGui::CalcTextSize(message.c_str());
        const std::string buttonLabel = TEXT::Localize("material.view.toStudio");
        const float buttonWidth = ImGui::CalcTextSize(buttonLabel.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        const float centerY = origin.y + canvasSize.y * 0.5f;
        drawList->AddText({origin.x + (canvasSize.x - textSize.x) * 0.5f, centerY - textSize.y - 8.0f},
                          IM_COL32(177, 191, 207, 255), message.c_str());
        ImGui::SetCursorScreenPos({origin.x + (canvasSize.x - buttonWidth) * 0.5f, centerY + 4.0f});
        if (ImGui::Button(buttonLabel.c_str())) {
            previewViewMode_ = PreviewViewMode::Studio;
            scenePreviewDefaultPending_ = false;
        }
        ImGui::SetCursorScreenPos({origin.x, limit.y});
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        return;
    }

    // 主場面の描画（影・AO・GI・反射・項目の後処理・描画様式）をこの大きさで作らせ、その出力を貼る。
    SERVICES::SetEditorGameViewportSize(static_cast<int>(canvasSize.x), static_cast<int>(canvasSize.y), true);
    const auto srv = POST::PostSystem::GetEditorViewportSrv();
    const bool ready = POST::PostSystem::IsEditorViewportReady() && srv.ptr != 0u;
    if (ready) {
        drawList->AddImage(reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(srv.ptr)), origin, limit);
    } else {
        const std::string waiting = TEXT::Localize("cine.waitingFrame");
        const ImVec2 textSize = ImGui::CalcTextSize(waiting.c_str());
        drawList->AddText(
            {origin.x + (canvasSize.x - textSize.x) * 0.5f, origin.y + (canvasSize.y - textSize.y) * 0.5f},
            IM_COL32(177, 191, 207, 255), waiting.c_str());
    }

    ImGui::SetCursorScreenPos(origin);
    ImGui::InvisibleButton("##ModelMaterialScenePreviewCanvas", canvasSize,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();
    const bool pointerBlocked = QueryEditorViewInputBlockState().pointer;
    const float aspect = (std::max)(0.05f, canvasSize.x / canvasSize.y);
    if (scenePreviewFramePending_ || !scenePreviewOrbit_.valid) {
        FrameScenePreviewTarget(scene, aspect);
        scenePreviewFramePending_ = false;
    }
    if (hovered) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY, ImGuiInputFlags_LockThisFrame);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX, ImGuiInputFlags_LockThisFrame);
    }
    if (scenePreviewOrbit_.valid && !pointerBlocked) {
        ScenePreviewOrbit& orbit = scenePreviewOrbit_;
        if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            orbit.yaw -= io.MouseDelta.x * kOrbitRadiansPerPixel;
            const float pitchLimit = scene.GetDebugCamera().Settings().pitchLimitRad;
            orbit.pitch = std::clamp(orbit.pitch - io.MouseDelta.y * kOrbitRadiansPerPixel, -pitchLimit, pitchLimit);
        } else if (active &&
                   (ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle))) {
            // 画面上の 1 画素が目標の距離で何 m か。カーソルに画面が付いて来るように中心を動かす。
            const float metersPerPixel =
                orbit.distance * 2.0f * std::tan(scene.GetCamera().GetFovYRad() * 0.5f) / canvasSize.y;
            const MATH::ViewBasisRH basis =
                MATH::BuildViewBasisRH(OrbitForward(orbit.yaw, orbit.pitch), {0.0f, 1.0f, 0.0f});
            orbit.center = orbit.center - basis.right * (io.MouseDelta.x * metersPerPixel) +
                           basis.up * (io.MouseDelta.y * metersPerPixel);
        }
        if (hovered && std::abs(io.MouseWheel) > 1.0e-4f) {
            orbit.distance = std::clamp(orbit.distance * std::pow(kDollyStep, io.MouseWheel),
                                        (std::max)(orbit.radius * 0.05f, scene.GetCamera().GetNearZ() * 2.0f),
                                        (std::max)(orbit.radius * 200.0f, 10.0f));
        }
    }
    ApplyScenePreviewCamera(scene);
    if (CanUseEditorShortcut(EditorShortcutScope::Viewport,
                             ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) {
        (void)commandRouter.ProcessViewportShortcuts(true);
    }

    // 画面の右下：今見ているのが場面の描画管線であることと、その環境・露出。
    const SceneEnvironment& environment = scene.GetSceneEnvironment();
    char exposure[64]{};
    if (environment.exposure.mode == RENDER3D::COLOR::ExposureMode::Automatic) {
        std::snprintf(exposure, sizeof(exposure), "%s EV %.1f", TEXT::Localize("material.view.auto").c_str(),
                      scene.GetCurrentExposureEv100());
    } else {
        std::snprintf(exposure, sizeof(exposure), "%s EV %.1f", TEXT::Localize("material.view.manual").c_str(),
                      environment.exposure.manualEv100);
    }
    const std::string caption = TEXT::Localize("material.view.pipeline") + " · " +
                                TEXT::Localize("material.view.environment") + ": " + EnvironmentDisplayName(scene) +
                                " · " + TEXT::Localize("material.view.exposure") + ": " + exposure;
    const ImVec2 captionSize = ImGui::CalcTextSize(caption.c_str());
    const ImVec2 captionPos{limit.x - captionSize.x - 10.0f, limit.y - captionSize.y - 8.0f};
    drawList->AddRectFilled({captionPos.x - 6.0f, captionPos.y - 3.0f}, {limit.x - 4.0f, limit.y - 4.0f},
                            IM_COL32(8, 10, 14, 170), 4.0f);
    drawList->AddText(captionPos, IM_COL32(214, 228, 238, 230), caption.c_str());
    if (hovered) {
        drawList->AddText({origin.x + 10.0f, origin.y + 10.0f}, IM_COL32(214, 228, 238, 200),
                          TEXT::Localize("material.view.help").c_str());
    }

    ImGui::SetCursorScreenPos({origin.x, limit.y});
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
}

} // namespace HIKARI::EDITOR
