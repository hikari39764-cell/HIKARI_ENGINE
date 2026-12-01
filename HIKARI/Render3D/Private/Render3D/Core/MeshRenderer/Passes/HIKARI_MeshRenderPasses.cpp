#include "Render3D/Core/HIKARI_MeshRenderer.h"
#include "Gfx/HIKARI_GfxContext.h"
#include "Render3D/Core/MeshRenderer/Bindings/HIKARI_MeshResourceBindings.h"
#include "Render3D/Shadow/HIKARI_ShadowMapRenderer.h"

#include <algorithm>
#include <array>

#include "Gfx/HIKARI_PixProfiler.h"
#include "Gfx/HIKARI_GpuFrameProfiler.h"
#include "Gfx/HIKARI_GpuPipelineStatsProfiler.h"
#include "Render3D/Core/MeshRenderer/Internal/HIKARI_MeshRendererInternal.h"
#include "Render3D/Extensions/HIKARI_RenderSurfaceRuntime.h"
#include "Render3D/GpuDriven/HIKARI_GpuDepthVisibilityLayer.h"
#include "Render3D/Surface/HIKARI_SceneScreenLayerBuffer.h"
#include "Render3D/Surface/HIKARI_SceneSurfaceBuffer.h"

namespace HIKARI::MESHRENDERER {
static bool RecordSurfaceExtensions(const GFX::Context& graphics, RenderSurfacePass pass,
                                    const MeshPassResources& passResources, MeshDrawPassKind passKind, bool featureMask,
                                    const INTERNAL::SurfaceRecordCamera* viewCamera = nullptr);
} // namespace HIKARI::MESHRENDERER

namespace HIKARI::MESHRENDERER::INTERNAL {
namespace {
constexpr std::array kMaterialFeaturePasses{
    RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque,
    RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardDepthAware,
    RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardTransparent,
};

bool ExecuteMaterialScopedFeaturePasses(const GFX::Context& graphics, const MeshPassResources& passResources,
                                        MeshDrawPassKind drawPass,
                                        RENDER3D::MESHLET::MeshletPipelineKind meshletPipeline) {
    bool hasSource = false;
    bool allSourcesExecuted = true;
    SyncGpuDrivenBackendAvailability();
    for (const RENDER3D::GPUDRIVEN::GpuDrivenPassKind sourcePass : kMaterialFeaturePasses) {
        if (!HasGpuDrivenPassSource(sourcePass) ||
            !gMeshRendererState.gpuDrivenLayer.IsMeshShaderConsumable(sourcePass)) {
            continue;
        }
        hasSource = true;
        allSourcesExecuted &= ExecuteGeometryBackendPlan(graphics, sourcePass, passResources, drawPass, meshletPipeline)
                                  .gpuBackendExecuted;
    }
    return hasSource && allSourcesExecuted;
}
} // namespace

bool RenderGeometryAuxPassInternal(const GFX::Context& graphics, RENDER3D::SURFACE::SceneSurfaceBuffer& surfaceBuffer,
                                   D3D12_CPU_DESCRIPTOR_HANDLE sceneDsv, bool writeFeatureMask,
                                   const RENDER3D::DEPTH::DepthPyramidView* historyDepth) {
    const bool hasMeshes = HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque);
    auto& sprites = gMeshRendererState.worldSpritePass;
    if (!hasMeshes && !sprites.HasOpaqueWork() && !RENDER3D::SURFACE_EXTENSIONS::HasWork()) {
        return false;
    }

    const CameraCB* camera = GetCameraConstants();
    const uint32_t width = static_cast<uint32_t>((std::max)(1.0f, camera ? camera->screenParams.x : 1.0f));
    const uint32_t height = static_cast<uint32_t>((std::max)(1.0f, camera ? camera->screenParams.y : 1.0f));
    if (!surfaceBuffer.EnsureSize(graphics, width, height, writeFeatureMask)) {
        return false;
    }

    if (sceneDsv.ptr == 0) {
        return false;
    }

