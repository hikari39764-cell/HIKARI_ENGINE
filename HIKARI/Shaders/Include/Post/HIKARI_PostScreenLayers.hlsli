#ifndef HIKARI_POST_SCREEN_LAYERS_HLSLI
#define HIKARI_POST_SCREEN_LAYERS_HLSLI

// Declare inputs:["ScreenLayers"] in the .hposteffect.
// 着色の類の屏幕深度层（RGBA16F、描画の解像度、時間方向に均していない）。通道 0〜3 = 層 0〜3 で一番手前の面の 1/視深度、
// 0 = その画素にその層の面が無い。どの類がどの層に書くかは類の登記が決める（CharacterKit の角色卡通は層 0 = 角色全体、
// 1 = 頭髪、2 = 顔）。主の視点と工具の預覧の視点がそれぞれ書く。層を書かなかった視点や帧では大きさ 0 の貼り図になって
// 全部 0 を読む。着色の類の側の HikariShadingScreenLayers（HIKARI/ShadingClass.hlsli）と同じ値を返す。
// 層はその帧の jitter（TAA・DLSS の画素以下のずらし）のまま描かれる。PreTemporal の pass では画面の色と同じずらし
// （gRasterJitterPixels）なので輪郭が合う。Scene・Display の pass では色だけが時間方向に均されているため、層の縁は
// 帧ごとに描画の画素で ±0.5 ほど揺れる（覆いの判定など粗い用途向き。縁を正確に使うなら PreTemporal に置く）。
Texture2D<float4> HikariPostScreenLayerTexture : register(t3);

// 画面の uv（左上 0、右下 1。範囲外は端の画素）で 4 層の視深度を読む（0 = 面が無い）。点で読む（補間しない）。
float4 HikariPostScreenLayers(float2 screenUv)
{
    uint width, height;
    HikariPostScreenLayerTexture.GetDimensions(width, height);
    if (width == 0u || height == 0u)
        return 0.0f.xxxx;
    const uint2 pixel = min(uint2(saturate(screenUv) * float2(width, height)), uint2(width - 1u, height - 1u));
    const float4 inverseDepth = HikariPostScreenLayerTexture.Load(int3(pixel, 0));
    return float4(inverseDepth.x > 0.0f ? 1.0f / inverseDepth.x : 0.0f,
        inverseDepth.y > 0.0f ? 1.0f / inverseDepth.y : 0.0f, inverseDepth.z > 0.0f ? 1.0f / inverseDepth.z : 0.0f,
        inverseDepth.w > 0.0f ? 1.0f / inverseDepth.w : 0.0f);
}

// layer（0〜3）の面の視深度（0 = 面が無い）。
float HikariPostScreenLayerDepth(uint layer, float2 screenUv)
{
    const float4 depths = HikariPostScreenLayers(screenUv);
    return layer == 0u ? depths.x : layer == 1u ? depths.y : layer == 2u ? depths.z : depths.w;
}

#endif
