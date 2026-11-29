#include "Include/Post/HIKARI_PostEffectInterface.hlsli"
#include "Include/Post/HIKARI_PostScreenLayers.hlsli"
#include "Include/Color/HIKARI_Luminance.hlsli"

// Bloom のピラミッドの一段を作る 13 点の縮小（Jimenez 2014）。双線形の 13 回の取得で 4x4 texel を重なり付きで
// 平均し、段を重ねても格子や角張った光の輪にならない。
// 先頭の段だけが閾値と上限を掛け、明るさで重みを下げる Karis 平均で明るい 1 点が点滅する光の輪になるのを防ぐ。
// gUser[0]: x 閾値（表示の明るさ、0 で全体）、y 先頭の段で掛ける明るさ、z 1 なら先頭の段、w 屏幕深度层 0 の画素の割合
// gUser[1]: xy 入力の texel、z 表示から場面色（Pre-Exposure 済み）へ戻す P/E、w 1 なら t3 に屏幕深度层がある（先頭の段）
// gUser[2]: x 1 なら閾値を超えた画素の色をそのまま使う（引かない。柔光）。判定は元の画素ごと（平均した後に判定すると、
//           灯泡のような数画素の光が平均で薄まり閾値を越えない）：先頭の段は出力の画素の下の 2x2 の画素を Gather して
//           一つずつ判定し平均する（three.js の UnrealBloom と同じく逐画素の高域通過の後に縮小。13 点と Karis 平均は使わない）。
Texture2D gSourceTex : register(t0);
// 着色の類の屏幕深度层は HikariPostScreenLayerTexture（t3）。層 0 に面がある画素は泛光へ gUser[0].w だけ入る。
SamplerState gSamp : register(s0);

// 表示の明るさでこれを超える値（太陽の円盤など）は止める。
static const float kMaximumDisplayRadiance = 4096.0f;

float3 SampleSource(float2 uv)
{
    float3 color = gSourceTex.SampleLevel(gSamp, uv, 0.0f).rgb;
    if (gUser[1].w > 0.5f)
    {
        // 層の縁は双線形で混ざる（角色の輪郭で泛光が段にならない）。
        const float covered = HikariPostScreenLayerTexture.SampleLevel(gSamp, uv, 0.0f).r > 0.0f ? 1.0f : 0.0f;
        color *= lerp(1.0f, saturate(gUser[0].w), covered);
    }
    return all(isfinite(color)) ? max(color, 0.0f.xxx) : 0.0f.xxx;
}

float3 ClampPeak(float3 color, float displayToScene)
{
    const float peak = max(max(color.r, color.g), color.b);
    const float limit = kMaximumDisplayRadiance * displayToScene;
    return peak > limit ? color * (limit / peak) : color;
}

// 閾値遮罩：この点の双線形の足場（texel の角にある点では 2x2 の画素）を画素ごとに判定して平均する。
float3 SampleMasked(float2 uv, float threshold, float width, float displayToScene)
{
    const float4 r = gSourceTex.GatherRed(gSamp, uv);
    const float4 g = gSourceTex.GatherGreen(gSamp, uv);
    const float4 b = gSourceTex.GatherBlue(gSamp, uv);
    float4 layerScale = 1.0f.xxxx;
    if (gUser[1].w > 0.5f)
    {
        const float4 layer = HikariPostScreenLayerTexture.GatherRed(gSamp, uv);
        layerScale = lerp(1.0f.xxxx, saturate(gUser[0].w).xxxx, float4(layer > 0.0f.xxxx));
    }
    float3 sum = 0.0f.xxx;
    [unroll] for (uint index = 0u; index < 4u; ++index)
    {
        float3 color = float3(r[index], g[index], b[index]) * layerScale[index];
        color = all(isfinite(color)) ? max(color, 0.0f.xxx) : 0.0f.xxx;
        color = ClampPeak(color, displayToScene);
        sum += color * smoothstep(threshold, threshold + width, HikariLuminance(color));
    }
    return sum * 0.25f;
}

