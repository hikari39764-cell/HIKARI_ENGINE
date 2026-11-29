#include <algorithm>
#include <cstdio>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <cstring>
#include <d3dx12.h>
#include <limits>
#include <thread>
#include <DirectXPackedVector.h>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/HIKARI_AssetImportInputs.h"
#include "Assets/HIKARI_AssetRegistryBuilder.h"
#include "Scene/Assets/HIKARI_AssetUsageAnalyzer.h"
#include "Editor/Export/Cooking/HIKARI_AssetCooker.h"
#include "Assets/Post/HIKARI_PostAssetStore.h"
#include "Assets/RenderStyle/HIKARI_RenderStyleAsset.h"
#include "RenderContracts/Shader/HIKARI_PostEffectShaderContract.h"
#include "Core/Content/HIKARI_EngineContentContext.h"
#include "Core/Serialization/Json/HIKARI_JsonFile.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Core/HIKARI_TimeService.h"
#include "HIKARI/Project/ActionViews.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectAuthoringInternal.h"
#include "Scene/HIKARI_World.h"
#include "Scene/HIKARI_RuntimeWorldServices.h"
#include "Scene/HIKARI_RuntimeSceneContext.h"
#include "Scene/Vfx/HIKARI_ActionPostReactionService.h"
#include "Gfx/HIKARI_DescriptorHeapLayout.h"
#include "Gfx/HIKARI_GpuDeferredReleaseQueue.h"
#include "RenderCore/Resources/Descriptors/HIKARI_FrameTransientDescriptors.h"
#include "RenderCore/Resources/Descriptors/HIKARI_RenderResourceDescriptorPool.h"
#include "Scene/HIKARI_SceneDocument.h"
#include "Scene/Serialization/HIKARI_SceneSerializer.h"
#include "Vfx/Post/HIKARI_PostEffect.h"
#include "Vfx/Post/HIKARI_PostProcessingStage.h"
#include "Vfx/Post/HIKARI_ActionPostProfile.h"
#include "Vfx/Post/HIKARI_PostQuadDrawer.h"
#include "Internal/HIKARI_GpuContractDevice.h"

