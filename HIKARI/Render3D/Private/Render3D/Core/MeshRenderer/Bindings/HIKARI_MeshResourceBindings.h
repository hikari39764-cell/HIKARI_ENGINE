#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <d3d12.h>

#include "Gfx/HIKARI_DynamicUploadBuffer.h"
#include "Gfx/HIKARI_GfxContext.h"
#include "Render3D/Core/HIKARI_MeshPassResources.h"
#include "Gfx/HIKARI_GpuBufferRange.h"
#include "Render3D/Core/MeshRenderer/Bindings/HIKARI_MeshFrameDescriptorRing.h"
#include "Render3D/Core/MeshRenderer/Bindings/HIKARI_MeshPassResourceTable.h"
#include "Render3D/Lighting/HIKARI_LocalLightList.h"
#include "Render3D/Core/MeshRenderer/Pipeline/HIKARI_MeshRootParameters.h"

namespace HIKARI::MESHRENDERER {

constexpr UINT kTrackedRootParamCount = ROOT_PARAM::SurfaceExtensionCount;

// 一つの通路の束縛の状態。資源の索引表は根に依らないので、根を替えても中身を保ち、張り直すだけにする。
struct MeshBindingStateCache {
    ID3D12RootSignature* rootSignature = nullptr;
    ID3D12PipelineState* pipelineState = nullptr;
    // 根の CBV・SRV に張ったアドレス。
    std::array<D3D12_GPU_VIRTUAL_ADDRESS, kTrackedRootParamCount> rootViewAddresses{};
    std::array<D3D12_GPU_DESCRIPTOR_HANDLE, kTrackedRootParamCount> descriptorTables{};
    std::array<uint32_t, kTrackedRootParamCount> rootConstants{};
    std::array<bool, kTrackedRootParamCount> rootConstantValid{};
    MeshPassResourceTable passResourceTable{};
    // 最後に上げた表の位置。表を書き換えたら上げ直し、根を替えたら張り直す。
    D3D12_GPU_VIRTUAL_ADDRESS committedPassResourceTable = 0u;
    bool passResourceTableDirty = true;
    bool passResourceTableBound = false;
};

struct MaterialTextureHandles {
    int baseColor = -1;
    int normal = -1;
    int emissive = -1;
    int metallicRoughness = -1;
    int occlusion = -1;
    int specular = -1;
    int specularColor = -1;
};

struct MeshBindingContext {
    const GFX::Context* graphics = nullptr;
    ID3D12GraphicsCommandList* cmd = nullptr;
    bool depthAwarePhase = false;
    int fallbackTextureHandle = -1;
    int fallbackNormalTextureHandle = -1;
    int fallbackBlackTextureHandle = -1;
    int fallbackCubeTextureHandle = -1;
    MeshPassResources passResources{};
    MeshBindingStateCache* cache = nullptr;
    // 資源の索引表を上げる先と、根から外した buffer の記述子を作る環（今のフレームの枠の分）。
    DX::DynamicUploadBuffer* passResourceTableUploads = nullptr;
    MeshFrameDescriptorRing* descriptorRing = nullptr;
    // モジュールの面の root（surfaceExtensionRootSig）へ張っている。場面の加速構造の枠があるのはこの root だけ。
    bool surfaceExtensionRoot = false;
};

void BindFrameCommonResources(const MeshBindingContext& ctx, ID3D12RootSignature* rootSig,
                              D3D12_GPU_VIRTUAL_ADDRESS cameraAddress, D3D12_GPU_VIRTUAL_ADDRESS cullingCameraAddress,
                              D3D12_GPU_VIRTUAL_ADDRESS lightAddress,
                              const RENDER3D::LIGHTING::LocalLightListGpuBindings& localLights,
                              const GFX::GpuBufferRange& materialProgramParameters,
                              const GFX::GpuBufferRange& materialProgramResources,
                              D3D12_GPU_VIRTUAL_ADDRESS shadowAddress, D3D12_GPU_VIRTUAL_ADDRESS skyEnvironmentAddress);

void BindObjectDataBuffer(const MeshBindingContext& ctx, D3D12_GPU_DESCRIPTOR_HANDLE objectDataSrv);

void BindObjectDataIndex(const MeshBindingContext& ctx, uint32_t objectIndex);

void BindMaterialDataBuffer(const MeshBindingContext& ctx, D3D12_GPU_DESCRIPTOR_HANDLE materialDataSrv);

void BindMaterialDataIndex(const MeshBindingContext& ctx, uint32_t materialIndex);

void BindSurfaceGpuSceneBuffer(const MeshBindingContext& ctx, D3D12_GPU_DESCRIPTOR_HANDLE surfaceGpuSceneSrv);

void BindSurfaceGpuSceneControl(const MeshBindingContext& ctx, uint32_t baseInstanceIndex, bool enabled);

void BindSurfaceFeatureData(const MeshBindingContext& ctx, const GFX::GpuBufferRange& featureData);

void BindOceanSpectrumData(const MeshBindingContext& ctx, D3D12_GPU_DESCRIPTOR_HANDLE spectrumTable, bool valid,
                           uint32_t resolution);

void BindScreenSpaceTraceResources(const MeshBindingContext& ctx);

void BindSurfaceFeatureFloats(const MeshBindingContext& ctx, const GFX::GpuBufferRange& featureFloats);

void BindMaterialTexturePool(const MeshBindingContext& ctx);

void BindClusterGeometryPool(const MeshBindingContext& ctx);

void BindMeshletVisibleRanges(const MeshBindingContext& ctx, const GFX::GpuBufferRange& visibleRanges);

void BindMeshletDeformationPalettes(const MeshBindingContext& ctx, const GFX::GpuBufferRange& palettes);

// 網格の可視性の 4 連続の記述子（MeshletRenderBackend::BeginVisibility）の先頭。
void BindMeshletVisibility(const MeshBindingContext& ctx, D3D12_GPU_DESCRIPTOR_HANDLE visibilityTable);

// 資源の索引表を上げて PassResources（b13）へ張る。描画・ExecuteIndirect の前に、その通路の束縛を
// 済ませてから呼ぶ。上げられなければ false（描かない）。
bool CommitMeshPassResources(const MeshBindingContext& ctx);

void BindPipelineState(const MeshBindingContext& ctx, ID3D12PipelineState* pso);

void BindShadowMap(const MeshBindingContext& ctx);
void BindSkyCube(const MeshBindingContext& ctx);
void BindSceneDepth(const MeshBindingContext& ctx);
void BindSceneColor(const MeshBindingContext& ctx);
void BindIblResources(const MeshBindingContext& ctx);
void BindReflectionProbeResources(const MeshBindingContext& ctx);
void BindSsao(const MeshBindingContext& ctx);
void BindLightProbeResources(const MeshBindingContext& ctx);

D3D12_GPU_DESCRIPTOR_HANDLE ResolveSkyCubeSrv(int fallbackTextureHandle);
D3D12_GPU_DESCRIPTOR_HANDLE ResolveSceneDepthSrv(bool depthAwarePhase, const RENDER3D::RenderTextureView& sceneDepth,
                                                 int fallbackTextureHandle);
D3D12_GPU_DESCRIPTOR_HANDLE ResolveSceneColorSrv(const RENDER3D::RenderTextureView& sceneColor,
                                                 int fallbackTextureHandle);
D3D12_GPU_DESCRIPTOR_HANDLE ResolveIblIrradianceSrv(int fallbackTextureHandle);
D3D12_GPU_DESCRIPTOR_HANDLE ResolveIblPrefilteredSrv(int fallbackTextureHandle);
D3D12_GPU_DESCRIPTOR_HANDLE ResolveIblBrdfLutSrv(int fallbackTextureHandle);
D3D12_GPU_DESCRIPTOR_HANDLE ResolveReflectionProbePrefilteredSrv(size_t slot, int fallbackCubeTextureHandle);
D3D12_GPU_DESCRIPTOR_HANDLE ResolveSsaoSrv(const RENDER3D::RenderTextureView& ambientOcclusion,
                                           int fallbackAoTextureHandle);
D3D12_GPU_DESCRIPTOR_HANDLE ResolveLightProbeShSrv(size_t slot);

} // namespace HIKARI::MESHRENDERER