    GFX::PIX::ScopedGpuEvent pixGeometry(graphics.cmdList, GFX::PIX::kColorRender, "SceneSurface");
    surfaceBuffer.BeginWrite(graphics.cmdList, sceneDsv);
    MeshPassResources passResources{};
    if (historyDepth != nullptr)
        passResources.geometryAuxHistoryDepth = *historyDepth;
    // モジュールの面（地形）を先に描く。山の陰の物はこの深度で着色の前に落ちる。
    const bool extensionsWritten = RecordSurfaceExtensions(
        graphics, RenderSurfacePass::GeometrySurface, passResources,
        writeFeatureMask ? MeshDrawPassKind::GeometryAuxFeatureMask : MeshDrawPassKind::GeometryAux, writeFeatureMask);
    const bool meshesWritten =
        !hasMeshes || ExecuteGeometryBackendPlan(
                          graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::GeometryAux, passResources,
                          writeFeatureMask ? MeshDrawPassKind::GeometryAuxFeatureMask : MeshDrawPassKind::GeometryAux,
                          writeFeatureMask ? RENDER3D::MESHLET::MeshletPipelineKind::GeometryAuxFeatureMask
                                           : RENDER3D::MESHLET::MeshletPipelineKind::GeometryAux)
                          .gpuBackendExecuted;
    const bool spritesWritten =
        !sprites.HasOpaqueWork() ||
        sprites.ExecuteSurface(graphics, GetActiveMeshFrameResources().view.Bindings().camera, writeFeatureMask);
    surfaceBuffer.EndWrite(graphics.cmdList);
    return meshesWritten && spritesWritten && extensionsWritten;
}

bool RenderDepthPrepassInternal(const GFX::Context& graphics, D3D12_CPU_DESCRIPTOR_HANDLE sceneDsv,
                                bool useCullingCamera) {
    const bool hasMeshes = HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::DepthPrepass);
    auto& sprites = gMeshRendererState.worldSpritePass;
    if (!hasMeshes && !sprites.HasOpaqueWork() && !RENDER3D::SURFACE_EXTENSIONS::HasWork()) {
        return false;
    }

    ID3D12GraphicsCommandList* cmd = graphics.cmdList;
    if (cmd == nullptr || sceneDsv.ptr == 0) {
        return false;
    }

    const CameraCB* camera = useCullingCamera ? GetGpuDrivenCullingCameraConstants() : GetCameraConstants();
    const uint32_t width = static_cast<uint32_t>((std::max)(1.0f, camera ? camera->screenParams.x : 1.0f));
    const uint32_t height = static_cast<uint32_t>((std::max)(1.0f, camera ? camera->screenParams.y : 1.0f));
    D3D12_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(width);
    viewport.Height = static_cast<float>(height);
    viewport.MaxDepth = 1.0f;
    D3D12_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};

    GFX::PIX::ScopedGpuEvent pixDepth(cmd, GFX::PIX::kColorRender, "GpuDepthVisibility.DepthPrepass");
    cmd->OMSetRenderTargets(0, nullptr, FALSE, &sceneDsv);
    cmd->RSSetViewports(1, &viewport);
    cmd->RSSetScissorRects(1, &scissor);

    MeshFrameBindingOverrides overrides{};
    if (useCullingCamera) {
        overrides.cameraAddress = GetActiveMeshFrameResources().view.Bindings().cullingCamera;
        if (overrides.cameraAddress == 0u)
            return false;
    }
    const MeshPassResources passResources{};
    const bool meshesWritten =
        !hasMeshes || ExecuteDepthVisibilityBackendPlan(graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::DepthPrepass,
                                                        passResources, useCullingCamera ? &overrides : nullptr)
                          .gpuBackendExecuted;
    const auto cameraAddress =
        useCullingCamera ? overrides.cameraAddress : GetActiveMeshFrameResources().view.Bindings().camera;
    const bool spritesWritten = !sprites.HasOpaqueWork() || sprites.ExecuteDepth(graphics, cameraAddress);
    const bool extensionsWritten =
        useCullingCamera || RecordSurfaceExtensions(graphics, RenderSurfacePass::Depth, passResources,
                                                    MeshDrawPassKind::DepthPrepass, false);
    return meshesWritten && spritesWritten && extensionsWritten;
}

bool RenderWaterVisibilityDepthInternal(const GFX::Context& graphics, D3D12_CPU_DESCRIPTOR_HANDLE waterDsv,
                                        const MeshPassResources& passResources) {
    if (!HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardDepthAware) ||
        graphics.cmdList == nullptr || waterDsv.ptr == 0 || !passResources.sceneDepth.IsSampleable()) {
        return false;
    }

    const CameraCB* camera = GetCameraConstants();
    const uint32_t width = static_cast<uint32_t>(
        (std::max)(1.0f, camera ? camera->screenParams.x : static_cast<float>(passResources.sceneDepth.width)));
    const uint32_t height = static_cast<uint32_t>(
        (std::max)(1.0f, camera ? camera->screenParams.y : static_cast<float>(passResources.sceneDepth.height)));
    if (width != passResources.sceneDepth.width || height != passResources.sceneDepth.height) {
        return false;
    }

    D3D12_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(width);
    viewport.Height = static_cast<float>(height);
    viewport.MaxDepth = 1.0f;
    D3D12_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};

    GFX::PIX::ScopedGpuEvent pixWater(graphics.cmdList, GFX::PIX::kColorRender, "GpuDepthVisibility.Water");
    graphics.cmdList->OMSetRenderTargets(0, nullptr, FALSE, &waterDsv);
    graphics.cmdList->RSSetViewports(1, &viewport);
    graphics.cmdList->RSSetScissorRects(1, &scissor);

    const GeometryBackendExecutionResult backendResult = ExecuteGeometryBackendPlan(
        graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardDepthAware, passResources,
        MeshDrawPassKind::WaterVisibility, RENDER3D::MESHLET::MeshletPipelineKind::WaterVisibility);
    return backendResult.gpuBackendExecuted;
}

