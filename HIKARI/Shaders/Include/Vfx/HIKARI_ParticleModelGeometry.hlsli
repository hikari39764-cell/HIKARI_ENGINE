// 網格出力（Model 形状）：模型資産の簇を粒子ごとに網格着色器で描く。簇の幾何は簇幾何資源（ClusterGeometryResourceSystem）
// の ByteAddressBuffer を記述子の堆から直接読み、複製しない。材質・合成・翻頁・年齢は手続き形状と同じ（ParticlePS と
// ParticleFinishVertex）。HIKARI_ParticleGeometry.hlsli の後に含める。
#include "Include/Cluster/HIKARI_ClusterGpuData.hlsli"

static const uint HIKARI_PARTICLE_MODEL_MAX_VERTICES = HIKARI_CLUSTER_GEOMETRY_MAX_MESHLET_VERTICES;
static const uint HIKARI_PARTICLE_MODEL_MAX_PRIMITIVES = HIKARI_CLUSTER_GEOMETRY_MAX_MESHLET_PRIMITIVES;

// 通し番号（0..modelClusterCount）を最も細かい LOD の区間の簇番号へ写す。
uint ParticleModelClusterIndex(uint ordinal)
{
    uint begin = 0u;
    [unroll] for (uint span = 0u; span < 4u; ++span)
    {
        if (span < gShapeState.modelSpanCount && ordinal < gShapeState.modelSpanEnd[span])
            return gShapeState.modelSpanFirst[span] + (ordinal - begin);
        begin = gShapeState.modelSpanEnd[span];
    }
    return HIKARI_CLUSTER_GEOMETRY_INVALID_INDEX;
}

// 模型は原点を軸に回転・拡縮するので、包囲半径（模型原点から）にアンカーのずれを足して倍率を掛ける。
bool ParticleModelInFrustum(Particle particle)
{
    float3 position = particle.positionAge.xyz;
    const float3 scale = abs(particle.scaleRotation.xyw);
    float radius = (gShapeState.modelRadius + length(gRenderAnchor.xyz)) * max(scale.x, max(scale.y, scale.z));
    ParticleSpatialBounds(position, radius);
    if (!all(isfinite(position)) || !isfinite(radius)) return true;
    const float4 planes[6] = {
        gViewProjection[3]+gViewProjection[0], gViewProjection[3]-gViewProjection[0],
        gViewProjection[3]+gViewProjection[1], gViewProjection[3]-gViewProjection[1],
        gViewProjection[2], gViewProjection[3]-gViewProjection[2]
    };
    [unroll] for (uint i=0u;i<6u;++i)
        if (dot(planes[i],float4(position,1)) < -radius*length(planes[i].xyz)) return false;
    return true;
}

// 見える粒子を 32 個ずつ集め、(簇, 粒子) の格子で網格着色器を起こす。x は簇（最大 1024）、y は負載の粒子（最大 32）。
[numthreads(32,1,1)]
void ParticleModelAS(uint3 groupId : SV_GroupID, uint lane : SV_GroupThreadID)
{
    ParticleLoadShapeState();
    if (lane == 0u) gParticleVisibilityMask = 0u;
    GroupMemoryBarrierWithGroupSync();
    const uint aliveIndex = groupId.x * 32u + lane;
    uint index = 0u;
    bool visible = false;
    if (aliveIndex < gParticleAliveCounts[gParticleReserved])
    {
        index = gAliveParticleIndices[gAliveIndexBase + aliveIndex];
        visible = ParticleModelInFrustum(gDrawParticles[index]);
    }
    if (visible) InterlockedOr(gParticleVisibilityMask, 1u << lane);
    GroupMemoryBarrierWithGroupSync();
    if (visible)
        gParticlePayload.indices[countbits(gParticleVisibilityMask & ((1u << lane)-1u))] = index;
    if (lane == 0u) gParticlePayload.count = countbits(gParticleVisibilityMask);
    GroupMemoryBarrierWithGroupSync();
    const uint clusters = gShapeState.modelDescriptorIndex != HIKARI_CLUSTER_GEOMETRY_INVALID_INDEX
        ? min(gShapeState.modelClusterCount, 1024u) : 0u;
    DispatchMesh(gParticlePayload.count != 0u ? clusters : 0u, gParticlePayload.count, 1u, gParticlePayload);
}

