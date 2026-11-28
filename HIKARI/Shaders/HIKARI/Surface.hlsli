#ifndef HIKARI_SURFACE_HLSLI
#define HIKARI_SURFACE_HLSLI

// 模块の面（include/HIKARI/Project/RenderSurface.h の IRenderSurfaceExtension）の着色器の入口。
// 引擎が持つ root の束縛、面の常量、視点の値、几何通路の出力を、名前を固定して出す。光は HIKARI/Lighting.hlsli、
// 空と探針は HIKARI/Sky.hlsli、光線の問い合わせは HIKARI/RayScene.hlsli、水面の光学は HIKARI/Water.hlsli。
//
// 入口の名前（引擎が使う通路で初めて描く時に編む。RenderSurfaceRuntime）：
//   SurfaceVS（vs_6_6）か SurfaceMS（ms_6_6）  位置を作る（頂点の緩衝は無い。頂点番号と実例から作る）
//   SurfaceGeometryPS / SurfaceGeometryFeaturePS  深度の後の面の情報（HikariSurfacePackGeometry）
//   SurfaceForwardPS                           前向き不透明
//   SurfaceDepthAwarePS                        不透明の後、場面の深度を読みながら場面色へ事前乗算で混ぜる（水面など）
// 宏 HIKARI_BINDLESS_MESH_PASS=1 で編まれる（場面の資源は網格の通路の索引表から引く）。
#include "ShaderContext.hlsli"
#if defined(HIKARI_SHADER_CONTEXT) && HIKARI_SHADER_CONTEXT != HIKARI_SHADER_CONTEXT_SURFACE
#error "HIKARI/Surface.hlsli cannot share a shader with another binding-context header (see HIKARI/ShaderContext.hlsli)"
#endif
#define HIKARI_SHADER_CONTEXT HIKARI_SHADER_CONTEXT_SURFACE

#include "../Include/Forward/HIKARI_ForwardCommon.hlsli"
#include "../Include/Render3D/HIKARI_RenderGeometryInterface.hlsli"
#include "../Include/Surface/HIKARI_SurfacePartition.hlsli"
#include "../Include/Surface/HIKARI_SceneSurfaceContract.hlsli"
#include "../Include/Surface/HIKARI_ScreenSpaceGeometry.hlsli"

// ---- 模块の資源（RenderSurfaceDraw の instances と textures[]。引擎の root で t0..t8, space10）----
// 例：StructuredBuffer<MyInstance> gInstances : HIKARI_SURFACE_INSTANCES;
//     Texture2DArray<float> gHeight : HIKARI_SURFACE_TEXTURE_0;
#define HIKARI_SURFACE_INSTANCES register(t0, space10)
#define HIKARI_SURFACE_TEXTURE_0 register(t1, space10)
#define HIKARI_SURFACE_TEXTURE_1 register(t2, space10)
#define HIKARI_SURFACE_TEXTURE_2 register(t3, space10)
#define HIKARI_SURFACE_TEXTURE_3 register(t4, space10)
#define HIKARI_SURFACE_TEXTURE_4 register(t5, space10)
#define HIKARI_SURFACE_TEXTURE_5 register(t6, space10)
#define HIKARI_SURFACE_TEXTURE_6 register(t7, space10)
#define HIKARI_SURFACE_TEXTURE_7 register(t8, space10)

// ---- 面の常量（b3）：引擎の分の後に、模块の値（RenderSurfaceDraw::constants、128 バイトまで）を並べる ----
//   HIKARI_SURFACE_CONSTANTS_BEGIN
//       float gMyScale;
//       uint gMyFlags;
//   HIKARI_SURFACE_CONSTANTS_END
// HikariSurfaceViewProjection はこの描画の視投影（影の段ごとに違う）。HikariSurfacePass は RenderSurfacePass の番号。
#define HIKARI_SURFACE_CONSTANTS_BEGIN                                                                                 \
    cbuffer RenderSurfaceConstants : register(b3)                                                                      \
    {                                                                                                                  \
        float4x4 HikariSurfaceViewProjection;                                                                          \
        float3 HikariSurfaceCameraPosition;                                                                            \
        uint HikariSurfacePass;
#define HIKARI_SURFACE_CONSTANTS_END };

// ---- 引擎の標本器 ----
#define HIKARI_SAMPLER_LINEAR_WRAP gLinearWrap
#define HIKARI_SAMPLER_LINEAR_CLAMP gLinearClamp
#define HIKARI_SAMPLER_POINT_CLAMP gPointClamp

// ---- 視点（この視点の主相机。影の段でも主相机）----
float3 HikariViewCameraPosition() { return gCameraPos.xyz; }
// 面の点から相机へ向かう単位の向き。
float3 HikariViewDirection(float3 worldPosition) { return HikariCameraViewDirection(worldPosition); }
float4x4 HikariViewProjection() { return gViewProj; }
float4x4 HikariViewInverseProjection() { return gInvViewProj; }
// 経過時間（秒）。
float HikariViewTime() { return gTimeParams.x; }

// ---- 几何通路の出力（SurfaceGeometryPS / SurfaceGeometryFeaturePS）----
// 法線・粗さ・金属度を詰める（画面空間の追跡と光追の影が読む）。
float4 HikariSurfacePackGeometry(float3 normal, float roughness, float metallic)
{
    return HikariPackSceneSurface(normal, roughness, metallic);
}
// 近くの自分自身の影を SurfaceForwardPS で自分で求める面（地形の頂面など）は、金属度の代わりにこの印を入れる。
// 光追の影はこの面から HIKARI_SURFACE_OWN_NEAR_SHADOW_METERS より先でだけ遮る物を見る。
static const float HIKARI_SURFACE_OWN_NEAR_SHADOW_METALLIC = HIKARI_OWN_NEAR_SHADOW_METALLIC;
static const float HIKARI_SURFACE_OWN_NEAR_SHADOW_METERS = HIKARI_OWN_NEAR_SHADOW_METERS;
// SurfaceGeometryFeaturePS の出力。features と outlineStyle は後処理の部位の分類と描線の形（0 で何も無い）。
struct HikariSurfaceGeometryFeatureOutput
{
    float4 surface : SV_TARGET0;
    uint2 features : SV_TARGET1;
    float4 outlineStyle : SV_TARGET2;
};

// ---- 場面の深度（SurfaceDepthAwarePS だけで有効）----
uint2 HikariSceneDepthSize()
{
    uint width;
    uint height;
    gSceneDepthTex.GetDimensions(width, height);
    return uint2(width, height);
}
float HikariSceneDepthAt(int2 pixel) { return gSceneDepthTex.Load(int3(pixel, 0)).r; }
// 画面の uv と深度から世界の位置。空（深度が無い所）は偽。
bool HikariSceneWorldPosition(float2 uv, float depth, out float3 worldPosition)
{
    return HikariReconstructWorldPosition(uv, depth, gInvViewProj, worldPosition);
}

#endif
