#include "Include/Post/HIKARI_PostEffectInterface.hlsli"

// 柔光（泛光の前の場面色から作る、低い閾値で広い二つ目の泛光）を場面色へ合成する。
// 表示参照の明るさ c に柔光 d を c + d / (1 + c) で足す：暗い所はほぼそのまま足し、明るい所ほど足す量を減らす
// （柔光で白い面が飛ばず、明るい物のまわりの暗い所へ光がにじむ）。
// t0: 場面色（前露出済み HDR）、t1: 柔光の金字塔の一番上の段（半解像度、強さを掛けた後）
// gUser[0]: x 画面の読みやすさの保護の湾曲（泛光の合成と同じ値。負なら保護しない）、y 表示参照から場面色への倍率
Texture2D gSceneTex : register(t0);
Texture2D gDiffusionTex : register(t1);
SamplerState gSamp : register(s0);

float4 main(HikariPostEffectInput input) : SV_TARGET
{
    const float4 scene = gSceneTex.Load(int3(input.position.xy, 0));
    float3 diffusion = gDiffusionTex.SampleLevel(gSamp, input.uv, 0.0f).rgb;
    diffusion = all(isfinite(diffusion)) ? max(diffusion, 0.0f.xxx) : 0.0f.xxx;
    if (gUser[0].x >= 0.0f) {
        // 泛光の合成（QuadDrawer の加算の写し）と同じく、画面の保護の領域では 9 割減らす。
        uint width, height;
        gDiffusionTex.GetDimensions(width, height);
        float2 centered = input.uv * 2.0f - 1.0f;
        centered *= 1.0f + gUser[0].x * dot(centered, centered);
        diffusion *= 1.0f - .9f * HikariScreenReadability(centered * .5f + .5f, float2(width, height));
    }
    const float displayToScene = max(gUser[0].y, 1e-6f);
    const float3 display = max(scene.rgb, 0.0f.xxx) / displayToScene;
    return float4(scene.rgb + diffusion / (1.0f + display), scene.a);
}
