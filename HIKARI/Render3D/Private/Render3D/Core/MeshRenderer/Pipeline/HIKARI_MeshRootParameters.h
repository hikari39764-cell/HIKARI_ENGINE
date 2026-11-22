#pragma once

#include <d3d12.h>

namespace HIKARI::MESHRENDERER::ROOT_PARAM {

// MeshGraphics 根布局の引数の番号。根には視点ごとの定数（相机・光・影・空）、描画ごとの定数、増幅着色器が group・
// 簇ごとに読むもの（剔除の相机、可視範囲、面の GPU 場面と大量配置の代理、網格の可視性）を置く。それ以外の場面・
// 通路の資源（場面のテクスチャ、物体と材質の表、局所光、材質程序の塊、面の機能、変形の調色板、画面空間の追跡、
// 光線の影、海）は通路の索引表（PassResources、b13）が記述子の堆の番号で持つ（HIKARI_MeshPassResourceTable.h）。
// 簇の幾何の池は堆の決まった位置から直接引く（HIKARI_ClusterGeometryPool.hlsli）。材質テクスチャの池は表のまま。
// 増幅着色器の読みを索引表経由にすると「表の番号 → 記述子 → 中身」と一段か二段深くなり、実例が多く一つあたりの
// 簇が少ない場面で group ごとの待ちが積もる（2026-11-22、RTX 4060、TerrainKitLab の 10 万本の木：全部を索引表に
// 置いた版は増幅着色器を通る dispatch ごとに約 0.45 ms 遅かった）。

// Camera -> b0
constexpr UINT Camera = 0;
// Light -> b2
constexpr UINT Light = 1;
// ShadowCB -> b4
constexpr UINT ShadowCB = 2;
// SkyEnvironment -> b5
constexpr UINT SkyEnvironment = 3;
// 通路の資源の索引表 -> b13
constexpr UINT PassResources = 4;
// Mesh object data index -> b6
constexpr UINT ObjectIndex = 5;
// Mesh material data index -> b7
constexpr UINT MaterialIndex = 6;
// Surface GPU scene base index / mode -> b8
constexpr UINT SurfaceGpuSceneControl = 7;
// GPU-driven culling camera -> b9
constexpr UINT CullingCamera = 8;
// Meshlet visible range buffer -> t18
constexpr UINT MeshletVisibleRanges = 9;
// 面の GPU 場面（t17）と大量配置の代理（t0, space8）の 2 連続の表
constexpr UINT SurfaceGpuScene = 10;
// 網格の可視性の 4 連続の表：遮蔽深度（t19）、計数（u0, space8）、問い合わせ（b12）、前フレームの深度（t3, space8）
constexpr UINT MeshletVisibility = 11;
// 材質テクスチャプール -> t20[]
constexpr UINT TexturePool = 12;

constexpr UINT Count = TexturePool + 1;

// 蒙皮の頂点着色器の根だけが持つ枠：物体の定数（b1）と関節の調色板（b3）。調色板は間接描画の引数で描画ごとに替える。
constexpr UINT SkinnedObject = Count;
constexpr UINT SkinnedJointPalette = Count + 1;
constexpr UINT SkinnedCount = SkinnedJointPalette + 1;

// モジュールの面の根だけが持つ枠：模块の資源（t0, space10）、描画の定数（b3）、模块の貼り図の表（t1.., space10）、
// 場面の加速構造（t0, space11）。
constexpr UINT SurfaceModuleResources = Count;
constexpr UINT SurfaceModuleConstants = Count + 1;
constexpr UINT SurfaceModuleTextures = Count + 2;
constexpr UINT SurfaceRayScene = Count + 3;
constexpr UINT SurfaceExtensionCount = SurfaceRayScene + 1;

// Root descriptor は 2 DWORD、descriptor table は 1 DWORD（MeshGraphics 本体の根）。
constexpr UINT RootDescriptorCount = 7u;
constexpr UINT DescriptorTableCount = 3u;
constexpr UINT RootConstantDwordCount = 6u;
constexpr UINT DwordCost = RootDescriptorCount * 2u + DescriptorTableCount + RootConstantDwordCount;
static_assert(Count == 13u, "Update the mesh root-signature budget.");
static_assert(DwordCost == 23u);
static_assert(DwordCost <= 64u);

} // namespace HIKARI::MESHRENDERER::ROOT_PARAM