RENDER3D::SurfaceLightingBindings ResolveSurfaceLightingBindings() {
    const auto& frame = GetActiveMeshFrameResources();
    const auto& view = frame.view.Bindings();
    RENDER3D::SurfaceLightingBindings lighting{};
    lighting.light = view.light;
    lighting.shadow = view.shadow;
    lighting.skyEnvironment = view.skyEnvironment;
    lighting.localLights = view.localLights.lights.address;
    lighting.localLightHeaders = view.localLights.clusterHeaders.address;
    lighting.localLightIndices = view.localLights.clusterIndices.address;
    lighting.shadowMap = SHADOW::GetDirectionalShadowSrv();
    lighting.irradiance = ResolveIblIrradianceSrv(gMeshRendererState.fallbackTextureHandle);
    lighting.prefiltered = ResolveIblPrefilteredSrv(gMeshRendererState.fallbackTextureHandle);
    return lighting;
}

bool ExecuteParticleForwardTransparent(RENDER3D::PARTICLES::ParticleGpuDrivenPass& particlePass,
                                       const GFX::Context& graphics, D3D12_GPU_VIRTUAL_ADDRESS cameraAddress,
                                       const MATH::Vec3& cameraPosition, const MeshPassResources& passResources,
                                       const RENDER3D::FLUID::FluidCameraVolumeView& fluidVolume,
                                       const MATH::Mat4* collisionViewProj) {
    if (!particlePass.HasDrawWork(passResources.particlePostProcessMode, passResources.particleDistortionMask)) {
        return true;
    }
    const MeshFrameResources& frame = GetActiveMeshFrameResources();
    RENDER3D::PARTICLES::ParticleGpuDrivenDrawBindings bindings{};
    bindings.camera = cameraAddress;
    bindings.postProcessMode = passResources.particlePostProcessMode;
    bindings.distortionMask = passResources.particleDistortionMask;
    static_cast<RENDER3D::SurfaceLightingBindings&>(bindings) = ResolveSurfaceLightingBindings();
    bindings.materialData = frame.materialDataBuffer != nullptr ? frame.materialDataBuffer->GetGPUVirtualAddress() : 0u;
    bindings.materialParameters = frame.materialProgramParameterBuffer != nullptr
                                      ? frame.materialProgramParameterBuffer->GetGPUVirtualAddress()
                                      : 0u;
    bindings.materialResources = frame.materialProgramResourceBuffer != nullptr
                                     ? frame.materialProgramResourceBuffer->GetGPUVirtualAddress()
                                     : 0u;
    if (passResources.sceneDepth.IsSampleable()) {
        bindings.sceneDepth = passResources.sceneDepth.srv;
    }
    bindings.cameraPosition = cameraPosition;
    bindings.cameraPositionValid = true;
    bindings.compositionTarget = passResources.compositionTarget;
    bindings.compositionDepth = passResources.compositionDepth;
    bindings.width = passResources.sceneDepth.width;
    bindings.height = passResources.sceneDepth.height;
    bindings.fluidCameraVolume = fluidVolume.srv;
    bindings.fluidCameraVolumeParams = fluidVolume.params;
    if (collisionViewProj != nullptr) {
        bindings.captureCollisionDepth = true;
        bindings.collisionViewProj = *collisionViewProj;
    }
    return particlePass.ExecuteForwardTransparent(graphics, bindings);
}

bool ExecutePreparedParticleForwardTransparent(const GFX::Context& graphics, D3D12_GPU_VIRTUAL_ADDRESS cameraAddress,
                                               const MeshPassResources& passResources) {
    MATH::Vec3 cameraPosition{};
    const MeshFrameResources& frame = GetActiveMeshFrameResources();
    if (frame.view.IsInitialized()) {
        cameraPosition = {
            frame.view.camera.cameraPos.x,
            frame.view.camera.cameraPos.y,
            frame.view.camera.cameraPos.z,
        };
    }
    return ExecuteParticleForwardTransparent(gMeshRendererState.particlePass, graphics, cameraAddress, cameraPosition,
                                             passResources, gMeshRendererState.fluidPass.GetCameraVolume(),
                                             frame.view.IsInitialized() ? &frame.cameraRelativeViewProj : nullptr);
}

