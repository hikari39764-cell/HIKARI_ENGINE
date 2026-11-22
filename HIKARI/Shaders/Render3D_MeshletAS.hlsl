#include "Include/Meshlet/HIKARI_MeshletDraw.hlsli"
#include "Include/Render3D/HIKARI_RenderGeometryInterface.hlsli"
#define HIKARI_SURFACE_GPU_SCENE_SKIP_CONTROL_CB 1
#define HIKARI_SURFACE_GPU_SCENE_SKIP_CONTROL_HELPERS 1
#include "Include/HIKARI_SurfaceGpuScene.hlsli"
#include "Include/HIKARI_ClusterGpuData.hlsli"
#include "Include/HIKARI_RenderDescriptorLayout.hlsli"
#include "Include/Cluster/HIKARI_ClusterCullingMath.hlsli"
#include "Include/Meshlet/HIKARI_MeshletDeformedBounds.hlsli"
#include "Include/Surface/HIKARI_SurfacePartition.hlsli"
#include "Include/Surface/HIKARI_MaterialShell.hlsli"

cbuffer CameraCB : register(b0)
{
    float4x4 gViewProj;
    float4x4 gInvViewProj;
    float4 gCameraPos;
    float4 gTimeParams;
    float4 gSimulationTimeParams;
    float4 gScreenParams;
};

// 剔除の相机（通路の索引表の CBV。凍結した相机でも主の相机と同じ並び）。
#include "Include/Render3D/HIKARI_MeshPassResources.hlsli"
#if defined(HIKARI_BINDLESS_MESH_PASS)
struct HikariMeshletCullingCamera
{
    float4x4 viewProj;
    float4x4 invViewProj;
    float4 cameraPos;
    float4 timeParams;
    float4 simulationTimeParams;
    float4 screenParams;
};
HikariMeshletCullingCamera HikariLoadMeshletCullingCamera()
{
    ConstantBuffer<HikariMeshletCullingCamera> camera = ResourceDescriptorHeap[gHikariMeshPass.cullingCamera];
    return camera;
}
#define gCullViewProj (HikariLoadMeshletCullingCamera().viewProj)
#define gCullInvViewProj (HikariLoadMeshletCullingCamera().invViewProj)
#define gCullCameraPos (HikariLoadMeshletCullingCamera().cameraPos)
#define gCullTimeParams (HikariLoadMeshletCullingCamera().timeParams)
#define gCullSimulationTimeParams (HikariLoadMeshletCullingCamera().simulationTimeParams)
#define gCullScreenParams (HikariLoadMeshletCullingCamera().screenParams)
#else
cbuffer CullingCameraCB : register(b9)
{
    float4x4 gCullViewProj;
    float4x4 gCullInvViewProj;
    float4 gCullCameraPos;
    float4 gCullTimeParams;
    float4 gCullSimulationTimeParams;
    float4 gCullScreenParams;
};
#endif

static const uint HIKARI_CLUSTER_SRV_POOL_BEGIN = HIKARI_RENDER_CLUSTER_GEOMETRY_SRV_BEGIN;
static const uint HIKARI_CLUSTER_SRV_POOL_COUNT = HIKARI_RENDER_CLUSTER_GEOMETRY_SRV_COUNT;
static const uint HIKARI_CLUSTER_DRAW_BUCKET_DOUBLE_SIDED = 1u;

ByteAddressBuffer gClusterGeometryPool[HIKARI_CLUSTER_SRV_POOL_COUNT] : register(t0, space1);

