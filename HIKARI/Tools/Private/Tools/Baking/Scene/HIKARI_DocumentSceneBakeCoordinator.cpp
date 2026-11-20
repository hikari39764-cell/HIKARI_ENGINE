#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Tools/Baking/Scene/HIKARI_DocumentSceneBakeCoordinator.h"
#include "Tools/Baking/Scene/Internal/HIKARI_DocumentSceneBakeSupport.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <utility>

#include "RenderContracts/Lighting/HIKARI_LightingBakeManifest.h"
#include "Scene/Lighting/HIKARI_LightingBakeDependencyHash.h"
#include "Core/HIKARI_Logger.h"
#include "Gfx/HIKARI_GfxContext.h"
#include "Scene/Lighting/HIKARI_LightingAuthoringModel.h"
#include "Scene/Lighting/HIKARI_SceneLightingSet.h"
#include "Tools/Baking/HIKARI_LightingBakeService.h"

namespace HIKARI {
using namespace DOCUMENT_SCENE_BAKING;
bool DocumentSceneBakeCoordinator::RequestReflectionProbeBake(DocumentSceneBase& scene, SceneObjectId targetObjectId) {
    if (reflectionProbeJob_ && TOOLS::BAKING::IsLightingBakeJobRunning(reflectionProbeJob_->state)) {
        lastReport_ = reflectionProbeJob_->report;
        lastReport_.warnings.push_back("Reflection probe bake is already running.");
        hasLastReport_ = true;
        return false;
    }
    if (lightProbeJob_ && TOOLS::BAKING::IsLightingBakeJobRunning(lightProbeJob_->state)) {
        lastReport_ = lightProbeJob_->report;
        lastReport_.warnings.push_back("Light probe volume bake is already running.");
        hasLastReport_ = true;
        return false;
    }
    if (lightmapJob_ && TOOLS::BAKING::IsLightingBakeJobRunning(lightmapJob_->state)) {
        lastReport_ = lightmapJob_->report;
        lastReport_.warnings.push_back("Surface lightmap bake is already running.");
        hasLastReport_ = true;
        return false;
    }

    TOOLS::BAKING::LightingBakeReport report{};
    report.action = TOOLS::BAKING::LightingBakeAction::BakeReflectionProbes;
    report.target = TOOLS::BAKING::LightingBakeTarget::ReflectionProbesOnly;
    SetBakeJobState(report, TOOLS::BAKING::LightingBakeJobState::Requested);

    if (scene.GetAssetDatabase().GetProjectRoot().empty()) {
        scene.GetAssetDatabase().Initialize({});
    }

    const std::vector<LIGHTING_AUTHORING::ReflectionProbeAuthoring> probes =
        LIGHTING_AUTHORING::CollectReflectionProbes(scene.GetSceneDocument());
    const auto probeIt = std::find_if(
        probes.begin(), probes.end(), [targetObjectId](const LIGHTING_AUTHORING::ReflectionProbeAuthoring& probe) {
            return targetObjectId.value != 0u ? probe.objectId == targetObjectId : probe.settings.enabled;
        });
    const LIGHTING_AUTHORING::ReflectionProbeAuthoring* probe = probeIt == probes.end() ? nullptr : &*probeIt;

    const std::filesystem::path projectRoot = scene.GetAssetDatabase().GetProjectRoot();
    if (projectRoot.empty()) {
        AddBakeError(report, "Project root is empty.");
    }
    if (!scene.GetCurrentSceneAssetGuid().IsValid()) {
        AddBakeError(report, "Current scene has no stable asset GUID. Save scene before baking.");
    }
    if (probe == nullptr || !probe->settings.enabled) {
        AddBakeError(report, "No enabled reflection probe matches the bake request.");
    }
    if (probe != nullptr && probe->settings.radius <= 0.0f) {
        AddBakeError(report, "Reflection probe radius must be greater than zero.");
    }

    report.bakeRoot = ASSETS::LIGHTING::BuildLightingBakeRoot(projectRoot, scene.GetCurrentSceneAssetGuid().value);
    report.manifestPath =
        ASSETS::LIGHTING::BuildLightingBakeManifestPath(projectRoot, scene.GetCurrentSceneAssetGuid().value);
    const std::string probeId =
        probe != nullptr ? "reflection_probe_" + std::to_string(probe->objectId.value) : "reflection_probe_invalid";
    report.reflectionProbeCapturePath =
        ReflectionProbeOutputDirectory(projectRoot, scene.GetCurrentSceneAssetGuid().value) /
        (probeId + "_capture.dds");
    report.reflectionProbePrefilteredPath =
        ReflectionProbeOutputDirectory(projectRoot, scene.GetCurrentSceneAssetGuid().value) /
        (probeId + "_prefiltered.dds");
    report.reflectionProbeBrdfLutPath =
        (projectRoot / "Library" / "Generated" / "IBL" / "brdf_lut.dds").lexically_normal();
    report.reflectionProbeCaptureMode = "SceneCapture";
    report.reflectionProbeCaptureResolution = 128;

    if (!report.errors.empty()) {
        SetBakeJobState(report, TOOLS::BAKING::LightingBakeJobState::Failed);
        lastReport_ = report;
        hasLastReport_ = true;
        HIKARI_LOG_WARN("[LightingBake] reflection probe bake request failed.");
        return false;
    }

    auto job = std::make_unique<ReflectionProbeJob>();
    const ASSETS::LIGHTING::LightingBakeHashSnapshot hashes =
        ASSETS::LIGHTING::BuildLightingBakeHashSnapshot(scene.GetSceneDocument(), scene.GetAssetDatabase());
    job->state = TOOLS::BAKING::LightingBakeJobState::Requested;
    job->request.projectRoot = projectRoot;
    job->request.sceneGuid = scene.GetCurrentSceneAssetGuid().value;
    job->request.sceneName = scene.GetCurrentSceneDisplayName();
    job->request.probeId = probeId;
    job->request.probeName = probe->name;
    job->request.position = probe->settings.position;
    job->request.radius = probe->settings.radius;
    job->request.intensity = probe->settings.intensity;
    job->request.influenceShape = ReflectionProbeInfluenceShapeName(probe->settings.influenceShape);
    job->request.influenceBoxCenter = probe->settings.influenceBoxCenter;
    job->request.influenceBoxSize = probe->settings.influenceBoxSize;
    job->request.projectionShape = ReflectionProbeProjectionShapeName(probe->settings.projectionShape);
    job->request.projectionBoxCenter = probe->settings.projectionBoxCenter;
    job->request.projectionBoxSize = probe->settings.projectionBoxSize;
    job->request.blendDistance = probe->settings.blendDistance;
    job->request.priority = probe->settings.priority;
    job->request.resolution = probe->captureResolution;
    job->request.forceRebake = batchForce_;
    const auto objectHash = hashes.recordAuthoringHashes.find(probeId);
    job->request.authoringHash = objectHash == hashes.recordAuthoringHashes.end() ? std::string{} : objectHash->second;
    job->request.sceneHash = hashes.sceneHash;
    job->request.dependencyHash = hashes.dependencyHash;
    job->request.bakeSet = probe->bakeSet;
    job->request.scenario = probe->scenario;
    job->report = report;
    job->report.dirtyReasons = lastReport_.dirtyReasons;
    job->report.bakeItemCount = batchItemCount_;
    job->report.dirtyItemCount = static_cast<uint32_t>(queuedBakeItems_.size()) + 1u;
    job->report.completedItemCount = batchCompletedItemCount_;
    job->report.reusedItemCount = batchReusedItemCount_;
    job->report.currentItemName = probe->name;
    job->report.messages.push_back("Reflection probe scene capture requested.");

    reflectionProbeJob_ = std::move(job);
    lastReport_ = reflectionProbeJob_->report;
    hasLastReport_ = true;
    HIKARI_LOG_INFO("[LightingBake] reflection probe scene capture requested scene=" +
                    scene.GetCurrentSceneAssetGuid().value);
    return true;
}

bool DocumentSceneBakeCoordinator::RequestLightProbeBake(DocumentSceneBase& scene, SceneObjectId targetObjectId) {
    if (lightProbeJob_ && TOOLS::BAKING::IsLightingBakeJobRunning(lightProbeJob_->state)) {
        lastReport_ = lightProbeJob_->report;
        lastReport_.warnings.push_back("Light probe volume bake is already running.");
        hasLastReport_ = true;
        return false;
    }
    if (reflectionProbeJob_ && TOOLS::BAKING::IsLightingBakeJobRunning(reflectionProbeJob_->state)) {
        lastReport_ = reflectionProbeJob_->report;
        lastReport_.warnings.push_back("Reflection probe bake is already running.");
        hasLastReport_ = true;
        return false;
    }
    if (lightmapJob_ && TOOLS::BAKING::IsLightingBakeJobRunning(lightmapJob_->state)) {
        lastReport_ = lightmapJob_->report;
        lastReport_.warnings.push_back("Surface lightmap bake is already running.");
        hasLastReport_ = true;
        return false;
    }

    TOOLS::BAKING::LightingBakeReport report{};
    report.action = TOOLS::BAKING::LightingBakeAction::BakeLightProbes;
    report.target = TOOLS::BAKING::LightingBakeTarget::LightProbesOnly;
    SetBakeJobState(report, TOOLS::BAKING::LightingBakeJobState::Requested);

    if (scene.GetAssetDatabase().GetProjectRoot().empty()) {
        scene.GetAssetDatabase().Initialize({});
    }

    const std::filesystem::path projectRoot = scene.GetAssetDatabase().GetProjectRoot();
    const std::vector<LIGHTING_AUTHORING::IrradianceVolumeAuthoring> volumes =
        LIGHTING_AUTHORING::CollectBakedIrradianceVolumes(scene.GetSceneDocument());
    const auto volumeIt = std::find_if(
        volumes.begin(), volumes.end(), [targetObjectId](const LIGHTING_AUTHORING::IrradianceVolumeAuthoring& volume) {
            return targetObjectId.value != 0u ? volume.objectId == targetObjectId : volume.settings.enabled;
        });
    const LIGHTING_AUTHORING::IrradianceVolumeAuthoring* volume = volumeIt == volumes.end() ? nullptr : &*volumeIt;
    LightProbeVolumeSettings settings = volume != nullptr ? volume->settings : LightProbeVolumeSettings{};
    if (volume == nullptr) {
        settings.enabled = false;
    }
    ClampLightProbeVolumeSettings(settings);

    if (projectRoot.empty()) {
        AddBakeError(report, "Project root is empty.");
    }
    if (!scene.GetCurrentSceneAssetGuid().IsValid()) {
        AddBakeError(report, "Current scene has no stable asset GUID. Save scene before baking.");
    }
    if (!settings.enabled) {
        AddBakeError(report, "Light probe volume is disabled in the current scene.");
    }

    auto job = std::make_unique<LightProbeJob>();
    report.dxrBackendAvailable = TOOLS::BAKING::DxrProgressiveLightmapBaker::IsAvailable(GFX::GetCurrentContext());
    if (!report.dxrBackendAvailable) {
        AddBakeError(report, "DXR 1.1 and Shader Model 6.5 are required for light probe baking.");
    }

    const uint32_t probeCount = GetLightProbeVolumeProbeCount(settings);
    report.bakeRoot = ASSETS::LIGHTING::BuildLightingBakeRoot(projectRoot, scene.GetCurrentSceneAssetGuid().value);
    report.manifestPath =
        ASSETS::LIGHTING::BuildLightingBakeManifestPath(projectRoot, scene.GetCurrentSceneAssetGuid().value);
    report.lightProbeVolumePath =
        ASSETS::LIGHTING::BuildLightProbeVolumeOutputPath(projectRoot, scene.GetCurrentSceneAssetGuid().value);
    report.lightProbeProbeCount = probeCount;
    report.lightProbeMessages.push_back("Light probe volume requested: probes=" + std::to_string(probeCount) +
                                        " directions=" + std::to_string(TOOLS::BAKING::kDxrProbeDirectionCount));

    if (!report.errors.empty()) {
        SetBakeJobState(report, TOOLS::BAKING::LightingBakeJobState::Failed);
        lastReport_ = report;
        hasLastReport_ = true;
        HIKARI_LOG_WARN("[LightingBake] light probe bake request failed.");
        return false;
    }

    const ASSETS::LIGHTING::LightingBakeHashSnapshot hashes =
        ASSETS::LIGHTING::BuildLightingBakeHashSnapshot(scene.GetSceneDocument(), scene.GetAssetDatabase());
    job->state = TOOLS::BAKING::LightingBakeJobState::Requested;
    job->request.projectRoot = projectRoot;
    job->request.sceneGuid = scene.GetCurrentSceneAssetGuid().value;
    job->request.sceneName = scene.GetCurrentSceneDisplayName();
    job->request.volumeId = "irradiance_volume_" + std::to_string(volume->objectId.value);
    job->request.volumeName = volume->name;
    job->request.settings = settings;
    job->request.sampleCount = scene.GetSceneDocument().lightingBake.sampleCount;
    job->request.bounceCount = scene.GetSceneDocument().lightingBake.bounceCount;
    job->request.priority = volume->priority;
    job->request.forceRebake = batchForce_;
    const auto objectHash = hashes.recordAuthoringHashes.find(job->request.volumeId);
    job->request.authoringHash = objectHash == hashes.recordAuthoringHashes.end() ? std::string{} : objectHash->second;
    job->request.sceneHash = hashes.sceneHash;
    job->request.dependencyHash = hashes.dependencyHash;
    job->request.bakeSet = volume->bakeSet;
    job->request.scenario = volume->scenario;
    job->transportScene = BuildTransportScene(
        scene, LIGHTING_AUTHORING::BuildRuntimeSceneLightingSet(scene.GetSceneDocument(), scene.GetWorld()));
    job->positions.reserve(probeCount);
    for (uint32_t probe = 0; probe < probeCount; ++probe)
        job->positions.push_back(GetLightProbePositionByIndex(settings, probe));
    job->visibilityDistance = GetLightProbeVisibilityDistance(settings);
    report.lightingTransportBackend = "DxrPathTracing";
    report.transportRequestedSamples = job->request.sampleCount;
    job->report = report;
    job->report.dirtyReasons = lastReport_.dirtyReasons;
    job->report.bakeItemCount = batchItemCount_;
    job->report.dirtyItemCount = static_cast<uint32_t>(queuedBakeItems_.size()) + 1u;
    job->report.completedItemCount = batchCompletedItemCount_;
    job->report.reusedItemCount = batchReusedItemCount_;
    job->report.currentItemName = volume->name;
    job->report.messages.push_back("Light probe volume path tracing requested.");

    lightProbeJob_ = std::move(job);
    lastReport_ = lightProbeJob_->report;
    hasLastReport_ = true;
    HIKARI_LOG_INFO("[LightingBake] light probe volume path tracing requested scene=" +
                    scene.GetCurrentSceneAssetGuid().value + " probes=" + std::to_string(probeCount));
    return true;
}

TOOLS::BAKING::LightingBakeJobState DocumentSceneBakeCoordinator::GetJobState() const {
    if (lightmapJob_ && TOOLS::BAKING::IsLightingBakeJobRunning(lightmapJob_->state)) {
        return lightmapJob_->state;
    }
    if (lightProbeJob_ && TOOLS::BAKING::IsLightingBakeJobRunning(lightProbeJob_->state)) {
        return lightProbeJob_->state;
    }
    if (reflectionProbeJob_ && TOOLS::BAKING::IsLightingBakeJobRunning(reflectionProbeJob_->state)) {
        return reflectionProbeJob_->state;
    }
    return hasLastReport_ ? lastReport_.jobState : TOOLS::BAKING::LightingBakeJobState::Idle;
}

bool DocumentSceneBakeCoordinator::HasLastReport() const { return hasLastReport_; }

const TOOLS::BAKING::LightingBakeReport& DocumentSceneBakeCoordinator::GetLastReport() const { return lastReport_; }

bool DocumentSceneBakeCoordinator::OnBeforeSceneRender(DocumentSceneBase& scene) {
    return ProcessReflectionProbeBakeJob(scene) || ProcessLightProbeBakeJob(scene) || ProcessLightmapBakeJob(scene);
}

void DocumentSceneBakeCoordinator::Shutdown() {
    lightmapJob_.reset();
    lightProbeJob_.reset();
    reflectionProbeJob_.reset();
    queuedBakeItems_.clear();
}

} // namespace HIKARI
