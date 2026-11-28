#include "Audio/HIKARI_Audio.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Runtime/SceneSession/Internal/HIKARI_DocumentSceneState.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <sstream>
#include <utility>

#include "Runtime/Services/HIKARI_RuntimeServices.h"
#include "Runtime/Game/HIKARI_GameLayer.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"
#include "Scene/Binding/HIKARI_RuntimeBindingCatalogJson.h"
#include "Core/HIKARI_Logger.h"
#include "Core/Math/HIKARI_MathValidation.h"
#include "Render3D/Core/HIKARI_MeshRenderer.h"
#include "Render3D/Render/HIKARI_ModelRenderer.h"
#include "Render3D/Lighting/HIKARI_PanoramaSkyLayerStage.h"
#include "Render3D/Lighting/HIKARI_SkyRenderer.h"
#include "Physics/Backends/Jolt/HIKARI_JoltPhysicsBackend.h"
#include "Project/HIKARI_ProjectSettings.h"
#include "Scene/Features/HIKARI_RuntimeFeatureContextAccess.h"
#include "Runtime/Project/HIKARI_GameProjectSessionRuntimeExtension.h"
#include "Runtime/SceneSession/HIKARI_BuiltInRuntimeFeatures.h"
#include "HIKARI/Project/RuntimeFeature.h"
#include "Scene/Features/HIKARI_RuntimeFeatureIds.h"
#include "Scene/HIKARI_RuntimeSceneContext.h"
#include "Scene/HIKARI_RenderSubmissionSystem.h"
#include "Scene/HIKARI_SceneDocumentQueries.h"
#include "Scene/Lighting/HIKARI_LightingAuthoringModel.h"
#include "Scene/Vfx/HIKARI_ActionPostReactionService.h"
#include "Scene/Vfx/HIKARI_CombatAfterimageService.h"
#include "Scene/Vfx/HIKARI_CombatPresentationService.h"
#include "Scene/Vfx/HIKARI_VfxAttachmentResolver.h"
#include "Vfx/Post/HIKARI_PostSystem.h"

namespace HIKARI {

namespace {
std::string ElapsedMilliseconds(std::chrono::steady_clock::time_point started) {
    return std::to_string(static_cast<int>(
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count() + 0.5));
}

class PhysicsWaterBathymetryProvider final : public WATER::IWaterBathymetryProvider {
public:
    explicit PhysicsWaterBathymetryProvider(const PHYSICS::PhysicsWorldService& physics) noexcept
        : physics_(&physics) {}

