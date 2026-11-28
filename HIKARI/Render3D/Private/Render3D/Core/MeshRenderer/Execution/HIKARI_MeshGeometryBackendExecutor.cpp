#include "Render3D/Core/MeshRenderer/Internal/HIKARI_MeshRendererInternal.h"
#include "Gfx/HIKARI_GfxContext.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

#include "Render3D/Cluster/HIKARI_ClusterGpuCullingPass.h"
#include "Render3D/Core/MeshRenderer/Bindings/HIKARI_MeshResourceBindings.h"
#include "Render3D/GpuDriven/HIKARI_GpuDrivenDrawCommandStream.h"

namespace HIKARI::MESHRENDERER::INTERNAL {
bool ExecuteMeshletDrawFrame(const GFX::Context& graphics, const MeshPassResources& passResources,
                             RENDER3D::GPUDRIVEN::GpuDrivenPassKind gpuPass, MeshDrawPassKind passKind,
                             RENDER3D::MESHLET::MeshletPipelineKind pipelineKind,
                             RENDER3D::GPUDRIVEN::GpuDrivenLayer* layerOverride = nullptr,
                             const MeshFrameBindingOverrides* bindingOverrides = nullptr) {
    RENDER3D::GPUDRIVEN::GpuDrivenLayer& layer =
        layerOverride != nullptr ? *layerOverride : gMeshRendererState.gpuDrivenLayer;
    if (layerOverride != nullptr) {
        if (!layer.IsPassGpuReady(gpuPass)) {
            return false;
        }
    } else if (!IsGpuDrivenWorkPreparedForPass(gpuPass)) {
        return false;
    }

    const RENDER3D::GPUDRIVEN::GeometryBackendContext backendContext =
        layer.BuildGeometryBackendContext(graphics.cmdList, gpuPass);
    ID3D12Resource* visibleRangeBuffer =
        backendContext.visibility != nullptr ? backendContext.visibility->visibleMeshletRangeBuffer : nullptr;
    if (visibleRangeBuffer == nullptr) {
        return false;
    }

    MeshBindingStateCache bindingCache{};
    // 深度を読む段：深度を読む前向き（半透明の前）と、着色の類の重ね（不透明の後、深度を読み取り専用にして描く）。
    const bool depthAwarePhase = gpuPass == RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardDepthAware ||
                                 passKind == MeshDrawPassKind::ShadingClassOverlay;
    MeshDrawContext drawCtx = BuildDrawContext(graphics, depthAwarePhase, passKind, passResources, bindingOverrides);
    drawCtx.binding.cache = &bindingCache;
    BindSurfaceRecordFrameResources(drawCtx);
    BindMeshletVisibleRanges(
        drawCtx.binding,
        GFX::WholeBufferRange(visibleRangeBuffer, RENDER3D::CLUSTER::ClusterGpuCullingPass::kVisibleRangeBytes));
    const MeshFrameResources& frame = GetActiveMeshFrameResources();
    const GFX::GpuBufferRange& jointPalettes = bindingOverrides != nullptr && bindingOverrides->jointPalettes.IsValid()
                                                   ? bindingOverrides->jointPalettes
                                                   : frame.jointPalettes;
    BindMeshletDeformationPalettes(drawCtx.binding, jointPalettes);

    const auto& visibilityDepth = passResources.visibilityDepthPyramid;
    const bool occlusionValid = gpuPass == RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque &&
                                // SSR 用 MRT は同じ視点の主描画。capture 出力形式で可視性を無効にしない。
                                passKind == MeshDrawPassKind::Forward && GetCameraConstants() != nullptr &&
                                GetGpuDrivenCullingCameraConstants() != nullptr &&
                                RENDER3D::MESHLET::IsMeshletOcclusionViewUsable(
                                    visibilityDepth, GetCameraConstants()->viewProj,
                                    GetGpuDrivenCullingCameraConstants()->viewProj, IsGpuDrivenCullingCameraFrozen());
    const bool aux = passKind == MeshDrawPassKind::GeometryAux || passKind == MeshDrawPassKind::GeometryAuxFeatureMask;
    using RENDER3D::MESHLET::MeshletVisibilityPhase;
    const auto& auxHistory = passResources.geometryAuxHistoryDepth;
    auto& meshletBackend = gMeshRendererState.meshletRenderBackend;
    const RENDER3D::MESHLET::MeshletVisibilityBinding visibilityBinding =
        aux && passResources.geometryAuxSecondPhase
            ? meshletBackend.BeginVisibility(graphics, &visibilityDepth, MeshletVisibilityPhase::GeometryAuxSecond,
                                             &auxHistory)
        : aux ? meshletBackend.BeginVisibility(graphics, auxHistory.valid ? &auxHistory : nullptr,
                                               MeshletVisibilityPhase::GeometryAux)
              : meshletBackend.BeginVisibility(graphics, occlusionValid ? &visibilityDepth : nullptr,
                                               passKind == MeshDrawPassKind::Forward &&
                                                       gpuPass == RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque
                                                   ? MeshletVisibilityPhase::Forward
                                                   : MeshletVisibilityPhase::Other);
    if (visibilityBinding.table.ptr == 0u)
        return false;
    BindMeshletVisibility(drawCtx.binding, visibilityBinding.table);
    if (!CommitMeshPassResources(drawCtx.binding)) {
        meshletBackend.EndVisibility(graphics);
        return false;
    }

    RENDER3D::MESHLET::MeshletRenderExecutionContext ctx{};
    ctx.commandList = backendContext.commandList;
    ctx.pass = backendContext.pass;
    ctx.visibility = backendContext.visibility;
    ctx.drawCommandRange = backendContext.drawCommandRange;
    ctx.pipelineKind = pipelineKind;
    ctx.reflectionCapture = passResources.reflectionCapture;
    ctx.subsurfaceCapture = passResources.subsurfaceCapture;
    ctx.opaqueDepthComplete = passResources.opaqueDepthComplete;
    ctx.forwardCostMode = RENDER3D::GetRenderQualitySettings().forwardCostMode;
    ctx.materialProgramLighting = gMeshRendererState.gpuDrivenSceneSource.materialProgramLighting;
    ctx.moduleShadingLighting = gMeshRendererState.gpuDrivenSceneSource.moduleShadingLighting;
    ctx.forwardDebugView = frame.view.light.debugView != 0u;
    const bool executed = gMeshRendererState.meshletRenderBackend.Execute(ctx);
    gMeshRendererState.meshletRenderBackend.EndVisibility(graphics);
    UpdateMeshletBackendDebugStats();
    return executed;
}

bool PrepareForwardReflectionCapturePipelines(const GFX::Context& graphics, bool captureSubsurface) {
    if (!graphics.device || !graphics.cmdList)
        return false;
    SyncGpuDrivenBackendAvailability();
    return gMeshRendererState.gpuDrivenLayer.IsMeshShaderConsumable(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque) &&
           gMeshRendererState.meshletRenderBackend.PrepareReflectionCapture(captureSubsurface);
}

namespace {
// 通路に網格着色器の仕事があれば描く。layerOverride が無ければ主の GPU 駆動層。
GeometryBackendExecutionResult ExecuteMeshShaderPass(const GFX::Context& graphics,
                                                     RENDER3D::GPUDRIVEN::GpuDrivenPassKind pass,
                                                     const MeshPassResources& passResources, MeshDrawPassKind passKind,
                                                     RENDER3D::MESHLET::MeshletPipelineKind meshletPipelineKind,
                                                     RENDER3D::GPUDRIVEN::GpuDrivenLayer* layerOverride,
                                                     const MeshFrameBindingOverrides* bindingOverrides) {
    GeometryBackendExecutionResult result{};
    const RENDER3D::GPUDRIVEN::GpuDrivenLayer& layer =
        layerOverride != nullptr ? *layerOverride : gMeshRendererState.gpuDrivenLayer;
    if (layer.IsMeshShaderConsumable(pass)) {
        result.gpuBackendExecuted = ExecuteMeshletDrawFrame(graphics, passResources, pass, passKind,
                                                            meshletPipelineKind, layerOverride, bindingOverrides);
    }
    return result;
}
} // namespace

GeometryBackendExecutionResult ExecuteGeometryBackendPlan(const GFX::Context& graphics,
                                                          RENDER3D::GPUDRIVEN::GpuDrivenPassKind pass,
                                                          const MeshPassResources& passResources,
                                                          MeshDrawPassKind passKind,
                                                          RENDER3D::MESHLET::MeshletPipelineKind meshletPipelineKind) {
    SyncGpuDrivenBackendAvailability();
    return ExecuteMeshShaderPass(graphics, pass, passResources, passKind, meshletPipelineKind, nullptr, nullptr);
}

GeometryBackendExecutionResult ExecuteSecondaryViewGeometryBackendPlan(
    const GFX::Context& graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind pass, const MeshPassResources& passResources,
    MeshDrawPassKind passKind, RENDER3D::MESHLET::MeshletPipelineKind meshletPipelineKind,
    RENDER3D::GPUDRIVEN::GpuDrivenLayer& layer, const MeshFrameBindingOverrides& bindingOverrides) {
    return ExecuteMeshShaderPass(graphics, pass, passResources, passKind, meshletPipelineKind, &layer,
                                 &bindingOverrides);
}

#if defined(HIKARI_WITH_EDITOR)
GeometryBackendExecutionResult ExecuteEditorInteractiveGeometryBackendPlan(
    const GFX::Context& graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind pass, const MeshPassResources& passResources,
    MeshDrawPassKind passKind, RENDER3D::MESHLET::MeshletPipelineKind meshletPipelineKind,
    RENDER3D::GPUDRIVEN::GpuDrivenLayer& layer, const MeshFrameBindingOverrides& bindingOverrides) {
    return ExecuteSecondaryViewGeometryBackendPlan(graphics, pass, passResources, passKind, meshletPipelineKind, layer,
                                                   bindingOverrides);
}
#endif

GeometryBackendExecutionResult ExecuteDepthVisibilityBackendPlan(const GFX::Context& graphics,
                                                                 RENDER3D::GPUDRIVEN::GpuDrivenPassKind pass,
                                                                 const MeshPassResources& passResources,
                                                                 const MeshFrameBindingOverrides* bindingOverrides) {
    SyncGpuDrivenBackendAvailability();
    return ExecuteMeshShaderPass(graphics, pass, passResources, MeshDrawPassKind::DepthPrepass,
                                 RENDER3D::MESHLET::MeshletPipelineKind::DepthPrepass, nullptr, bindingOverrides);
}

} // namespace HIKARI::MESHRENDERER::INTERNAL