bool ExecutePreparedWorldSpriteForwardOpaque(const GFX::Context& graphics, D3D12_GPU_VIRTUAL_ADDRESS cameraAddress) {
    if (!gMeshRendererState.worldSpritePass.HasOpaqueWork()) {
        return true;
    }
    return gMeshRendererState.worldSpritePass.ExecuteForwardOpaque(graphics, cameraAddress,
                                                                   ResolveSurfaceLightingBindings());
}

bool ExecutePreparedWorldSpriteForwardTransparent(const GFX::Context& graphics, D3D12_GPU_VIRTUAL_ADDRESS cameraAddress,
                                                  const MeshPassResources& passResources) {
    if (!gMeshRendererState.worldSpritePass.HasTransparentWork()) {
        return true;
    }
    const auto* capture = passResources.worldSpriteDepthOfFieldCapture;
    if (capture != nullptr && gMeshRendererState.worldSpritePass.GetStats().depthOfFieldCaptureReady &&
        graphics.cmdList != nullptr && passResources.compositionDepth.ptr != 0u) {
        graphics.cmdList->OMSetRenderTargets(static_cast<UINT>(capture->renderTargets.size()),
                                             capture->renderTargets.data(), FALSE, &passResources.compositionDepth);
        const bool captured = gMeshRendererState.worldSpritePass.ExecuteForwardTransparentDepthOfField(
            graphics, cameraAddress, ResolveSurfaceLightingBindings(), *capture);
        if (captured) {
            RENDER3D::DOF::MarkWorldSpriteLayerCapture(capture->frameIndex);
        }
        const bool rebound = passResources.compositionTarget.Rebind();
        if (!rebound) {
            return false;
        }
        if (captured) {
            return true;
        }
    }
    return gMeshRendererState.worldSpritePass.ExecuteForwardTransparent(graphics, cameraAddress,
                                                                        ResolveSurfaceLightingBindings());
}

bool ExecutePreparedWorldTextForwardTransparent(const GFX::Context& graphics, D3D12_GPU_VIRTUAL_ADDRESS cameraAddress) {
    if (!gMeshRendererState.worldTextPass.HasTransparentWork()) {
        return true;
    }
    return gMeshRendererState.worldTextPass.ExecuteForwardTransparent(graphics, cameraAddress);
}

} // namespace HIKARI::MESHRENDERER::INTERNAL

namespace HIKARI::MESHRENDERER {

using namespace INTERNAL;
bool RenderGeometryAuxPass(const GFX::Context& graphics, RENDER3D::SURFACE::SceneSurfaceBuffer& surfaceBuffer,
                           D3D12_CPU_DESCRIPTOR_HANDLE sceneDsv, bool writeFeatureMask,
                           const RENDER3D::DEPTH::DepthPyramidView* historyDepth) {
    return RenderGeometryAuxPassInternal(graphics, surfaceBuffer, sceneDsv, writeFeatureMask, historyDepth);
}

bool RenderGeometryAuxSecondPhase(const GFX::Context& graphics, RENDER3D::SURFACE::SceneSurfaceBuffer& surfaceBuffer,
                                  D3D12_CPU_DESCRIPTOR_HANDLE sceneDsv, bool writeFeatureMask,
                                  const RENDER3D::DEPTH::DepthPyramidView& historyDepth,
                                  const RENDER3D::DEPTH::DepthPyramidView& currentDepth) {
    if (!HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque))
        return true;
    GFX::PIX::ScopedGpuEvent pixGeometry(graphics.cmdList, GFX::PIX::kColorRender, "SceneSurface.SecondPhase");
    surfaceBuffer.ResumeWrite(graphics.cmdList, sceneDsv);
    MeshPassResources passResources{};
    passResources.visibilityDepthPyramid = currentDepth;
    passResources.geometryAuxHistoryDepth = historyDepth;
    passResources.geometryAuxSecondPhase = true;
    const bool written =
        ExecuteGeometryBackendPlan(graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::GeometryAux, passResources,
                                   writeFeatureMask ? MeshDrawPassKind::GeometryAuxFeatureMask
                                                    : MeshDrawPassKind::GeometryAux,
                                   writeFeatureMask ? RENDER3D::MESHLET::MeshletPipelineKind::GeometryAuxFeatureMask
                                                    : RENDER3D::MESHLET::MeshletPipelineKind::GeometryAux)
            .gpuBackendExecuted;
    surfaceBuffer.EndWrite(graphics.cmdList);
    return written;
}

bool INTERNAL::HasLayerScreenLayerWork(const RENDER3D::GPUDRIVEN::GpuDrivenLayer& layer,
                                  const RENDER3D::GPUDRIVEN::GpuDrivenSceneSource& sceneSource) {
    constexpr auto forward = RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque;
    return gMeshRendererState.meshletRenderBackend.HasScreenLayerPipelines() &&
           sceneSource.moduleShadingLighting != 0u && layer.GetPassExecutionState(forward).hasSource &&
           layer.IsMeshShaderConsumable(forward);
}

