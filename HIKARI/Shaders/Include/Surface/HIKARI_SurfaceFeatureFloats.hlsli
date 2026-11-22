#ifndef HIKARI_SURFACE_FEATURE_FLOATS_INCLUDED
#define HIKARI_SURFACE_FEATURE_FLOATS_INCLUDED

// 水面 coverage などの面の field を並べる単一 float pool。offset 0 は 4 個の zero を指す neutral 値。
// 網格の通路の索引表から引く（MeshGraphics の程序と模块表面だけが含む）。
#include "Include/Render3D/HIKARI_MeshPassResources.hlsli"
#if !defined(HIKARI_BINDLESS_MESH_PASS)
#error HIKARI_SurfaceFeatureFloats.hlsli は網格の通路の索引表（HIKARI_BINDLESS_MESH_PASS）で編む。
#endif
HIKARI_MESH_PASS_RESOURCE(StructuredBuffer<float>, HikariMeshPassSurfaceFeatureFloats, surfaceFeatureFloats)
#define gSurfaceFeatureFloats HikariMeshPassSurfaceFeatureFloats()

// 正方形格子 (gridResolution+1)^2 の field を uv で双線形サンプルする。
// uv は [0,1] へ丸め、端は外側の頂点を繰り返す。
struct HikariSurfaceFeatureCorners
{
    uint i00;
    uint i10;
    uint i01;
    uint i11;
    float2 t;
};

HikariSurfaceFeatureCorners HikariResolveSurfaceFeatureCorners(
    uint gridResolution,
    float2 uv)
{
    const float2 f = saturate(uv) * (float)gridResolution;
    const uint x0 = min((uint)f.x, gridResolution);
    const uint y0 = min((uint)f.y, gridResolution);
    const uint x1 = min(x0 + 1u, gridResolution);
    const uint y1 = min(y0 + 1u, gridResolution);
    const uint stride = gridResolution + 1u;
    HikariSurfaceFeatureCorners corners;
    corners.i00 = y0 * stride + x0;
    corners.i10 = y0 * stride + x1;
    corners.i01 = y1 * stride + x0;
    corners.i11 = y1 * stride + x1;
    corners.t = f - float2((float)x0, (float)y0);
    return corners;
}

float HikariSampleSurfaceFeatureField(
    uint offset,
    uint gridResolution,
    float2 uv)
{
    const HikariSurfaceFeatureCorners c =
        HikariResolveSurfaceFeatureCorners(gridResolution, uv);
    return lerp(
        lerp(gSurfaceFeatureFloats[offset + c.i00], gSurfaceFeatureFloats[offset + c.i10], c.t.x),
        lerp(gSurfaceFeatureFloats[offset + c.i01], gSurfaceFeatureFloats[offset + c.i11], c.t.x),
        c.t.y);
}

#endif
