#ifndef HIKARI_GPU_DRIVEN_SKINNING_INCLUDED
#define HIKARI_GPU_DRIVEN_SKINNING_INCLUDED

// One upload-buffer arena is shared by all mesh-shader passes. Each GPU-scene
// instance owns a byte offset/count, so a single DispatchMesh can animate many
// independent skeletons without per-draw root-CBV changes.
// 面の塊は [関節行列 × jointPaletteMatrixCount][形態目標の重みの塊]。重みの塊は uint の列で
// [形態目標の表面の数 n][表面ごとの（重みの byte 位置、目標の数）× n][重み …]（位置は塊の先頭から。
// C++ は GpuScenePoseBuilder::BuildMorphWeightBlock）。
#include "Include/Render3D/HIKARI_MeshPassResources.hlsli"
#if defined(HIKARI_BINDLESS_MESH_PASS)
HIKARI_MESH_PASS_RESOURCE(ByteAddressBuffer, HikariMeshPassDeformationPalettes, deformationPalettes)
#define gGpuDeformationPalettes HikariMeshPassDeformationPalettes()
#else
ByteAddressBuffer gGpuDeformationPalettes : register(t0, space3);
#endif

float4x4 HikariLoadGpuDeformationMatrix(uint byteOffset)
{
    float4 c0 = asfloat(gGpuDeformationPalettes.Load4(byteOffset + 0u));
    float4 c1 = asfloat(gGpuDeformationPalettes.Load4(byteOffset + 16u));
    float4 c2 = asfloat(gGpuDeformationPalettes.Load4(byteOffset + 32u));
    float4 c3 = asfloat(gGpuDeformationPalettes.Load4(byteOffset + 48u));
    return float4x4(
        c0.x, c1.x, c2.x, c3.x,
        c0.y, c1.y, c2.y, c3.y,
        c0.z, c1.z, c2.z, c3.z,
        c0.w, c1.w, c2.w, c3.w);
}

// 形態目標：簇頂点（packed の絶対番号）を含む形態目標の表面を探し、その元の頂点の差分を重みで足す（bind 空間）。
// 元の頂点の差分は目標ごとに高々 1 つなので、区間の長さは目標の数で抑える。
void HikariApplyGpuDrivenMorph(
    ByteAddressBuffer geometry,
    HikariClusterGeometryHeader header,
    uint blockOffset,
    uint vertexIndex,
    inout float3 localPosition,
    inout float3 localNormal)
{
    const uint morphCount = min(gGpuDeformationPalettes.Load(blockOffset), header.morphSurfaceCount);
    for (uint morphIndex = 0u; morphIndex < morphCount; ++morphIndex)
    {
        const HikariClusterMorphSurface morph = HikariLoadClusterMorphSurface(geometry, header, morphIndex);
        if (vertexIndex < morph.firstVertex || vertexIndex - morph.firstVertex >= morph.vertexCount)
        {
            continue;
        }
        const uint2 weights = gGpuDeformationPalettes.Load2(blockOffset + 4u + morphIndex * 8u);
        const uint targetCount = min(weights.y, morph.targetCount);
        const uint source =
            geometry.Load(morph.sourceVertexOffsetBytes + (vertexIndex - morph.firstVertex) * 4u);
        if (targetCount == 0u || source >= morph.sourceVertexCount)
        {
            return;
        }
        const uint2 range = geometry.Load2(morph.deltaRangeOffsetBytes + source * 4u);
        const uint end = min(min(range.y, header.morphDeltaCount), range.x + targetCount);
        for (uint entry = range.x; entry < end; ++entry)
        {
            const HikariClusterMorphDelta delta = HikariLoadClusterMorphDelta(geometry, header, entry);
            if (delta.targetIndex >= targetCount)
            {
                continue;
            }
            const float weight =
                asfloat(gGpuDeformationPalettes.Load(blockOffset + weights.x + delta.targetIndex * 4u));
            localPosition += delta.position * weight;
            localNormal += delta.normal * weight;
        }
        return;
    }
}