bool HasScreenLayerWork() {
    return INTERNAL::HasLayerScreenLayerWork(gMeshRendererState.gpuDrivenLayer, gMeshRendererState.gpuDrivenSceneSource);
}

namespace {
// 層を 0 で消して描画先にし、層の大きさの視口で draw を記録する（draw は前向き不透明の可視範囲で類の面を描く）。
template <class Draw>
bool RecordScreenLayers(const GFX::Context& graphics, RENDER3D::SURFACE::SceneScreenLayerBuffer& layers, Draw&& draw) {
    if (graphics.cmdList == nullptr || !layers.BeginWrite(graphics.cmdList))
        return false;
    GFX::PIX::ScopedGpuEvent pix(graphics.cmdList, GFX::PIX::kColorRender, "ShadingClass.ScreenLayers");
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = layers.GetRtv();
    graphics.cmdList->OMSetRenderTargets(1u, &rtv, FALSE, nullptr);
    D3D12_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(layers.GetWidth());
    viewport.Height = static_cast<float>(layers.GetHeight());
    viewport.MaxDepth = 1.0f;
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(layers.GetWidth()), static_cast<LONG>(layers.GetHeight())};
    graphics.cmdList->RSSetViewports(1, &viewport);
    graphics.cmdList->RSSetScissorRects(1, &scissor);
    const bool written = draw();
    layers.EndWrite(graphics.cmdList, written);
    return written;
}
} // namespace

bool RenderScreenLayersPass(const GFX::Context& graphics, RENDER3D::SURFACE::SceneScreenLayerBuffer& layers) {
    // 前向き不透明の可視範囲を使う（類の AS が模块の類の面だけを残す）。
    return RecordScreenLayers(graphics, layers, [&] {
        return ExecuteGeometryBackendPlan(graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque,
                                          MeshPassResources{}, MeshDrawPassKind::ScreenLayers,
                                          RENDER3D::MESHLET::MeshletPipelineKind::ScreenLayers)
            .gpuBackendExecuted;
    });
}

#if defined(HIKARI_WITH_EDITOR)
bool INTERNAL::RenderEditorInteractiveScreenLayersPass(const GFX::Context& graphics,
                                                       RENDER3D::SURFACE::SceneScreenLayerBuffer& layers,
                                                       RENDER3D::GPUDRIVEN::GpuDrivenLayer& layer,
                                                       const MeshFrameBindingOverrides& bindingOverrides) {
    return RecordScreenLayers(graphics, layers, [&] {
        return ExecuteEditorInteractiveGeometryBackendPlan(
                   graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque, MeshPassResources{},
                   MeshDrawPassKind::ScreenLayers, RENDER3D::MESHLET::MeshletPipelineKind::ScreenLayers, layer,
                   bindingOverrides)
            .gpuBackendExecuted;
    });
}
#endif

bool HasShadingClassOverlayWork() {
    return gMeshRendererState.meshletRenderBackend.HasShadingClassOverlayPipelines() &&
           gMeshRendererState.gpuDrivenSceneSource.moduleShadingLighting != 0u &&
           HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque) &&
           gMeshRendererState.gpuDrivenLayer.IsMeshShaderConsumable(
               RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque);
}

bool RenderShadingClassOverlayPass(const GFX::Context& graphics, const MeshPassResources& passResources) {
    if (graphics.cmdList == nullptr)
        return false;
    GFX::PIX::ScopedGpuEvent pix(graphics.cmdList, GFX::PIX::kColorRender, "ShadingClass.Overlay");
    // 前向き不透明の可視範囲を使う（類の AS が模块の類の面だけを残す）。色と深度の目标は前向きのまま。
    return ExecuteGeometryBackendPlan(graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque, passResources,
                                      MeshDrawPassKind::ShadingClassOverlay,
                                      RENDER3D::MESHLET::MeshletPipelineKind::ShadingClassOverlay)
        .gpuBackendExecuted;
}

bool HasStylizedFeatureMaskBackend() {
    return gMeshRendererState.meshletRenderBackend.GetStats().geometryFeatureMaskPipelineReady;
}

bool HasGeometryOutlineFeatureBackend() {
    return gMeshRendererState.meshletRenderBackend.GetStats().geometryOutlinePipelineReady;
}

bool HasVisibilityOverlayFeatureBackend() {
    return gMeshRendererState.meshletRenderBackend.GetStats().visibilityOverlayPipelineReady;
}

