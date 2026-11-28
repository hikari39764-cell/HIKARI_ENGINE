#ifndef HIKARI_SHADING_CLASS_FRAME_INCLUDED
#define HIKARI_SHADING_CLASS_FRAME_INCLUDED

// 着色の類（HIKARI/ShadingClass.hlsli）が画素ごとに読む引擎の値。前向きの PS（Render3D_StaticPS）が類の関数
// HikariShadeClass を呼ぶ前に HikariBeginShadingClassFrame で書く（gVertexGiDiffuse と同じく画素の static）。
// 公开の头の関数だけがここを読み、類の原文からは名前が見えない。
#include "Include/Forward/HIKARI_ForwardCommon.hlsli"
#include "Include/Render3D/HIKARI_RenderGeometryInterface.hlsli"
#include "Include/Surface/HIKARI_SurfacePartition.hlsli"
#include "Include/Material/HIKARI_MaterialProgramData.hlsli"
#include "Include/Forward/HIKARI_AmbientIblCommon.hlsli"
#include "Include/Lighting/HIKARI_LocalLightTextures.hlsli"

struct HikariShadingClassFrame
{
    HikariMeshMaterialData material;
    float3 worldPosition;
    float3 view;
    float2 pixelPosition;
    float3 geometricNormal; // 裏返さない幾何の法線（局所光の影図を引く）
    uint receiveShadow;
    float3 sunDirection;
    float3 sunRadiance;     // 雲と烟の影を含み、影図の影を含まない
    float sunVisibility;    // 影図・接触影・光追の影
    float3 ambientDiffuse;  // 基本色と遮蔽を含む環境の拡散光
    float3 ambientSpecular;
    float4 lightmap;
    float lightmapWeight;
    bool lightProbes;
    float3 characterRight;
    float3 characterForward;
    float3 anchor;
    uint objectDataIndex;      // 物体の行列を引く（HikariGetMeshObjectDataForPixel）
    uint surfaceGpuSceneIndex;
    float2 uv;                 // 頂点の UV（材質の UV の変換の前）
    float2 uv1;
};

static HikariShadingClassFrame gHikariShadingClassFrame;

// 材質の貼り図（前向きは SRV の池から引く）を mip を決めて引く・大きさを読む。
float4 HikariShadingClassSampleLevel(uint descriptorIndex, SamplerState samplerState, float2 uv, float lod,
    float4 fallbackValue)
{
    if (!HikariHasMaterialTexture(descriptorIndex))
        return fallbackValue;
    return gMaterialTexturePool[NonUniformResourceIndex(descriptorIndex)].SampleLevel(samplerState, uv, lod);
}
float2 HikariShadingClassTextureSize(uint descriptorIndex)
{
    if (!HikariHasMaterialTexture(descriptorIndex))
        return 0.0f.xx;
    uint width;
    uint height;
    uint levels;
    gMaterialTexturePool[NonUniformResourceIndex(descriptorIndex)].GetDimensions(0u, width, height, levels);
    return float2(width, height);
}

void HikariBeginShadingClassFrame(HikariShadingClassFrame frame)
{
    gHikariShadingClassFrame = frame;
}

#endif
