#include "Render3D/Vfx/Fluid/HIKARI_FluidRender.h"

#include <memory>
#include <string>
#include <utility>

#include <d3dx12.h>

#include "RenderContracts/Shader/HIKARI_FluidShaderContract.h"
#include "Core/HIKARI_Logger.h"
#include "Gfx/D3D12/HIKARI_D3D12RootSignature.h"
#include "Gfx/HIKARI_DXCheck.h"
#include "Gfx/HIKARI_GpuDeferredReleaseQueue.h"
#include "Gfx/HIKARI_ShaderDeviceCapabilities.h"
#include "Gfx/HIKARI_VideoMemory.h"
#include "RenderCore/Resources/Descriptors/HIKARI_FrameTransientDescriptors.h"

// 流体の描画の資源：根と PSO、視図ごとの半分辨率の描画先と履歴と相機体積、細部のノイズ、空の体積。
namespace HIKARI::RENDER3D::FLUID::INTERNAL {
using Microsoft::WRL::ComPtr;

bool FluidRenderer::EnsurePipelines(ID3D12Device* device, DXGI_FORMAT sceneColorFormat) {
    if (device_ != device) {
        root_.Reset();
        noise_.Reset();
        light_.Reset();
        cameraVolume_.Reset();
        solar_.Reset();
        march_.Reset();
        marchWide_.Reset();
        composite_.Reset();
        coverage_.Reset();
        compositeFormat_ = DXGI_FORMAT_UNKNOWN;
        failed_ = false;
        device_ = device;
    }
    if (failed_)
        return false;
    const GFX::ShaderDeviceCapabilities deviceCaps = GFX::QueryShaderDeviceCapabilities(device);
    const ASSETS::SHADER::ShaderRuntimeDeviceCapabilities caps{deviceCaps.shaderModel, deviceCaps.rootSignatureVersion,
                                                               deviceCaps.featureMask};
    using ASSETS::SHADER::ShaderStage;
    const auto resolve = [&](const char* entry, ShaderStage stage, ASSETS::SHADER::ShaderAssetResolveResult& out) {
        out = ASSETS::SHADER::ResolveFluidVolumeShaderEntry(entry, stage, caps);
        if (!out)
            HIKARI_LOG_WARN(std::string("[FluidSmoke] Volume shader unavailable: ") + entry + ": " + out.diagnostic);
        return static_cast<bool>(out);
    };
    if (!root_) {
        failed_ = true;
        std::array<CD3DX12_DESCRIPTOR_RANGE, kInputCount + 2u> ranges{};
        std::array<CD3DX12_ROOT_PARAMETER, kRootCount> parameters{};
        parameters[kConstants].InitAsConstantBufferView(0);
        parameters[kPassConstants].InitAsConstants(4, 1);
        for (UINT index = 0; index < kInputCount; ++index) {
            ranges[index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, index);
            parameters[kFirstInput + index].InitAsDescriptorTable(1, &ranges[index]);
        }
        ranges[kInputCount].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0);
        parameters[kOutput].InitAsDescriptorTable(1, &ranges[kInputCount]);
        ranges[kInputCount + 1u].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 1);
        parameters[kSolarOutput].InitAsDescriptorTable(1, &ranges[kInputCount + 1u]);
        for (UINT index = 0; index < kMaximumRenderedFluidDomains; ++index)
            parameters[kActivity + index].InitAsShaderResourceView(kInputCount + index);
        std::array<CD3DX12_STATIC_SAMPLER_DESC, 5> samplers{};
        samplers[0].Init(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
                         D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
        samplers[1].Init(1, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_BORDER,
                         D3D12_TEXTURE_ADDRESS_MODE_BORDER, D3D12_TEXTURE_ADDRESS_MODE_BORDER, 0.0f, 16,
                         D3D12_COMPARISON_FUNC_ALWAYS, D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK);
        samplers[2].Init(2, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP,
                         D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_TEXTURE_ADDRESS_MODE_WRAP);
        samplers[3].Init(3, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
                         D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
        samplers[4].Init(4, D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_BORDER,
                         D3D12_TEXTURE_ADDRESS_MODE_BORDER, D3D12_TEXTURE_ADDRESS_MODE_BORDER, 0.0f, 16,
                         D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE);
        const CD3DX12_ROOT_SIGNATURE_DESC description(kRootCount, parameters.data(), static_cast<UINT>(samplers.size()),
                                                      samplers.data());
        if (!HIKARI_DX_CHECK(GFX::CreateRootSignature(device, description, root_.ReleaseAndGetAddressOf()),
                             "FluidRenderer::CreateRoot"))
            return false;
        const std::array<std::pair<const char*, ComPtr<ID3D12PipelineState>*>, 4> computes{
            {{"NoiseCS", std::addressof(noise_)},
             {"LightCS", std::addressof(light_)},
             {"CameraVolumeCS", std::addressof(cameraVolume_)},
             {"SolarVisibilityCS", std::addressof(solar_)}}};
        for (const auto& [entry, pipeline] : computes) {
            ASSETS::SHADER::ShaderAssetResolveResult shader{};
            if (!resolve(entry, ShaderStage::Compute, shader))
                return false;
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root_.Get();
            desc.CS = {shader.lease.GetDxil().data(), shader.lease.GetDxil().size()};
            if (!HIKARI_DX_CHECK(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(pipeline->GetAddressOf())),
                                 "FluidRenderer::CreateComputePipeline"))
                return false;
        }
        failed_ = false;
    }
    if (sceneColorFormat == DXGI_FORMAT_UNKNOWN ||
        (march_ && marchWide_ && composite_ && coverage_ && compositeFormat_ == sceneColorFormat))
        return true;
    failed_ = true;
    ASSETS::SHADER::ShaderAssetResolveResult vertex{}, marchShader{}, marchWideShader{}, compositeShader{},
        coverageShader{};
    if (!resolve("FullscreenVS", ShaderStage::Vertex, vertex) || !resolve("MarchPS", ShaderStage::Pixel, marchShader) ||
        !resolve("MarchWidePS", ShaderStage::Pixel, marchWideShader) ||
        !resolve("CompositePS", ShaderStage::Pixel, compositeShader) ||
        !resolve("CoveragePS", ShaderStage::Pixel, coverageShader))
        return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = root_.Get();
    desc.VS = {vertex.lease.GetDxil().data(), vertex.lease.GetDxil().size()};
    desc.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
    desc.DepthStencilState.DepthEnable = FALSE;
    desc.DepthStencilState.StencilEnable = FALSE;
    desc.SampleMask = UINT_MAX;
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.SampleDesc.Count = 1u;
    desc.PS = {marchShader.lease.GetDxil().data(), marchShader.lease.GetDxil().size()};
    desc.NumRenderTargets = 2u;
    desc.RTVFormats[0] = kColorFormat;
    desc.RTVFormats[1] = kDepthFormat;
    if (!HIKARI_DX_CHECK(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(march_.ReleaseAndGetAddressOf())),
                         "FluidRenderer::CreateMarchPipeline"))
        return false;
    desc.PS = {marchWideShader.lease.GetDxil().data(), marchWideShader.lease.GetDxil().size()};
    if (!HIKARI_DX_CHECK(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(marchWide_.ReleaseAndGetAddressOf())),
                         "FluidRenderer::CreateMarchWidePipeline"))
        return false;
    // 合成は乗算済みの流体を場面の上へ重ねる（ONE / INV_SRC_ALPHA）。深度は読み取り専用で束ねたまま。
    desc.PS = {compositeShader.lease.GetDxil().data(), compositeShader.lease.GetDxil().size()};
    desc.NumRenderTargets = 1u;
    desc.RTVFormats[1] = DXGI_FORMAT_UNKNOWN;
    desc.RTVFormats[0] = sceneColorFormat;
    desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    D3D12_RENDER_TARGET_BLEND_DESC& blend = desc.BlendState.RenderTarget[0];
    blend.BlendEnable = TRUE;
    blend.SrcBlend = D3D12_BLEND_ONE;
    blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOp = D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    if (!HIKARI_DX_CHECK(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(composite_.ReleaseAndGetAddressOf())),
                         "FluidRenderer::CreateCompositePipeline"))
        return false;
    // 烟の覆い（体積霧の合成が読む）は混ぜずに書く。深度は束ねない。
    desc.PS = {coverageShader.lease.GetDxil().data(), coverageShader.lease.GetDxil().size()};
    desc.RTVFormats[0] = kCoverageFormat;
    desc.DSVFormat = DXGI_FORMAT_UNKNOWN;
    blend = CD3DX12_BLEND_DESC(D3D12_DEFAULT).RenderTarget[0];
    if (!HIKARI_DX_CHECK(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(coverage_.ReleaseAndGetAddressOf())),
                         "FluidRenderer::CreateCoveragePipeline"))
        return false;
    compositeFormat_ = sceneColorFormat;
    failed_ = false;
    return true;
}