// 描画・影・光線追跡の変形の入口：形態目標を足してから骨格で蒙皮する（どの pass も同じ形になる）。
// 着色の基準（角色の右・前の向きと頭の中心の点）も頂点と同じ関節と重みで動かす。
void HikariApplyGpuDrivenSkinning(
    ByteAddressBuffer geometry,
    HikariSurfaceGpuSceneInstance instance,
    uint vertexIndex,
    inout float3 localPosition,
    inout float3 localNormal,
    inout float3 localTangent,
    inout float3 localCharacterRight,
    inout float3 localCharacterForward,
    inout float3 localCharacterCenter)
{
    const bool morphed = (instance.flags & HIKARI_SURFACE_GPU_SCENE_FLAG_MORPH_TARGETS) != 0u;
    const bool skinned = (instance.flags & HIKARI_SURFACE_GPU_SCENE_FLAG_SKINNED) != 0u &&
        instance.jointPaletteMatrixCount != 0u;
    if (!morphed && !skinned)
    {
        return;
    }

    HikariClusterGeometryHeader geometryHeader =
        HikariLoadClusterGeometryHeader(geometry);
    if (!HikariIsValidClusterGeometryHeader(geometryHeader))
    {
        return;
    }
    if (morphed)
    {
        const float3 baseNormal = localNormal;
        HikariApplyGpuDrivenMorph(
            geometry,
            geometryHeader,
            instance.jointPaletteOffsetBytes + instance.jointPaletteMatrixCount * 64u,
            vertexIndex,
            localPosition,
            localNormal);
        // 接線の差分は持たないので、変形した法線に対して直交化し直す。
        localNormal = HikariNormalizeOrDefault(localNormal, baseNormal);
        localTangent = HikariNormalizeOrDefault(
            localTangent - localNormal * dot(localNormal, localTangent), localTangent);
    }
    if (!skinned || vertexIndex >= geometryHeader.skinVertexCount)
    {
        return;
    }

    HikariClusterSkinVertex skin =
        HikariLoadClusterSkinVertex(geometry, geometryHeader, vertexIndex);
    float4 position = 0.0f;
    float3 normal = 0.0f;
    float3 tangent = 0.0f;
    float3 characterRight = 0.0f;
    float3 characterForward = 0.0f;
    float3 characterCenter = 0.0f;
    float appliedWeight = 0.0f;

    [unroll]
    for (uint influence = 0u; influence < 4u; ++influence)
    {
        const uint jointIndex = skin.joints[influence];
        const float weight = skin.weights[influence];
        if (weight <= 0.0f || jointIndex >= instance.jointPaletteMatrixCount)
        {
            continue;
        }

        float4x4 jointMatrix = HikariLoadGpuDeformationMatrix(
            instance.jointPaletteOffsetBytes + jointIndex * 64u);
        position += mul(jointMatrix, float4(localPosition, 1.0f)) * weight;
        normal += mul((float3x3)jointMatrix, localNormal) * weight;
        tangent += mul((float3x3)jointMatrix, localTangent) * weight;
        characterRight +=
            mul((float3x3)jointMatrix, localCharacterRight) * weight;
        characterForward +=
            mul((float3x3)jointMatrix, localCharacterForward) * weight;
        characterCenter +=
            mul(jointMatrix, float4(localCharacterCenter, 1.0f)).xyz * weight;
        appliedWeight += weight;
    }

    if (appliedWeight > 1.0e-6f)
    {
        localPosition = position.xyz / appliedWeight;
        localNormal = HikariNormalizeOrDefault(normal, localNormal);
        localTangent = HikariNormalizeOrDefault(tangent, localTangent);
        localCharacterRight = HikariNormalizeOrDefault(
            characterRight, localCharacterRight);
        localCharacterForward = HikariNormalizeOrDefault(
            characterForward, localCharacterForward);
        localCharacterCenter = characterCenter / appliedWeight;
    }
}

// Passes that do not consume a character shading basis still share the exact
// same deformation function. Keep their compact call surface while forwarding
// to the basis-aware path used by the forward material pass.
void HikariApplyGpuDrivenSkinning(
    ByteAddressBuffer geometry,
    HikariSurfaceGpuSceneInstance instance,
    uint vertexIndex,
    inout float3 localPosition,
    inout float3 localNormal,
    inout float3 localTangent)
{
    float3 localCharacterRight = float3(1.0f, 0.0f, 0.0f);
    float3 localCharacterForward = float3(0.0f, 0.0f, 1.0f);
    float3 localCharacterCenter = 0.0f.xxx;
    HikariApplyGpuDrivenSkinning(
        geometry,
        instance,
        vertexIndex,
        localPosition,
        localNormal,
        localTangent,
        localCharacterRight,
        localCharacterForward,
        localCharacterCenter);
}

#endif
