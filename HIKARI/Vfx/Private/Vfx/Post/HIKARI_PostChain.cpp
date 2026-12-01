#include "Vfx/Post/HIKARI_PostChain.h"
#include "Vfx/Post/HIKARI_PostQuadDrawer.h"
#include "Vfx/Post/HIKARI_PostEffect.h"
#include <sstream>
#include <string>
#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_RateLimitedReport.h"
#include "Diagnostics/HIKARI_DebugLogBuffer.h"
#include "RenderCore/Resources/Descriptors/HIKARI_FrameTransientDescriptors.h"
#include "RenderContracts/Shader/HIKARI_PostEffectShaderContract.h"

namespace HIKARI {
namespace POST {

namespace {
// 入力の記述子が取れず効果を飛ばした時の警告（最初はすぐ、その後は 2 秒に 1 回、抑えた回数を添える）。
void ReportSkippedEffect(const std::string& chainName) noexcept {
    static CORE::RateLimitedReport report{};
    uint32_t suppressed = 0u;
    if (!report.Allow(suppressed)) {
        return;
    }
    try {
        const RENDER3D::FrameTransientDescriptorStats frame = RENDER3D::GetFrameTransientDescriptorStats();
        CORE::Log(CORE::LogLevel::Warn, "[PostChain] effect skipped in '" + chainName +
                                            "': frame transient descriptors unavailable (used " +
                                            std::to_string(frame.used) + "/" +
                                            std::to_string(frame.capacityPerFrame) + ", suppressed " +
                                            std::to_string(suppressed) + ")");
    } catch (...) {
    }
}
} // namespace

void PostChain::Clear() { effects_.clear(); }

void PostChain::Add(PostEffect* effect) {
    if (!effect) {
        return;
    }
    effects_.push_back(effect);
}

void PostChain::UpdateContext(const GFX::Context& ctx) {
    context_ = ctx;
    ping_.UpdateContext(ctx);
    pong_.UpdateContext(ctx);
}

void PostChain::SetDebugName(std::string name) {
    debugName_ = std::move(name);
    ping_.SetDebugName(debugName_ + ".Ping");
    pong_.SetDebugName(debugName_ + ".Pong");
}

std::string PostChain::DumpState() const {
    std::ostringstream oss;
    oss << "[PostChain] name=" << debugName_ << " effectCount=" << effects_.size()
        << " tempsInitialized=" << tempsInitialized_ << "\n  " << ping_.DumpState() << "\n  " << pong_.DumpState();
    return oss.str();
}

void PostChain::Finalize() {
    ping_.Finalize();
    pong_.Finalize();
    tempsInitialized_ = false;
    effects_.clear();
}

bool PostChain::EnsureTempSize(int w, int h) {
    if (w <= 0 || h <= 0) {
        return false;
    }

    constexpr DXGI_FORMAT kPostChainFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    const bool recreate = !tempsInitialized_ || ping_.GetResource() == nullptr || pong_.GetResource() == nullptr ||
                          ping_.GetFormat() != kPostChainFormat || pong_.GetFormat() != kPostChainFormat ||
                          ping_.GetWidth() != w || ping_.GetHeight() != h || pong_.GetWidth() != w ||
                          pong_.GetHeight() != h;
    if (!recreate) {
        return true;
    }

    // ping/pong は常に同じ世代として再生成し、片方だけ古い状態を
    // 後段へ公開しない。
    ping_.Finalize();
    pong_.Finalize();
    tempsInitialized_ = false;
    ping_.UpdateContext(context_);
    pong_.UpdateContext(context_);
    const bool okPing =
        ping_.Init(GFX::VIDEO_MEMORY::Owner::Post, w, h, kPostChainFormat, false, {0.0f, 0.0f, 0.0f, 0.0f});
    const bool okPong =
        pong_.Init(GFX::VIDEO_MEMORY::Owner::Post, w, h, kPostChainFormat, false, {0.0f, 0.0f, 0.0f, 0.0f});
    tempsInitialized_ = okPing && okPong;
    if (!tempsInitialized_) {
        ping_.Finalize();
        pong_.Finalize();
        DEBUGLOG::PushRenderError(std::string("[PostChain][ERROR] EnsureTempSize failed.\n") + DumpState());
    }
    return tempsInitialized_;
}

RenderTarget2D* PostChain::Execute(RenderTarget2D& src, QuadDrawer& quad, const CommonParams& params, int tempWidth,
                                   int tempHeight, const RENDER3D::RenderTextureView* surfaceFeatureMask,
                                   ID3D12Resource* sceneDepth, const RENDER3D::RenderTextureView* screenLayers,
                                   bool bindAuxiliary) {
    if (effects_.empty()) {
        return &src;
    }
    // t2・t3 の貼り図は view の形式のまま読む（特性マスクは R32G32_UINT、屏幕深度层は RGBA16F）。
    const auto readable = [](const RENDER3D::RenderTextureView* view) {
        return view == nullptr ||
               (view->IsSampleable() && view->resource && view->format != DXGI_FORMAT_UNKNOWN &&
                (view->state & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
    };
    const bool auxiliary = bindAuxiliary || surfaceFeatureMask || sceneDepth || screenLayers;
    if (!readable(surfaceFeatureMask) || !readable(screenLayers) ||
        (auxiliary && (!context_.device || !context_.srvHeap || !context_.deferredReleaseQueue ||
                       context_.currentFrameRetireFenceValue == 0u)))
        return &src;

    int w = tempWidth > 0 ? tempWidth : src.GetWidth();
    int h = tempHeight > 0 ? tempHeight : src.GetHeight();
    if (!EnsureTempSize(w, h) || ping_.GetResource() == nullptr || pong_.GetResource() == nullptr) {
        DEBUGLOG::PushRenderError(std::string("[PostChain][ERROR] Execute skipped: temp buffers invalid.\n") +
                                  DumpState());
        return &src;
    }

    RenderTarget2D* cur = &src;

    for (size_t i = 0; i < effects_.size(); i++) {
        if (effects_[i] == nullptr) {
            DEBUGLOG::PushRenderError(std::string("[PostChain][ERROR] Execute skipped null effect.\n") + DumpState());
            return &src;
        }
        RenderTarget2D* dst = nullptr;

        if (cur == &ping_) {
            dst = &pong_;
        } else if (cur == &pong_) {
            dst = &ping_;
        } else {
            dst = &ping_;
        }

        dst->BeginCapture(0, 0, 0, 0);

        if (auxiliary) {
            // 入力の記述子（t0 と補助の t1〜t3）は一フレームだけの区画から取る（返さない）。
            const RENDER3D::FrameTransientDescriptorSpan inputs = RENDER3D::AllocateFrameTransientDescriptors(
                context_, 1u + ASSETS::SHADER::kPostEffectAuxiliaryTextureCount,
                RENDER3D::FrameTransientDescriptorUser::PostChain);
            if (!inputs) {
                ReportSkippedEffect(debugName_);
                dst->EndCapture();
                return &src;
            }
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.Texture2D.MipLevels = 1u;
            // 渡さない枠は資源なしの記述子（着色器は大きさ 0 の貼り図として読み、値は 0）。
            const auto describe = [&](ID3D12Resource* resource, DXGI_FORMAT format, uint32_t slot) {
                view.Format = format;
                context_.device->CreateShaderResourceView(resource, &view, inputs.Cpu(slot));
            };
            describe(cur->GetResource(), cur->GetFormat(), 0u);
            describe(sceneDepth, DXGI_FORMAT_R32_FLOAT, 1u);
            describe(surfaceFeatureMask ? surfaceFeatureMask->resource : nullptr,
                     surfaceFeatureMask ? surfaceFeatureMask->format : DXGI_FORMAT_R32G32_UINT, 2u);
            describe(screenLayers ? screenLayers->resource : nullptr,
                     screenLayers ? screenLayers->format : DXGI_FORMAT_R16G16B16A16_FLOAT, 3u);
            quad.SetInputTexture(context_.srvHeap, inputs.Gpu(0u), inputs.Gpu(1u));
        } else {
            quad.SetInputTexture(cur->GetSrvHeap(), cur->GetSrvGpu());
        }
        if (!quad.SetOutputFormat(dst->GetFormat())) {
            DEBUGLOG::PushRenderError(std::string("[PostChain][ERROR] Execute SetOutputFormat failed.\n") +
                                      DumpState());
            dst->EndCapture();
            return &src;
        }

        effects_[i]->ApplyCommonParams(params);
        if (!effects_[i]->BindAndDraw(quad)) {
            DEBUGLOG::PushRenderError(std::string("[PostChain][ERROR] Effect BindAndDraw failed.\n") + DumpState());
            dst->EndCapture();
            return &src;
        }

        dst->EndCapture();

        cur = dst;
    }

    return cur;
}

} // namespace POST
} // namespace HIKARI