bool FluidRenderer::EnsureView(const GFX::Context& context, ViewState& state, uint32_t width, uint32_t height) {
    const uint32_t halfWidth = (width + 1u) / 2u, halfHeight = (height + 1u) / 2u;
    if (state.width == width && state.height == height && state.marchColor.resource)
        return true;
    RetireView(context, state);
    ID3D12Device* device = context.device;
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heapDesc.NumDescriptors = 3u;
    if (!HIKARI_DX_CHECK(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(state.rtvHeap.GetAddressOf())),
                         "FluidRenderer::CreateRtvHeap"))
        return false;
    const UINT stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const auto create = [&](Target& target, DXGI_FORMAT format, uint32_t index, uint32_t targetWidth,
                            uint32_t targetHeight) {
        const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
        const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(format, targetWidth, targetHeight, 1u, 1u, 1u, 0u,
                                                       D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        if (!HIKARI_DX_CHECK(GFX::VIDEO_MEMORY::CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                                        kRead, nullptr, GFX::VIDEO_MEMORY::Owner::Vfx,
                                                                        IID_PPV_ARGS(target.resource.GetAddressOf())),
                             "FluidRenderer::CreateTarget"))
            return false;
        target.srv = AllocateTexture2DSrvDescriptor(target.resource.Get(), format, 0u, 1u);
        target.rtv = {state.rtvHeap->GetCPUDescriptorHandleForHeapStart().ptr + index * stride};
        device->CreateRenderTargetView(target.resource.Get(), nullptr, target.rtv);
        target.state = kRead;
        return target.srv.IsValid();
    };
    const bool created =
        create(state.marchColor, kColorFormat, 0u, halfWidth, halfHeight) &&
        create(state.marchDepth, kDepthFormat, 1u, halfWidth, halfHeight) &&
        create(state.coverage, kCoverageFormat, 2u, width, height) &&
        CreateFluidVolumeTexture(device, kColorFormat, (width + kCameraVolumeTile - 1u) / kCameraVolumeTile,
                                 (height + kCameraVolumeTile - 1u) / kCameraVolumeTile, kCameraVolumeSlices,
                                 state.cameraVolume);
    if (!created) {
        RetireView(context, state);
        return false;
    }
    state.width = width;
    state.height = height;
    return true;
}

