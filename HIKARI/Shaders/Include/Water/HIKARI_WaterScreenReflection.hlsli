#ifndef HIKARI_WATER_SCREEN_REFLECTION_HLSLI
#define HIKARI_WATER_SCREEN_REFLECTION_HLSLI

// 水面の画面空間反射（引擎の水面 Render3D_WaterSurfacePS と、公开着色层 HIKARI/Water.hlsli を通した模块の水面が共用）。
// 前向きの視点の値（gScreenSpace*、gSceneColorTex など）を使うので、HIKARI_ForwardCommon.hlsli の後で include する。
#include "Include/Surface/HIKARI_ScreenSpaceReflectionTrace.hlsli"
#include "Include/Water/HIKARI_WaterOptics.hlsli"

// 水面は前向きの通路の中で全解像度に追跡する。全体の SSR（半解像度）より 1 画素あたりが重いため、同じ距離を
// 半分の歩数で覆い、交差の後の二分探索で詰める。
static const float HIKARI_WATER_SSR_STEP_FRACTION = 0.5f;

// 視点の SSR の設定から水面用の追跡の設定を作って追跡し、当たりを検査して前露出を外す（場面色は前露出済み）。
// reflectionGain はこの水面の反射の強さ。0 以下（反射の budget の gain が 0）か、この視点で深度の追跡が使えない時は
// 追跡しない（当たり無し）。
HikariScreenSpaceReflectionTraceResult HikariTraceWaterScreenSpaceReflection(float3 worldPosition, float3 normal,
                                                                             float roughness, float reflectionGain)
{
    HikariScreenSpaceReflectionTraceConfig config;
    config.valid = (gScreenSpaceTraceFlags & HIKARI_SCREEN_SPACE_DEPTH_TRACE_VALID) != 0u &&
                           gScreenSpaceReflectionParams0.x > 0.0f && HikariFiniteOr(reflectionGain, 0.0f) > 0.0f
                       ? 1u
                       : 0u;
    const float globalSteps = max(HikariFiniteOr(gScreenSpaceReflectionParams1.z, 0.0f), 0.0f);
    config.maxSteps = (uint)ceil(globalSteps * HIKARI_WATER_SSR_STEP_FRACTION);
    config.hzbMipCount = max(gScreenSpaceDepthPyramidMipCount, 1u);
    config.maxDistance = HikariFiniteOr(gScreenSpaceReflectionParams0.y, 0.0f);
    config.thickness = HikariFiniteOr(gScreenSpaceReflectionParams0.z, 0.0f);
    config.maxRoughness = HikariFiniteOr(gScreenSpaceReflectionParams0.w, 0.0f);
    config.stride = HikariFiniteOr(gScreenSpaceReflectionParams1.x, 1.0f) *
                    (globalSteps / max((float)config.maxSteps, 1.0f));
    config.edgeFade = HikariFiniteOr(gScreenSpaceReflectionParams1.y, 0.0f);
    HikariScreenSpaceReflectionTraceResult traced = HikariTraceScreenSpaceReflectionFromSurface(
        gSceneColorTex, gSceneDepthTex, gScreenSpaceDepthPyramid, gScreenSpacePackedSurface, gLinearClamp, gPointClamp,
        worldPosition, normal, roughness, gCameraPos.xyz, gViewProj, gInvViewProj, config);
    // 追跡結果は場面色（Pre-Exposure 済み）。書かれた値で検査してから絶対量へ戻す。
    if (traced.hit != 0u && HikariIsValidScreenSpaceReflectionRadiance(traced.radiance))
    {
        traced.radiance = HikariRemovePreExposure(traced.radiance, gViewExposure);
    }
    else
    {
        traced.hit = 0u;
    }
    return traced;
}

// 追跡の結果で環境の反射を置き換える（SSR → 探針・IBL → 空の順。外れた追跡は黒で置き換えない）。
float3 HikariResolveWaterReflection(float3 environment, HikariScreenSpaceReflectionTraceResult traced, float fresnel)
{
    return HikariWaterResolveSsrReplacement(environment, traced, fresnel,
                                            max(HikariFiniteOr(gScreenSpaceReflectionParams0.x, 0.0f), 0.0f));
}

#endif
