#ifndef HIKARI_WATER_HLSLI
#define HIKARI_WATER_HLSLI

// 模块の水面（SurfaceDepthAwarePS）の光学：引擎の水面と同じフレネル、環境の反射、画面空間の反射。
#include "Lighting.hlsli"
#include "../Include/Water/HIKARI_WaterScreenReflection.hlsli"

// 水のフレネル（cosineIncident は法線と相机への向きの内積）。
float HikariWaterFresnel(float cosineIncident) { return HikariWaterResolveFresnel(cosineIncident, true); }
// 反射の向き（相机から来て法線で返る向き。退化した時は法線）。
float3 HikariWaterReflectionDirection(float3 view, float3 normal)
{
    return HikariSafeNormalize(reflect(-view, normal), normal);
}
// 環境の反射（探針・IBL の鏡面 ambientSpecular を水面用に整え、外れた所は空で埋める）。scatteringColor は水の色。
float3 HikariWaterEnvironmentReflection(float3 ambientSpecular, float3 reflectionDirection, float normalViewCosine,
                                        float fresnel, float roughness, float3 scatteringColor)
{
    return HikariWaterResolveEnvironmentFallback(ambientSpecular, reflectionDirection, normalViewCosine, fresnel,
                                                 roughness, 1.0f, scatteringColor);
}

// 画面空間の反射の追跡結果。中身は引擎の内部で、模块は HikariWaterResolveReflection へ渡すだけ。
struct HikariWaterScreenReflection
{
    HikariScreenSpaceReflectionTraceResult trace;
};
HikariWaterScreenReflection HikariWaterTraceScreenReflection(float3 worldPosition, float3 normal, float roughness)
{
    HikariWaterScreenReflection reflection;
    reflection.trace = HikariTraceWaterScreenSpaceReflection(worldPosition, normal, roughness, 1.0f);
    return reflection;
}
// 追跡が当たった所は画面の色、外れた所は environment（HikariWaterEnvironmentReflection の値）。
float3 HikariWaterResolveReflection(float3 environment, HikariWaterScreenReflection reflection, float fresnel)
{
    return HikariResolveWaterReflection(environment, reflection.trace, fresnel);
}

#endif
