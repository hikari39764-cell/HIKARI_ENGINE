#pragma once

#include <d3d12.h>

namespace HIKARI::MESHRENDERER::ROOT_PARAM {

// MeshGraphics 根布局の引数の番号。根には視点ごとの定数（相机・光・影・空）と描画ごとの定数、二つの大きな記述子の
// 表だけを置く。それ以外の場面・通路の資源（場面のテクスチャ、物体と材質の表、面の GPU 場面、局所光、材質程序の
// 塊、面の機能、網格の可視性と可視範囲、変形の調色板、剔除の相机、画面空間の追跡、光線の影、海）は通路の索引表
// （PassResources、b13）が記述子の堆の番号で持つ（HIKARI_MeshPassResourceTable.h）。

// Camera -> b0
constexpr UINT Camera = 0;
// Object -> b1（蒙皮の頂点着色器だけが読む）
constexpr UINT Object = 1;
// Light -> b2
constexpr UINT Light = 2;
// ShadowCB -> b4
constexpr UINT ShadowCB = 3;
// SkyEnvironment -> b5
constexpr UINT SkyEnvironment = 4;
// 通路の資源の索引表 -> b13
constexpr UINT PassResources = 5;
// Mesh object data index -> b6
constexpr UINT ObjectIndex = 6;
// Mesh material data index -> b7
constexpr UINT MaterialIndex = 7;
// 材質テクスチャプール -> t20[]
constexpr UINT TexturePool = 8;
// Surface GPU scene base index / mode -> b8
constexpr UINT SurfaceGpuSceneControl = 9;
// Cluster geometry resource pool -> t0[], space1
constexpr UINT ClusterGeometryPool = 10;

constexpr UINT Count = ClusterGeometryPool + 1;

// 蒙皮の頂点着色器の根だけが持つ枠：関節の調色板（b3）。間接描画の引数で描画ごとに替える。
constexpr UINT SkinnedJointPalette = Count;
constexpr UINT SkinnedCount = SkinnedJointPalette + 1;

// モジュールの面の根だけが持つ枠：模块の資源（t0, space10）、描画の定数（b3）、模块の貼り図の表（t1.., space10）、
// 場面の加速構造（t0, space11）。
constexpr UINT SurfaceModuleResources = Count;
constexpr UINT SurfaceModuleConstants = Count + 1;
constexpr UINT SurfaceModuleTextures = Count + 2;
constexpr UINT SurfaceRayScene = Count + 3;
constexpr UINT SurfaceExtensionCount = SurfaceRayScene + 1;

// Root descriptor は 2 DWORD、descriptor table は 1 DWORD（MeshGraphics 本体の根）。
constexpr UINT RootDescriptorCount = 6u;
constexpr UINT DescriptorTableCount = 2u;
constexpr UINT RootConstantDwordCount = 6u;
constexpr UINT DwordCost = RootDescriptorCount * 2u + DescriptorTableCount + RootConstantDwordCount;
static_assert(Count == 11u, "Update the mesh root-signature budget.");
static_assert(DwordCost == 20u);
static_assert(DwordCost <= 64u);

} // namespace HIKARI::MESHRENDERER::ROOT_PARAM
