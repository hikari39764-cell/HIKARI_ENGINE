#ifndef HIKARI_LIGHTING_HLSLI
#define HIKARI_LIGHTING_HLSLI

// 模块の面の光（引擎の前向き標準 PBR と同じ光の経路の部品）。二つに分かれる：
//   光の問い合わせ：太陽の向き・輝度・雲の影、影図と接触影、光追の影、近場の遮蔽（SSAO）、霧
//   PBR の求値：着色の文脈（HikariPbrSurface）を作り、環境・太陽・局所光の拡散と鏡面（HikariLightLobes）を得る
// 合わせ方（影をどう掛けるか、どの順で足すか）は模块が決める。最後に HikariOutputRadiance で出力の露出へ写す。
#include "Surface.hlsli"
#include "../Include/Forward/HIKARI_AmbientIblCommon.hlsli"
#include "../Include/Lighting/HIKARI_SurfaceDirectLighting.hlsli"
#include "../Include/Forward/HIKARI_ContactShadow.hlsli"
#include "../Include/Forward/HIKARI_ForwardMaterialInputs.hlsli"

// ---- PBR の求値 ----
// 着色の文脈。中身は引擎の内部で、模块は値を読まない（作って求値の関数へ渡すだけ）。
struct HikariPbrSurface
{
    HikariPbrShadingContext context;
};
struct HikariLightLobes
{
    float3 diffuse;
    float3 specular;
};

// 誘電体・金属の標準 PBR（鏡面の色と強さは標準の 1）。normal は細部を含む着色の法線、view は面から相机への向き。
HikariPbrSurface HikariBuildPbrSurface(float3 baseColor, float metallic, float roughness, float3 normal, float3 view)
{
    HikariPbrSurface surface;
    surface.context =
        HikariBuildForwardPbrShadingContext(baseColor, metallic, roughness, 1.0f.xxx, 1.0f, normal, view);
    return surface;
}

// 環境（探針・IBL・空）。occlusion は面の AO、nearField は HikariNearFieldLighting の値、geometricNormal は探針を
// 読む向き。
HikariLightLobes HikariEvaluateAmbientLobes(HikariPbrSurface surface, float occlusion, float4 nearField,
                                            float3 worldPosition, float3 geometricNormal)
{
    const HikariAmbientIblLobes lobes = HikariEvaluateAmbientIblLobes(
        surface.context, occlusion, nearField, worldPosition, geometricNormal, 0.0f.xxxx, 0.0f);
    HikariLightLobes result;
    result.diffuse = lobes.diffuse;
    result.specular = lobes.specular;
    return result;
}

// 太陽（方向光）。radiance は HikariSunRadiance の値（影は掛かっていない。模块が掛ける）。
HikariLightLobes HikariEvaluateSunLobes(HikariPbrSurface surface, float3 lightDirection, float3 radiance)
{
    const HikariDirectPbrLobes lobes =
        HikariEvaluateDirectionalPbrLobes(surface.context, lightDirection, radiance, gDirectionalDir.w);
    HikariLightLobes result;
    result.diffuse = lobes.diffuse;
    result.specular = lobes.specular;
    return result;
}

// 局所光（点光・聚光、影を含む）。pixelPosition は SV_POSITION.xy。
HikariLightLobes HikariEvaluateLocalLightLobes(HikariPbrSurface surface, float3 worldPosition, float2 pixelPosition,
                                               float3 geometricNormal)
{
    const HikariDirectPbrLobes lobes =
        AccumulateLocalLightPbrLobes(surface.context, worldPosition, pixelPosition, geometricNormal, 1u);
    HikariLightLobes result;
    result.diffuse = lobes.diffuse;
    result.specular = lobes.specular;
    return result;
}

