#ifndef HIKARI_SKY_HLSLI
#define HIKARI_SKY_HLSLI

// 模块の面が読む空と探針の拡散光（網格の段でも読める：草の組ごとの光など）。
#include "Surface.hlsli"
#include "../Include/Lighting/HIKARI_LightingProviderSampling.hlsli"

// 探針（動的 GI と焼き込み）の拡散光。rgb は反照率 1 の面の出射輝度、a は探針が覆う割合（1 未満の残りは空で埋める）。
// skyVisibility は空の見える割合。
float4 HikariProbeDiffuse(float3 worldPosition, float3 geometricNormal, float3 normal, float3 view,
                          out float skyVisibility)
{
    return HikariResolveLightProbeDiffuse(worldPosition, geometricNormal, normal, view, skyVisibility);
}

// 空からの拡散光（固定の環境光 + 天空の IBL、天空光の倍率を含む）。normal の向きから受ける分。
float3 HikariSkyDiffuse(float3 normal)
{
    return gAmbientColor.rgb * gAmbientIntensity + HikariEvaluateSkyDiffuseIrradiance(normal);
}

#endif