#if !defined(HIKARI_MESHLET_DISABLE_OCCLUSION)
#include "Include/Depth/HIKARI_DepthOcclusion.hlsli"
#include "Include/Render3D/HIKARI_MeshPassResources.hlsli"
// 網格の可視性の 4 連続の記述子（MeshletRenderBackend::BeginVisibility）：遮蔽深度、計数、問い合わせ、前フレームの深度。
struct HikariMeshletOcclusionQuery
{
    float4x4 occlusionViewProj;
    uint visibilityControl; // 下位 8 bit: 遮蔽深度の mip 数、次の 8 bit: 前フレームの mip 数、bit 30: 二段目、bit 31: 計数
    uint3 padding;
    float4x4 historyViewProj;
};
Texture2D<float> HikariMeshletOcclusionDepth()
{
    Texture2D<float> depth = ResourceDescriptorHeap[gHikariMeshPass.meshletVisibility];
    return depth;
}
RWByteAddressBuffer HikariMeshletVisibilityCounters()
{
    RWByteAddressBuffer counters = ResourceDescriptorHeap[gHikariMeshPass.meshletVisibility + 1u];
    return counters;
}
HikariMeshletOcclusionQuery HikariLoadMeshletOcclusionQuery()
{
    ConstantBuffer<HikariMeshletOcclusionQuery> query = ResourceDescriptorHeap[gHikariMeshPass.meshletVisibility + 2u];
    return query;
}
// GeometryAux の二段目だけが読む前フレームの階層（一段目はこれを遮蔽深度で読む）。
Texture2D<float> HikariMeshletHistoryDepth()
{
    Texture2D<float> depth = ResourceDescriptorHeap[gHikariMeshPass.meshletVisibility + 3u];
    return depth;
}
#define gMeshletOcclusionDepth HikariMeshletOcclusionDepth()
#define gMeshletHistoryDepth HikariMeshletHistoryDepth()
#define gMeshletVisibilityCounters HikariMeshletVisibilityCounters()
#define gMeshletOcclusionViewProj (HikariLoadMeshletOcclusionQuery().occlusionViewProj)
#define gMeshletVisibilityControl (HikariLoadMeshletOcclusionQuery().visibilityControl)
#define gMeshletHistoryViewProj (HikariLoadMeshletOcclusionQuery().historyViewProj)
static const uint HIKARI_MESHLET_VISIBILITY_SECOND_PHASE = 0x40000000u;

void HikariMeshletAsRecordCount(uint offset, bool predicate)
{
    uint count = WaveActiveCountBits(predicate);
    if (WaveIsFirstLane() && count != 0u) gMeshletVisibilityCounters.InterlockedAdd(offset, count);
}

bool HikariMeshletAsOccluded(Texture2D<float> depth, float4x4 viewProj, uint mipCount,
    float4x4 cullWorld, float4 cullMin, float4 cullMax, out bool tested)
{
    tested = false;
    if (mipCount == 0u) return false;
    uint width, height;
    depth.GetDimensions(width, height);
    HikariDepthOcclusionQuery query;
    if (!HikariBuildDepthOcclusionQuery(viewProj, cullWorld, cullMin.xyz,
        cullMax.xyz, uint2(width, height), query)) return false;
    tested = true;
    return HikariDepthOccluded(depth, query, uint2(width, height), mipCount, 0.0f);
}
#endif

groupshared HikariMeshletPayload gMeshletAsPayload;
#include "Include/Meshlet/HIKARI_MeshletASCompaction.hlsli"

void HikariMeshletAsInitPayload()
{
    gMeshletAsPayload.visibleClusterCount = 0u;
    gMeshletAsPayload.clusterGeometryPoolIndex = 0u;
    gMeshletAsPayload.gpuSceneInstanceIndex = 0u;
    gMeshletAsPayload.clusterSurfaceIndex = 0u;
    gMeshletAsPayload.sectionIndex = 0u;
    gMeshletAsPayload.lodIndex = 0u;
    gMeshletAsPayload.drawBucket = 0u;
    gMeshletAsPayload.vertexOffsetBytes = 0u;
    gMeshletAsPayload.vertexCount = 0u;
    gMeshletAsPayload.meshletPrimitiveOffsetBytes = 0u;
    gMeshletAsPayload.meshletPrimitiveCount = 0u;
    gMeshletAsPayload.firstCluster = 0u;
    gMeshletAsPayload.rangeClusterCount = 0u;
    gMeshletAsPayload.geometryClusterCount = 0u;
    gMeshletAsPayload.shellLayerCount = 0u;
    gMeshletAsPayload.shellLodAmount = 0.0f;
    HikariMeshletAsResetCompaction();
}