    bool RaycastBathymetry(const WATER::WaterBathymetryRay& ray, float& outDistance) const noexcept override {
        outDistance = 0.0f;
        if (physics_ == nullptr) {
            return false;
        }

        PHYSICS::PhysicsRaycastQuery query{};
        query.origin = ray.originWS;
        query.direction = ray.directionWS;
        query.maxDistance = ray.maximumDistance;
        query.filter.includeTriggers = false;
        query.filter.ignoredObject = ray.surfaceObject;

        PHYSICS::PhysicsHit hit{};
        if (!physics_->Raycast(query, hit)) {
            return false;
        }
        outDistance = hit.distance;
        return true;
    }

private:
    const PHYSICS::PhysicsWorldService* physics_ = nullptr;
};

void DetachAndStopGameProjectSession(DocumentSceneRuntimeState& runtime) {
    World& world = runtime.world;
    if (RUNTIME::GameProjectSessionRuntimeExtension* sessionOwner =
            world.Services().Find<RUNTIME::GameProjectSessionRuntimeExtension>()) {
        sessionOwner->ExitScene(world);
    }
    runtime.systemScheduler.DetachWorld(world);
    runtime.systemScheduler.Clear();
    world.Clear();
    // ゲーム層の購読・時間の予約・届く前のイベント・イベントの型は DLL の関数を持つ。世界と一緒に空にする。
    GAME::ResetGame(*runtime.gameHost);
    runtime.worldBuilt = false;
    if (RUNTIME::GameProjectSessionRuntimeExtension* sessionOwner =
            world.Services().Find<RUNTIME::GameProjectSessionRuntimeExtension>()) {
        sessionOwner->StopGameSession();
    }
    runtime.playActive = false;
    runtime.stopGameProjectSessionAfterWorldDetach = false;
}
} // namespace

bool DocumentSceneBase::IsRuntimePlayActive() const { return state_->runtime.playActive; }

bool DocumentSceneBase::ApplySystemRuntimeChanges() {
    state_->runtime.systemScheduler.DetachWorld(state_->runtime.world);
    state_->runtime.systemScheduler.Clear();
    // Presentation submissions belong to the exact World instance.  A
    // rebuild can happen after LateUpdate but before Render, so stale
    // records must not survive merely because the absolute frame token is
    // still current.
    state_->runtime.presentationModelService.Clear();
    state_->runtime.localFogService.Clear();
    state_->runtime.fluidInteractionService.Clear();
    state_->runtime.fixedStepClock.Reset();
    // プロシージャルキャッシュは settings キーで不変なので、
    // シーン再構築ごとに破棄せずプロセス内で再利用する。
    RenderSubmissionSystem::InvalidateSceneResources(false);

    const bool configured = BuildSystemScheduleFromDocument();
    state_->runtime.systemScheduler.AttachWorld(state_->runtime.world);

    if (state_->runtime.playActive) {
        state_->camera.runtimeSceneCameraActive = HasRuntimeSceneCameraDriver();
        state_->camera.runtimePreviewCameraActive = !state_->camera.runtimeSceneCameraActive;
    }
    return configured;
}
bool DocumentSceneBase::BeginRuntimePlay(std::string_view spawnPointId, uint64_t entryUserData) {
    if (state_->runtime.playActive || !state_->identity.currentSceneAssetGuid.IsValid()) {
        return false;
    }

    const auto started = std::chrono::steady_clock::now();
    EndEditorCameraPreview();
    const bool preserveEditorState = SERVICES::IsEditorHost();
    if (preserveEditorState) {
        state_->camera.editorCameraSnapshot = state_->camera.editorCamera;
        state_->camera.editorDebugCameraSnapshot = state_->camera.debugCamera;
        state_->editor.componentGizmoSnapshot = state_->editor.componentGizmoState;
        state_->editor.overlaySnapshot = state_->editor.viewportOverlayState;
        state_->editor.performanceSnapshot = state_->editor.viewportPerformanceState;
        state_->editor.debugViewSnapshot = state_->editor.viewportDebugViewState;
        state_->editor.selectedGizmoObjectSnapshot = state_->editor.selectedGizmoObjectId;
        state_->editor.sceneIdSnapshot = state_->identity.sceneId;
        state_->editor.scenePathSnapshot = state_->identity.scenePath;
        state_->editor.sceneAssetGuidSnapshot = state_->identity.currentSceneAssetGuid;
        state_->editor.documentRevisionSnapshot = state_->identity.documentRevision;
        state_->editor.documentSnapshot = state_->identity.document;
        state_->runtime.editorDocumentDirtySnapshot = state_->identity.documentDirty;
        state_->runtime.editorDocumentSnapshotValid = true;

        // In-process Play must test the document currently visible in
        // the editor, including unsaved component changes. Rebuilding
        // from disk here silently discarded the latest authoring state.
        if (!RebuildRuntimeWorld()) {
            state_->identity.sceneId = std::move(state_->editor.sceneIdSnapshot);
            state_->identity.scenePath = std::move(state_->editor.scenePathSnapshot);
            state_->identity.currentSceneAssetGuid = state_->editor.sceneAssetGuidSnapshot;
            state_->identity.documentRevision = state_->editor.documentRevisionSnapshot;
            state_->identity.document = std::move(state_->editor.documentSnapshot);
            state_->identity.documentDirty = state_->runtime.editorDocumentDirtySnapshot;
            state_->runtime.editorDocumentSnapshotValid = false;
            (void)RebuildRuntimeWorld();
            state_->camera.editorCamera = state_->camera.editorCameraSnapshot;
            state_->camera.debugCamera = state_->camera.editorDebugCameraSnapshot;
            HIKARI_LOG_ERROR("Runtime Play scene rebuild failed.");
            return false;
        }
        ++state_->identity.documentRevision;
        state_->camera.editorCamera = state_->camera.editorCameraSnapshot;
    } else {
        // Standalone hosts already own a freshly built runtime World.
        // They must not retain an editor document snapshot or rebuild
        // the same scene a second time.
        state_->runtime.editorDocumentSnapshotValid = false;
    }

    state_->camera.gameplayCamera = state_->camera.editorCamera;
    state_->camera.sequencePlayback.Reset();
    state_->camera.currentCameraSequenceHandle = {};
    state_->camera.rigService.Clear();
    state_->camera.director.Reset();
    state_->camera.director.SetBaseCamera(
        state_->identity.document.camera.defaultCameraObjectId.value_or(SceneObjectId{}));
    state_->camera.resolvedFrame = {};
    if (preserveEditorState) {
        state_->camera.runtimePreviewCamera = state_->camera.editorDebugCameraSnapshot;
    }
    state_->camera.runtimePreviewCamera.ResetFromCamera(state_->camera.gameplayCamera);
    state_->camera.runtimePreviewCamera.SetEnabled(true);
    state_->camera.runtimeSceneCameraActive = HasRuntimeSceneCameraDriver();
    state_->camera.runtimePreviewCameraActive = !state_->camera.runtimeSceneCameraActive;
    if (preserveEditorState) {
        state_->editor.componentGizmoState = {};
        state_->editor.viewportOverlayState = {};
        state_->editor.viewportDebugViewState = {};
        state_->editor.selectedGizmoObjectId = {};
    }
    INPUT::InputContextStack& inputContexts = SERVICES::GetInputService().Contexts();
    if (preserveEditorState) {
        state_->runtime.editorInputContextWasActive = inputContexts.IsActive("Editor");
        state_->runtime.gameplayInputContextWasActive = inputContexts.IsActive("Gameplay");
        state_->runtime.inputContextSnapshotValid = true;
    } else {
        state_->runtime.inputContextSnapshotValid = false;
    }
    inputContexts.SetActive("Editor", false);
    inputContexts.SetActive("Gameplay", true);
    AUDIO::UseCameraListener();
    state_->runtime.playActive = true;
    // World 再構築後、Session の開始前に一回限りの入口を配送する。再構築失敗時の残留を防ぐ。
    if (!spawnPointId.empty() || entryUserData != 0) {
        RuntimeSceneContext::SetPendingSceneEntry(state_->identity.sceneId, std::string(spawnPointId), entryUserData);
        RuntimeSceneContext::ResolvePendingSceneEntry(state_->runtime.world, state_->identity.sceneId);
    }
    // Navigation is prepared at the Play boundary so the first enemy
    // query cannot synchronously scan and build the whole navigation mesh.
    if (NAVIGATION::NavigationWorldService* navigation =
            state_->runtime.world.Services().Find<NAVIGATION::NavigationWorldService>()) {
        (void)navigation->Synchronize(state_->runtime.world);
    }
    state_->runtime.fixedStepClock.Reset();
    std::string sessionMessage{};
    RUNTIME::GameProjectSessionRuntimeExtension* sessionOwner =
        state_->runtime.world.Services().Find<RUNTIME::GameProjectSessionRuntimeExtension>();
    if (sessionOwner != nullptr && !sessionOwner->StartGameSession(state_->runtime.world, sessionMessage)) {
        HIKARI_LOG_ERROR("[RuntimeLifecycle] " + sessionMessage);
        (void)EndRuntimePlay();
        return false;
    }
    if (sessionOwner != nullptr && !sessionOwner->EnterScene(state_->runtime.world, sessionMessage)) {
        HIKARI_LOG_ERROR("[RuntimeLifecycle] " + sessionMessage);
        (void)EndRuntimePlay();
        return false;
    }
    HIKARI_LOG_INFO("Document scene entered runtime Play state in " + ElapsedMilliseconds(started) + " ms.");
    return true;
}
bool DocumentSceneBase::EndRuntimePlay() {
    if (!state_->runtime.playActive) {
        return true;
    }

    const auto started = std::chrono::steady_clock::now();
    if (RUNTIME::GameProjectSessionRuntimeExtension* sessionOwner =
            state_->runtime.world.Services().Find<RUNTIME::GameProjectSessionRuntimeExtension>()) {
        sessionOwner->ExitScene(state_->runtime.world);
    }
    SERVICES::GetInputService().ReleaseDeveloperInput();
    state_->runtime.debugService.Reset(state_->runtime.world);
    // 自由視点は Play の間だけ。速度も含めて次の Play へ持ち越さない。
    state_->camera.freeCameraActive = false;
    state_->camera.freeCamera = {};
    // play.run の指定機位も Play の間だけ。
    state_->camera.viewCameraOverride.reset();
    state_->camera.appliedViewCameraOverrideRevision = 0;
    AUDIO::StopOwner(state_->runtime.world.GetRuntimeIdentity());
    state_->runtime.fixedStepClock.Reset();
    if (state_->runtime.inputContextSnapshotValid) {
        INPUT::InputContextStack& inputContexts = SERVICES::GetInputService().Contexts();
        inputContexts.SetActive("Editor", state_->runtime.editorInputContextWasActive);
        inputContexts.SetActive("Gameplay", state_->runtime.gameplayInputContextWasActive);
        state_->runtime.inputContextSnapshotValid = false;
    }
    state_->camera.runtimePreviewCameraActive = false;
    state_->camera.runtimeSceneCameraActive = false;
    state_->camera.sequencePlayback.Reset();
    state_->camera.currentCameraSequenceHandle = {};
    state_->camera.director.Reset();
    state_->camera.rigService.Clear();
    if (!state_->runtime.editorDocumentSnapshotValid) {
        // Standalone hosts do not own editor snapshots to restore.
        // Stop failed or explicit Play through the same detach boundary;
        // RuntimeEngineApp will then stop the standalone host.
        DetachAndStopGameProjectSession(state_->runtime);
        state_->camera.resolvedFrame = {};
        HIKARI_LOG_INFO("Standalone document scene left runtime Play state.");
        return true;
    }

    // Runtime scene flow is allowed to replace the live document and its
    // identity while Play is active.  Restore both halves before the
    // editor World is rebuilt; otherwise a later editor auto-save can
    // write the restored document through the runtime target's path.
    state_->identity.sceneId = std::move(state_->editor.sceneIdSnapshot);
    state_->identity.scenePath = std::move(state_->editor.scenePathSnapshot);
    state_->identity.currentSceneAssetGuid = state_->editor.sceneAssetGuidSnapshot;
    state_->identity.documentRevision = state_->editor.documentRevisionSnapshot;
    state_->identity.document = std::move(state_->editor.documentSnapshot);
    state_->identity.documentDirty = state_->runtime.editorDocumentDirtySnapshot;
    state_->runtime.editorDocumentSnapshotValid = false;
    state_->runtime.stopGameProjectSessionAfterWorldDetach = true;
    const bool restored = RebuildRuntimeWorld();
    if (!restored && state_->runtime.stopGameProjectSessionAfterWorldDetach) {
        DetachAndStopGameProjectSession(state_->runtime);
        RuntimeSceneContext::SetCurrentWorld(nullptr);
    }
    ++state_->identity.documentRevision;
    state_->camera.editorCamera = state_->camera.editorCameraSnapshot;
    state_->camera.gameplayCamera = state_->camera.editorCamera;
    state_->camera.debugCamera = state_->camera.editorDebugCameraSnapshot;
    state_->editor.componentGizmoState = state_->editor.componentGizmoSnapshot;
    state_->editor.viewportOverlayState = state_->editor.overlaySnapshot;
    state_->editor.viewportPerformanceState = state_->editor.performanceSnapshot;
    state_->editor.viewportDebugViewState = state_->editor.debugViewSnapshot;
    state_->editor.selectedGizmoObjectId = state_->editor.selectedGizmoObjectSnapshot;
    state_->camera.resolvedFrame = {};
    state_->camera.resolvedFrame.camera = state_->camera.editorCamera;
    state_->camera.resolvedFrame.cameraCut = true;
    state_->camera.resolvedFrame.valid = true;
    state_->camera.editorCameraCutPending = true;
    if (!restored) {
        HIKARI_LOG_ERROR("Editor scene restoration after runtime Play failed.");
        return false;
    }
    HIKARI_LOG_INFO("Document scene restored after runtime Play in " + ElapsedMilliseconds(started) + " ms.");
    return true;
}
bool DocumentSceneBase::ReleaseRuntimeForModuleReload() {
    if (state_->runtime.playActive) {
        HIKARI_LOG_WARN("[GameProjectReload] the project module cannot be replaced during Play");
        return false;
    }
    // 会話の OnSceneExiting・システムの OnWorldDetached・部品の OnDetach はまだ古い DLL で走る。
    DetachAndStopGameProjectSession(state_->runtime);
    state_->runtime.presentationModelService.Clear();
    state_->runtime.localFogService.Clear();
    state_->runtime.fluidInteractionService.Clear();
    // 登記表は部品の作り方・システムの作り方・Mass の型・描画代理を DLL の関数として持つ。Feature は DLL が作り、
    // DLL の関数で壊す。どれも FreeLibrary より前に空にする。
    state_->runtime.componentRegistry.Clear();
    state_->runtime.massSchemaRegistry.Clear();
    state_->runtime.systemTypeRegistry.Clear();
    state_->runtime.componentSystemPolicy.Clear();
    state_->runtime.featureCatalog.Clear();
    state_->runtime.featureInstallReport = {};
    return true;
}

bool DocumentSceneBase::RegisterRuntimeFeatures() {
    state_->runtime.componentRegistry.Clear();
    state_->runtime.massSchemaRegistry.Clear();
    state_->runtime.systemTypeRegistry.Clear();
    state_->runtime.componentSystemPolicy.Clear();
    state_->runtime.featureCatalog = CreateBuiltInRuntimeFeatureCatalog();
    const bool extensionsRegistered =
        state_->runtime.extensionHost.RegisterRuntimeFeatures(state_->runtime.featureCatalog);
    if (!extensionsRegistered) {
        HIKARI_LOG_ERROR("[RuntimeExtension] one or more extensions failed to register features");
    }

    ProjectSettingsService projectSettings{};
    const bool settingsLoaded = projectSettings.Load(state_->assets.Database().GetProjectRoot());
    if (!settingsLoaded) {
        HIKARI_LOG_WARN("[RuntimeFeature] project settings could not be loaded; defaults are used");
    }

    RuntimeFeatureContext context =
        RuntimeFeatureContextAccess::Create(state_->runtime.componentRegistry, state_->runtime.massSchemaRegistry,
                                            state_->runtime.systemTypeRegistry, state_->runtime.componentSystemPolicy);
    std::vector<std::string> enabledFeatures = projectSettings.GetSettings().enabledRuntimeFeatures;
    for (const std::string& featureId : state_->runtime.extensionHost.GetEnabledByExtensions()) {
        if (std::find(enabledFeatures.begin(), enabledFeatures.end(), featureId) == enabledFeatures.end()) {
            enabledFeatures.push_back(featureId);
        }
    }
    state_->runtime.featureInstallReport = state_->runtime.featureCatalog.RegisterEnabled(context, enabledFeatures);
    state_->runtime.featureInstallReport.success = state_->runtime.featureInstallReport.success && extensionsRegistered;

    for (const std::string& issue : state_->runtime.featureInstallReport.resolution.issues) {
        HIKARI_LOG_ERROR("[RuntimeFeature] " + issue);
    }
    for (const std::string& featureId : state_->runtime.featureInstallReport.resolution.implicitlyEnabledFeatures) {
        HIKARI_LOG_INFO("[RuntimeFeature] dependency enabled: " + featureId);
    }
    for (const std::string& featureId : state_->runtime.featureInstallReport.installedFeatures) {
        HIKARI_LOG_INFO("[RuntimeFeature] installed: " + featureId);
    }
    for (const std::string& featureId : state_->runtime.featureInstallReport.failedFeatures) {
        HIKARI_LOG_ERROR("[RuntimeFeature] failed: " + featureId);
    }
    if (!state_->runtime.featureCatalog.IsFeatureActive(RuntimeFeatureIds::Cinematics)) {
        state_->camera.sequencePlayback.Reset();
        state_->camera.currentCameraSequenceHandle = {};
    }
    return state_->runtime.featureInstallReport.success;
}

bool DocumentSceneBase::ConfigureRuntimeWorldServices() {
    const bool physicsEnabled = state_->runtime.featureCatalog.IsFeatureActive(RuntimeFeatureIds::Physics);
    const bool waterEnabled = state_->runtime.featureCatalog.IsFeatureActive(RuntimeFeatureIds::Water);
    const bool navigationEnabled = state_->runtime.featureCatalog.IsFeatureActive(RuntimeFeatureIds::Navigation);
    const bool vfxEnabled = state_->runtime.featureCatalog.IsFeatureActive(RuntimeFeatureIds::Vfx);
    const bool actionPresentationEnabled =
        state_->runtime.featureCatalog.IsFeatureActive(RuntimeFeatureIds::ActionPresentation);
    const bool renderingEnabled = state_->runtime.featureCatalog.IsFeatureActive(RuntimeFeatureIds::Rendering);
    const bool animationEnabled = state_->runtime.featureCatalog.IsFeatureActive(RuntimeFeatureIds::Animation);

    // This method is called only before the first World build or after
    // every old component/system has detached. Publish an empty registry
    // first so every failure path is fail-closed instead of retaining
    // services owned by the previous feature selection.
    WorldServiceRegistry& services = state_->runtime.world.Services();
    SERVICES::GetInputService().ReleaseDeveloperInput();
    state_->runtime.debugService.Reset(state_->runtime.world);
    state_->camera.freeCameraActive = false;
    state_->runtime.developerDiagnosticsAllowed =
        IsEditorHostMode(SERVICES::GetRuntimeHostMode()) || HasRuntimeCommandLineFlag(L"--developer-console");
    services.Clear();
    state_->runtime.worldServicesConfigured = false;
    state_->runtime.presentationModelService.Clear();
    state_->runtime.localFogService.Clear();
    state_->runtime.fluidInteractionService.Clear();
    state_->runtime.sceneCaptureService.Reset();
    state_->runtime.runtimeObjectActivityService.Clear();
    state_->runtime.waterSurfaceQueryService.Clear();
    state_->runtime.navigationWorldService.Clear();
    MESHRENDERER::ReleaseParticleNamespace(state_->runtime.vfxPlaybackService.GetPlaybackNamespace());
    AUDIO::StopOwner(state_->runtime.world.GetRuntimeIdentity());
    state_->runtime.vfxPlaybackService.Reset();
    state_->runtime.vfxPlaybackService.SetProgramResolver({});
    state_->runtime.vfxPlaybackService.SetAttachmentResolver({});
    state_->runtime.vfxPlaybackService.SetReliableRenderDeliveryEnabled(false);
    state_->runtime.combatAfterimageService.Reset();
    state_->runtime.actionPostReactionService.Reset();
    POST::PostSystem::ClearActionPostFrame(state_->runtime.world.GetRuntimeIdentity());
    state_->runtime.animationPoseService.Clear();
    state_->runtime.animationNodeOverrideService.Clear();
    state_->runtime.animationRootMotionService.Clear();
    state_->runtime.animationStateMachineRuntimeService.Clear();
    state_->runtime.animationStateMachineAssets.SetAssetDatabase(animationEnabled ? &state_->assets.Database()
                                                                                  : nullptr);
    state_->runtime.animationStateMachineAssets.Clear();
    state_->runtime.waterSurfaceQueryService.SetBathymetryProvider(nullptr);
    if (!physicsEnabled) {
        state_->runtime.physicsWorldService.DetachWorld();
        (void)state_->runtime.physicsWorldService.RemoveBackend();
    }
    if (!waterEnabled || !physicsEnabled) {
        state_->runtime.waterBathymetryProvider.reset();
    }

    BINDING::Catalog bindingCatalog{};
    const std::filesystem::path bindingCatalogPath =
        BINDING::GetCatalogPath(state_->assets.Database().GetProjectRoot());
    std::string bindingCatalogMessage{};
    if (std::filesystem::exists(bindingCatalogPath)) {
        if (!BINDING::LoadCatalog(bindingCatalogPath, bindingCatalog, bindingCatalogMessage)) {
            HIKARI_LOG_ERROR("[RuntimeBinding] " + bindingCatalogMessage);
            return false;
        }
    }
    if (!state_->runtime.bindingStore.Initialize(std::move(bindingCatalog))) {
        HIKARI_LOG_ERROR("[RuntimeBinding] catalog initialization failed");
        return false;
    }
    if (vfxEnabled) {
        state_->runtime.vfxPlaybackService.SetProgramResolver(
            [registry = &state_->assets.Registry()](const AssetGuid& guid,
                                                    std::string& outError) -> std::shared_ptr<const VFX::VfxProgram> {
                const AssetDescriptor* base = registry->FindDescriptor(guid.value);
                const auto* descriptor = dynamic_cast<const VfxAssetDescriptor*>(base);
                if (descriptor == nullptr || !descriptor->program) {
                    outError = "compiled VFX asset is not registered: " + guid.value;
                    return {};
                }
                outError.clear();
                return descriptor->program;
            });
        state_->runtime.vfxPlaybackService.SetReliableRenderDeliveryEnabled(true);
    }
    state_->runtime.gameUiPresentationService.SetProjectRoot(state_->assets.Database().GetProjectRoot());
    state_->runtime.gameUiPresentationService.SetAssetDatabase(&state_->assets.Database());
    if (actionPresentationEnabled && !state_->runtime.combatPresentationService.Prewarm()) {
        HIKARI_LOG_WARN("[Vfx] combat presentation prewarm failed; "
                        "runtime will retry lazily");
    }

    if (physicsEnabled) {
        std::string physicsSettingsMessage{};
        if (!state_->runtime.physicsSettings.Load(state_->assets.Database().GetProjectRoot() /
                                                      "ProjectSettings/Physics/collision.json",
                                                  physicsSettingsMessage)) {
            HIKARI_LOG_WARN("[Physics] " + physicsSettingsMessage + "; using built-in defaults");
            state_->runtime.physicsSettings.ResetToDefaults();
        }
    }
    state_->runtime.playStateService.active = &state_->runtime.playActive;
    state_->runtime.gameplayCameraService.camera = &state_->camera.gameplayCamera;
    state_->runtime.gameplayCameraService.runtimeSceneCameraActive = &state_->camera.runtimeSceneCameraActive;
    state_->runtime.runtimeAssetContextService.assetRegistry = &state_->assets.Registry();
    state_->runtime.runtimeAssetContextService.modelManager = &state_->assets.Models();
    state_->runtime.prefabAssets.Configure(&state_->assets.Database());
    state_->runtime.runtimeAssetContextService.prefabAssetStore = &state_->runtime.prefabAssets;
    state_->runtime.runtimeAssetContextService.preparePrefabRuntimeAssets = [this](std::string_view prefabGuid,
                                                                                   std::string& outError) {
        return state_->assets.PrepareRuntimePrefabAssets(
            AssetGuid{std::string(prefabGuid)}, state_->runtime.prefabAssets, state_->runtime.builder,
            state_->runtime.componentRegistry, state_->lighting.sky, outError);
    };
    if (physicsEnabled) {
        state_->runtime.collisionGeometryStore.SetAssetDatabase(&state_->assets.Database());
        if (!state_->runtime.physicsWorldService.HasBackend() &&
            !state_->runtime.physicsWorldService.InstallBackend(PHYSICS::CreateJoltPhysicsBackend())) {
            HIKARI_LOG_ERROR("[Physics] failed to install default Jolt backend");
            return false;
        }
    }
    if (waterEnabled && physicsEnabled && !state_->runtime.waterBathymetryProvider) {
        state_->runtime.waterBathymetryProvider =
            std::make_unique<PhysicsWaterBathymetryProvider>(state_->runtime.physicsWorldService);
    }
    state_->runtime.waterSurfaceQueryService.SetBathymetryProvider(
        waterEnabled ? state_->runtime.waterBathymetryProvider.get() : nullptr);

    bool success = services.Register(SERVICES::GetInputService());
    success = services.Register(SERVICES::GetActionTimeDilationService()) && success;
    success = services.Register(state_->runtime.debugService) && success;
    success = services.Register(state_->runtime.systemScheduler) && success;
    success = services.Register(state_->runtime.bindingStore) && success;
    success = (!vfxEnabled || services.Register(state_->runtime.vfxPlaybackService)) && success;
    success = (!actionPresentationEnabled || services.Register(state_->runtime.combatPresentationService)) && success;
    success = (!actionPresentationEnabled || services.Register(state_->runtime.combatAfterimageService)) && success;
    success = (!actionPresentationEnabled || services.Register(state_->runtime.actionPostReactionService)) && success;
    success = services.Register(state_->runtime.gameUiPresentationService) && success;
    success = services.Register(state_->runtime.dialogueSessionService) && success;
    success = (!waterEnabled || services.Register(state_->runtime.waterSurfaceQueryService)) && success;
    success = services.Register(state_->camera.sequencePlayback) && success;
    success = services.Register(state_->runtime.sceneCaptureService) && success;
    success = services.Register(state_->runtime.playStateService) && success;
    // ゲーム層の部品・システムは世界に付く時にここから GameHost を引く。
    success = GAME::RegisterGameHostService(*state_->runtime.gameHost, state_->runtime.world, services) && success;
    GAME::BindGameAssetDatabase(*state_->runtime.gameHost, &state_->assets.Database());
    GAME::BindGameSystemTypes(*state_->runtime.gameHost, &state_->runtime.systemTypeRegistry);
    success = services.Register(state_->runtime.gameplayCameraService) && success;
    success = services.Register(state_->runtime.runtimeAssetContextService) && success;
    success = services.Register(state_->camera.director) && success;
    success = services.Register(state_->camera.rigService) && success;
    // カメラ導演（Scene 層）は遮蔽物の補正を接口の型で頼む。実装は Gameplay 層にあり、世界ごとに無条件で登録する。
    success =
        services.Register<CAMERA::IGameplayCameraSafetyService>(state_->runtime.gameplayCameraSafetyService) && success;
    // 流体の障碍物（Scene 層）は物体の碰撞器の形を接口の型で頼む。実装は Physics 層にあり、世界ごとに無条件で登録する。
    success = services.Register<IFluidObstacleColliderSource>(state_->runtime.colliderFluidObstacleSource) && success;
    state_->assets.GameplayCameras().Configure(&state_->assets.Database());
    success = services.Register(state_->assets.GameplayCameras()) && success;
    state_->assets.TextAssets().Configure(&state_->assets.Database());
    success = services.Register(state_->assets.TextAssets()) && success;
    state_->assets.ModuleAssets().Configure(&state_->assets.Database());
    success = services.Register(state_->assets.ModuleAssets()) && success;
    state_->assets.SpriteAssets().Configure(&state_->assets.Database());
    success = services.Register(state_->assets.SpriteAssets()) && success;
    state_->assets.SpriteMaterials().Configure(&state_->assets.Database(), &state_->assets.Registry());
    success = services.Register(state_->assets.SpriteMaterials()) && success;
    state_->assets.PostAssets().Configure(&state_->assets.Database());
    success = services.Register(state_->assets.PostAssets()) && success;
    state_->assets.EnvironmentAssets().Configure(&state_->assets.Database());
    success = services.Register(state_->assets.EnvironmentAssets()) && success;
    state_->assets.RenderStyleAssets().Configure(&state_->assets.Database());
    success = services.Register(state_->assets.RenderStyleAssets()) && success;
    state_->runtime.environment.Configure(&state_->assets.EnvironmentAssets());
    success = services.Register(state_->runtime.environment) && success;
    success = (!animationEnabled || services.Register(state_->runtime.animationPoseService)) && success;
    success = (!animationEnabled || services.Register(state_->runtime.animationNodeOverrideService)) && success;
    success = (!renderingEnabled || services.Register(state_->runtime.animationSocketService)) && success;
    success = (!animationEnabled || services.Register(state_->runtime.animationRootMotionService)) && success;
    success = (!animationEnabled || services.Register(state_->runtime.animationStateMachineAssets)) && success;
    success = services.Register(state_->runtime.dialogueAssets) && success;
    success = (!animationEnabled || services.Register(state_->runtime.animationStateMachineRuntimeService)) && success;
    success = services.Register(state_->runtime.motionIntentService) && success;
    success = services.Register(state_->runtime.characterMotionStateService) && success;
    success = (!physicsEnabled || services.Register(state_->runtime.kinematicMotionService)) && success;
    success = services.Register(state_->runtime.presentationModelService) && success;
    success = services.Register(state_->runtime.localFogService) && success;
    success = services.Register(state_->runtime.fluidInteractionService) && success;
    success = services.Register(state_->runtime.presentationTransformService) && success;
    success = services.Register(state_->runtime.runtimeObjectActivityService) && success;
    success = (!physicsEnabled || services.Register(state_->runtime.collisionGeometryStore)) && success;
    success = (!physicsEnabled || services.Register(state_->runtime.physicsStatusService)) && success;
    success = (!physicsEnabled || services.Register(state_->runtime.physicsSettings)) && success;
    success = (!physicsEnabled || services.Register(state_->runtime.physicsWorldService)) && success;
    success = (!navigationEnabled || services.Register(state_->runtime.navigationWorldService)) && success;
    success = state_->runtime.extensionHost.RegisterWorldServices(services) && success;
    if (!success) {
        services.Clear();
        state_->runtime.waterSurfaceQueryService.SetBathymetryProvider(nullptr);
        return false;
    }
    if (vfxEnabled) {
        VFX::ConfigureVfxWorldAttachmentResolver(state_->runtime.world, state_->runtime.vfxPlaybackService);
    }
    state_->runtime.worldServicesConfigured = true;
    return true;
}
bool DocumentSceneBase::BuildSystemScheduleFromDocument() {
    if (state_->identity.document.systems.empty()) {
        state_->identity.document.systems = state_->runtime.featureCatalog.CreateDefaultSceneSystems();
    }

    bool fullyConfigured = true;
    for (const SceneSystemData& entry : state_->identity.document.systems) {
        if (!entry.enabled) {
            continue;
        }

        if (!state_->runtime.systemTypeRegistry.Find(entry.systemId)) {
            const std::string owner = state_->runtime.featureCatalog.FindOwningFeatureForSystem(entry.systemId);
            if (!owner.empty() && !state_->runtime.featureCatalog.IsFeatureActive(owner)) {
                HIKARI_LOG_WARN("[RuntimeFeature] disabled system preserved: " + entry.systemId + " feature=" + owner);
                continue;
            }
            HIKARI_LOG_WARN("[SceneSystem] unavailable system skipped: " + entry.systemId);
            fullyConfigured = false;
            continue;
        }

        if (const SystemTypeInfo* typeInfo = state_->runtime.systemTypeRegistry.Find(entry.systemId);
            typeInfo != nullptr && typeInfo->sessionPersistent) {
            // HIKARI_PERSIST のシステムは場面ごとの予定表ではなく、Play の始まりに GameHost が一つだけ作る。
            HIKARI_LOG_WARN("[SceneSystem] a HIKARI_PERSIST system is created by the game session, not listed in "
                            "a scene: " +
                            entry.systemId);
            continue;
        }
        std::unique_ptr<ISystem> system = state_->runtime.systemTypeRegistry.Create(entry.systemId, entry.settings);
        if (!system) {
            HIKARI_LOG_ERROR("[SceneSystem] factory failed: " + entry.systemId);
            fullyConfigured = false;
            continue;
        }

        if (!state_->runtime.systemScheduler.AddSystem(entry.systemId, entry.executionOrder, std::move(system))) {
            HIKARI_LOG_WARN("[SceneSystem] duplicate or invalid system skipped: " + entry.systemId);
            fullyConfigured = false;
        }
    }

    const ComponentSystemInstallResult componentSystems = state_->runtime.componentSystemPolicy.InstallRequiredSystems(
        state_->identity.document, state_->runtime.systemTypeRegistry, state_->runtime.systemScheduler);
    if (!componentSystems.success) {
        fullyConfigured = false;
        for (const std::string& systemId : componentSystems.unavailableSystems) {
            HIKARI_LOG_ERROR("[SceneSystem] component companion unavailable: " + systemId);
        }
    }

    // 新しい層のシステムの LateUpdate・PreRender の入口（HIKARI_LATE_ORDER の実行順ごと）。同じ実行順の引擎のシステムより
    // 後になるよう、最後に足す。
    if (!GAME::InstallGameLayerPhaseSystems(state_->runtime.systemScheduler, *state_->runtime.gameHost,
                                            state_->runtime.systemTypeRegistry)) {
        HIKARI_LOG_ERROR("[SceneSystem] the game layer phase systems could not be scheduled");
        fullyConfigured = false;
    }

    std::ostringstream schedule;
    const std::vector<std::string> order = state_->runtime.systemScheduler.GetExecutionOrder();
    for (size_t i = 0; i < order.size(); ++i) {
        if (i > 0) {
            schedule << ", ";
        }
        schedule << order[i];
    }
    HIKARI_LOG_INFO("[SceneSystem] active schedule: " + (order.empty() ? std::string("<none>") : schedule.str()));
    return fullyConfigured;
}

bool DocumentSceneBase::ReloadSceneDocument() {
    if (state_->identity.currentSceneAssetGuid.IsValid()) {
        return OpenSceneAssetNow(state_->identity.currentSceneAssetGuid);
    }
    return OpenStartupSceneAsset();
}
bool DocumentSceneBase::ApplyRuntimeObjectChanges(const SceneObjectChanges& requested) {
    DocumentSceneRuntimeState& runtime = state_->runtime;
    const SceneDocument& document = state_->identity.document;
    if (!runtime.worldBuilt || runtime.playActive) {
        return RebuildRuntimeWorld();
    }
    const SceneObjectChanges changes = runtime.builder.ClassifyObjectChanges(document, requested, runtime.world);
    SceneDependencySet dependencies{};
    bool lightingChanged = false;
    const auto noteWorldLighting = [&](SceneObjectId id) {
        if (const GameObject* object = runtime.world.FindObject(id)) {
            for (const auto& component : object->GetComponents()) {
                lightingChanged = lightingChanged ||
                                  (component && LIGHTING_AUTHORING::IsLightingComponentType(component->GetTypeName()));
            }
        }
    };
    for (const std::vector<SceneObjectId>* ids : {&changes.added, &changes.changed}) {
        for (SceneObjectId id : *ids) {
            const SceneObjectData* object = FindSceneObjectData(document, id);
            if (object == nullptr) {
                return RebuildRuntimeWorld();
            }
            for (const SceneComponentData& component : object->components) {
                if (runtime.componentSystemPolicy.NeedsSystemInstall(component.type, document,
                                                                     runtime.systemScheduler)) {
                    return RebuildRuntimeWorld();
                }
                lightingChanged = lightingChanged || LIGHTING_AUTHORING::IsLightingComponentType(component.type);
            }
            noteWorldLighting(id);
            runtime.builder.CollectObjectDependencies(*object, &runtime.componentRegistry, dependencies);
        }
    }
    if (state_->assets.NeedsRuntimeDependencyRegistryRefresh(dependencies)) {
        return RebuildRuntimeWorld();
    }
    for (SceneObjectId id : changes.removed) {
        noteWorldLighting(id);
    }
    if (!changes.added.empty() || !changes.changed.empty()) {
        // 照明は下の RefreshLightingRuntime がまとめて読み直すので、ここでは資産だけを先読みする。
        (void)runtime.builder.PreloadDependencies(dependencies, state_->assets.Registry(), state_->assets.Models(),
                                                  state_->lighting.sky, state_->assets.Database().GetProjectRoot(),
                                                  state_->identity.currentSceneAssetGuid.value, false,
                                                  &state_->assets.SpriteAssets());
    }
    if (!runtime.builder.ApplyObjectChanges(document, changes, runtime.world, state_->assets.Registry(),
                                            runtime.componentRegistry, state_->assets.Models())) {
        return RebuildRuntimeWorld();
    }
    if (lightingChanged) {
        (void)RefreshLightingRuntime();
    }
    ApplyCameraRuntimeChanges();
    return true;
}

bool DocumentSceneBase::RebuildRuntimeWorld(bool reconfigureWorldServices, bool assetSnapshotAlreadyRefreshed,
                                            bool* outOldWorldDetached) {
    if (outOldWorldDetached != nullptr) {
        *outOldWorldDetached = false;
    }
    // Play の開始と停止、シーンの読み込みは、文書の初期の時刻・天気から始め直す。
    // 空の資産は解決したプロファイルから決まるので、依存の収集より前に作る。
    ResetEnvironmentRuntime();
    SceneDependencySet deps = CollectRuntimeDependencies();
    std::string dependencyReason;
    const auto rejectAssetAdmission = [&](const char* message) {
        state_->identity.loadError = state_->identity.document.sceneName + ": " + message + " " + dependencyReason;
        HIKARI_LOG_ERROR(state_->identity.loadError);
        return false;
    };
    if (state_->assets.NeedsRuntimeDependencyRegistryRefresh(deps, &dependencyReason)) {
        if (assetSnapshotAlreadyRefreshed && !state_->assets.NeedsRuntimeProgramImport(deps)) {
            return rejectAssetAdmission("[SceneRuntime] freshly published asset registry is "
                                        "missing required Scene dependencies.");
        }
        if (!ReloadAssets()) {
            return rejectAssetAdmission("[SceneRuntime] asset registry refresh failed before "
                                        "runtime rebuild.");
        }
        deps = CollectRuntimeDependencies();
        if (state_->assets.NeedsRuntimeDependencyRegistryRefresh(deps, &dependencyReason)) {
            return rejectAssetAdmission("[SceneRuntime] runtime rebuild rejected because "
                                        "required asset descriptors remain unavailable.");
        }
    }

    RUNTIME::GameProjectSessionRuntimeExtension* sessionOwner =
        state_->runtime.world.Services().Find<RUNTIME::GameProjectSessionRuntimeExtension>();
    if (outOldWorldDetached != nullptr) {
        *outOldWorldDetached = true;
    }
    if (state_->runtime.playActive && sessionOwner != nullptr) {
        sessionOwner->ExitScene(state_->runtime.world);
    }
    SERVICES::GetActionTimeDilationService().ReleaseOwner(&state_->runtime.world);
    state_->runtime.gameUiPresentationService.Reset();
    state_->runtime.sceneCaptureService.Reset();
    MODELRENDERER::ResetSecondarySceneCaptureTarget();
    state_->runtime.dialogueSessionService.Reset(&state_->runtime.world);
    state_->runtime.systemScheduler.DetachWorld(state_->runtime.world);
    state_->runtime.systemScheduler.Clear();
    // Component detach callbacks observe the complete old service set.
    // Service-owned snapshots are cleared only after every old object
    // has released its borrowed service references.
    state_->runtime.world.Clear();
    // Play の途中の場面の切り替えでは、HIKARI_PERSIST のシステム（と持ち物）を残す。Play を終える再構築・編集の再構築では壊す。
    GAME::ResetGame(*state_->runtime.gameHost,
                    state_->runtime.playActive && !state_->runtime.stopGameProjectSessionAfterWorldDetach);
    state_->runtime.world.BindInstanceStore(&state_->identity.instances);
    state_->runtime.worldBuilt = false;
    if (state_->runtime.stopGameProjectSessionAfterWorldDetach) {
        if (sessionOwner != nullptr) {
            sessionOwner->StopGameSession();
        }
        state_->runtime.playActive = false;
        state_->runtime.stopGameProjectSessionAfterWorldDetach = false;
    }
    MESHRENDERER::ReleaseParticleNamespace(state_->runtime.vfxPlaybackService.GetPlaybackNamespace());
    AUDIO::StopOwner(state_->runtime.world.GetRuntimeIdentity());
    state_->runtime.vfxPlaybackService.Reset();
    state_->runtime.combatAfterimageService.Reset();
    state_->runtime.actionPostReactionService.Reset();
    POST::PostSystem::ClearActionPostFrame(state_->runtime.world.GetRuntimeIdentity());
    // Presentation records are owned by the exact runtime World. A
    // rebuild can occur after LateUpdate while the absolute frame token
    // is still current, so the old world's render-only attachments must
    // not survive into the replacement world.
    state_->runtime.presentationModelService.Clear();
    state_->runtime.localFogService.Clear();
    state_->runtime.fluidInteractionService.Clear();
    state_->runtime.navigationWorldService.Clear();
    state_->runtime.fixedStepClock.Reset();
    // プロシージャルキャッシュは settings キーで不変なので、
    // シーン再構築ごとに破棄せずプロセス内で再利用する。
    RenderSubmissionSystem::InvalidateSceneResources(false);

    const bool servicesRequireConfiguration = reconfigureWorldServices || !state_->runtime.worldServicesConfigured;
    if (servicesRequireConfiguration) {
        if (!ConfigureRuntimeWorldServices()) {
            RuntimeSceneContext::SetCurrentWorld(nullptr);
            return false;
        }
    }

    state_->runtime.builder.PreloadDependencies(deps, state_->assets.Registry(), state_->assets.Models(),
                                                state_->lighting.sky, state_->assets.Database().GetProjectRoot(),
                                                state_->identity.currentSceneAssetGuid.value, true,
                                                &state_->assets.SpriteAssets());
    SKYRENDERER::InvalidateSkyTextureCache();
    RENDER3D::PANORAMA_SKY::InvalidatePanoramaSkyLayerTextureCache();
    for (const RuntimeFeatureSceneIssue& issue :
         state_->runtime.featureCatalog.AnalyzeSceneDocument(state_->identity.document)) {
        HIKARI_LOG_WARN(
            "[RuntimeFeature] scene data preserved but inactive: " + issue.itemId + " feature=" + issue.featureId +
            (issue.objectId.value != 0 ? " objectId=" + std::to_string(issue.objectId.value) : std::string{}));
    }
    const bool built = state_->runtime.builder.BuildWorldFromDocument(
        state_->identity.document, state_->runtime.world, state_->assets.Registry(), state_->runtime.componentRegistry,
        state_->runtime.massSchemaRegistry, state_->assets.Models(), state_->lighting.sky);
    state_->runtime.worldBuilt = built;

    if (!built) {
        RuntimeSceneContext::SetCurrentWorld(nullptr);
        ApplyCameraRuntimeChanges();
        return false;
    }

    RuntimeSceneContext::SetCurrentWorld(&state_->runtime.world, state_->identity.sceneId);
    RuntimeSceneContext::SetCurrentSceneFilePath(state_->identity.scenePath);
    RuntimeSceneContext::ResolvePendingSceneEntry(state_->runtime.world, state_->identity.sceneId);
    BuildSystemScheduleFromDocument();
    state_->runtime.systemScheduler.AttachWorld(state_->runtime.world);
    if (state_->runtime.playActive) {
        sessionOwner = state_->runtime.world.Services().Find<RUNTIME::GameProjectSessionRuntimeExtension>();
        if (sessionOwner != nullptr) {
            std::string sessionMessage{};
            if (!sessionOwner->EnterScene(state_->runtime.world, sessionMessage)) {
                state_->identity.loadError = sessionMessage;
                return false;
            }
        }
    }
    ApplyCameraRuntimeChanges();
    return true;
}

} // namespace HIKARI