bool RenderGeometryOutlineFeaturePass(const GFX::Context& graphics, const MeshPassResources& passResources) {
    GFX::PIX::ScopedGpuEvent event(graphics.cmdList, GFX::PIX::kColorRender, "RenderFeature.GeometryOutline");
    GFX::GPU_PROFILE::ScopedGpuTimer timer(graphics.cmdList, GFX::GPU_PROFILE::Pass::StylizedGeometryOutline);
    const bool drawn = ExecuteMaterialScopedFeaturePasses(graphics, passResources, MeshDrawPassKind::GeometryOutline,
                                                          RENDER3D::MESHLET::MeshletPipelineKind::GeometryOutline);
    // 着色の類が描線の色を決める時：類の面の同じ殻を類の色で塗り替える（類の面は前向き不透明だけ）。
    if (drawn && gMeshRendererState.meshletRenderBackend.HasShadingClassOutlinePipelines() &&
        gMeshRendererState.gpuDrivenSceneSource.moduleShadingLighting != 0u &&
        HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque) &&
        gMeshRendererState.gpuDrivenLayer.IsMeshShaderConsumable(
            RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque)) {
        GFX::PIX::ScopedGpuEvent classEvent(graphics.cmdList, GFX::PIX::kColorRender, "ShadingClass.Outline");
        (void)ExecuteGeometryBackendPlan(graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque, passResources,
                                         MeshDrawPassKind::ShadingClassOutline,
                                         RENDER3D::MESHLET::MeshletPipelineKind::ShadingClassOutline);
    }
    return drawn;
}

bool RenderVisibilityOverlayFeaturePass(const GFX::Context& graphics, const MeshPassResources& passResources) {
    GFX::PIX::ScopedGpuEvent event(graphics.cmdList, GFX::PIX::kColorRender, "RenderFeature.VisibilityOverlay");
    GFX::GPU_PROFILE::ScopedGpuTimer timer(graphics.cmdList, GFX::GPU_PROFILE::Pass::StylizedVisibilityOverlay);
    return ExecuteMaterialScopedFeaturePasses(graphics, passResources, MeshDrawPassKind::VisibilityOverlay,
                                              RENDER3D::MESHLET::MeshletPipelineKind::VisibilityOverlay);
}

// モジュールの面を今の描画先へ描く。場面の定数と光の束縛は通常の面と同じものを、モジュール用の root へ張る。
// viewCamera が無ければ主視点（主相机の定数と帧の相机位置）。
static bool RecordSurfaceExtensions(const GFX::Context& graphics, RenderSurfacePass pass,
                                    const MeshPassResources& passResources, MeshDrawPassKind passKind, bool featureMask,
                                    const SurfaceRecordCamera* viewCamera) {
    if (!RENDER3D::SURFACE_EXTENSIONS::HasWork()) {
        return true;
    }
    const CameraCB* camera = GetCameraConstants();
    ID3D12RootSignature* rootSignature = gMeshRendererState.pipelines.surfaceExtensionRootSig.Get();
    if ((viewCamera == nullptr && camera == nullptr) || rootSignature == nullptr) {
        return false;
    }
    MeshBindingStateCache bindingCache{};
    MeshDrawContext drawCtx = BuildDrawContext(graphics, false, passKind, passResources,
                                               viewCamera != nullptr ? viewCamera->bindings : nullptr);
    drawCtx.binding.cache = &bindingCache;
    drawCtx.staticRootSig = rootSignature;
    drawCtx.binding.surfaceExtensionRoot = true;
    BindSurfaceRecordFrameResources(drawCtx);
    if (!CommitMeshPassResources(drawCtx.binding)) {
        return false;
    }
    RENDER3D::SURFACE_EXTENSIONS::RecordInput input{};
    input.pass = pass;
    input.geometryFeatureMask = featureMask;
    input.viewProjection = viewCamera != nullptr ? viewCamera->viewProjection : camera->viewProj;
    input.cameraPosition =
        viewCamera != nullptr ? viewCamera->position : RENDER3D::SURFACE_EXTENSIONS::GetFrameCameraPosition();
    return RENDER3D::SURFACE_EXTENSIONS::Record(graphics, rootSignature, input);
}

bool INTERNAL::RecordViewSurfaceExtensions(const GFX::Context& graphics, RenderSurfacePass pass,
                                           const MeshPassResources& passResources, const SurfaceRecordCamera& camera) {
    return RecordSurfaceExtensions(graphics, pass, passResources, MeshDrawPassKind::Forward, false, &camera);
}