void HikariMeshletAsStoreRangePayload(
    HikariMeshletVisibleRange visible,
    uint clusterGeometryPoolIndex)
{
    gMeshletAsPayload.clusterGeometryPoolIndex = clusterGeometryPoolIndex;
    gMeshletAsPayload.gpuSceneInstanceIndex = visible.gpuSceneInstanceIndex;
    gMeshletAsPayload.clusterSurfaceIndex = visible.clusterSurfaceIndex;
    gMeshletAsPayload.sectionIndex = visible.sectionIndex;
    gMeshletAsPayload.lodIndex = visible.lodIndex;
    gMeshletAsPayload.drawBucket = visible.drawBucket;
    gMeshletAsPayload.vertexOffsetBytes = visible.vertexOffsetBytes;
    gMeshletAsPayload.vertexCount = visible.vertexCount;
    gMeshletAsPayload.meshletPrimitiveOffsetBytes = visible.meshletPrimitiveOffsetBytes;
    gMeshletAsPayload.meshletPrimitiveCount = visible.meshletPrimitiveCount;
    gMeshletAsPayload.firstCluster = visible.firstCluster;
    gMeshletAsPayload.rangeClusterCount = visible.clusterCount;
    gMeshletAsPayload.geometryClusterCount = visible.geometryClusterCount;
}

bool HikariMeshletAsBuildPayloadCluster(
    HikariClusterGeometryHeader header,
    uint relativeClusterIndex,
    HikariMeshCluster cluster,
    out HikariMeshletPayloadCluster payloadCluster)
{
    payloadCluster = (HikariMeshletPayloadCluster)0;
    uint vertexCount = min(
        cluster.vertexCount,
        HIKARI_CLUSTER_GEOMETRY_MAX_MESHLET_VERTICES);
    uint primitiveCount = min(
        cluster.triangleCount,
        HIKARI_CLUSTER_GEOMETRY_MAX_MESHLET_PRIMITIVES);
    bool valid =
        relativeClusterIndex < 65536u &&
        vertexCount != 0u &&
        primitiveCount != 0u &&
        cluster.firstVertex < header.vertexCount &&
        cluster.firstPrimitive < header.meshletPrimitiveCount;
    if (!valid)
    {
        return false;
    }

    vertexCount = min(vertexCount, header.vertexCount - cluster.firstVertex);
    primitiveCount = min(
        primitiveCount,
        header.meshletPrimitiveCount - cluster.firstPrimitive);
    if (vertexCount == 0u || primitiveCount == 0u)
    {
        return false;
    }

    payloadCluster.clusterIndex = relativeClusterIndex;
    payloadCluster.firstVertex = cluster.firstVertex;
    payloadCluster.firstPrimitive = cluster.firstPrimitive;
    payloadCluster.packedCounts =
        HikariMeshletPackPayloadCounts(relativeClusterIndex, vertexCount, primitiveCount);
    return true;
}

bool HikariMeshletAsCanConeCull(HikariMeshletVisibleRange visible)
{
    return
        !HikariSurfaceUsesVertexDeformation(visible.flags) &&
        visible.drawBucket != HIKARI_CLUSTER_DRAW_BUCKET_DOUBLE_SIDED &&
        (visible.flags & (
            HIKARI_SURFACE_GPU_SCENE_FLAG_TRANSPARENT |
            HIKARI_SURFACE_GPU_SCENE_FLAG_DOUBLE_SIDED)) == 0u;
}

