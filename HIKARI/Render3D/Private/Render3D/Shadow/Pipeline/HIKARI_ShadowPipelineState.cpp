#include "Gfx/D3D12/HIKARI_D3D12RootSignature.h"
#include "Render3D/Shadow/Internal/HIKARI_ShadowRendererInternal.h"
#include "Gfx/HIKARI_GfxContext.h"

#include <iterator>

#include <d3dx12.h>

#include "Diagnostics/HIKARI_DebugLogBuffer.h"
#include "Gfx/HIKARI_DescriptorHeapLayout.h"
#include "Gfx/HIKARI_DXCheck.h"
#include "Render3D/Shadow/Pipeline/HIKARI_ShadowRootParameters.h"

namespace HIKARI::SHADOW::INTERNAL {

namespace {

D3D12_DESCRIPTOR_RANGE MakeSrvRange(UINT descriptorCount, UINT shaderRegister, UINT registerSpace = 0) {
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = descriptorCount;
    range.BaseShaderRegister = shaderRegister;
    range.RegisterSpace = registerSpace;
    range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
    return range;
}

D3D12_ROOT_PARAMETER MakeRootDescriptor(D3D12_ROOT_PARAMETER_TYPE type, UINT shaderRegister, UINT registerSpace = 0,
                                        D3D12_SHADER_VISIBILITY visibility = D3D12_SHADER_VISIBILITY_ALL) {
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = type;
    parameter.ShaderVisibility = visibility;
    parameter.Descriptor.ShaderRegister = shaderRegister;
    parameter.Descriptor.RegisterSpace = registerSpace;
    return parameter;
}

D3D12_ROOT_PARAMETER MakeRootDescriptorTable(const D3D12_DESCRIPTOR_RANGE& range,
                                             D3D12_SHADER_VISIBILITY visibility = D3D12_SHADER_VISIBILITY_ALL) {
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.ShaderVisibility = visibility;
    parameter.DescriptorTable.NumDescriptorRanges = 1;
    parameter.DescriptorTable.pDescriptorRanges = &range;
    return parameter;
}

D3D12_ROOT_PARAMETER MakeRootConstants(UINT shaderRegister, UINT valueCount, UINT registerSpace = 0) {
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    parameter.Constants.ShaderRegister = shaderRegister;
    parameter.Constants.RegisterSpace = registerSpace;
    parameter.Constants.Num32BitValues = valueCount;
    return parameter;
}

bool CreateNamedRootSignature(ID3D12Device* device, const D3D12_ROOT_SIGNATURE_DESC& description,
                              ComPtr<ID3D12RootSignature>& rootSignature, const char* operation,
                              const wchar_t* debugName) {
    HRESULT createResult = GFX::CreateRootSignature(device, description, rootSignature.ReleaseAndGetAddressOf());
    if (!HIKARI_DX_CHECK(createResult, operation)) {
        return false;
    }
    GFX::SetD3D12Name(rootSignature.Get(), debugName);
    return true;
}

} // namespace

bool CreateShadowRootSignature(ShadowRendererState& state, const GFX::Context& graphics) {
    ID3D12Device* device = graphics.device;
    const D3D12_DESCRIPTOR_RANGE textureRange = MakeSrvRange(1, 0);
    const D3D12_DESCRIPTOR_RANGE materialDataRange = MakeSrvRange(1, 16);
    const D3D12_DESCRIPTOR_RANGE surfaceGpuSceneRange = MakeSrvRange(1, 17);
    const D3D12_DESCRIPTOR_RANGE objectDataRange = MakeSrvRange(1, 15);
    const D3D12_DESCRIPTOR_RANGE texturePoolRange = MakeSrvRange(GFX::DESCRIPTOR::kUserSrvCount, 20);

    D3D12_ROOT_PARAMETER params[PIPELINE::kShadowStaticRootParamTexturePool + 1]{};
    params[PIPELINE::kShadowStaticRootParamCamera] = MakeRootDescriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0);
    params[PIPELINE::kShadowStaticRootParamObject] = MakeRootDescriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 1);
    params[PIPELINE::kShadowStaticRootParamBaseColorTexture] =
        MakeRootDescriptorTable(textureRange, D3D12_SHADER_VISIBILITY_PIXEL);
    params[PIPELINE::kShadowStaticRootParamMaterialData] = MakeRootDescriptorTable(materialDataRange);
    params[PIPELINE::kShadowStaticRootParamSurfaceGpuScene] = MakeRootDescriptorTable(surfaceGpuSceneRange);
    params[PIPELINE::kShadowStaticRootParamSurfaceGpuSceneControl] =
        MakeRootConstants(8, PIPELINE::kShadowSurfaceGpuSceneControlConstantCount);
    params[PIPELINE::kShadowStaticRootParamMaterialIndex] = MakeRootConstants(7, 1);
    params[PIPELINE::kShadowStaticRootParamObjectData] = MakeRootDescriptorTable(objectDataRange);
    params[PIPELINE::kShadowStaticRootParamMeshletVisibleRanges] =
        MakeRootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 18);
    params[PIPELINE::kShadowStaticRootParamCullingCamera] = MakeRootDescriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 9);
    params[PIPELINE::kShadowStaticRootParamDeformationPalettes] =
        MakeRootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0, 3);
    params[PIPELINE::kShadowStaticRootParamMaterialProgramParameters] =
        MakeRootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0, 6);
    params[PIPELINE::kShadowStaticRootParamMaterialProgramResources] =
        MakeRootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1, 6);
    params[PIPELINE::kShadowStaticRootParamMaterialCamera] = MakeRootDescriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 10);
    params[PIPELINE::kShadowStaticRootParamTexturePool] =
        MakeRootDescriptorTable(texturePoolRange, D3D12_SHADER_VISIBILITY_PIXEL);
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.ShaderRegister = 0;
    sampler.RegisterSpace = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = static_cast<UINT>(std::size(params));
    rsDesc.pParameters = params;
    rsDesc.NumStaticSamplers = 1;
    rsDesc.pStaticSamplers = &sampler;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    if (!CreateNamedRootSignature(device, rsDesc, state.rootSig, "CreateRootSignature: Shadow static",
                                  L"Shadow Static RootSignature")) {
        return false;
    }

    return true;
}