bool RenderSurfaceExtensionsForward(const GFX::Context& graphics, const MeshPassResources& passResources) {
    if (!RENDER3D::SURFACE_EXTENSIONS::HasWork()) {
        return true;
    }
    GFX::GPU_PROFILE::ScopedGpuTimer timer(graphics.cmdList, GFX::GPU_PROFILE::Pass::ModuleSurfaces);
    // 管線統計（gfxDebug.enableGpuPipelineStats）：モジュールの面の前向きの着色回数も通道ごとに見えるようにする。
    GFX::GPU_PIPELINE_STATS::ScopedPipelineStats pipelineStats(graphics.cmdList,
                                                               GFX::GPU_PROFILE::Pass::ModuleSurfaces);
    return RecordSurfaceExtensions(graphics, RenderSurfacePass::Forward, passResources, MeshDrawPassKind::Forward,
                                   false);
}

ID3D12RootSignature* GetSurfaceExtensionRootSignature() {
    return gMeshRendererState.pipelines.surfaceExtensionRootSig.Get();
}

bool HasDepthPrepassWork() {
    return HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::DepthPrepass) ||
           gMeshRendererState.worldSpritePass.HasOpaqueWork() || RENDER3D::SURFACE_EXTENSIONS::HasWork();
}

bool RenderDepthPrepass(const GFX::Context& graphics, D3D12_CPU_DESCRIPTOR_HANDLE sceneDsv, bool useCullingCamera) {
    return RenderDepthPrepassInternal(graphics, sceneDsv, useCullingCamera);
}

bool RenderWaterVisibilityDepth(const GFX::Context& graphics, D3D12_CPU_DESCRIPTOR_HANDLE waterDsv,
                                const MeshPassResources& passResources) {
    return RenderWaterVisibilityDepthInternal(graphics, waterDsv, passResources);
}

bool FinalizeGpuDrivenVisibilityWithoutDepth(const GFX::Context& graphics) {
    if (!HasGpuDrivenSceneSource()) {
        return false;
    }

    GFX::PIX::ScopedGpuEvent pixFinalize(graphics.cmdList, GFX::PIX::kColorUpload,
                                         "GpuDepthVisibility.FinalizeVisibility.NoHZB");
    BuildGpuDrivenWorkFrame(graphics, nullptr, MakeMainCameraGpuDrivenPassMask(), true);
    SyncGpuDrivenBackendAvailability();
    BuildStrictGpuDrivenCommandFrame();
    return true;
}

bool FinalizeGpuDrivenVisibilityFromDepth(const GFX::Context& graphics,
                                          const RENDER3D::GPUDRIVEN::GpuDepthVisibilityStats& depthVisibilityStats) {
    const HIKARI::RENDER3D::DEPTH::DepthPyramidView& depthPyramid = depthVisibilityStats.depthPyramid;
    if (!HasGpuDrivenSceneSource() || !depthPyramid.valid || depthPyramid.pyramidSrv.ptr == 0 ||
        depthPyramid.width == 0 || depthPyramid.height == 0 || !depthPyramid.viewProjValid) {
        return false;
    }

    GFX::PIX::ScopedGpuEvent pixFinalize(graphics.cmdList, GFX::PIX::kColorUpload,
                                         "GpuDepthVisibility.FinalizeVisibility");
    BuildGpuDrivenWorkFrame(graphics, &depthPyramid, MakeMainCameraGpuDrivenPassMask(), true);
    SyncGpuDrivenBackendAvailability();
    BuildStrictGpuDrivenCommandFrame();
    return true;
}

bool PrepareForwardReflectionCapture(const GFX::Context& graphics, bool captureSubsurface) {
    if (gMeshRendererState.worldSpritePass.HasOpaqueWork())
        return false;
    return !HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque) ||
           PrepareForwardReflectionCapturePipelines(graphics, captureSubsurface);
}

RENDER3D::WORLD_SPRITES::WorldSpritePass* PrepareWorldSpritesForView(const GFX::Context& graphics,
                                                                     const RENDER3D::RenderViewContext& view) {
    if (!view.cameraFrame || !view.cameraFrame->valid)
        return nullptr;
    auto& sprites = gMeshRendererState.worldSpritePass;
    return sprites.PrepareFrame(graphics, view.worldSpriteFrameSource, view.cameraFrame->camera) ? &sprites : nullptr;
}

bool RenderForwardOpaquePass(const GFX::Context& graphics, const MeshPassResources& passResources) {
    bool surfaceExecuted = true;
    if (HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque)) {
        const GeometryBackendExecutionResult backendResult = ExecuteGeometryBackendPlan(
            graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque, passResources, MeshDrawPassKind::Forward,
            RENDER3D::MESHLET::MeshletPipelineKind::ForwardOpaque);
        const bool massSubmissionResident =
            gMeshRendererState.gpuDrivenLayer.GetSceneUploadStats().massSceneResident &&
            gMeshRendererState.gpuDrivenLayer.GetFrameContext().scene.massInstanceCount != 0u;
        if (massSubmissionResident && backendResult.gpuBackendExecuted) {
            gMeshRendererState.massForwardOpaqueSubmissionCommitted = true;
        }
        surfaceExecuted = backendResult.gpuBackendExecuted;
    }
    const MeshFrameResources& frame = GetActiveMeshFrameResources();
    const bool spritesExecuted = ExecutePreparedWorldSpriteForwardOpaque(graphics, frame.view.Bindings().camera);
    return surfaceExecuted && spritesExecuted;
}

