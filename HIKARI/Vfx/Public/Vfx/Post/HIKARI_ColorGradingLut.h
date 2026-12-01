#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <d3d12.h>
#include <wrl.h>

#include "Gfx/HIKARI_GfxContext.h"
#include "Render3D/Lighting/HIKARI_SceneEnvironment.h"
#include "RenderCore/Resources/Descriptors/HIKARI_FrameTransientDescriptors.h"
#include "RenderCore/Resources/HIKARI_RenderResourcePool.h"

namespace HIKARI {
class RenderTarget2D;
namespace ASSETS::COLOR {
struct ColorLutAsset;
}
} // namespace HIKARI

namespace HIKARI::POST {

class QuadDrawer;

// 色調整の 3D LUT の GPU 側。設定・.cube・表示の gamma が変わった時だけ CPU で焼き直し、フレームの命令列で写す。
class ColorGradingLut {
public:
    void SetSource(const ColorGradingSettings& settings, std::shared_ptr<const ASSETS::COLOR::ColorLutAsset> lut);
    // 焼き直しが要れば複写を記録し、引く LUT を返す。調整が恒等なら nullptr。
    ID3D12Resource* Prepare(const GFX::Context& context, float gamma);
    // 最後に Prepare した LUT（同じ環境を描く別のビューが借りる）。
    ID3D12Resource* GetCurrent() const noexcept { return active_ ? texture_.Get() : nullptr; }
    void Release(const GFX::Context& context);

private:
    bool Upload(const GFX::Context& context);

    ColorGradingSettings settings_{};
    std::shared_ptr<const ASSETS::COLOR::ColorLutAsset> lut_{};
    std::vector<uint16_t> texels_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> texture_{};
    ID3D12Device* device_ = nullptr;
    uint64_t deviceGeneration_ = 0u;
    float bakedGamma_ = 0.0f;
    bool dirty_ = true;
    bool active_ = false;
};

// トーンマッピングの入力（t0 = 場面の HDR、t1 = 色調整の LUT か空、t2 = 場景の深度か空、t3 = 空）を描画へ束ねる。記述子は一フレームだけの
// 区画（RENDER3D::AllocateFrameTransientDescriptors）から取り、返さない。LUT が無くても補助表を必ず束ね、shader が
// 宣言する全レジスターを有効にしておく。
class ToneMappingInputs {
public:
    // sceneDepth は画面の保護を前の物の上へ透けさせないための場景の深度（t2）。無ければ nullptr。
    ToneMappingInputs(const GFX::Context& context, QuadDrawer& quad, RenderTarget2D& source, ID3D12Resource* gradingLut,
                      ID3D12Resource* sceneDepth);
    ToneMappingInputs(const ToneMappingInputs&) = delete;
    ToneMappingInputs& operator=(const ToneMappingInputs&) = delete;

    explicit operator bool() const noexcept { return static_cast<bool>(views_); }

private:
    RENDER3D::FrameTransientDescriptorSpan views_{};
};

} // namespace HIKARI::POST
