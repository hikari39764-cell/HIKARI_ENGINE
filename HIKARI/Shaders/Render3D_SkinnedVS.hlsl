#define gFxUser0 gFxUser[0]
#include "Include/Render3D/HIKARI_RenderGeometryInterface.hlsli"
#include "Include/Surface/HIKARI_SurfaceTangentFrame.hlsli"
#include "Include/Surface/HIKARI_MaterialShell.hlsli"
#define gFxUser1 gFxUser[1]
#define gFxUser2 gFxUser[2]
#define gFxUser3 gFxUser[3]
#define gFxUser4 gFxUser[4]
#define gFxUser5 gFxUser[5]
#define gFxUser6 gFxUser[6]
#define gFxUser7 gFxUser[7]

#include "Include/Render3D/HIKARI_MeshCameraData.hlsli"

cbuffer ObjectCB : register(b1)
{
    float4x4 gWorld;
    float4x4 gNormalMatrix;
    float4 gBaseColor;
    uint gHasBaseColorTexture;
    uint gFxFlags;
    uint gMaterialFlags;
    float gAlphaCutoff;
    float4 gEmissiveFactor;
    uint gHasNormalTexture;
    float gNormalScale;
    float2 gNormalPadding;
    uint gReceiveShadow;
    float3 gShadowObjectPadding;
    float4 gFxUser[8];

};

#define MAX_JOINTS 128

cbuffer JointPaletteCB : register(b3)
{
    float4x4 gJointMatrices[MAX_JOINTS];
};

cbuffer MaterialIndexCB : register(b7)
{
    uint gMaterialDataIndex;
    uint3 gMaterialDataPadding;
};

#include "Include/HIKARI_SurfaceGpuScene.hlsli"
#include "Include/Forward/HIKARI_ForwardVertexMeta.hlsli"
#define HIKARI_MESH_MATERIAL_DATA_EXTERNAL_INDEX_CB 1
#include "Include/HIKARI_MeshMaterialData.hlsli"
#include "Include/Material/HIKARI_CharacterToonMaterial.hlsli"
#if defined(HIKARI_GEOMETRY_OUTLINE_VERTEX)
#include "Include/Features/HIKARI_GeometryOutlineVertex.hlsli"
#endif

struct VSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD1;
    float4 color0 : COLOR0;
    uint4 joints : JOINTS0;
    float4 weights : WEIGHTS0;
    uint instanceId : SV_InstanceID;
};

typedef HikariForwardVertexOutput VSOutput;

float4x4 ResolveJointMatrix(uint jointIndex)
{
    return gJointMatrices[min(jointIndex, MAX_JOINTS - 1)];
}