[numthreads(HIKARI_MESHLET_AS_MAX_CLUSTER_PAYLOAD, 1, 1)]
void main(uint groupIndex : SV_GroupIndex, uint3 groupId : SV_GroupID)
{
    // D3D12 の標準上限に収まる二次元 grid。最後の行の余りは読まずに除外。
    const uint rangeOffset = groupId.y * min(gMeshletVisibleRangeCount, 65535u) + groupId.x;
    const uint visibleRangeIndex = gMeshletVisibleRangeIndex + rangeOffset;
    if (groupIndex == 0u)
    {
        HikariMeshletAsInitPayload();
    }
    GroupMemoryBarrierWithGroupSync();

    HikariMeshletVisibleRange visible = (HikariMeshletVisibleRange)0;
    if (rangeOffset < gMeshletVisibleRangeCount)
        visible = gMeshletVisibleRanges[visibleRangeIndex];
#if HIKARI_MATERIAL_CLASS != HIKARI_MATERIAL_CLASS_ANY
    // 標準 PBR と材質 program の面も同じ可視範囲を別 PSO で dispatch する。
    const bool programRange =
        (visible.flags & HIKARI_SURFACE_GPU_SCENE_FLAG_MATERIAL_PROGRAM) != 0u;
    if (programRange != (HIKARI_MATERIAL_CLASS == HIKARI_MATERIAL_CLASS_PROGRAM))
        visible = (HikariMeshletVisibleRange)0;
#endif
#if HIKARI_SURFACE_COVERAGE != HIKARI_SURFACE_COVERAGE_ANY
    // 捨てない面と捨てうる面も同じ可視範囲を別 PSO で dispatch する（殻は alpha test の材質だけが持つ）。
    const bool clipRange = (visible.flags & (HIKARI_SURFACE_GPU_SCENE_FLAG_ALPHA_MASKED |
        HIKARI_SURFACE_GPU_SCENE_FLAG_MATERIAL_FX | HIKARI_SURFACE_GPU_SCENE_FLAG_MATERIAL_PROGRAM)) != 0u;
    if (clipRange != (HIKARI_SURFACE_COVERAGE == HIKARI_SURFACE_COVERAGE_CLIP))
        visible = (HikariMeshletVisibleRange)0;
#endif
#if HIKARI_SURFACE_LIGHTING != HIKARI_SURFACE_LIGHTING_ANY
    // 光照贴图の面と探針の面も同じ可視範囲を別 PSO で dispatch する。
    const bool lightmappedRange = (visible.flags & HIKARI_SURFACE_GPU_SCENE_FLAG_LIGHTMAPPED) != 0u;
    if (lightmappedRange != (HIKARI_SURFACE_LIGHTING == HIKARI_SURFACE_LIGHTING_LIGHTMAP))
        visible = (HikariMeshletVisibleRange)0;
#if HIKARI_MATERIAL_CLASS == HIKARI_MATERIAL_CLASS_STANDARD && HIKARI_SURFACE_LIGHTING != HIKARI_SURFACE_LIGHTING_LIGHTMAP
    // 標準材質の大量配置は軽い GI の PSO が描く。材質 program の大量配置は PROBES のまま。
    if (HikariIsMassGpuSceneIndex(visible.gpuSceneInstanceIndex) !=
        (HIKARI_SURFACE_LIGHTING == HIKARI_SURFACE_LIGHTING_MASS))
        visible = (HikariMeshletVisibleRange)0;
#endif
#endif
    const uint sourceClusterCount = visible.clusterCount;
    const bool candidateLane = groupIndex < min(sourceClusterCount, HIKARI_MESHLET_AS_MAX_CLUSTER_PAYLOAD);
    bool frustumCulled = false, coneTested = false, coneCulled = false;
    bool hzbTested = false, hzbCulled = false;

    bool rangeValid =
        sourceClusterCount != 0u &&
        visible.clusterGeometryMetadataSrvDescriptorIndex >= HIKARI_CLUSTER_SRV_POOL_BEGIN &&
        visible.clusterGeometrySrvDescriptorIndex >= HIKARI_CLUSTER_SRV_POOL_BEGIN;
    const uint clusterMetadataPoolIndex = rangeValid
        ? visible.clusterGeometryMetadataSrvDescriptorIndex - HIKARI_CLUSTER_SRV_POOL_BEGIN
        : 0u;
    const uint clusterGeometryPoolIndex = rangeValid
        ? visible.clusterGeometrySrvDescriptorIndex - HIKARI_CLUSTER_SRV_POOL_BEGIN
        : 0u;
    rangeValid =
        rangeValid &&
        clusterMetadataPoolIndex < HIKARI_CLUSTER_SRV_POOL_COUNT &&
        clusterGeometryPoolIndex < HIKARI_CLUSTER_SRV_POOL_COUNT;

    if (rangeValid && groupIndex == 0u)
    {
        HikariMeshletAsStoreRangePayload(visible, clusterGeometryPoolIndex);
    }

    HikariClusterGeometryHeader header = (HikariClusterGeometryHeader)0;
    header.clusterOffsetBytes = visible.clusterOffsetBytes;
    header.vertexOffsetBytes = visible.vertexOffsetBytes;
    header.vertexCount = visible.vertexCount;
    header.meshletPrimitiveOffsetBytes = visible.meshletPrimitiveOffsetBytes;
    header.meshletPrimitiveCount = visible.meshletPrimitiveCount;
    header.clusterCount = visible.geometryClusterCount;

    uint clusterIndex = 0xffffffffu;
    bool clusterValid =
        rangeValid &&
        groupIndex < min(
            sourceClusterCount,
            HIKARI_MESHLET_AS_MAX_CLUSTER_PAYLOAD);
    if (clusterValid)
    {
        clusterIndex = visible.firstCluster + groupIndex;
        clusterValid =
            clusterIndex != 0xffffffffu &&
            clusterIndex < header.clusterCount;
    }

    HikariSurfaceGpuSceneInstance instance = (HikariSurfaceGpuSceneInstance)0;
    HikariMeshCluster cluster = (HikariMeshCluster)0;
    if (clusterValid)
    {
        ByteAddressBuffer metadata =
            gClusterGeometryPool[NonUniformResourceIndex(clusterMetadataPoolIndex)];
        instance = HikariGetSurfaceGpuSceneInstanceAt(
            visible.gpuSceneInstanceIndex);
        cluster = HikariLoadMeshCluster(metadata, header, clusterIndex);
        clusterValid =
            cluster.indexCount != 0u &&
            cluster.surfaceIndex == visible.clusterSurfaceIndex;
    }

    float4x4 cullWorld = instance.clusterWorld;
    float4 cullMin = cluster.boundsMin, cullMax = cluster.boundsMax;
    float4 cullSphere = cluster.sphereCenterRadius;
    bool requiresFineCull = HikariClusterHasConservativeBounds(instance);
    // 頂点変形する有限水面も、変形包絡で広げた bounds で剔除する。
    if (clusterValid && !requiresFineCull &&
        HikariMeshletResolveDeformedClusterBounds(instance, gInvViewProj, gCameraPos, cullMin, cullMax))
    {
        requiresFineCull = true;
        // 平面用の球は使わず、広げた box から作り直す。
        cullSphere.w = 0.0f;
    }
    if (clusterValid && requiresFineCull)
    {
        const float4 worldSphere = HikariClusterBuildCullSphere(
            instance,
            cullSphere,
            cullMin,
            cullMax);
        clusterValid = HikariClusterSphereVisible(
            gCullViewProj,
            worldSphere);
        if (clusterValid) {
            HikariClusterBuildCullBox(instance, cullWorld, cullMin, cullMax);
            clusterValid = HikariClusterBoxVisible(gCullViewProj, cullWorld, cullMin.xyz, cullMax.xyz);
        }
        frustumCulled = !clusterValid;
        coneTested = clusterValid &&
            instance.shellSettings.x == 0.0f &&
            HikariMeshletAsCanConeCull(visible) &&
            cluster.coneAxisCutoff.w >= 0.0f && cluster.coneAxisCutoff.w < 1.0f &&
            dot(gCullViewProj[3].xyz, gCullViewProj[3].xyz) > 1e-12f;
        if (coneTested && HikariClusterConeBackfacing(
                instance.clusterWorld,
                cluster,
                gCullCameraPos.xyz))
        {
            coneCulled = true;
            clusterValid = false;
        }
    }

#if !defined(HIKARI_MESHLET_DISABLE_OCCLUSION)
    // GeometryAux の二段目は、一段目が前フレームの深度で落とした簇だけを見る。同じ判定で見分ける（一段目が描いた簇は
    // 描かない）。
    bool firstPhaseDrew = false;
    if (clusterValid && (gMeshletVisibilityControl & HIKARI_MESHLET_VISIBILITY_SECOND_PHASE) != 0u) {
        bool historyTested = false;
        firstPhaseDrew = !requiresFineCull || !HikariMeshletAsOccluded(gMeshletHistoryDepth, gMeshletHistoryViewProj,
            (gMeshletVisibilityControl >> 8u) & 255u, cullWorld, cullMin, cullMax, historyTested);
        if (firstPhaseDrew) clusterValid = false;
    }
    if (clusterValid && requiresFineCull) {
        hzbCulled = HikariMeshletAsOccluded(gMeshletOcclusionDepth, gMeshletOcclusionViewProj,
            gMeshletVisibilityControl & 255u, cullWorld, cullMin, cullMax, hzbTested);
        if (hzbCulled) clusterValid = false;
    }
#endif

    HikariMeshletPayloadCluster payloadCluster = (HikariMeshletPayloadCluster)0;
    const bool payloadValid =
        clusterValid &&
        HikariMeshletAsBuildPayloadCluster(
            header,
            clusterIndex - visible.firstCluster,
            cluster,
            payloadCluster);
#if !defined(HIKARI_MESHLET_DISABLE_OCCLUSION)
    // 診断フレームだけ wave 単位で加算。通常フレームは UAV/atomic を実行しない。
    if ((gMeshletVisibilityControl & 0x80000000u) != 0u) {
        HikariMeshletAsRecordCount(0u, candidateLane);
        HikariMeshletAsRecordCount(4u, frustumCulled);
        HikariMeshletAsRecordCount(8u, coneTested);
        HikariMeshletAsRecordCount(12u, coneCulled);
        HikariMeshletAsRecordCount(16u, hzbTested);
        HikariMeshletAsRecordCount(20u, hzbCulled);
        HikariMeshletAsRecordCount(24u, candidateLane && !requiresFineCull);
        HikariMeshletAsRecordCount(28u, payloadValid);
        HikariMeshletAsRecordCount(32u, candidateLane && !payloadValid &&
            !frustumCulled && !coneCulled && !hzbCulled && !firstPhaseDrew);
    }
#endif
    const uint compactIndex = HikariMeshletAsCompactVisibleLane(
        payloadValid,
        groupIndex);
    if (payloadValid && compactIndex < HIKARI_MESHLET_AS_MAX_CLUSTER_PAYLOAD)
    {
        gMeshletAsPayload.clusterFirstVertices[compactIndex] =
            payloadCluster.firstVertex;
        gMeshletAsPayload.clusterFirstPrimitives[compactIndex] =
            payloadCluster.firstPrimitive;
        gMeshletAsPayload.clusterPackedCounts[compactIndex] =
            payloadCluster.packedCounts;
    }
    GroupMemoryBarrierWithGroupSync();

    if (groupIndex == 0u)
    {
        gMeshletAsPayload.visibleClusterCount = gMeshletAsVisibleCount;
        // Shadow/depth は基底面のみ。画面の pass は同じ shell 選択を共有する。
        if (gMeshletDrawPassKind != 3u && gMeshletDrawPassKind != 6u)
        {
            gMeshletAsPayload.shellLodAmount = HikariShellLodAmount(
                instance.shellSettings, instance.boundsCenterRadius, gViewProj, gScreenParams.y);
            gMeshletAsPayload.shellLayerCount = HikariShellLayerCount(
                instance.shellSettings, gMeshletAsPayload.shellLodAmount);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    DispatchMesh(
        gMeshletAsPayload.visibleClusterCount,
        gMeshletAsPayload.shellLayerCount + 1u,
        1u,
        gMeshletAsPayload);
}
