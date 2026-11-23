#include "Gfx/D3D12/HIKARI_D3D12RootSignature.h"
#include "Render3D/Core/MeshRenderer/Pipeline/HIKARI_MeshPipelineStore.h"

#include <algorithm>
#include <iterator>

#include <d3dx12.h>

#include "Gfx/HIKARI_DescriptorHeapLayout.h"
#include "HIKARI/Project/RenderSurface.h"
#include "Render3D/Core/MeshRenderer/Pipeline/HIKARI_MeshRootParameters.h"

namespace HIKARI::MESHRENDERER {

using Microsoft::WRL::ComPtr;

bool InitializeMeshRootSignatures(ID3D12Device* device, MeshPipelineStore& store) {
    constexpr D3D12_SHADER_VISIBILITY kAll = D3D12_SHADER_VISIBILITY_ALL;
    constexpr D3D12_SHADER_VISIBILITY kPixel = D3D12_SHADER_VISIBILITY_PIXEL;
    // 場面・通路の資源は通路の索引表（PassResources）が堆の番号で持つ（HIKARI_MeshRootParameters.h）。
    CD3DX12_ROOT_PARAMETER params[ROOT_PARAM::Count]{};
    params[ROOT_PARAM::Camera].InitAsConstantBufferView(0, 0, kAll);
    params[ROOT_PARAM::Light].InitAsConstantBufferView(2, 0, kAll);
    params[ROOT_PARAM::ShadowCB].InitAsConstantBufferView(4, 0, kPixel);
    // 環境と探針は大量配置と草の mesh shader も読む（光は頂点か meshlet ごとに決める）。
    params[ROOT_PARAM::SkyEnvironment].InitAsConstantBufferView(5, 0, kAll);
    params[ROOT_PARAM::PassResources].InitAsConstantBufferView(13, 0, kAll);
    params[ROOT_PARAM::ObjectIndex].InitAsConstants(1, 6, 0, kAll);
    params[ROOT_PARAM::MaterialIndex].InitAsConstants(1, 7, 0, kAll);
    params[ROOT_PARAM::SurfaceGpuSceneControl].InitAsConstants(4, 8, 0, kAll);
    params[ROOT_PARAM::CullingCamera].InitAsConstantBufferView(9, 0, kAll);
    params[ROOT_PARAM::MeshletVisibleRanges].InitAsShaderResourceView(18, 0, kAll);
    CD3DX12_DESCRIPTOR_RANGE surfaceGpuSceneRanges[2]{};
    surfaceGpuSceneRanges[0].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 17u, 0u, 0u);
    surfaceGpuSceneRanges[1].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 0u, 8u, 1u);
    params[ROOT_PARAM::SurfaceGpuScene].InitAsDescriptorTable(2u, surfaceGpuSceneRanges, kAll);
    CD3DX12_DESCRIPTOR_RANGE meshletVisibilityRanges[4]{};
    meshletVisibilityRanges[0].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 19u, 0u, 0u);
    meshletVisibilityRanges[1].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1u, 0u, 8u, 1u);
    meshletVisibilityRanges[2].Init(D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 1u, 12u, 0u, 2u);
    meshletVisibilityRanges[3].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 3u, 8u, 3u);
    params[ROOT_PARAM::MeshletVisibility].InitAsDescriptorTable(4u, meshletVisibilityRanges, kAll);
    CD3DX12_DESCRIPTOR_RANGE materialTexturePoolRange{};
    materialTexturePoolRange.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, GFX::DESCRIPTOR::kUserSrvCount, 20u, 0u);
    params[ROOT_PARAM::TexturePool].InitAsDescriptorTable(1, &materialTexturePoolRange, kAll);

    // 零初期化した上で必要な欄だけを設定する（比較関数・境界色の既定値を持ち込まない）。
    const auto sampler = [](UINT shaderRegister, D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE addressU,
                            D3D12_TEXTURE_ADDRESS_MODE addressVW) {
        D3D12_STATIC_SAMPLER_DESC desc{};
        desc.Filter = filter;
        desc.AddressU = addressU;
        desc.AddressV = addressVW;
        desc.AddressW = addressVW;
        desc.ShaderRegister = shaderRegister;
        desc.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        desc.MaxLOD = D3D12_FLOAT32_MAX;
        return desc;
    };
    D3D12_STATIC_SAMPLER_DESC linearWrapSampler =
        sampler(0, D3D12_FILTER_ANISOTROPIC, D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_TEXTURE_ADDRESS_MODE_WRAP);
    linearWrapSampler.MaxAnisotropy = 8;
    D3D12_STATIC_SAMPLER_DESC shadowSampler =
        sampler(1, D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_BORDER,
                D3D12_TEXTURE_ADDRESS_MODE_BORDER);
    shadowSampler.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    shadowSampler.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
    const D3D12_STATIC_SAMPLER_DESC staticSamplers[] = {
        linearWrapSampler,
        shadowSampler,
        sampler(2, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP),
        sampler(3, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP),
        sampler(4, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP),
    };

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = static_cast<UINT>(std::size(params));
    rsDesc.pParameters = params;
    rsDesc.NumStaticSamplers = static_cast<UINT>(std::size(staticSamplers));
    rsDesc.pStaticSamplers = staticSamplers;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    if (FAILED(GFX::CreateRootSignature(device, rsDesc, store.rootSig.GetAddressOf()))) {
        return false;
    }

    CD3DX12_ROOT_PARAMETER surfaceExtensionParams[ROOT_PARAM::SurfaceExtensionCount]{};
    std::copy(std::begin(params), std::end(params), surfaceExtensionParams);
    const CD3DX12_DESCRIPTOR_RANGE surfaceExtensionTextures(D3D12_DESCRIPTOR_RANGE_TYPE_SRV,
                                                            kRenderSurfaceTextureSlotCount, 1, 10);
    surfaceExtensionParams[ROOT_PARAM::SurfaceModuleResources].InitAsShaderResourceView(0, 10, kAll);
    surfaceExtensionParams[ROOT_PARAM::SurfaceModuleConstants].InitAsConstantBufferView(3, 0, kAll);
    surfaceExtensionParams[ROOT_PARAM::SurfaceModuleTextures].InitAsDescriptorTable(1, &surfaceExtensionTextures, kAll);
    // 場面の加速構造（t0, space11）。影の光線は mesh 段からも飛ばすので、影の設定（ShadowCB）も全段から読める
    // ようにする（有効かどうかの旗は通路の索引表にある）。
    const CD3DX12_DESCRIPTOR_RANGE surfaceExtensionRayScene(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 11);
    surfaceExtensionParams[ROOT_PARAM::SurfaceRayScene].InitAsDescriptorTable(1, &surfaceExtensionRayScene, kAll);
    surfaceExtensionParams[ROOT_PARAM::ShadowCB].InitAsConstantBufferView(4, 0, kAll);
    D3D12_ROOT_SIGNATURE_DESC surfaceExtensionRsDesc = rsDesc;
    surfaceExtensionRsDesc.NumParameters = static_cast<UINT>(std::size(surfaceExtensionParams));
    surfaceExtensionRsDesc.pParameters = surfaceExtensionParams;
    // 頂点着色器が高さ図を標本化する。通常の面の標本器は画素着色器だけに見せている。
    D3D12_STATIC_SAMPLER_DESC surfaceExtensionSamplers[std::size(staticSamplers)]{};
    std::copy(std::begin(staticSamplers), std::end(staticSamplers), surfaceExtensionSamplers);
    for (D3D12_STATIC_SAMPLER_DESC& surfaceSampler : surfaceExtensionSamplers) {
        surfaceSampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    surfaceExtensionRsDesc.pStaticSamplers = surfaceExtensionSamplers;
    if (FAILED(
            GFX::CreateRootSignature(device, surfaceExtensionRsDesc, store.surfaceExtensionRootSig.GetAddressOf()))) {
        return false;
    }
    return true;
}

} // namespace HIKARI::MESHRENDERER