bool CreateShadowPipelineState(ShadowRendererState& state, const GFX::Context& graphics) {
    if (!CreateShadowRootSignature(state, graphics))
        return false;
    ID3D12Device* device = graphics.device;
    if (!state.clusterGpuCullingPass.Initialize(graphics, state.rootSig.Get(),
                                                PIPELINE::kShadowStaticRootParamSurfaceGpuSceneControl,
                                                PIPELINE::kShadowSurfaceGpuSceneControlConstantCount)) {
        DEBUGLOG::PushRenderError(
            "[ShadowMapRenderer][WARN] Shadow cluster GPU culling initialization failed. GPU-driven shadow pass will be unavailable.");
    }
    if (!state.meshletRenderBackend.Initialize(device, state.rootSig.Get(),
                                               RENDER3D::MESHLET::MeshletPipelineMask::ShadowRenderer)) {
        DEBUGLOG::PushRenderError(
            "[ShadowMapRenderer][WARN] Shadow meshlet backend initialization failed. GPU-driven shadow mesh shader route will be unavailable.");
    }
    state.clusterGpuDrivenProducer.Attach(&state.clusterGpuCullingPass);
    state.gpuDrivenLayer.Attach(&state.surfaceGpuSceneBuffer, nullptr, &state.clusterGpuDrivenProducer);
    if (!state.gpuDrivenLayer.Initialize(device, state.rootSig.Get(),
                                         PIPELINE::kShadowStaticRootParamSurfaceGpuSceneControl,
                                         PIPELINE::kShadowSurfaceGpuSceneControlConstantCount)) {
        DEBUGLOG::PushRenderError(
            "[ShadowMapRenderer][WARN] Shadow GPU-driven layer initialization failed. Shadow draw backend will be unavailable.");
    }
    return true;
}

bool EnsureShadowRendererInitialized(ShadowRendererState& state, const GFX::Context& graphics) {
    if (state.initialized) {
        return true;
    }
    auto* device = graphics.device;
    if (device == nullptr) {
        return false;
    }
    state.fallbackTextureResource = RENDER3D::CreateSolidColorTextureResource(
        "shadow/fallback_white", 0xffffffffu, RENDER3D::TextureResourceColorSpace::Linear);
    state.fallbackTextureHandle = RENDER3D::GetTextureResourceBackendHandle(state.fallbackTextureResource);
    if (!RENDER3D::IsTextureResourceValid(state.fallbackTextureResource)) {
        DEBUGLOG::PushRenderError("[Shadow][ERROR] Failed to create generated fallback white texture.");
        return false;
    }
    state.initialized = CreateShadowFrameResources(state, graphics) && CreateShadowPipelineState(state, graphics);
    return state.initialized;
}

} // namespace HIKARI::SHADOW::INTERNAL
