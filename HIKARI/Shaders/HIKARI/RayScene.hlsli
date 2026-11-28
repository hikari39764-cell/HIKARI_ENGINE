#ifndef HIKARI_RAY_SCENE_HLSLI
#define HIKARI_RAY_SCENE_HLSLI

// 模块の面からの光線の問い合わせ（場面の光追の加速構造。模块の光追の代理も入っている）。
#include "Surface.hlsli"
#include "../Include/Surface/HIKARI_SurfaceRayScene.hlsli"

// この視点で光線の問い合わせが使えるか（機器と場面の設定）。偽の時に HikariRayOccluded を呼ばない。
bool HikariRaySceneAvailable() { return HikariSurfaceRaySceneValid(); }
// origin から direction へ [minDistance, maxDistance] の間に不透明な物があるか。
bool HikariRayOccluded(float3 origin, float3 direction, float minDistance, float maxDistance)
{
    return HikariSurfaceRayOccluded(origin, direction, minDistance, maxDistance);
}

#endif
