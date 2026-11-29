#pragma once
#include <array>
#include <cstdint>
#include <string_view>
#include <memory>
#include <vector>
#include <wrl.h>
#include <d3d12.h>
#include <DirectXMath.h>
#include "RenderContracts/Shader/HIKARI_ShaderAssetResolver.h"
#include "Vfx/Post/HIKARI_PostTypes.h"
#include "Vfx/Post/HIKARI_PostCommon.h"
#include "Gfx/HIKARI_GfxContext.h"

namespace HIKARI {
class AssetRegistry;
namespace POST {

class QuadDrawer;

class PostEffect {
public:
    PostEffect();
    ~PostEffect();
    static void UpdateContext(const GFX::Context& ctx);

    // 項目の着色器は effect が宣言した入力だけを使える（sceneDepth = t1、surfaceFeatureMask = t2、screenLayers = t3）。
    // 引擎の着色器（effect なし）は問わない。
    bool LoadPixelShader(const PostEffectPass& pass, const AssetRegistry* registry = nullptr,
                         const PostEffectDefinition* effect = nullptr);

    void ApplyCommonParams(const CommonParams& p);

    void SetTime(float t);

    bool BindAndDraw(QuadDrawer& drawer, bool additive = false);
    // 同じ定数で、矩形ごとに切り抜きを絞って描く（一フレームの定数の枠は一つだけ使う）。視口は呼び手のまま。
    // 描いた後の切り抜きは最後の矩形のままなので、呼び手が戻す。rects が空なら何もしない。
    bool BindAndDrawScissored(QuadDrawer& drawer, const std::vector<D3D12_RECT>& rects, bool additive = false);
    // 全ての後処理の効果が共有する、フレームの枠ごとの定数の upload を手放す（後処理の終了時）。次に描く時に作り直す。
    static void ReleaseSharedConstants();

private:
    // 定数を共有の upload（フレームの枠ごと、描くたびに 256 byte 揃えで割り当て、足りなければ頁を足す）へ書き、描き方と
    // 定数を四角の描き手へ結ぶ。一フレームに描ける回数に上限は無い。
    bool BindConstants(QuadDrawer& drawer, bool additive);

private:
    static GFX::Context context_;
    ASSETS::SHADER::ShaderAssetEntryLease psLease_{};

    CommonParams params_{};
};

bool BuildPostEffectPasses(const PostEffectDefinition& definition, const AssetRegistry* registry,
                           std::vector<std::unique_ptr<PostEffect>>& passes);

} // namespace POST
} // namespace HIKARI
