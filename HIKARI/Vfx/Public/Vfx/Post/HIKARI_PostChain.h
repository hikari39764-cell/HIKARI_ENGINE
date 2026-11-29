#pragma once
#include <vector>
#include <string>

#include "RenderCore/Targets/HIKARI_RenderTarget2D.h"
#include "Vfx/Post/HIKARI_PostCommon.h"
#include "Gfx/HIKARI_GfxContext.h"
#include "RenderCore/Resources/HIKARI_RenderTextureView.h"

namespace HIKARI {
namespace POST {

class QuadDrawer;
class PostEffect;

class PostChain {
public:
    void Clear();
    void Add(PostEffect* effect);
    void UpdateContext(const GFX::Context& ctx);
    void SetDebugName(std::string name);
    std::string DumpState() const;

    bool HasAny() const { return !effects_.empty(); }
    // tempWidth/tempHeight を指定すると ping/pong をそのサイズで確保し、
    // 先頭エフェクトの描画がそのままダウンサンプルを兼ねる (bloom 用)。
    // 0 のときは src と同サイズ。sceneDepth（D32 を shader 読みの状態にした資源）は t1、surfaceFeatureMask（特性マスク）は
    // t2、screenLayers（着色の類の屏幕深度层）は t3 へ、それぞれ view の形式のまま渡す。どれかを渡すか bindAuxiliary の時は
    // t1〜t3 の表を必ず束ね、渡さない枠は空の記述子にする（着色器は大きさ 0 の貼り図として読み、値は 0）。
    RenderTarget2D* Execute(RenderTarget2D& src, QuadDrawer& quad, const CommonParams& params, int tempWidth = 0,
                            int tempHeight = 0, const RENDER3D::RenderTextureView* surfaceFeatureMask = nullptr,
                            ID3D12Resource* sceneDepth = nullptr,
                            const RENDER3D::RenderTextureView* screenLayers = nullptr, bool bindAuxiliary = false);
    RenderTarget2D* GetPing() { return &ping_; }

    void Finalize();

private:
    bool EnsureTempSize(int w, int h);

private:
    std::vector<PostEffect*> effects_;

    RenderTarget2D ping_{};
    RenderTarget2D pong_{};
    bool tempsInitialized_ = false;
    std::string debugName_ = "PostChain";
    GFX::Context context_{};
};

} // namespace POST
} // namespace HIKARI