bool RenderForwardTransparentPass(const GFX::Context& graphics, const MeshPassResources& passResources) {
    bool surfaceExecuted = true;
    if (HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardTransparent)) {
        const GeometryBackendExecutionResult backendResult = ExecuteGeometryBackendPlan(
            graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardTransparent, passResources,
            MeshDrawPassKind::Forward, RENDER3D::MESHLET::MeshletPipelineKind::ForwardTransparent);
        surfaceExecuted = backendResult.gpuBackendExecuted;
    }
    const MeshFrameResources& frame = GetActiveMeshFrameResources();
    const bool spritesExecuted =
        ExecutePreparedWorldSpriteForwardTransparent(graphics, frame.view.Bindings().camera, passResources);
    const bool particlesExecuted =
        ExecutePreparedParticleForwardTransparent(graphics, frame.view.Bindings().camera, passResources);
    const bool textExecuted = ExecutePreparedWorldTextForwardTransparent(graphics, frame.view.Bindings().camera);
    return surfaceExecuted && spritesExecuted && particlesExecuted && textExecuted;
}

bool HasPreservedVfxWork() {
    return gMeshRendererState.particlePass.HasDrawWork(VFX::VfxPostProcessMode::PreserveColor);
}

bool RenderPreservedVfxPass(const GFX::Context& graphics, const MeshPassResources& passResources) {
    auto resources = passResources;
    resources.particlePostProcessMode = VFX::VfxPostProcessMode::PreserveColor;
    return ExecutePreparedParticleForwardTransparent(graphics, GetActiveMeshFrameResources().view.Bindings().camera,
                                                     resources);
}

bool HasVfxDistortionWork() { return gMeshRendererState.particlePass.HasDrawWork(std::nullopt, true); }

bool RenderVfxDistortionMaskPass(const GFX::Context& graphics, const MeshPassResources& passResources,
                                 RENDER3D::RenderTextureView& outMask, D3D12_CPU_DESCRIPTOR_HANDLE& outMaskSrvCpu) {
    auto resources = passResources;
    resources.particleDistortionMask = true;
    return ExecutePreparedParticleForwardTransparent(graphics, GetActiveMeshFrameResources().view.Bindings().camera,
                                                     resources) &&
           gMeshRendererState.particlePass.GetDistortionMask(outMask, outMaskSrvCpu);
}

bool HasDepthAwarePassWork() {
    return HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardDepthAware) ||
           RENDER3D::SURFACE_EXTENSIONS::HasDepthAwareWork();
}

bool HasForwardTransparentPassWork() {
    return HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardTransparent) ||
           gMeshRendererState.worldSpritePass.HasTransparentWork() ||
           gMeshRendererState.worldTextPass.HasTransparentWork() || gMeshRendererState.particlePass.HasDrawWork() ||
           gMeshRendererState.particlePass.HasDrawWork(std::nullopt, true);
}

bool RenderDepthAwarePass(const GFX::Context& graphics, const MeshPassResources& passResources) {
    bool executed = true;
    if (HasGpuDrivenPassSource(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardDepthAware)) {
        executed = ExecuteGeometryBackendPlan(graphics, RENDER3D::GPUDRIVEN::GpuDrivenPassKind::ForwardDepthAware,
                                              passResources, MeshDrawPassKind::Forward,
                                              RENDER3D::MESHLET::MeshletPipelineKind::ForwardDepthAware)
                       .gpuBackendExecuted;
    }
    return RecordSurfaceExtensions(graphics, RenderSurfacePass::DepthAware, passResources, MeshDrawPassKind::Forward,
                                   false) &&
           executed;
}

bool SetAmbientOcclusionRuntimeEnabled(bool enabled) {
    auto& view = GetActiveMeshFrameResources().view;
    if (!view.IsInitialized())
        return false;
    const float value = enabled ? 1.0f : 0.0f;
    if (view.skyEnvironment.ambientSamplingParams.x == value)
        return true;
    const float previous = view.skyEnvironment.ambientSamplingParams.x;
    view.skyEnvironment.ambientSamplingParams.x = value;
    if (view.PublishSkyEnvironment(GFX::GetCurrentContext()))
        return true;
    view.skyEnvironment.ambientSamplingParams.x = previous;
    return false;
}

} // namespace HIKARI::MESHRENDERER
