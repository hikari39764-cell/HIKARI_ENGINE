#include "Render3D/Surface/HIKARI_SceneScreenLayerBuffer.h"
#include <d3dx12.h>
#include "Core/HIKARI_TimeService.h"
#include "Core/Numeric/HIKARI_NonZero.h"
#include "Gfx/HIKARI_GpuDeferredReleaseQueue.h"
#include "Gfx/HIKARI_VideoMemory.h"
#include "RenderCore/Resources/Descriptors/HIKARI_RenderResourceDescriptorPool.h"

namespace HIKARI::RENDER3D::SURFACE {

bool SceneScreenLayerBuffer::Ensure(const GFX::Context& graphics, uint32_t width, uint32_t height, bool enabled) {
    ready_ = written_ = false;
    if (!enabled) {
        if (!context_.frameFence || context_.frameFence->GetCompletedValue() >= lastRetireFence_)
            Discard(false, true);
        return false;
    }
    if (!graphics.device || !graphics.srvHeap || !graphics.deviceGeneration || !graphics.frameFence ||
        !graphics.currentFrameRetireFenceValue || graphics.frameIndex >= GFX::kFrameResourceCount || !width ||
        !height || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        return false;
    if (context_.device &&
        (context_.device != graphics.device || context_.deviceGeneration != graphics.deviceGeneration ||
         context_.srvHeap != graphics.srvHeap || context_.frameFence != graphics.frameFence)) {
        Discard(true);
    }
    UpdateRenderResourceDescriptorPoolContext(graphics);
    const auto pool = GetRenderResourceDescriptorPoolStats();
    if (!pool.contextAvailable || !pool.contextCompatible)
        return false;
    context_ = graphics;
    frameSlot_ = graphics.frameIndex;
    if (!texture_ || width_ != width || height_ != height) {
        const auto completed = graphics.frameFence->GetCompletedValue();
        if (completed == UINT64_MAX)
            return false;
        // GPU がまだ古い貼图を読んでいれば、本帧の fence まで遅らせて捨て、新しい貼图はすぐ作る。
        // ここで諦めると、大きさを変えた直後の帧は層なしで描かれ、描き直さない工具の視点ではそのまま残る。
        Discard(false, completed >= lastRetireFence_);
        const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
        const auto desc =
            CD3DX12_RESOURCE_DESC::Tex2D(kFormat, width, height, 1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        const D3D12_CLEAR_VALUE clear{kFormat, {0, 0, 0, 0}};
        const auto bytes = graphics.device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        constexpr uint64_t budget = 192ull * 1024 * 1024;
        if (!bytes || bytes > budget)
            return false;
        Microsoft::WRL::ComPtr<ID3D12Resource> replacement;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> replacementHeap;
        if (FAILED(GFX::VIDEO_MEMORY::CreateCommittedResource(graphics.device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                              state_, &clear, GFX::VIDEO_MEMORY::Owner::SceneTargets,
                                                              IID_PPV_ARGS(&replacement))))
            return false;
        const D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
        if (FAILED(graphics.device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&replacementHeap))))
            return false;
        texture_.Swap(replacement);
        rtvHeap_.Swap(replacementHeap);
        rtv_ = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
        D3D12_RENDER_TARGET_VIEW_DESC view{};
        view.Format = kFormat;
        view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        graphics.device->CreateRenderTargetView(texture_.Get(), &view, rtv_);
        texture_->SetName(L"HIKARI.SceneSurface.ScreenLayers");
        workingSetBytes_ = bytes;
        width_ = width;
        height_ = height;
        NUMERIC::AdvanceNonZero(generation_);
    }
    ready_ = PublishDescriptor(graphics);
    return ready_;
}

bool SceneScreenLayerBuffer::PublishDescriptor(const GFX::Context& graphics) {
    auto& view = srvs_[frameSlot_];
    if (!view.IsValid())
        view = AllocateRenderResourceDescriptor();
    if (!view.IsValid())
        return false;
    if (descriptorGenerations_[frameSlot_] != generation_) {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = kFormat;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        graphics.device->CreateShaderResourceView(texture_.Get(), &srv, view.cpu);
        descriptorGenerations_[frameSlot_] = generation_;
    }
    return true;
}

void SceneScreenLayerBuffer::Discard(bool releaseDescriptors, bool completed) {
    const auto& current = GFX::GetCurrentContext();
    const bool compatible = current.device == context_.device &&
                            current.deviceGeneration == context_.deviceGeneration &&
                            current.srvHeap == context_.srvHeap;
    const GFX::Context retireContext = compatible ? context_ : GFX::Context{};
    if (completed) {
        texture_.Reset();
        rtvHeap_.Reset();
    } else {
        GFX::RetireD3D12ObjectForFrame(texture_, retireContext, "SceneScreenLayerBuffer.Texture");
        GFX::RetireD3D12ObjectForFrame(rtvHeap_, retireContext, "SceneScreenLayerBuffer.RTVHeap");
    }
    if (releaseDescriptors) {
        for (auto& view : srvs_) {
            if (compatible)
                RetireRenderResourceDescriptor(view, retireContext, "SceneScreenLayerBuffer.SRV");
            else
                view = {}; // 古いデバイスの記述子を新しい arena に返してはいけない。
        }
        descriptorGenerations_.fill(0);
    }
    rtv_ = {};
    width_ = height_ = 0;
    lastRetireFence_ = workingSetBytes_ = 0;
    state_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    ready_ = written_ = false;
}

void SceneScreenLayerBuffer::Release() {
    Discard(true);
    context_ = {};
    generation_ = 0;
    frameSlot_ = 0;
}

void SceneScreenLayerBuffer::Transition(ID3D12GraphicsCommandList* commands, D3D12_RESOURCE_STATES nextState) {
    if (state_ == nextState || !texture_)
        return;
    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(texture_.Get(), state_, nextState);
    commands->ResourceBarrier(1, &barrier);
    state_ = nextState;
}

bool SceneScreenLayerBuffer::BeginWrite(ID3D12GraphicsCommandList* commands) {
    written_ = false;
    if (!commands || !ready_)
        return false;
    lastRetireFence_ = context_.currentFrameRetireFenceValue;
    Transition(commands, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const float clear[]{0, 0, 0, 0};
    commands->ClearRenderTargetView(rtv_, clear, 0, nullptr);
    return true;
}

void SceneScreenLayerBuffer::EndWrite(ID3D12GraphicsCommandList* commands, bool succeeded) {
    if (!commands || !ready_ || state_ != D3D12_RESOURCE_STATE_RENDER_TARGET)
        return;
    Transition(commands, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    written_ = succeeded;
    writtenFrame_ = TIME::GetFrameContext().frameIndex;
}

RenderTextureView SceneScreenLayerBuffer::GetView() const {
    const bool current = written_ && writtenFrame_ == TIME::GetFrameContext().frameIndex;
    return {texture_.Get(), srvs_[frameSlot_].gpu,
            kFormat,        width_,
            height_,        1,
            state_,         bool(texture_) && ready_ && current && descriptorGenerations_[frameSlot_] == generation_};
}

} // namespace HIKARI::RENDER3D::SURFACE
