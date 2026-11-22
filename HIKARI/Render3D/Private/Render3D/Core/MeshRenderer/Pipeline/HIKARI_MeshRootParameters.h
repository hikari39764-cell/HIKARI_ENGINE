#pragma once

#include <d3d12.h>

namespace HIKARI::MESHRENDERER::ROOT_PARAM {

// MeshGraphics 根布局の引数の番号。場面・通路の資源（影、空、IBL、探針、SSAO、場面の深度と色、物体と材質の
// 表、面の GPU 場面、網格の可視性、画面空間の追跡、光線の影、海）は通路の索引表（PassResources、b13）が
// 記述子の堆の番号で持ち、根には置かない（HIKARI_MeshPassResourceTable.h）。

// Camera -> b0
constexpr UINT Camera = 0;
// GPU-driven culling camera -> b9
constexpr UINT CullingCamera = 1;
// Object -> b1
constexpr UINT Object = 2;
// Light -> b2
constexpr UINT Light = 3;
// ShadowCB -> b4
constexpr UINT ShadowCB = 4;
// SkyEnvironment -> b5
constexpr UINT SkyEnvironment = 5;
// 通路の資源の索引表 -> b13
constexpr UINT PassResources = 6;
// Mesh object data index -> b6
constexpr UINT ObjectIndex = 7;
// Mesh material data index -> b7
constexpr UINT MaterialIndex = 8;
// 材質テクスチャプール -> t20[]
constexpr UINT TexturePool = 9;
// Surface GPU scene base index / mode -> b8
constexpr UINT SurfaceGpuSceneControl = 10;
// Cluster geometry resource pool -> t0[], space1
constexpr UINT ClusterGeometryPool = 11;
// Meshlet visible range buffer -> t18
constexpr UINT MeshletVisibleRanges = 12;
// Mesh-shader deformation palettes -> t0, space3. The skinned VS/PS root signature
// overrides this same slot as the legacy b3 CBV during migration.
constexpr UINT JointPalette = 13;
// Per-view local light records -> t0, space5
constexpr UINT LocalLights = 14;
// Per-view clustered light headers -> t1, space5
constexpr UINT LocalLightClusterHeaders = 15;
// Per-view compact clustered light indices -> t2, space5
constexpr UINT LocalLightClusterIndices = 16;
// Fixed material-program float4 parameter blocks -> t0, space6
constexpr UINT MaterialProgramParameters = 17;
// Fixed material-program descriptor-index tables -> t1, space6
constexpr UINT MaterialProgramResources = 18;
// Water surface feature records -> t0, space7
constexpr UINT SurfaceFeatureData = 19;
// Surface feature float pool (water coverage) -> t1, space7
constexpr UINT SurfaceFeatureFloats = 20;

constexpr UINT Count = SurfaceFeatureFloats + 1;

// モジュールの面の root だけが持つ枠：場面の加速構造（t0, space11）。モジュールの面は JointPalette を
// 模块の資源の SRV（t0, space10）、MeshletVisibleRanges を描画の定数（b3）、ClusterGeometryPool を模块の
// 貼り図の表（t1.., space10）に使う。
constexpr UINT SurfaceExtensionRayScene = Count;
constexpr UINT SurfaceExtensionCount = SurfaceExtensionRayScene + 1;

// Root descriptor は 2 DWORD、descriptor table は 1 DWORD。
// Static/Skinned は JointPalette slot の型だけを置換し、同じ予算を使う。
constexpr UINT RootDescriptorCount = 16u;
constexpr UINT DescriptorTableCount = 2u;
constexpr UINT RootConstantDwordCount = 6u;
constexpr UINT DwordCost = RootDescriptorCount * 2u + DescriptorTableCount + RootConstantDwordCount;
static_assert(Count == 21u, "Update the mesh root-signature budget.");
static_assert(DwordCost == 40u);
static_assert(DwordCost <= 64u);

} // namespace HIKARI::MESHRENDERER::ROOT_PARAM