namespace {
void CheckActionPostSubmission() {
    using namespace HIKARI;
    VFX::ActionPostReactionService service;
    GameProjectActionPostFrameRequest low;
    low.sourceId = 9;
    low.priority = 1;
    low.values[0].x = 99;
    low.channelMasks[0] = 1;
    auto high = low;
    high.sourceId = 3;
    high.priority = 2;
    high.channelMasks[0] = 2;
    high.values[0].y = 7;
    assert(service.SubmitPostProfile("low", low, 10));
    assert(service.SubmitPostProfile("high", high, 10));
    auto loser = high;
    loser.sourceId = 8;
    loser.channelMasks[0] = 15;
    assert(service.SubmitPostProfile("loser", loser, 10));
    for (int fault = 0; fault < 6; ++fault) {
        auto bad = high;
        bad.priority = 100;
        if (fault == 0)
            bad.structSize = 8;
        if (fault == 1)
            bad.version = 2;
        if (fault == 2)
            bad.sourceId = 0;
        if (fault == 3)
            bad.reserved = 1;
        if (fault == 4)
            bad.channelMasks[15] = 16;
        if (fault == 5)
            bad.values[0].y = std::numeric_limits<float>::quiet_NaN();
        assert(!service.SubmitPostProfile("invalid", bad, 10));
    }
    assert(service.ClearPostProfile(low.sourceId, 10));
    std::optional<VFX::ActionPostReactionService::PostProfileFrame> winner;
    assert(service.FreezePostProfile(10, winner));
    assert(winner && winner->profileId == "high" && winner->request.channelMasks[0] == 2);
    assert(!service.SubmitPostProfile("late", low, 10));
    assert(!service.ClearPostProfile(high.sourceId, 10));
    assert(!service.FreezePostProfile(10, winner));
    assert(service.FreezePostProfile(11, winner) && !winner);
    assert(service.SubmitPostProfile("low", low, 12));
    assert(service.SubmitPostProfile("high", high, 12));
    assert(service.ClearPostProfile(high.sourceId, 12));
    assert(service.FreezePostProfile(12, winner) && !winner); // no loser replay
    assert(service.SubmitPostProfile("reset", high, 13));
    service.Reset();
    assert(service.FreezePostProfile(13, winner) && !winner);
    assert(service.SubmitPostProfile("first", low, 14));
    auto replacement = low;
    replacement.channelMasks[0] = 2;
    assert(service.SubmitPostProfile("replacement", replacement, 14));
    assert(service.FreezePostProfile(14, winner) && winner && winner->profileId == "replacement" &&
           winner->request.channelMasks[0] == 2);
    assert(service.SubmitPostProfile("expired", low, 15));
    service.Tick(0.016f, 16);
    assert(service.FreezePostProfile(16, winner) && !winner);

    World world, other;
    bool playing = true, runtimeCamera = true;
    RuntimePlayStateService play{&playing};
    GameplayCameraService camera{nullptr, &runtimeCamera};
    assert(world.Services().Register(service));
    assert(world.Services().Register(play));
    assert(world.Services().Register(camera));
    RuntimeSceneContext::SetCurrentWorld(&world);
    TIME::Reset();
    TIME::BeginFrame();
    const auto view = GameProjectSdkAccess::MakePresentationVfxView(world);
    assert(view.SubmitActionPostProfile("profile", high));
    bool wrongThread = true;
    std::thread thread([&] { wrongThread = view.SubmitActionPostProfile("profile", high); });
    thread.join();
    assert(!wrongThread);
    RuntimeSceneContext::SetCurrentWorld(&other);
    assert(!view.SubmitActionPostProfile("profile", high));
    RuntimeSceneContext::SetCurrentWorld(&world);
    TIME::SetPaused(true);
    assert(!view.SubmitActionPostProfile("profile", high));
    assert(view.ClearActionPost(high.sourceId));
    TIME::SetPaused(false);
    playing = false;
    assert(!view.SubmitActionPostProfile("profile", high));
    playing = true;
    runtimeCamera = false;
    assert(!view.SubmitActionPostProfile("profile", high));
    RuntimeSceneContext::SetCurrentWorld(nullptr);
    std::puts(
        "Action Post CPU: atomic arbitration, validation, freeze/late rejection, expiry, clear/reset, World/thread/pause passed.");
}

// 長期領域を埋めて細切れにしても、トーンマッピングは一フレームだけの区画から入力を取り、色調整の LUT を必ず掛ける。
// 区画が埋まった時は色調整と後処理の連鎖のための末尾だけが残り、それも尽きると調整なしで描く。枠を使い直す時は前に
// その枠を使ったフレームの fence を確かめ、終わっていなければ渡さない。
void CheckToneMappingUnderDescriptorPressure(HIKARI::TESTS::INTERNAL::GpuContractDevice& gpu,
                                             HIKARI::GFX::Context& context, HIKARI::POST::QuadDrawer& quad,
                                             ID3D12Resource* readback, const HIKARI::BloomSettings& bloom) {
    using namespace HIKARI;
    using RENDER3D::FrameTransientDescriptorUser;
    const auto advance = [&](uint64_t serial, uint32_t frameIndex) {
        context.currentFrameRetireFenceValue = serial;
        context.frameIndex = frameIndex;
        GFX::PublishCurrentContext(context);
        RENDER3D::UpdateRenderResourceDescriptorPoolContext(context);
        POST::PostEffect::UpdateContext(context);
    };
    gpu.ResetCommands();
    advance(5u, 1u);

    RenderTarget2D gray;
    gray.UpdateContext(context);
    assert(gray.Init(GFX::VIDEO_MEMORY::Owner::Post, 4, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, false,
                     {.5f, .5f, .5f, 1.f}));
    POST::PostProcessingStage stage;
    stage.UpdateContext(context);
    stage.SetBloomSettings(bloom);
    auto exposure = stage.GetExposureState();
    exposure.exposure = 1;
    exposure.preExposure = 1;
    stage.SetExposureFrame(exposure);
    ColorGradingSettings grading{};
    grading.shadowsTint = grading.midtonesTint = grading.highlightsTint = {1.f, 0.f, 0.f};
    uint8_t rgb[3]{};
    const auto resolve = [&](uint64_t submitFence) {
        gray.BeginCapture(.5f, .5f, .5f, 1.f);
        gray.EndCapture();
        RenderTarget2D* output = stage.ResolveLdr(gray, DXGI_FORMAT_R8G8B8A8_UNORM, quad, nullptr, nullptr);
        assert(output && output->GetWidth() == 4);
        // 表示の解決の後に FXAA の連鎖が入ると出力は RGBA16F になる。描画先の状態は RenderTarget2D が持つものに従う。
        const DXGI_FORMAT format = output->GetFormat();
        const bool half = format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        assert(half || format == DXGI_FORMAT_R8G8B8A8_UNORM);
        output->TransitionColor(D3D12_RESOURCE_STATE_COPY_SOURCE);
        const D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{0u, {format, 4u, 1u, 1u, 256u}};
        const CD3DX12_TEXTURE_COPY_LOCATION from(output->GetResource(), 0u), to(readback, footprint);
        gpu.commands->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
        output->TransitionColor(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        gpu.SubmitAndWait(submitFence);
        void* mapped = nullptr;
        const HRESULT mappedResult = readback->Map(0u, nullptr, &mapped);
        if (FAILED(mappedResult))
            std::fprintf(stderr, "tone mapping readback (fence %llu) map 0x%08lx removed 0x%08lx\n",
                         static_cast<unsigned long long>(submitFence), static_cast<unsigned long>(mappedResult),
                         static_cast<unsigned long>(gpu.device->GetDeviceRemovedReason()));
        assert(SUCCEEDED(mappedResult));
        for (uint32_t index = 0u; index < 3u; ++index) {
            const float value = half ? DirectX::PackedVector::XMConvertHalfToFloat(
                                           static_cast<const uint16_t*>(mapped)[index])
                                     : static_cast<float>(static_cast<const uint8_t*>(mapped)[index]) / 255.f;
            rgb[index] = static_cast<uint8_t>(std::clamp(value, 0.f, 1.f) * 255.f + .5f);
        }
        readback->Unmap(0u, nullptr);
        gpu.ResetCommands();
    };
    const auto channel = [&](size_t index) { return static_cast<uint32_t>(rgb[index]); };
    const auto graded = [&]() {
        return channel(0u) > 32u && channel(1u) * 4u < channel(0u) && channel(2u) * 4u < channel(0u);
    };
    const auto neutral = [&]() { return channel(0u) > 32u && channel(1u) * 4u >= channel(0u) * 3u; };

    // 細切れにする前：色調整なしは灰色のまま、赤だけを残す色調整は緑と青を消す。
    resolve(5u);
    std::fprintf(stderr, "tone mapping neutral rgb %u %u %u\n", channel(0u), channel(1u), channel(2u));
    assert(neutral());
    stage.SetColorGrading(grading, nullptr);
    resolve(6u);
    std::fprintf(stderr, "tone mapping graded rgb %u %u %u\n", channel(0u), channel(1u), channel(2u));
    assert(graded());

    // 長期領域を全部取り、一つおきに返して、連続 3 個が取れない細切れにする。それでも色調整は掛かる。
    std::vector<RENDER3D::RenderResourceView> filler;
    for (;;) {
        const RENDER3D::RenderResourceView view = RENDER3D::AllocateRenderResourceDescriptor();
        if (!view.IsValid())
            break;
        filler.push_back(view);
    }
    assert(filler.size() > 2u);
    for (size_t index = 0u; index < filler.size(); index += 2u) {
        assert(RENDER3D::ReleaseRenderResourceDescriptor(filler[index]));
        filler[index] = {};
    }
    assert(RENDER3D::AllocateRenderResourceDescriptorRange(3u).empty());
    assert(RENDER3D::GetRenderResourceDescriptorPoolStats().largestFreeRange == 1u);
    const uint32_t failedBefore = RENDER3D::GetFrameTransientDescriptorStats().failedTotal;
    resolve(7u);
    assert(graded());
    assert(RENDER3D::GetFrameTransientDescriptorStats().failedTotal == failedBefore);

    // 区画を普通の用途で埋めると、末尾の予約だけが残り、色調整はそこから取れる。
    advance(8u, 2u);
    uint32_t normal = 0u;
    while (RENDER3D::AllocateFrameTransientDescriptors(context, 1u, FrameTransientDescriptorUser::Other))
        ++normal;
    assert(normal ==
           GFX::DESCRIPTOR::kFrameTransientDescriptorCountPerFrame - RENDER3D::kFrameTransientCriticalReserve);
    resolve(8u);
    assert(graded());
    // 予約も尽きると色調整の入力も取れず、失敗を数える（その時の描画の代わりの束縛は ResolveLdr の側の問題で、
    // 根の表 3 を張らないまま描くので WARP では device が外れる。ここでは描かずに数えるところまで確かめる）。
    while (RENDER3D::AllocateFrameTransientDescriptors(context, 1u, FrameTransientDescriptorUser::ToneMapping)) {
    }
    const uint32_t failedFull = RENDER3D::GetFrameTransientDescriptorStats().failedTotal;
    assert(!RENDER3D::AllocateFrameTransientDescriptors(context, 3u, FrameTransientDescriptorUser::ToneMapping));
    assert(RENDER3D::GetFrameTransientDescriptorStats().failedTotal == failedFull + 1u);
    assert(RENDER3D::GetFrameTransientDescriptorStats().used ==
           GFX::DESCRIPTOR::kFrameTransientDescriptorCountPerFrame);

    // 枠 1 を使い直す：前に使った序号 5 は終わっているので先頭から渡す。同じ buffer の範囲は一つの SRV にまとめる。
    advance(10u, 1u);
    const RENDER3D::FrameTransientDescriptorSpan first =
        RENDER3D::AllocateFrameTransientDescriptors(context, 1u, FrameTransientDescriptorUser::Other);
    assert(first && first.first == GFX::DESCRIPTOR::kFrameTransientDescriptorBegin +
                                       GFX::DESCRIPTOR::kFrameTransientDescriptorCountPerFrame);
    {
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
        const auto desc = CD3DX12_RESOURCE_DESC::Buffer(256u);
        assert(SUCCEEDED(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                             D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                             IID_PPV_ARGS(&buffer))));
        const GFX::GpuBufferRange range = GFX::WholeBufferRange(buffer.Get(), 16u);
        const uint32_t a = RENDER3D::AcquireFrameTransientBufferSrv(context, range, FrameTransientDescriptorUser::Mesh);
        const uint32_t b = RENDER3D::AcquireFrameTransientBufferSrv(context, range, FrameTransientDescriptorUser::Mesh);
        assert(a != UINT32_MAX && a == b);
    }
    gpu.SubmitAndWait(10u);

    // 枠 2 を序号 11 で使い（GPU へはまだ出さない）、序号 12 でもう一度枠 2 を使おうとすると、11 が終わっていないので
    // 渡さない。12 まで終わった後の序号 13 では使い直せる。
    gpu.ResetCommands();
    advance(11u, 2u);
    assert(RENDER3D::AllocateFrameTransientDescriptors(context, 1u, FrameTransientDescriptorUser::Other));
    const uint32_t blockedBefore = RENDER3D::GetFrameTransientDescriptorStats().blockedResets;
    advance(12u, 2u);
    assert(RENDER3D::GetFrameTransientDescriptorStats().blockedResets == blockedBefore + 1u);
    assert(!RENDER3D::AllocateFrameTransientDescriptors(context, 1u, FrameTransientDescriptorUser::ToneMapping));
    gpu.SubmitAndWait(12u);
    gpu.ResetCommands();
    advance(13u, 2u);
    assert(RENDER3D::AllocateFrameTransientDescriptors(context, 1u, FrameTransientDescriptorUser::Other));
    gpu.SubmitAndWait(13u);

    stage.Shutdown();
    gray.Finalize();
    for (const RENDER3D::RenderResourceView& view : filler)
        if (view.IsValid())
            (void)RENDER3D::ReleaseRenderResourceDescriptor(view);
    std::puts("Frame transient descriptors GPU: color grading under persistent-pool pressure, critical reserve, "
              "full region fallback, slot reuse fence check and buffer SRV dedup passed.");
}

// 屏幕深度层（t3）：層の無いビューは空の記述子で 0 を読み、あれば層 0 の視深度（1/値）を読む。
// 二回の描画を一つの提出にまとめ、まだ使っていない fence で待つ（使い終えた値で待つと GPU を待たずに返る）。
void CheckPostScreenLayerDraw(HIKARI::TESTS::INTERNAL::GpuContractDevice& gpu, HIKARI::GFX::Context& context,
                              HIKARI::GFX::GpuDeferredReleaseQueue& retirement, HIKARI::POST::QuadDrawer& quad,
                              const HIKARI::POST::PostEffectDefinition& definition,
                              const HIKARI::AssetRegistry& registry, uint64_t fence) {
    using namespace HIKARI;
    using Microsoft::WRL::ComPtr;
    context.currentFrameRetireFenceValue = fence;
    GFX::PublishCurrentContext(context);
    RENDER3D::UpdateRenderResourceDescriptorPoolContext(context);
    POST::PostEffect::UpdateContext(context);
    const auto buffer = [&](D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, UINT64 size) {
        ComPtr<ID3D12Resource> result;
        const CD3DX12_HEAP_PROPERTIES properties(type);
        const auto desc = CD3DX12_RESOURCE_DESC::Buffer(size);
        assert(SUCCEEDED(gpu.device->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                                             IID_PPV_ARGS(&result))));
        return result;
    };
    constexpr UINT64 kReadbackStride = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
    auto upload = buffer(D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, 256u);
    auto readback = buffer(D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, 2u * kReadbackStride);
    ComPtr<ID3D12Resource> layers;
    const CD3DX12_HEAP_PROPERTIES gpuHeap(D3D12_HEAP_TYPE_DEFAULT);
    const auto layerDesc = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R16G16B16A16_FLOAT, 4u, 1u, 1u, 1u);
    assert(SUCCEEDED(gpu.device->CreateCommittedResource(&gpuHeap, D3D12_HEAP_FLAG_NONE, &layerDesc,
                                                         D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&layers))));
    void* mapped = nullptr;
    assert(SUCCEEDED(upload->Map(0u, nullptr, &mapped)));
    const uint16_t texels[16]{0x3800u}; // 画素 0 の層 0 = 1/視深度 0.5（視深度 2）、他は面が無い。
    std::memcpy(mapped, texels, sizeof(texels));
    upload->Unmap(0u, nullptr);
    gpu.ResetCommands();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{0u, {DXGI_FORMAT_R16G16B16A16_FLOAT, 4u, 1u, 1u, 256u}};
    CD3DX12_TEXTURE_COPY_LOCATION from(upload.Get(), footprint), to(layers.Get(), 0u);
    gpu.commands->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
    auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(layers.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                                                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    gpu.commands->ResourceBarrier(1u, &barrier);
    auto descriptor = RENDER3D::AllocateTexture2DSrvDescriptor(layers.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    assert(descriptor.IsValid());
    const RENDER3D::RenderTextureView layerView{layers.Get(), descriptor.gpu, DXGI_FORMAT_R16G16B16A16_FLOAT, 4u, 1u, 1u,
                                                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, true};
    RenderTarget2D source;
    source.UpdateContext(context);
    assert(source.Init(GFX::VIDEO_MEMORY::Owner::Post, 4, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, false));
    source.BeginCapture(0, 0, 0, 0);
    source.EndCapture();
    POST::PostEffect effect;
    assert(effect.LoadPixelShader(definition.passes[0], &registry, &definition));
    POST::PostChain chain;
    chain.UpdateContext(context);
    chain.Add(&effect);
    POST::CommonParams params{};
    params.intensity = 1.f;
    params.resolutionX = 4.f;
    params.resolutionY = 1.f;
    for (const bool present : {false, true}) {
        auto* output = chain.Execute(source, quad, params, 0, 0, nullptr, nullptr, present ? &layerView : nullptr, true);
        assert(output != &source);
        barrier = CD3DX12_RESOURCE_BARRIER::Transition(output->GetResource(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                       D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu.commands->ResourceBarrier(1u, &barrier);
        footprint.Offset = present ? kReadbackStride : 0u;
        from = CD3DX12_TEXTURE_COPY_LOCATION(output->GetResource(), 0u);
        to = CD3DX12_TEXTURE_COPY_LOCATION(readback.Get(), footprint);
        gpu.commands->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
        barrier = CD3DX12_RESOURCE_BARRIER::Transition(output->GetResource(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        gpu.commands->ResourceBarrier(1u, &barrier);
    }
    gpu.SubmitAndWait(fence);
    assert(SUCCEEDED(readback->Map(0u, nullptr, &mapped)));
    for (const bool present : {false, true}) {
        const auto* pixels =
            reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped) + (present ? kReadbackStride : 0u));
        for (uint32_t pixel = 0u; pixel < 4u; ++pixel) {
            const uint16_t expected = present && pixel == 0u ? 0x4000u : 0u; // 視深度 2 × 強さ 1
            if (pixels[pixel * 4u] != expected || pixels[pixel * 4u + 2u] != expected)
                std::fprintf(stderr, "screen layer draw present=%d pixel=%u rgba=%04x %04x %04x %04x\n", present ? 1 : 0,
                             pixel, pixels[pixel * 4u], pixels[pixel * 4u + 1u], pixels[pixel * 4u + 2u],
                             pixels[pixel * 4u + 3u]);
            assert(pixels[pixel * 4u] == expected && pixels[pixel * 4u + 2u] == expected);
        }
    }
    readback->Unmap(0u, nullptr);
    std::puts("Post screen layers GPU: empty view reads 0, layer 0 view depth reaches the project shader.");

    // 同じ効果を一フレームに 300 回描いても飛ばさない（定数は描くたびに共有の upload から 512 byte ずつ割り当て、64 KiB の
    // 頁を足していく。300 回で頁が 3 枚になる。以前は効果ごと一フレーム 32 回で打ち切っていた）。描くたびに強さを変え、
    // 結果を一つずつ写して、どの描画も自分の定数を読んだか見る。
    constexpr uint32_t kDraws = 300u;
    const uint64_t manyFence = fence + 1u;
    context.currentFrameRetireFenceValue = manyFence;
    GFX::PublishCurrentContext(context);
    POST::PostEffect::UpdateContext(context);
    chain.UpdateContext(context);
    auto manyReadback = buffer(D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, kDraws * kReadbackStride);
    gpu.ResetCommands();
    for (uint32_t draw = 0u; draw < kDraws; ++draw) {
        params.intensity = static_cast<float>(draw + 1u) / 128.0f; // 画素 0 = 視深度 2 × 強さ = (draw + 1) / 64
        auto* output = chain.Execute(source, quad, params, 0, 0, nullptr, nullptr, &layerView, true);
        assert(output != nullptr && output != &source);
        barrier = CD3DX12_RESOURCE_BARRIER::Transition(output->GetResource(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                       D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu.commands->ResourceBarrier(1u, &barrier);
        footprint.Offset = draw * kReadbackStride;
        from = CD3DX12_TEXTURE_COPY_LOCATION(output->GetResource(), 0u);
        to = CD3DX12_TEXTURE_COPY_LOCATION(manyReadback.Get(), footprint);
        gpu.commands->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
        barrier = CD3DX12_RESOURCE_BARRIER::Transition(output->GetResource(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        gpu.commands->ResourceBarrier(1u, &barrier);
    }
    gpu.SubmitAndWait(manyFence);
    assert(SUCCEEDED(manyReadback->Map(0u, nullptr, &mapped)));
    for (uint32_t draw = 0u; draw < kDraws; ++draw) {
        const auto* pixels =
            reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped) + draw * kReadbackStride);
        const float value = DirectX::PackedVector::XMConvertHalfToFloat(pixels[0]);
        const float expected = static_cast<float>(draw + 1u) / 64.0f;
        if (value != expected)
            std::fprintf(stderr, "post draw %u of one frame read %f, expected %f\n", draw, value, expected);
        assert(value == expected);
    }
    manyReadback->Unmap(0u, nullptr);
    chain.Finalize();
    source.Finalize();
    RENDER3D::RetireRenderResourceDescriptor(descriptor, context, "PostLayerContract");
    retirement.Collect(manyFence);
    std::printf("Post constants: %u draws of one effect in one frame, each read its own constants.\n", kDraws);
}

void CheckPostSurfaceDraw(HIKARI::TESTS::INTERNAL::GpuContractDevice& gpu,
                          std::shared_ptr<const HIKARI::POST::PostEffectDefinition> definition,
                          std::shared_ptr<const HIKARI::POST::PostEffectDefinition> layerDefinition,
                          const HIKARI::AssetRegistry& registry) {
    using namespace HIKARI;
    using Microsoft::WRL::ComPtr;
    GFX::GpuDeferredReleaseQueue retirement;
    ComPtr<ID3D12DescriptorHeap> heap;
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, GFX::DESCRIPTOR::kSrvHeapCapacity,
                                        D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    assert(SUCCEEDED(gpu.device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap))));
    GFX::Context context{};
    context.device = gpu.device.Get();
    context.deviceGeneration = 1u;
    context.cmdList = gpu.commands.Get();
    context.queue = gpu.queue.Get();
    context.srvHeap = heap.Get();
    context.deferredReleaseQueue = &retirement;
    context.frameFence = gpu.fence.Get();
    context.currentFrameRetireFenceValue = 1u;
    context.backBufferWidth = 4;
    context.backBufferHeight = 1;
    GFX::PublishCurrentContext(context);
    RENDER3D::UpdateRenderResourceDescriptorPoolContext(context);
    POST::PostEffect::UpdateContext(context);
    const auto buffer = [&](D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
        ComPtr<ID3D12Resource> result;
        const CD3DX12_HEAP_PROPERTIES properties(type);
        const auto desc = CD3DX12_RESOURCE_DESC::Buffer(256u);
        assert(SUCCEEDED(gpu.device->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                                             IID_PPV_ARGS(&result))));
        return result;
    };
    auto upload = buffer(D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    auto readback = buffer(D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ComPtr<ID3D12Resource> mask;
    const CD3DX12_HEAP_PROPERTIES properties(D3D12_HEAP_TYPE_DEFAULT);
    const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R32G32_UINT, 4u, 1u, 1u, 1u);
    assert(SUCCEEDED(gpu.device->CreateCommittedResource(
        &properties, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&mask))));
    void* mapped = nullptr;
    assert(SUCCEEDED(upload->Map(0u, nullptr, &mapped)));
    const uint32_t classifications[]{0u, 1u, 0u, 2u, 0u, 0x80000001u, 0u, 0u};
    std::memcpy(mapped, classifications, sizeof(classifications));
    upload->Unmap(0u, nullptr);
    gpu.ResetCommands();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{0u, {DXGI_FORMAT_R32G32_UINT, 4u, 1u, 1u, 256u}};
    CD3DX12_TEXTURE_COPY_LOCATION from(upload.Get(), footprint), to(mask.Get(), 0u);
    gpu.commands->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
    auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(mask.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                                                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    gpu.commands->ResourceBarrier(1u, &barrier);
    auto maskDescriptor = RENDER3D::AllocateTexture2DSrvDescriptor(mask.Get(), DXGI_FORMAT_R32G32_UINT);
    assert(maskDescriptor.IsValid());
    const RENDER3D::RenderTextureView maskView{
        mask.Get(), maskDescriptor.gpu, DXGI_FORMAT_R32G32_UINT, 4u, 1u, 1u, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
        true};
    {
        POST::PostEffect effect;
        assert(effect.LoadPixelShader(definition->passes[0], &registry, definition.get()));
        POST::QuadDrawer quad;
        assert(quad.Init(context));
        RenderTarget2D source;
        source.UpdateContext(context);
        assert(source.Init(GFX::VIDEO_MEMORY::Owner::Post, 4, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, false));
        source.BeginCapture(0, 0, 0, 0);
        source.EndCapture();
        POST::PostChain chain;
        chain.UpdateContext(context);
        chain.Add(&effect);
        POST::CommonParams params{};
        params.intensity = 1.f;
        params.resolutionX = 4.f;
        params.resolutionY = 1.f;
        auto* output = chain.Execute(source, quad, params, 0, 0, &maskView);
        // 連鎖の入力（場面・深度・特性マスク）は一フレームだけの区画から取り、長期領域にはマスクだけが残る。
        assert(output != &source);
        assert(RENDER3D::GetRenderResourceDescriptorPoolStats().used == 1u);
        assert(RENDER3D::GetFrameTransientDescriptorStats().used >= 3u);
        barrier = CD3DX12_RESOURCE_BARRIER::Transition(
            output->GetResource(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu.commands->ResourceBarrier(1u, &barrier);
        footprint.Footprint.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        from = CD3DX12_TEXTURE_COPY_LOCATION(output->GetResource(), 0u);
        to = CD3DX12_TEXTURE_COPY_LOCATION(readback.Get(), footprint);
        gpu.commands->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
        gpu.SubmitAndWait(1u);
        retirement.Collect(1u);
        assert(RENDER3D::GetRenderResourceDescriptorPoolStats().used == 1u);
        assert(SUCCEEDED(readback->Map(0u, nullptr, &mapped)));
        const auto* pixels = static_cast<const uint16_t*>(mapped);
        for (uint32_t pixel = 0u; pixel < 4u; ++pixel) {
            assert(pixels[pixel * 4u] == (pixel == 0u ? 0x3c00u : 0u));
            assert(pixels[pixel * 4u + 1u] == (pixel == 0u ? 0u : 0x3c00u));
        }
        readback->Unmap(0u, nullptr);
        chain.Finalize();

        gpu.ResetCommands();
        context.currentFrameRetireFenceValue = 2u;
        GFX::PublishCurrentContext(context);
        RENDER3D::UpdateRenderResourceDescriptorPoolContext(context);
        POST::PostProcessingStage stage;
        stage.UpdateContext(context);
        BloomSettings bloom;
        bloom.enabled = false;
        stage.SetBloomSettings(bloom);
        stage.UpdateCommonParams(0.016f, 4, 1);
        POST::PostParameterBlock globalValues{};
        globalValues[1].z = 2;
        const POST::ResolvedPostLayer globalLayer{"global", definition, globalValues};
        assert(stage.SetGlobalEffects({&globalLayer, 1u}, &registry));
        assert(stage.SubmitEffectParameter("global", 1, 4, {0, 0, 4, 0}, 1, 1));
        auto authored = *definition;
        VFX::ParamDesc gain;
        gain.key = "gain";
        gain.ref.slot = 0;
        gain.defaultValues[0] = 1;
        VFX::ParamDesc blue;
        blue.key = "blue";
        blue.ref.slot = 1;
        blue.ref.channel = 2;
        blue.defaultValues[0] = 5;
        authored.params = {gain, blue};
        POST::PostProfileAsset profile;
        profile.values["gain"] = {2, 0, 0, 0};
        GameProjectActionPostFrameRequest request;
        request.values[1].x = 99;
        request.channelMasks[1] = 1;
        const auto actionValues = POST::ResolveActionPostParameters(authored, profile, request);
        assert(actionValues[0].x == 2 && actionValues[1].z == 5 && actionValues[1].x == 99);
        const auto frame = TIME::GetFrameContext().frameIndex;
        assert(stage.SetActionPostFrame(42, frame, "action", definition, actionValues, registry));
        assert(!stage.RequiresActionSurfaceFeatureMask()); // not bound to a primary game view
        stage.SetActionPostView(42, true);
        assert(stage.RequiresActionSurfaceFeatureMask() && stage.RequiresSurfaceFeatureMask());
        stage.ClearActionPostFrame(43); // a different World cannot clear this frame
        assert(stage.RequiresActionSurfaceFeatureMask());
        output = stage.ResolveHdr(source, quad, false, "contract", true, nullptr, &maskView);
        assert(output && output != &source);
        barrier = CD3DX12_RESOURCE_BARRIER::Transition(
            output->GetResource(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu.commands->ResourceBarrier(1u, &barrier);
        from = CD3DX12_TEXTURE_COPY_LOCATION(output->GetResource(), 0u);
        to = CD3DX12_TEXTURE_COPY_LOCATION(readback.Get(), footprint);
        gpu.commands->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
        gpu.SubmitAndWait(2u);
        retirement.Collect(2u);
        assert(SUCCEEDED(readback->Map(0u, nullptr, &mapped)));
        pixels = static_cast<const uint16_t*>(mapped);
        for (uint32_t pixel = 0; pixel < 4; ++pixel) {
            assert(DirectX::PackedVector::XMConvertHalfToFloat(pixels[pixel * 4]) == (pixel == 0 ? 4.f : 0.f));
            assert(DirectX::PackedVector::XMConvertHalfToFloat(pixels[pixel * 4 + 1]) == (pixel == 0 ? 0.f : 4.f));
            assert(DirectX::PackedVector::XMConvertHalfToFloat(pixels[pixel * 4 + 2]) == 17.f);
        }
        readback->Unmap(0u, nullptr);
        stage.ClearGlobalEffects();
        assert(stage.RequiresActionSurfaceFeatureMask() && !stage.RequiresSurfaceFeatureMask());
        assert(stage.ResolveHdr(source, quad, false, "contract", true, nullptr) == &source);
        assert(!stage.RequiresActionSurfaceFeatureMask()); // missing mask clears only Action
        assert(stage.SetActionPostFrame(42, frame, "action", definition, actionValues, registry));
        stage.SetActionPostView(43, true);
        assert(!stage.RequiresActionSurfaceFeatureMask());
        assert(stage.ResolveHdr(source, quad, false, "contract", true, nullptr, &maskView) == &source);
        assert(stage.SetActionPostFrame(42, frame, "action", definition, actionValues, registry));
        stage.SetActionPostView(42, false);
        assert(!stage.RequiresActionSurfaceFeatureMask());
        assert(stage.ResolveHdr(source, quad, false, "contract", true, nullptr, &maskView) == &source);
        assert(stage.SetActionPostFrame(42, frame, "action", definition, actionValues, registry));
        stage.SetActionPostView(42, true);
        TIME::BeginFrame();
        assert(!stage.RequiresActionSurfaceFeatureMask());
        stage.ClearActionPostFrame(42);
        stage.Shutdown();

        // 本番の Pixel を使い、線が解決前だけに入り、手前の面の内側に付くことを GPU で読む。
        for (const int renderHeight : {1080, 540}) {
            const uint64_t inkFence = renderHeight == 1080 ? 3u : 4u;
            gpu.ResetCommands();
            context.currentFrameRetireFenceValue = inkFence;
            GFX::PublishCurrentContext(context);
            RENDER3D::UpdateRenderResourceDescriptorPoolContext(context);
            POST::PostEffect::UpdateContext(context);
            RenderTarget2D depthSource;
            depthSource.UpdateContext(context);
            assert(depthSource.Init(GFX::VIDEO_MEMORY::Owner::Post, 4, renderHeight, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                    true));
            depthSource.BeginCapture(2, 2, 2, .5f);
            const D3D12_RECT nearRect{0, 0, 2, renderHeight}, farRect{2, 0, 4, renderHeight};
            gpu.commands->ClearDepthStencilView(depthSource.GetDsvHandle(), D3D12_CLEAR_FLAG_DEPTH, .2f, 0, 1,
                                                &nearRect);
            gpu.commands->ClearDepthStencilView(depthSource.GetDsvHandle(), D3D12_CLEAR_FLAG_DEPTH, .9f, 0, 1,
                                                &farRect);
            depthSource.EndCapture();
            auto pixelDefinition = std::make_shared<POST::PostEffectDefinition>();
            std::string diagnostic;
            assert(POST::LoadPostEffectDefinition(POST::ResolveBuiltinPostEffectPath("engine.post.effect.pixel"),
                                                  *pixelDefinition, diagnostic));
            assert(pixelDefinition->passes.size() == 2u &&
                   pixelDefinition->passes[0].phase == POST::PostEffectPhase::PreTemporal &&
                   pixelDefinition->passes[1].phase == POST::PostEffectPhase::Display);
            auto pixelValues = POST::ResolvePostParameters(*pixelDefinition, nullptr);
            pixelValues[0].y = 1;
            pixelValues[1].x = 1;
            pixelValues[2] = {.5f, .5f, .5f, 0};
            POST::PostProcessingStage inkStage;
            inkStage.UpdateContext(context);
            inkStage.SetBloomSettings(bloom);
            auto exposure = inkStage.GetExposureState();
            exposure.exposure = 1;
            exposure.preExposure = 2;
            inkStage.SetExposureFrame(exposure);
            const POST::ResolvedPostLayer inkLayer{"pixel", pixelDefinition, pixelValues};
            assert(inkStage.SetGlobalEffects({&inkLayer, 1u}, &registry));
            assert(!inkStage.SetActionPostFrame(42, TIME::GetFrameContext().frameIndex, "pixel", pixelDefinition,
                                                pixelValues, registry));
            output = inkStage.ResolvePreTemporal(depthSource, quad, depthSource);
            assert(output && output != &depthSource);
            assert(inkStage.ResolveHdr(*output, quad, false, "contract", true, &depthSource) == output);
            barrier = CD3DX12_RESOURCE_BARRIER::Transition(
                output->GetResource(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
            gpu.commands->ResourceBarrier(1u, &barrier);
            from = CD3DX12_TEXTURE_COPY_LOCATION(output->GetResource(), 0u);
            to = CD3DX12_TEXTURE_COPY_LOCATION(readback.Get(), footprint);
            const D3D12_BOX firstRow{0, 0, 0, 4, 1, 1};
            gpu.commands->CopyTextureRegion(&to, 0u, 0u, 0u, &from, &firstRow);
            // 解決前後の解像度が違っても、次のフレームに解決前の描画先を作り直さない。
            ComPtr<ID3D12Resource> retainedInk = output->GetResource();
            barrier = CD3DX12_RESOURCE_BARRIER::Transition(output->GetResource(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                                                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            gpu.commands->ResourceBarrier(1u, &barrier);
            auto* displayOutput = inkStage.ResolveLdr(source, DXGI_FORMAT_R8G8B8A8_UNORM, quad, nullptr, nullptr);
            assert(displayOutput && displayOutput->GetHeight() == 1);
            auto* nextInk = inkStage.ResolvePreTemporal(depthSource, quad, depthSource);
            assert(nextInk && nextInk->GetResource() == retainedInk.Get());
            gpu.SubmitAndWait(inkFence);
            retirement.Collect(inkFence);
            assert(SUCCEEDED(readback->Map(0u, nullptr, &mapped)));
            pixels = static_cast<const uint16_t*>(mapped);
            for (uint32_t pixel = 0; pixel < 4; ++pixel) {
                const float coverage = static_cast<float>(renderHeight) / 1080.f;
                const float expected = pixel == 1 ? 2.f + (std::pow(.5f, 2.2f) * 2.f - 2.f) * coverage : 2.f;
                assert(std::abs(DirectX::PackedVector::XMConvertHalfToFloat(pixels[pixel * 4]) - expected) < .002f);
                assert(DirectX::PackedVector::XMConvertHalfToFloat(pixels[pixel * 4 + 3]) == .5f);
            }
            readback->Unmap(0u, nullptr);
            inkStage.Shutdown();
            depthSource.Finalize();
        }
        std::puts("Post Geometry Ink GPU: pre-temporal routing, fractional coverage, HDR color and alpha passed.");
        CheckToneMappingUnderDescriptorPressure(gpu, context, quad, readback.Get(), bloom);
        CheckPostScreenLayerDraw(gpu, context, retirement, quad, *layerDefinition, registry, 14u);
        source.Finalize();
        quad.Finalize();
    }
    RENDER3D::RetireRenderResourceDescriptor(maskDescriptor, context, "PostMaskContract");
    // 共有の定数の upload は、この退役の列が生きているうちに返す（最後に描いたのは fence 15）。
    POST::PostEffect::ReleaseSharedConstants();
    retirement.Collect(15u);
    RENDER3D::ShutdownRenderResourceDescriptorPool();
    POST::PostEffect::UpdateContext({});
    GFX::ClearCurrentContext();
}
} // namespace

void CheckProjectPostContracts(const std::filesystem::path& testRoot) {
    using namespace HIKARI;
    namespace SHADER = ASSETS::SHADER;
    namespace fs = std::filesystem;
    CheckActionPostSubmission();
    const auto root = testRoot / "ProjectPost";
    fs::create_directories(root / "Assets/Shaders/Post");
    fs::copy_file(fs::path(HIKARI_CONTRACT_SOURCE_ROOT) / "Tests/Fixtures/Projects/EmptyProject/Project.hikari",
                  root / "Project.hikari");
    const auto contract = SHADER::MakePostEffectShaderContract({60u, 10u, 0u});
    SHADER::ShaderSourceManifest manifest;
    manifest.programId = "Contract.ProjectPost";
    manifest.sourcePath = "Post/Classifier.hlsl";
    manifest.entries = {{"Main", SHADER::ShaderStage::Pixel, "main", "ps_6_0"}};
    manifest.includeRoots = {SHADER::ShaderIncludeRoot::Project, SHADER::ShaderIncludeRoot::EngineSdk};
    manifest.engineInterfaceId = contract.engineInterfaceId;
    manifest.engineInterfaceVersion = contract.engineInterfaceVersion;
    manifest.engineInterfaceHash = contract.engineInterfaceHash;
    manifest.rootLayoutId = contract.rootLayoutId;
    manifest.rootLayoutVersion = contract.rootLayoutVersion;
    manifest.rootLayoutHash = contract.rootLayoutHash;
    std::string text, error;
    assert(SHADER::SerializeCanonicalShaderSourceManifest(manifest, text, error));
    std::ofstream(root / "Assets/Shaders/Post/Classifier.hshader") << text;
    std::ofstream(root / "Assets/Shaders/Post/Classification.hlsli") << "static const uint kGroups = 1u;\n";
    std::ofstream(root / "Assets/Shaders/Post/Classifier.hlsl") << R"hlsl(
#include "HIKARI/PostEffect.hlsli"
#include "Post/Classification.hlsli"
Texture2D<float4> sceneColor : register(t0);
SamplerState linearClamp : register(s0);
float4 main(HikariPostEffectInput input) : SV_TARGET {
    float3 color = sceneColor.Sample(linearClamp, input.uv).rgb;
    float3 classification = HikariPostHasGroup(input.uv, kGroups) ? float3(1,0,0) : float3(0,1,0);
    return float4(color * (1 + gUser[0].x) + classification * gIntensity + float3(0, 0, gUser[1].z), 1);
}
)hlsl";
    auto& content = CONTENT::GetEngineContentContext();
    assert(content.Open(HIKARI_CONTRACT_ENGINE_CONTENT_ROOT));
    AssetDatabase database;
    assert(database.Initialize(root) && database.ScanAssets(true));
    const auto shaderGuid = database.FindByPath("Assets/Shaders/Post/Classifier.hshader")->guid;
    if (!database.ImportAsset(shaderGuid)) {
        std::fprintf(stderr, "Project Post shader import failed: %s\n",
                     database.FindByGuid(shaderGuid)->lastImportMessage.c_str());
        assert(false);
    }
    // 読んだ引擎の頭は取り込みの入力（記録名 EngineSdk/…、今の引擎の着色器の中で解決）。中身が違えば取り込みが古い。
    {
        const auto& inputs = database.FindByGuid(shaderGuid)->artifactManifest.inputs;
        const std::string publicHeader = "EngineSdk/HIKARI/PostEffect.hlsli";
        assert(std::any_of(inputs.files.begin(), inputs.files.end(),
                           [&](const AssetImportInputFile& file) { return file.path == publicHeader; }));
        std::string reason;
        assert(CheckAssetImportInputs(root, inputs, reason));
        AssetImportInputs engineChanged = inputs;
        for (AssetImportInputFile& file : engineChanged.files) {
            if (file.path == publicHeader)
                file.digest = std::string(64u, '0');
        }
        assert(!CheckAssetImportInputs(root, engineChanged, reason) && reason == "Input changed: " + publicHeader);
    }
    // 引擎の外の着色器は公开着色层（HIKARI/…）しか include できない：内部の头を直接 include すると取り込みが断られる。
    {
        SHADER::ShaderSourceManifest internalManifest = manifest;
        internalManifest.programId = "Contract.ProjectPostInternalInclude";
        internalManifest.sourcePath = "Post/InternalInclude.hlsl";
        assert(SHADER::SerializeCanonicalShaderSourceManifest(internalManifest, text, error));
        std::ofstream(root / "Assets/Shaders/Post/InternalInclude.hshader") << text;
        std::ofstream(root / "Assets/Shaders/Post/InternalInclude.hlsl") << R"hlsl(
#include "Include/Post/HIKARI_PostEffectInterface.hlsli"
float4 main(HikariPostEffectInput input) : SV_TARGET { return float4(input.uv, gIntensity, 1); }
)hlsl";
        assert(database.ScanAssets(true));
        const auto internalGuid = database.FindByPath("Assets/Shaders/Post/InternalInclude.hshader")->guid;
        assert(!database.ImportAsset(internalGuid));
        assert(database.FindByGuid(internalGuid)->lastImportMessage.find("public layer HIKARI/") !=
               std::string::npos);
    }
    nlohmann::json definition{{"formatVersion", 1},
                              {"name", "Project Classification"},
                              {"inputs", {"SurfaceFeatureMask"}},
                              {"passes", {{{"name", "Classification"}, {"shaderAssetGuid", shaderGuid.value}}}}};
    assert(SERIALIZATION::JSON::WriteJsonFile(root / "Assets/Classifier.hposteffect", definition));
    assert(database.ScanAssets(true));
    const auto effectGuid = database.FindByPath("Assets/Classifier.hposteffect")->guid;
    assert(database.ImportAsset(effectGuid));
    const auto& effectDependencies = database.FindByGuid(effectGuid)->artifactManifest.dependencies;
    assert(effectDependencies.size() == 1u && effectDependencies.front().guid == shaderGuid);
    // 着色の類の屏幕深度层（t3）を読む効果は inputs に ScreenLayers を宣言する。
    SHADER::ShaderSourceManifest layerManifest = manifest;
    layerManifest.programId = "Contract.ProjectPostScreenLayers";
    layerManifest.sourcePath = "Post/LayerProbe.hlsl";
    assert(SHADER::SerializeCanonicalShaderSourceManifest(layerManifest, text, error));
    std::ofstream(root / "Assets/Shaders/Post/LayerProbe.hshader") << text;
    std::ofstream(root / "Assets/Shaders/Post/LayerProbe.hlsl") << R"hlsl(
#include "HIKARI/PostEffect.hlsli"
Texture2D<float4> sceneColor : register(t0);
SamplerState linearClamp : register(s0);
float4 main(HikariPostEffectInput input) : SV_TARGET {
    float3 color = sceneColor.Sample(linearClamp, input.uv).rgb;
    return float4(color + HikariPostScreenLayerDepth(0u, input.uv) * gIntensity, 1);
}
)hlsl";
    assert(database.ScanAssets(true));
    const auto layerShaderGuid = database.FindByPath("Assets/Shaders/Post/LayerProbe.hshader")->guid;
    if (!database.ImportAsset(layerShaderGuid)) {
        std::fprintf(stderr, "Screen layer post shader import failed: %s\n",
                     database.FindByGuid(layerShaderGuid)->lastImportMessage.c_str());
        assert(false);
    }
    const nlohmann::json layerDefinition{
        {"formatVersion", 1},
        {"name", "Project Screen Layers"},
        {"inputs", {"ScreenLayers"}},
        {"passes", {{{"name", "Layers"}, {"shaderAssetGuid", layerShaderGuid.value}}}}};
    assert(SERIALIZATION::JSON::WriteJsonFile(root / "Assets/LayerProbe.hposteffect", layerDefinition));
    assert(database.ScanAssets(true));
    const auto layerEffectGuid = database.FindByPath("Assets/LayerProbe.hposteffect")->guid;
    assert(database.ImportAsset(layerEffectGuid));
    POST::PostProfileAsset profile;
    profile.effectId = effectGuid.value;
    assert(POST::SavePostProfileAsset(root / "Assets/Classifier.hpostprofile", profile, error));
    assert(database.ScanAssets(true));
    const auto profileGuid = database.FindByPath("Assets/Classifier.hpostprofile")->guid;
    assert(database.ImportAsset(profileGuid));
    assert(database.FindByGuid(profileGuid)->artifactManifest.dependencies.front().guid == effectGuid);
    POST::PostEffectDefinition effect;
    assert(POST::ReadPostEffectDefinition(layerDefinition, effect, error) && effect.requiresScreenLayers &&
           !effect.requiresSurfaceFeatureMask && !effect.requiresSceneDepth);
    assert(POST::ReadPostEffectDefinition(definition, effect, error));
    auto duplicated = definition;
    duplicated["passes"].push_back(definition["passes"][0]);
    assert(POST::ReadPostEffectDefinition(duplicated, effect, error));
    assert(POST::CollectPostEffectDependencies(effect).size() == 1u);
    // root の既定段階を継ぎつつ、同じ効果の pass を前後へ分けられる。
    auto staged = duplicated;
    staged["phase"] = "Display";
    staged["passes"][0]["phase"] = "PreTemporal";
    assert(POST::ReadPostEffectDefinition(staged, effect, error));
    assert(effect.passes[0].phase == POST::PostEffectPhase::PreTemporal &&
           effect.passes[1].phase == POST::PostEffectPhase::Display);
    for (const char* invalid :
         {"ambiguous", "badGuid", "missing", "unknownInput", "duplicateInput", "badPhase", "badPassPhase"}) {
        auto broken = definition;
        if (std::string_view(invalid) == "ambiguous")
            broken["passes"][0]["programId"] = "Builtin";
        if (std::string_view(invalid) == "badGuid")
            broken["passes"][0]["shaderAssetGuid"] = "not-a-guid";
        if (std::string_view(invalid) == "missing")
            broken["passes"][0].erase("shaderAssetGuid");
        if (std::string_view(invalid) == "unknownInput")
            broken["inputs"] = {"Unknown"};
        if (std::string_view(invalid) == "duplicateInput")
            broken["inputs"].push_back("SurfaceFeatureMask");
        if (std::string_view(invalid) == "badPhase")
            broken["phase"] = "Tonemapped";
        if (std::string_view(invalid) == "badPassPhase")
            broken["passes"][0]["phase"] = "Unknown";
        const auto originalName = effect.name;
        assert(!POST::ReadPostEffectDefinition(broken, effect, error) && effect.name == originalName);
    }
    // 全体後処理はシーンが参照する描画の様式の層が選ぶ。シーン → 様式 → 後処理 → 効果 → shader と辿れること。
    RENDERSTYLE::RenderStyleAsset style;
    style.post = {{profileGuid.value, true}};
    assert(RENDERSTYLE::SaveRenderStyleAsset(root / "Assets/Classifier.hrenderstyle", style, error));
    assert(database.ScanAssets(true));
    const auto styleGuid = database.FindByPath("Assets/Classifier.hrenderstyle")->guid;
    assert(database.ImportAsset(styleGuid));
    assert(database.FindByGuid(styleGuid)->artifactManifest.dependencies.front().guid == profileGuid);
    SceneDocument scene;
    scene.sceneName = "ProjectPost";
    scene.environment.renderStyleId = styleGuid.value;
    const auto usage = AnalyzeAssetUsage(scene, database);
    assert(usage.missingReferences.empty() && usage.IsUsed(styleGuid) && usage.IsUsed(profileGuid) &&
           usage.IsUsed(effectGuid) && usage.IsUsed(shaderGuid));
    assert(SceneSerializer{}.SaveToFile(TEXT::PathToUtf8(root / "Assets/Scene.hscene"), scene));
    // Runtime-only Action profiles must close through declared roots, independently of Global Post.
    scene.environment = {};
    assert(SceneSerializer{}.SaveToFile(TEXT::PathToUtf8(root / "Assets/Scene.hscene"), scene));
    assert(database.ScanAssets(true));
    const auto sceneGuid = database.FindByPath("Assets/Scene.hscene")->guid;
    assert(database.ImportAsset(sceneGuid));
    ASSETS::COOKING::AssetCookOptions options;
    options.projectRoot = root;
    options.contentRoot = testRoot / "ProjectPostCooked";
    options.sceneGuids = {sceneGuid.value};
    options.startupSceneGuid = sceneGuid.value;
    options.assetRoots = {"Assets/Classifier.hpostprofile", "Assets/LayerProbe.hposteffect"};
    auto cooked = ASSETS::COOKING::AssetCooker{}.Cook(options);
    if (!cooked.success)
        std::fprintf(stderr, "%s\n", cooked.message.c_str());
    assert(cooked.success);
    AssetDatabase published;
    assert(published.Initialize(options.contentRoot) && published.IsCookedContent() && published.ScanAssets(false));
    AssetRegistry registry;
    assert(AssetRegistryBuilder{}.RebuildRegistry(published, registry));
    POST::PostAssetStore store;
    store.Configure(&published);
    const auto publishedProfile = store.LoadProfile(profileGuid.value, error);
    if (!publishedProfile)
        std::fprintf(stderr, "Cooked Post profile load failed: %s\n", error.c_str());
    assert(publishedProfile && publishedProfile->effectId == effectGuid.value);
    const auto publishedEffect = store.LoadEffect(effectGuid.value, error);
    if (!publishedEffect)
        std::fprintf(stderr, "Cooked Post effect load failed: %s\n", error.c_str());
    assert(publishedEffect && publishedEffect->requiresSurfaceFeatureMask);
    const auto layerEffect = store.LoadEffect(layerEffectGuid.value, error);
    if (!layerEffect)
        std::fprintf(stderr, "Cooked screen layer effect load failed: %s\n", error.c_str());
    assert(layerEffect && layerEffect->requiresScreenLayers && !layerEffect->requiresSurfaceFeatureMask);
    TESTS::INTERNAL::GpuContractDevice gpu;
    GFX::Context context{};
    context.device = gpu.device.Get();
    context.deviceGeneration = 1u;
    POST::PostEffect::UpdateContext(context);
    // 項目の着色器は、効果が宣言した入力の貼り図だけを使える（t2 = 特性マスク、t3 = 屏幕深度层）。
    POST::PostEffect pass;
    assert(!pass.LoadPixelShader(publishedEffect->passes[0], &registry));
    assert(!pass.LoadPixelShader(publishedEffect->passes[0], &registry, layerEffect.get()));
    assert(pass.LoadPixelShader(publishedEffect->passes[0], &registry, publishedEffect.get()));
    POST::PostEffect layerPass;
    assert(!layerPass.LoadPixelShader(layerEffect->passes[0], &registry, publishedEffect.get()));
    assert(layerPass.LoadPixelShader(layerEffect->passes[0], &registry, layerEffect.get()));
    // 屏幕深度层を読む効果も行動の後処理に使える（全体の層と同じく t3 を束ねる）。
    assert(POST::IsActionPostEffectCompatible(*layerEffect));
    CheckPostSurfaceDraw(gpu, publishedEffect, layerEffect, registry);
    POST::PostEffect::UpdateContext(context);
    POST::PostProcessingStage stage;
    stage.UpdateContext(context);
    const POST::ResolvedPostLayer publishedLayer{effectGuid.value, publishedEffect, {}};
    assert(stage.SetGlobalEffects({&publishedLayer, 1u}, &registry));
    assert(stage.RequiresSurfaceFeatureMask());
    assert(stage.SetActionPostFrame(42, TIME::GetFrameContext().frameIndex, effectGuid.value, publishedEffect, {},
                                    registry));
    stage.SetActionPostView(42, true);
    assert(stage.RequiresActionSurfaceFeatureMask());
    registry.Clear();
    assert(!stage.RequiresActionSurfaceFeatureMask());
    assert(!stage.SetActionPostFrame(42, TIME::GetFrameContext().frameIndex, effectGuid.value, publishedEffect, {},
                                     registry));
    assert(!stage.SetGlobalEffects({&publishedLayer, 1u}, &registry));
    assert(!stage.RequiresSurfaceFeatureMask());
    stage.Shutdown();
    POST::PostEffect::UpdateContext({});
    content.Close();
    std::puts(
        "Project Post: strict schema, shader import, dependency closure, cooked runtime load and stale registry rejection passed.");
}
