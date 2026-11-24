#include "Gameplay/Camera/HIKARI_CameraCollision.h"
#include "Editor/Workspaces/GameplayCamera/HIKARI_GameplayCameraWorkspaceController.h"
#include "HIKARI_EditorAuthoringSessionHost.h"
#include "HIKARI_EditorWorkspaceSessionProviders.h"
#include "Editor/Workspaces/HIKARI_EditorWorkspaceHost.h"
#include "Editor/Workspaces/AnimationStateMachine/HIKARI_AnimationStateMachineWorkspaceController.h"
#include "Editor/Workspaces/AnimationStateMachine/HIKARI_AnimationStateMachineOperations.h"
#include "Editor/Workspaces/Dialogue/HIKARI_DialogueWorkspaceController.h"
#include "Editor/Workspaces/Dialogue/HIKARI_DialogueOperations.h"
#include "Editor/Workspaces/RuntimeBinding/HIKARI_RuntimeBindingWorkspaceController.h"
#include "Editor/Workspaces/RuntimeBinding/HIKARI_RuntimeBindingOperations.h"
#include "Editor/Workspaces/RuntimeBinding/HIKARI_RuntimeBindingReferenceIndex.h"
#include "Editor/Workspaces/ModelCollision/HIKARI_ModelCollisionWorkspaceController.h"
#include "Editor/Workspaces/ModelCollision/HIKARI_ModelCollisionOperations.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsOperations.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Assets/HIKARI_AssetDatabase.h"
#include "Editor/HIKARI_EditorContext.h"
#include "Editor/Authoring/HIKARI_EditorAuthoringPreview.h"
#include "Editor/Authoring/HIKARI_SequenceFramePreview.h"
#include "Scene/Components/HIKARI_CameraComponent.h"
#include <type_traits>

namespace HIKARI::EDITOR {
namespace {
using SceneProvider = std::function<DocumentSceneBase*()>;

// 文書型ごとの処理は既存 registrar/controller を使う。非表示の ImGui
// ウィンドウは作成せず、画面を開く要求はセッション内で保持する。
template <class Controller>
class DocumentSession final : public EditorAuthoringSession {
public:
    using OpenDocument = std::function<bool(Controller&, DocumentSceneBase&, const AssetGuid&, std::string&)>;
    using Registrar = std::function<void(EditorOperationRegistry&, Controller&, EditorWorkspaceHost&, SceneProvider)>;
    using PreviewFactory = std::function<std::unique_ptr<EditorDocumentPreview>(const Controller&, SceneProvider)>;