void FluidRenderer::RetireView(const GFX::Context& context, ViewState& state) {
    for (Target* target : {&state.marchColor, &state.marchDepth, &state.coverage}) {
        RetireRenderResourceDescriptor(target->srv, context, "FluidRenderer.TargetSrv");
        if (target->resource)
            GFX::RetireD3D12ObjectForFrame(target->resource, context, "FluidRenderer.Target");
        *target = {};
    }
    if (state.rtvHeap)
        GFX::RetireD3D12ObjectForFrame(state.rtvHeap, context, "FluidRenderer.RtvHeap");
    RetireVolume(context, state.cameraVolume);
    state.width = state.height = 0u;
}

void FluidRenderer::TransitionTarget(ID3D12GraphicsCommandList* commands, Target& target, D3D12_RESOURCE_STATES state) {
    if (target.state == state)
        return;
    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(target.resource.Get(), target.state, state);
    commands->ResourceBarrier(1, &barrier);
    target.state = state;
}

void FluidRenderer::TransitionVolume(ID3D12GraphicsCommandList* commands, FluidVolume& volume,
                                     D3D12_RESOURCE_STATES state) {
    if (volume.state == state)
        return;
    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(volume.resource.Get(), volume.state, state);
    commands->ResourceBarrier(1, &barrier);
    volume.state = state;
}