VSOutput main(VSInput input)
{
    VSOutput output;

    float4 localPos =
        mul(ResolveJointMatrix(input.joints.x), float4(input.position, 1.0f)) * input.weights.x +
        mul(ResolveJointMatrix(input.joints.y), float4(input.position, 1.0f)) * input.weights.y +
        mul(ResolveJointMatrix(input.joints.z), float4(input.position, 1.0f)) * input.weights.z +
        mul(ResolveJointMatrix(input.joints.w), float4(input.position, 1.0f)) * input.weights.w;

    float3 localNormal =
        mul((float3x3)ResolveJointMatrix(input.joints.x), input.normal) * input.weights.x +
        mul((float3x3)ResolveJointMatrix(input.joints.y), input.normal) * input.weights.y +
        mul((float3x3)ResolveJointMatrix(input.joints.z), input.normal) * input.weights.z +
        mul((float3x3)ResolveJointMatrix(input.joints.w), input.normal) * input.weights.w;

    float3 localTangent =
        mul((float3x3)ResolveJointMatrix(input.joints.x), input.tangent.xyz) * input.weights.x +
        mul((float3x3)ResolveJointMatrix(input.joints.y), input.tangent.xyz) * input.weights.y +
        mul((float3x3)ResolveJointMatrix(input.joints.z), input.tangent.xyz) * input.weights.z +
        mul((float3x3)ResolveJointMatrix(input.joints.w), input.tangent.xyz) * input.weights.w;

    float3 localCharacterRight =
        mul((float3x3)ResolveJointMatrix(input.joints.x), float3(1.0f, 0.0f, 0.0f)) * input.weights.x +
        mul((float3x3)ResolveJointMatrix(input.joints.y), float3(1.0f, 0.0f, 0.0f)) * input.weights.y +
        mul((float3x3)ResolveJointMatrix(input.joints.z), float3(1.0f, 0.0f, 0.0f)) * input.weights.z +
        mul((float3x3)ResolveJointMatrix(input.joints.w), float3(1.0f, 0.0f, 0.0f)) * input.weights.w;
    float3 localCharacterForward =
        mul((float3x3)ResolveJointMatrix(input.joints.x), float3(0.0f, 0.0f, 1.0f)) * input.weights.x +
        mul((float3x3)ResolveJointMatrix(input.joints.y), float3(0.0f, 0.0f, 1.0f)) * input.weights.y +
        mul((float3x3)ResolveJointMatrix(input.joints.z), float3(0.0f, 0.0f, 1.0f)) * input.weights.z +
        mul((float3x3)ResolveJointMatrix(input.joints.w), float3(0.0f, 0.0f, 1.0f)) * input.weights.w;

    float4x4 world = gWorld;
    float4x4 normalMatrix = gNormalMatrix;
    uint materialDataIndex = gMaterialDataIndex;
    uint receiveShadow = gReceiveShadow;
    uint surfaceGpuSceneIndex = 0u;
    uint surfaceMaterialProgramFlags = 0u;
    uint debugSurfaceId = 0u;
    uint debugDrawBucket = 0u;
    uint surfaceFeatureFlags = 0u;
    float shellThickness = 0.0f;
    float shellBoundsRadius = 0.0f;
    if (gUseSurfaceGpuScene != 0u)
    {
        surfaceGpuSceneIndex = HikariGetSurfaceGpuSceneAbsoluteIndex(input.instanceId);
        HikariSurfaceGpuSceneInstance instance =
            HikariGetSurfaceGpuSceneInstanceAt(surfaceGpuSceneIndex);
        world = instance.world;
        normalMatrix = instance.normalMatrix;
        materialDataIndex = instance.materialDataIndex;
        surfaceMaterialProgramFlags = instance.materialProgramFlags;
        receiveShadow =
            (instance.flags & HIKARI_SURFACE_GPU_SCENE_FLAG_RECEIVE_SHADOW) != 0u
                ? 1u
                : 0u;
        debugSurfaceId = instance.sourceSurfaceInstanceIndex;
        debugDrawBucket = instance.geometryBackend;
        surfaceFeatureFlags = instance.flags;
        shellThickness = instance.shellSettings.y;
        shellBoundsRadius = instance.boundsCenterRadius.w;
    }

    float4 worldPos = mul(world, float4(localPos.xyz, 1.0f));
    output.normalWS = normalize(mul((float3x3)normalMatrix, normalize(localNormal)));
    output.shellLayer = HikariShellLayer(input.instanceId,
        gUseSurfaceGpuScene != 0u ? gSurfaceGpuSceneShellLayerCount : 0u,
        asfloat(gSurfaceGpuSceneShellLodBits));
    worldPos.xyz += output.normalWS *
        (shellThickness * output.shellLayer.x * HikariShellPush(localPos.xyz, shellBoundsRadius));
    output.worldPosWS = worldPos.xyz;
#if defined(HIKARI_GEOMETRY_OUTLINE_VERTEX)
    output.position = HikariExpandGeometryOutlineVertex(
        worldPos,
        output.normalWS,
        materialDataIndex,
        surfaceMaterialProgramFlags);
#else
    output.position = mul(gViewProj, worldPos);
#endif
    output.tangentWS = HikariTransformSurfaceTangent(
        float4(localTangent, input.tangent.w), (float3x3)world);
    output.uv = input.uv0;
    output.uv1 = input.uv1;
    output.materialDataIndex = materialDataIndex;
    output.forwardMeta = HikariPackForwardVertexMeta(
        receiveShadow, debugDrawBucket, 0u, 0u);
    output.objectDataIndex = 0u;
    output.surfaceGpuSceneIndex = surfaceGpuSceneIndex;
    output.debugSurfaceId = debugSurfaceId;
    output.surfaceFeatureFlags = surfaceFeatureFlags;
    output.surfaceFeatureData = float3(localPos.xz, 0.0f);
    output.characterRightWS = normalize(
        mul((float3x3)world,
            dot(localCharacterRight, localCharacterRight) > 1.0e-6f
                ? localCharacterRight
                : float3(1.0f, 0.0f, 0.0f)));
    output.characterForwardWS = normalize(
        mul((float3x3)world,
            dot(localCharacterForward, localCharacterForward) > 1.0e-6f
                ? localCharacterForward
                : float3(0.0f, 0.0f, 1.0f)));
    // 頭の中心も頂点と同じ関節と重みで蒙皮する（網目の段の HikariApplyGpuDrivenSkinning と同じ）。
    const float4 faceCenter = float4(HikariLoadCharacterToonFaceCenter(
        HikariGetMeshMaterialData(materialDataIndex)), 1.0f);
    const float3 localCharacterCenter =
        mul(ResolveJointMatrix(input.joints.x), faceCenter).xyz * input.weights.x +
        mul(ResolveJointMatrix(input.joints.y), faceCenter).xyz * input.weights.y +
        mul(ResolveJointMatrix(input.joints.z), faceCenter).xyz * input.weights.z +
        mul(ResolveJointMatrix(input.joints.w), faceCenter).xyz * input.weights.w;
    output.characterCenterWS = mul(world, float4(localCharacterCenter, 1.0f)).xyz;
    // 環境の拡散光を頂点で読むのは mesh shader だけ（無効にして PS が逐画素で読む）。
    output.vertexGiDiffuse = 0.0f.xxxx;
    output.vertexGiAverage = 0.0f.xxxx;
    return output;
}