    DocumentSession(SceneProvider scene, EditorWorkspaceHost& visibleHost, EditorWorkspaceId workspaceId,
                    Registrar registrar, OpenDocument open, PreviewFactory preview = {})
        : scene_(std::move(scene)), visibleHost_(visibleHost), workspaceId_(workspaceId), open_(std::move(open)) {
        registrar(operations_, controller_, privateHost_, scene_);
        if (preview)
            preview_ = preview(controller_, scene_);
    }
    bool HasInteractiveEdit() const override {
        if constexpr (requires(const Controller& c) { c.HasInteractiveEdit(); })
            return controller_.HasInteractiveEdit();
        else
            return false;
    }
    EditorOperationRegistry& Operations() override { return operations_; }
    std::any ControllerAddress() override { return &controller_; }
    void DetachVisible() override {
        if constexpr (requires(Controller& controller, EditorWorkspaceHost& host) {
                          controller.ClosePreviewRequest(host);
                      })
            controller_.ClosePreviewRequest(visibleHost_);
        if constexpr (std::is_same_v<Controller, CinematicsWorkspaceController>) {
            if (auto* scene = scene_()) {
                EditorContext context{};
                EditorWorkspaceActivation activation{};
                activation.previous = EditorWorkspaceId::Cinematics;
                activation.current = EditorWorkspaceId::Scene;
                controller_.ApplyWorkspaceActivation(*scene, activation, context, visibleHost_);
            }
        }
    }
    EditorOperationResult Open(const nlohmann::json& parameters) override {
        auto* scene = scene_();
        if (!scene)
            return {false, "NO_PROJECT", "No project is open."};
        std::string message;
        const AssetGuid guid{parameters.value("assetGuid", std::string{})};
        const bool ok = open_(controller_, *scene, guid, message);
        privateHost_.CancelPending();
        return {ok, ok ? "OK" : "OPEN_FAILED", message};
    }
    nlohmann::json Describe() const override {
        nlohmann::json state = controller_.DescribeDocumentState();
        state["preview"] = static_cast<bool>(preview_);
        return state;
    }
    EditorOperationResult Preview(const nlohmann::json& parameters) override {
        if (!preview_)
            return EditorAuthoringSession::Preview(parameters);
        auto* scene = scene_();
        if (!scene)
            return {false, "NO_SCENE", "No scene is available for this preview."};
        if (preview_->IsPending())
            return {false, "CAPTURE_BUSY", "A preview is already pending."};
        captureScene_ = scene;
        captureRevision_ = scene->GetSceneDocumentRevision();
        return preview_->Start(*scene, parameters);
    }
    EditorOperationResult PreviewStatus(const nlohmann::json& parameters) override {
        if (!preview_)
            return EditorAuthoringSession::PreviewStatus(parameters);
        const auto* scene = scene_();
        if (scene != captureScene_ || !scene || scene->GetSceneDocumentRevision() != captureRevision_) {
            preview_->Cancel();
            return {false, "DOCUMENT_CONFLICT", "The scene changed while rendering the preview; capture it again."};
        }
        return preview_->Poll();
    }
    void CancelPreview() override {
        if (preview_)
            preview_->Cancel();
    }
    bool SupportsPreviewOption(std::string_view option) const override {
        return preview_ && preview_->SupportsOption(option);
    }
    void Tick(uint64_t, float) override {
        privateHost_.CancelPending();
        if constexpr (requires(Controller& controller) { controller.TickBackgroundTasks(); })
            controller_.TickBackgroundTasks();
        if (preview_ && preview_->IsPending()) {
            // 場面が替わったら、撮影の途中のプレビューを畳む（物体を書いていたら、場面が同じ時に限って元へ戻す）。
            if (auto* scene = scene_(); scene != nullptr && scene == captureScene_)
                preview_->Tick(*scene);
            else
                preview_->Cancel();
        }
    }
    void BeginUiFrame() override {
        if (preview_)
            preview_->BeginUiFrame();
    }
    void EndUiFrame() override {
        // 場面が替わっていたら、Tick が次のフレームで畳む。ここでは書かない。
        if (auto* scene = scene_(); preview_ && preview_->IsPending() && scene != nullptr && scene == captureScene_)
            preview_->EndUiFrame(*scene);
    }
    EditorOperationResult Reveal() override {
        EditorWorkspaceOpenRequest request{};
        request.workspaceId = workspaceId_;
        visibleHost_.RequestOpen(request);
        return {true, "OK", "Workspace requested."};
    }

private:
    SceneProvider scene_;
    EditorWorkspaceHost& visibleHost_;
    EditorWorkspaceId workspaceId_;
    Controller controller_;
    EditorWorkspaceHost privateHost_;
    EditorOperationRegistry operations_;
    OpenDocument open_;
    // controller_ を借りるので、controller_ より後に宣言して先に壊す。
    std::unique_ptr<EditorDocumentPreview> preview_;
    const DocumentSceneBase* captureScene_ = nullptr;
    uint64_t captureRevision_ = 0;
};

class GameplayCameraPreview final : public EditorDocumentPreview {
public:
    explicit GameplayCameraPreview(const GameplayCameraWorkspaceController& controller)
        : controller_(controller), capture_(RENDER3D::RenderViewId{AllocateAuthoringPreviewViewId()}) {}
    EditorOperationResult Start(DocumentSceneBase& scene, const nlohmann::json& parameters) override {
        if (scene.IsRuntimePlayActive())
            return {false, "EDIT_MODE_REQUIRED", "Use the live viewport capture during Play."};
        const auto cameraId = SceneObjectId{parameters.value("cameraId", controller_.CameraId().value)};
        auto* camera = scene.GetWorld().FindObject(cameraId);
        if (!camera || !camera->GetComponent<CameraComponent>())
            return {false, "CAMERA_REQUIRED", "Provide cameraId of a scene CameraComponent to preview this profile."};
        CameraFollowComponent preview;
        nlohmann::json properties = nlohmann::json::object();
        if (const auto* bound = camera->GetComponent<CameraFollowComponent>())
            bound->Serialize(properties);
        if (parameters.contains("targetId"))
            properties["targetObjectId"] = parameters.at("targetId");
        if (parameters.contains("lookTargetId"))
            properties["cameraLookTarget"] = parameters.at("lookTargetId");
        preview.Deserialize(properties);
        preview.GameplayState().previewSource =
            std::make_shared<const CAMERA::GameplayCameraProfile>(controller_.Document().Profile());
        preview.GameplayState().requestedMode = parameters.value("mode", controller_.Document().Profile().defaultMode);
        if (!controller_.Document().Profile().FindMode(preview.GameplayState().requestedMode))
            return {false, "MODE_NOT_FOUND", "Requested mode does not exist in this profile."};
        CameraFollowSystem evaluator;
        if (!evaluator.EvaluatePreview(scene.GetWorld(), *camera, preview, 0))
            return {false, "TARGET_REQUIRED", "Provide targetId or bind a valid follow target on this scene camera."};
        const auto& pose = preview.GameplayState().previousPose;
        RENDER3D::EDITORVIEW::EditorInteractiveViewRequest request;
        request.viewId = capture_.ViewId();
        request.purpose = RENDER3D::RenderViewPurpose::ToolPreview;
        request.width = std::clamp(parameters.value("width", 960), 128, 1536);
        request.height = std::clamp(parameters.value("height", 540), 128, 1536);
        request.cameraFrame.camera.SetPerspective(
            pose.verticalFovRadians, static_cast<float>(request.width) / request.height, pose.nearClip, pose.farClip);
        request.cameraFrame.camera.SetLookAt(pose.eye, pose.target, pose.up);
        CAMERA::ResolveGameplayCameraSafety(scene.GetWorld(), cameraId, request.cameraFrame.camera, nullptr, &preview);
        request.cameraFrame.valid = true;
        request.sceneRevision = scene.GetSceneDocumentRevision();
        request.contentRevision =
            std::hash<std::string>{}(controller_.DescribeDocumentState().dump() + parameters.dump());
        request.cameraFrame.revision = request.contentRevision;
        request.visible = true;
        request.drawDebug = false;
        RENDER3D::EDITORVIEW::SubmitRequest(request);
        auto result = capture_.Start(
            scene.GetAssetDatabase().GetLibraryRoot(),
            {{"label", "Gameplay camera profile preview"},
             {"assetGuid", controller_.Document().Guid().value},
             {"mode", preview.GameplayState().activeMode},
             {"cameraId", cameraId.value},
             {"coverage",
              {{"cameraProfile", true}, {"collision", true}, {"sceneSimulation", false}, {"globalPost", false}}}});
        if (result.ok)
            capture_.Tick(true);
        return result;
    }
    EditorOperationResult Poll() override { return capture_.Poll(); }
    void Cancel() override { capture_.Cancel(); }
    bool IsPending() const noexcept override { return capture_.IsPending(); }

private:
    const GameplayCameraWorkspaceController& controller_;
    EditorAuthoringPreview capture_;
};

} // namespace

void RegisterDocumentAuthoringSessions(EditorAuthoringSessionHost& host, EditorWorkspaceHost& workspaceHost,
                                       SceneProvider scene, std::function<bool()> lightingBakeRunning) {
    host.RegisterWorkspace({"animation_state_machine", "Animation State Machine", [&workspaceHost, scene] {
                                using C = AnimationStateMachineWorkspaceController;
                                return std::make_unique<DocumentSession<C>>(
                                    scene, workspaceHost, EditorWorkspaceId::AnimationStateMachine,
                                    [](auto& registry, C& controller, auto&, auto provider) {
                                        RegisterAnimationStateMachineOperations(registry, controller, provider);
                                        controller.SetOperationRegistry(&registry);
                                    },
                                    [](C& controller, auto& owner, const AssetGuid& guid, auto& message) {
                                        return guid.IsValid()
                                                   ? controller.OpenAsset(owner.GetAssetDatabase(), guid, message)
                                                   : controller.NewAsset(message);
                                    });
                            }});
    host.RegisterWorkspace({"dialogue", "Dialogue", [&workspaceHost, scene] {
                                using C = DialogueWorkspaceController;
                                return std::make_unique<DocumentSession<C>>(
                                    scene, workspaceHost, EditorWorkspaceId::Dialogue,
                                    [](auto& registry, C& controller, auto&, auto provider) {
                                        RegisterDialogueOperations(registry, controller, provider);
                                    },
                                    [](C& controller, auto& owner, const AssetGuid& guid, auto& message) {
                                        return guid.IsValid() ? controller.RequestOpenAsset(owner.GetAssetDatabase(),
                                                                                            guid, message)
                                                              : controller.RequestNewAsset(message);
                                    });
                            }});
    host.RegisterWorkspace({"runtime_binding", "Runtime Bindings", [&workspaceHost, scene] {
                                using C = RuntimeBindingWorkspaceController;
                                return std::make_unique<DocumentSession<C>>(
                                    scene, workspaceHost, EditorWorkspaceId::RuntimeBinding,
                                    [](auto& registry, C& controller, auto&, auto provider) {
                                        RegisterRuntimeBindingOperations(registry, controller, provider);
                                        controller.SetReferenceProvider([provider](std::string_view id) {
                                            auto* scene = provider();
                                            return scene ? CollectRuntimeBindingReferences(*scene, id)
                                                         : std::vector<RuntimeBindingReference>{};
                                        });
                                    },
                                    [](C& controller, auto& owner, const AssetGuid&, auto& message) {
                                        return controller.Activate(owner, message);
                                    });
                            }});
    host.RegisterWorkspace({"model_collision", "Model Collision", [&workspaceHost, scene] {
                                using C = ModelCollisionWorkspaceController;
                                return std::make_unique<DocumentSession<C>>(
                                    scene, workspaceHost, EditorWorkspaceId::ModelCollision,
                                    [](auto& registry, C& controller, auto&, auto provider) {
                                        RegisterModelCollisionOperations(registry, controller, provider);
                                    },
                                    [](C& controller, auto& owner, const AssetGuid& guid, auto& message) {
                                        if (!guid.IsValid()) {
                                            message = "A model assetGuid is required.";
                                            return false;
                                        }
                                        return controller.OpenModel(owner.GetAssetDatabase(), guid, message);
                                    });
                            }});
    host.RegisterWorkspace({"gameplay_camera", "Gameplay Camera", [&workspaceHost, scene] {
                                using C = GameplayCameraWorkspaceController;
                                return std::make_unique<DocumentSession<C>>(
                                    scene, workspaceHost, EditorWorkspaceId::GameplayCamera,
                                    [](auto& registry, C& controller, auto& host, auto provider) {
                                        RegisterGameplayCameraOperations(registry, controller, host, provider);
                                    },
                                    [](C& controller, auto& owner, const AssetGuid& guid, auto& message) {
                                        return guid.IsValid()
                                                   ? controller.Document().Open(owner.GetAssetDatabase(), guid, message)
                                                   : controller.Document().New("third_person", message);
                                    },
                                    [](const C& controller, SceneProvider) {
                                        return std::make_unique<GameplayCameraPreview>(controller);
                                    });
                            }});
    host.RegisterWorkspace({"cinematics", "Cinematics", [&workspaceHost, scene, lightingBakeRunning] {
                                using C = CinematicsWorkspaceController;
                                return std::make_unique<DocumentSession<C>>(
                                    scene, workspaceHost, EditorWorkspaceId::Cinematics,
                                    [](auto& registry, C& controller, auto&, auto provider) {
                                        RegisterCinematicsOperations(registry, controller, provider);
                                    },
                                    [](C& controller, auto& owner, const AssetGuid& guid, auto& message) {
                                        return guid.IsValid()
                                                   ? controller.RequestOpenSequenceAsset(owner, guid, message)
                                                   : controller.RequestNewSequenceAsset(owner, message);
                                    },
                                    [lightingBakeRunning](const C& controller, SceneProvider scene) {
                                        return std::make_unique<SequenceFramePreview>(controller, std::move(scene),
                                                                                      lightingBakeRunning);
                                    });
                            }});
}
} // namespace HIKARI::EDITOR