// ---- 光の問い合わせ ----
// 面から太陽へ向かう単位の向き。
float3 HikariSunDirection() { return normalize(-gDirectionalDir.xyz); }
// 太陽の円盤の大きさ：sin²(角半径 / 2)。
float HikariSunDiscSine2() { return gDirectionalDir.w; }
// 太陽の輝度（色 × 強さ × 雲と流体の烟の影）。影図・光追の影は含まない。
float3 HikariSunRadiance(float3 worldPosition)
{
    return gDirectionalColor.rgb * (gDirectionalIntensity * HikariForwardCloudSolarVisibility(worldPosition));
}
// 雲の影だけを掛けた太陽の輝度（流体の烟の影を含まない）。
float3 HikariSunRadianceUnderClouds(float3 worldPosition)
{
    const float cloud = HikariSampleCloudSolarVisibility(
        gMaterialTexturePool[HikariSolarVisibilityDescriptor(gCloudSolarVisibility)], gCloudSolarVisibility,
        worldPosition);
    return gDirectionalColor.rgb * (gDirectionalIntensity * cloud);
}
// 太陽の影が有効か（場面の設定）。
bool HikariSunShadowsEnabled() { return gShadowEnabled != 0u; }
// 影図での太陽の見え方。
float HikariSunShadowMapVisibility(float3 worldPosition, float3 geometricNormal)
{
    return SampleDirectionalVisibility(worldPosition, geometricNormal, 1u);
}
// 画面空間の接触影。
float HikariContactShadowVisibility(float3 worldPosition, float3 geometricNormal, float2 pixelPosition)
{
    return HikariContactShadow(worldPosition, geometricNormal, pixelPosition, 1u);
}
// 光追の太陽の影がこの視点で使えるか。使える時は影図と接触影の代わりに HikariRayTracedSunShadow を読む。
bool HikariRayTracedSunShadowAvailable()
{
    return (gScreenSpaceTraceFlags & HIKARI_SCREEN_SPACE_RAY_SHADOW_VALID) != 0u && gShadowEnabled != 0u;
}
float HikariRayTracedSunShadow(int2 pixel) { return gRayTracedShadow.Load(int3(pixel, 0)); }
// 近場の遮蔽と照り返し（SSAO の結果。rgb は照り返し E/pi、a は見える割合）。無効なら (0, 0, 0, 1)。
float4 HikariNearFieldLighting(int2 pixel)
{
    float4 nearField = float4(0.0f, 0.0f, 0.0f, 1.0f);
    if (gSsaoEnabled > 0.5f)
    {
        nearField = gSsaoTex.Load(int3(pixel, 0));
        nearField.rgb = HikariRemovePreExposure(max(nearField.rgb, 0.0f.xxx), gViewExposure);
    }
    return nearField;
}
// 霧を掛ける。
float3 HikariApplyFog(float3 color, float3 worldPosition) { return ApplyFog(color, worldPosition); }
// 霧の掛かり具合（0..1。霧が無効なら 0）と霧の色。頂点や網格の段で一度求めて画素で混ぜる時に使う。
float HikariFogAmount(float3 worldPosition)
{
    return gFogParams.x < 0.5f ? 0.0f : HikariForwardFogFactor(worldPosition);
}
float3 HikariFogColor() { return gFogColorDensity.rgb; }

// ---- 出力と診断 ----
// 線形の輝度を、この視点の出力（前露出済み）へ写す。
float4 HikariOutputRadiance(float4 color) { return HikariPreExposeView(color); }
// 編集器の診断表示。HikariDebugView() が下のどれかなら、その成分だけを HikariOutputRadiance で返す。
uint HikariDebugView() { return gDebugView; }
static const uint HIKARI_SURFACE_DEBUG_NEUTRAL_CLAY = HIKARI_DEBUG_VIEW_NEUTRAL_CLAY;
static const uint HIKARI_SURFACE_DEBUG_DIRECT_DIFFUSE = HIKARI_DEBUG_VIEW_DIRECT_DIFFUSE;
static const uint HIKARI_SURFACE_DEBUG_DIRECTIONAL_SPECULAR = HIKARI_DEBUG_VIEW_DIRECTIONAL_SPECULAR;
static const uint HIKARI_SURFACE_DEBUG_LOCAL_SPECULAR = HIKARI_DEBUG_VIEW_LOCAL_SPECULAR;
static const uint HIKARI_SURFACE_DEBUG_INDIRECT_DIFFUSE = HIKARI_DEBUG_VIEW_INDIRECT_DIFFUSE;
static const uint HIKARI_SURFACE_DEBUG_INDIRECT_SPECULAR = HIKARI_DEBUG_VIEW_INDIRECT_SPECULAR;

#endif
