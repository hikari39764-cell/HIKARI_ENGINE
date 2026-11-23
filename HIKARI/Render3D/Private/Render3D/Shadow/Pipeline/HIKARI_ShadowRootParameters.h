#pragma once

#include <d3d12.h>

namespace HIKARI::SHADOW::PIPELINE {

// 簇の幾何の池は記述子の堆から直接引く（HIKARI_ClusterGeometryPool.hlsli）。
inline constexpr UINT kShadowStaticRootParamCamera = 0;
inline constexpr UINT kShadowStaticRootParamObject = 1;
inline constexpr UINT kShadowStaticRootParamBaseColorTexture = 2;
inline constexpr UINT kShadowStaticRootParamMaterialData = 3;
inline constexpr UINT kShadowStaticRootParamSurfaceGpuScene = 4;
inline constexpr UINT kShadowStaticRootParamSurfaceGpuSceneControl = 5;
// 面の GPU 場面の制御（b8）の根定数の個数（MeshletDrawControlCB と同じ）。
inline constexpr UINT kShadowSurfaceGpuSceneControlConstantCount = 4;
inline constexpr UINT kShadowStaticRootParamMaterialIndex = 6;
inline constexpr UINT kShadowStaticRootParamObjectData = 7;
inline constexpr UINT kShadowStaticRootParamMeshletVisibleRanges = 8;
inline constexpr UINT kShadowStaticRootParamCullingCamera = 9;
inline constexpr UINT kShadowStaticRootParamDeformationPalettes = 10;
inline constexpr UINT kShadowStaticRootParamMaterialProgramParameters = 11;
inline constexpr UINT kShadowStaticRootParamMaterialProgramResources = 12;
inline constexpr UINT kShadowStaticRootParamMaterialCamera = 13;
inline constexpr UINT kShadowStaticRootParamTexturePool = 14;

} // namespace HIKARI::SHADOW::PIPELINE