bool FluidRenderer::EnsureNoise(const GFX::Context& context, D3D12_GPU_VIRTUAL_ADDRESS constants) {
    if (noiseReady_)
        return true;
    constexpr DXGI_FORMAT kNoiseFormat = DXGI_FORMAT_R8_UNORM;
    if (!noiseVolume_.resource && !CreateFluidVolumeTexture(context.device, kNoiseFormat, kNoiseSize, kNoiseSize,
                                                            kNoiseSize, noiseVolume_, kNoiseMips))
        return false;
    ID3D12Resource* noise = noiseVolume_.resource.Get();
    // 段 1 以降を作る間だけ使う記述子（一フレームだけの区画）：段 m - 1 だけを読む srv（偶数番）と、段 m へ書く
    // uav（奇数番）。
    const FrameTransientDescriptorSpan mipViews =
        AllocateFrameTransientDescriptors(context, 2u * (kNoiseMips - 1u), FrameTransientDescriptorUser::Fluid);
    if (!mipViews) {
        return false;
    }
    const auto sourceAt = [&](uint32_t mip) { return mipViews.Gpu(2u * (mip - 1u)); };
    const auto targetAt = [&](uint32_t mip) { return mipViews.Gpu(2u * (mip - 1u) + 1u); };
    for (uint32_t mip = 1u; mip < kNoiseMips; ++mip) {
        D3D12_SHADER_RESOURCE_VIEW_DESC source{};
        source.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        source.Format = kNoiseFormat;
        source.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        source.Texture3D.MostDetailedMip = mip - 1u;
        source.Texture3D.MipLevels = 1u;
        context.device->CreateShaderResourceView(noise, &source, mipViews.Cpu(2u * (mip - 1u)));
        D3D12_UNORDERED_ACCESS_VIEW_DESC target{};
        target.Format = kNoiseFormat;
        target.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        target.Texture3D.MipSlice = mip;
        target.Texture3D.FirstWSlice = 0u;
        target.Texture3D.WSize = kNoiseSize >> mip;
        context.device->CreateUnorderedAccessView(noise, nullptr, &target, mipViews.Cpu(2u * (mip - 1u) + 1u));
    }
    ID3D12GraphicsCommandList* commands = context.cmdList;
    TransitionVolume(commands, noiseVolume_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    commands->SetComputeRootSignature(root_.Get());
    commands->SetPipelineState(noise_.Get());
    commands->SetComputeRootConstantBufferView(kConstants, constants);
    // 段 0 は関数から作る（NoiseCS は t27 を読まないが、根の表は空の体積で埋める）。
    uint32_t pass[4] = {0u, 0u, 0u, 0u};
    commands->SetComputeRoot32BitConstants(kPassConstants, 4, pass, 0);
    commands->SetComputeRootDescriptorTable(kFirstInput + kNoise, fallbackVolume_.srv.gpu);
    commands->SetComputeRootDescriptorTable(kOutput, noiseVolume_.uav.gpu);
    commands->Dispatch(kNoiseSize / 4u, kNoiseSize / 4u, kNoiseSize / 4u);
    // 段 m は段 m - 1 の 2×2×2 の平均（平均の明るさが段で変わらない）：細かい段だけを読める状態にして t27 に束ね、次の段へ書く。
    for (uint32_t mip = 1u; mip < kNoiseMips; ++mip) {
        const auto toRead =
            CD3DX12_RESOURCE_BARRIER::Transition(noise, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kRead, mip - 1u);
        commands->ResourceBarrier(1, &toRead);
        pass[0] = mip;
        commands->SetComputeRoot32BitConstants(kPassConstants, 4, pass, 0);
        commands->SetComputeRootDescriptorTable(kFirstInput + kNoise, sourceAt(mip));
        commands->SetComputeRootDescriptorTable(kOutput, targetAt(mip));
        const uint32_t groups = ((kNoiseSize >> mip) + 3u) / 4u;
        commands->Dispatch(groups, groups, groups);
    }
    const auto lastToRead =
        CD3DX12_RESOURCE_BARRIER::Transition(noise, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kRead, kNoiseMips - 1u);
    commands->ResourceBarrier(1, &lastToRead);
    noiseVolume_.state = kRead;
    noiseReady_ = true;
    return true;
}

std::array<D3D12_GPU_VIRTUAL_ADDRESS, kMaximumRenderedFluidDomains> FluidRenderer::PrepareActivity(
    ID3D12GraphicsCommandList* commands, std::span<FluidRenderDomain> domains, size_t count) {
    std::array<D3D12_GPU_VIRTUAL_ADDRESS, kMaximumRenderedFluidDomains> activity{};
    for (size_t slot = 0u; slot < kMaximumRenderedFluidDomains; ++slot) {
        activity[slot] = fallbackBuffer_->GetGPUVirtualAddress();
        if (slot >= count || domains[slot].stats == nullptr || domains[slot].statsState == nullptr)
            continue;
        if (*domains[slot].statsState != kRead) {
            const auto barrier =
                CD3DX12_RESOURCE_BARRIER::Transition(domains[slot].stats, *domains[slot].statsState, kRead);
            commands->ResourceBarrier(1, &barrier);
            *domains[slot].statsState = kRead;
        }
        activity[slot] = domains[slot].stats->GetGPUVirtualAddress();
    }
    return activity;
}

bool FluidRenderer::BeginFrame(const GFX::Context& context) {
    // 透明物体は流体の無いフレームでも相機体積を束ねるので、1 texel の空の体積を常に用意する。
    if (!fallbackVolume_.resource) {
        if (!CreateFluidVolumeTexture(context.device, kColorFormat, 1u, 1u, 1u, fallbackVolume_))
            return false;
        TransitionVolume(context.cmdList, fallbackVolume_, kRead);
    }
    if (!fallbackBuffer_ && !CreateFluidBuffer(context.device, D3D12_HEAP_TYPE_DEFAULT, 256u, kRead, fallbackBuffer_))
        return false;
    // 空の体積を束ね、params.w = 0（読まない）。MATH::Vec4{} は w = 1 なので 0 を明示する（w = 1 だと空の体積の透過率 0 を
    // 読んで、流体の無い場面の粒子が全部消えていた）。
    cameraVolumeView_ = {fallbackVolume_.srv.gpu, {0.0f, 0.0f, 0.0f, 0.0f}};
    // 長く描かれていない視図（閉じた編集器の視口など）の目標と相機体積は捨てる（描かれれば作り直す）。
    constexpr uint64_t kStaleViewFrames = 120u;
    for (auto it = views_.begin(); it != views_.end();) {
        const uint64_t last = it->second.lastFrame;
        if (last != UINT64_MAX && last + kStaleViewFrames >= context.currentFrameRetireFenceValue) {
            ++it;
            continue;
        }
        RetireView(context, it->second);
        it = views_.erase(it);
    }
    return true;
}

FluidCameraVolumeView FluidRenderer::GetCameraVolume() const noexcept { return cameraVolumeView_; }

void FluidRenderer::Shutdown(const GFX::Context& context) {
    for (auto& [key, state] : views_)
        RetireView(context, state);
    views_.clear();
    RetireVolume(context, noiseVolume_);
    RetireVolume(context, fallbackVolume_);
    if (fallbackBuffer_)
        GFX::RetireD3D12ObjectForFrame(fallbackBuffer_, context, "FluidRenderer.FallbackBuffer");
    if (solarTexture_)
        ReleaseTextureResource(solarTexture_);
    solarTexture_ = {};
    RetireVolume(context, solarAtlas_);
    noiseReady_ = false;
    for (ComPtr<ID3D12PipelineState>* pipeline :
         {std::addressof(noise_), std::addressof(light_), std::addressof(cameraVolume_), std::addressof(solar_),
          std::addressof(march_), std::addressof(marchWide_), std::addressof(composite_), std::addressof(coverage_)})
        if (*pipeline)
            GFX::RetireD3D12ObjectForFrame(*pipeline, context, "FluidRenderer.Pipeline");
    if (root_)
        GFX::RetireD3D12ObjectForFrame(root_, context, "FluidRenderer.Root");
    for (auto& upload : uploads_)
        upload.Finalize(&context);
    device_ = nullptr;
    compositeFormat_ = DXGI_FORMAT_UNKNOWN;
    cameraVolumeView_ = {};
}

} // namespace HIKARI::RENDER3D::FLUID::INTERNAL