// 模型の頂点を粒子の姿勢へ置く。位置はアンカーを引いてから三軸の倍率と回転、法線は倍率の逆で運ぶ（非一様な倍率でも
// 面に垂直なまま）。UV は模型の UV0 で、WorldLength の実寸は倍率の x/y とみなす。
ParticleVertex BuildParticleModelVertex(Particle particle, uint vertexIndex, HikariClusterVertex vertex)
{
    const float3 scale = max(abs(particle.scaleRotation.xyw), 1.0e-5f.xxx);
    const float4 orientation = NormalizeQuaternion(particle.orientation);
    const float3 worldPosition = particle.positionAge.xyz +
        RotateByQuaternion((vertex.position.xyz - gRenderAnchor.xyz) * scale, orientation);
    const float3 normal = NormalizeOr(RotateByQuaternion(vertex.normal.xyz / scale, orientation), float3(0.0f, 1.0f, 0.0f));
    const float3 right = NormalizeOr(RotateByQuaternion(vertex.tangent.xyz * scale, orientation), float3(1.0f, 0.0f, 0.0f));
    return ParticleFinishVertex(particle, vertexIndex, worldPosition, normal, right, vertex.uv01.xy, scale.xy);
}

[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void ParticleModelMS(
    uint3 groupId : SV_GroupID,
    uint groupThreadId : SV_GroupThreadID,
    in payload ParticlePayload payload,
    out vertices ParticleVertex verticesOut[HIKARI_PARTICLE_MODEL_MAX_VERTICES],
    out indices uint3 trianglesOut[HIKARI_PARTICLE_MODEL_MAX_PRIMITIVES])
{
    ParticleLoadShapeState();
    const uint clusterIndex = ParticleModelClusterIndex(groupId.x);
    // 無効な群は出力数を設定せずに終える（値は群で一様。設定を分岐の前後に二度置くと SM 6.6 の検証が通らない）。
    if (groupId.y >= payload.count || clusterIndex == HIKARI_CLUSTER_GEOMETRY_INVALID_INDEX ||
        gShapeState.modelDescriptorIndex == HIKARI_CLUSTER_GEOMETRY_INVALID_INDEX)
        return;
    // 簇幾何の記述子は 2 つ並ぶ：頂点と三角形の幾何（+0）、簇の表などの付帯情報（+1）。頭はそれぞれの先頭にある。
    ByteAddressBuffer geometry = ResourceDescriptorHeap[NonUniformResourceIndex(gShapeState.modelDescriptorIndex)];
    ByteAddressBuffer metadata = ResourceDescriptorHeap[NonUniformResourceIndex(gShapeState.modelDescriptorIndex + 1u)];
    const HikariClusterGeometryHeader header = HikariLoadClusterGeometryHeader(geometry);
    const HikariClusterGeometryHeader metadataHeader = HikariLoadClusterGeometryHeader(metadata);
    if (clusterIndex >= metadataHeader.clusterCount)
        return;
    const HikariMeshCluster cluster = HikariLoadMeshCluster(metadata, metadataHeader, clusterIndex);
    const uint vertexCount = min(cluster.vertexCount, HIKARI_PARTICLE_MODEL_MAX_VERTICES);
    const uint primitiveCount = min(cluster.triangleCount, HIKARI_PARTICLE_MODEL_MAX_PRIMITIVES);
    SetMeshOutputCounts(vertexCount, primitiveCount);
    const Particle particle = gDrawParticles[payload.indices[groupId.y]];
    for (uint vertexSlot = groupThreadId; vertexSlot < vertexCount; vertexSlot += 128u)
    {
        const HikariClusterVertex vertex = HikariLoadClusterVertex(geometry, header, cluster.firstVertex + vertexSlot);
        verticesOut[vertexSlot] = BuildParticleModelVertex(particle, vertexSlot, vertex);
    }
    for (uint primitiveSlot = groupThreadId; primitiveSlot < primitiveCount; primitiveSlot += 128u)
        trianglesOut[primitiveSlot] = HikariLoadMeshletPrimitiveIndices(geometry, header, cluster.firstPrimitive + primitiveSlot);
}