float3 Prefilter(float3 color, float displayToScene)
{
    color = ClampPeak(color, displayToScene);
    const float threshold = max(gUser[0].x, 0.0f) * displayToScene;
    if (threshold <= 0.0f)
    {
        return color;
    }
    const float luminance = HikariLuminance(color);
    // 閾値の前後を半分の幅でなめらかにつなぐ。
    const float knee = threshold * 0.5f;
    float soft = clamp(luminance - threshold + knee, 0.0f, 2.0f * knee);
    soft = soft * soft / (4.0f * knee + 1.0e-4f);
    return color * (max(luminance - threshold, soft) / max(luminance, 1.0e-4f));
}

float4 main(HikariPostEffectInput input) : SV_TARGET
{
    const float2 t = gUser[1].xy;
    const float2 uv = input.uv;
    const float displayToScene = max(gUser[1].z, 1.0e-8f);
    const float threshold = max(gUser[0].x, 0.0f) * displayToScene;
    // 閾値遮罩は先頭の段で閾値がある時だけ。出力の画素の中心は入力の 2x2 の画素の角にある。
    if (gUser[0].z > 0.5f && gUser[2].x > 0.5f && threshold > 0.0f)
    {
        const float3 masked = SampleMasked(uv, threshold, 0.01f * displayToScene, displayToScene);
        return float4(masked * max(gUser[0].y, 0.0f), 0.0f);
    }
    static const float2 kOffsets[13] = {
        float2(-2.0f, -2.0f), float2(0.0f, -2.0f), float2(2.0f, -2.0f), float2(-2.0f, 0.0f), float2(0.0f, 0.0f),
        float2(2.0f, 0.0f),   float2(-2.0f, 2.0f), float2(0.0f, 2.0f),  float2(2.0f, 2.0f),  float2(-1.0f, -1.0f),
        float2(1.0f, -1.0f),  float2(-1.0f, 1.0f), float2(1.0f, 1.0f),
    };
    float3 taps[13];
    [unroll] for (uint tap = 0u; tap < 13u; ++tap)
    {
        taps[tap] = SampleSource(uv + t * kOffsets[tap]);
    }
    const float3 a = taps[0];
    const float3 b = taps[1];
    const float3 c = taps[2];
    const float3 d = taps[3];
    const float3 e = taps[4];
    const float3 f = taps[5];
    const float3 g = taps[6];
    const float3 h = taps[7];
    const float3 i = taps[8];
    const float3 j = taps[9];
    const float3 k = taps[10];
    const float3 l = taps[11];
    const float3 m = taps[12];
    // 中央の箱（重み 0.5）と四隅の箱（各 0.125）。
    const float3 boxes[5] = {
        (j + k + l + m) * 0.25f,
        (a + b + d + e) * 0.25f,
        (b + c + e + f) * 0.25f,
        (d + e + g + h) * 0.25f,
        (e + f + h + i) * 0.25f,
    };
    static const float kBoxWeights[5] = {0.5f, 0.125f, 0.125f, 0.125f, 0.125f};
    if (gUser[0].z <= 0.5f)
    {
        float3 sum = 0.0f.xxx;
        [unroll] for (uint index = 0u; index < 5u; ++index)
        {
            sum += boxes[index] * kBoxWeights[index];
        }
        return float4(sum, 0.0f);
    }
    float3 sum = 0.0f.xxx;
    float weightSum = 0.0f;
    [unroll] for (uint index = 0u; index < 5u; ++index)
    {
        const float3 box = Prefilter(boxes[index], displayToScene);
        const float weight = kBoxWeights[index] / (1.0f + HikariLuminance(box) / displayToScene);
        sum += box * weight;
        weightSum += weight;
    }
    return float4(sum / max(weightSum, 1.0e-8f) * max(gUser[0].y, 0.0f), 0.0f);
}
