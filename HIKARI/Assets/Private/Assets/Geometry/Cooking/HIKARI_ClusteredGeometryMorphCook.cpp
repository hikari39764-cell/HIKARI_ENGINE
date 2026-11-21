#include "Assets/Geometry/Cooking/Internal/HIKARI_ClusteredGeometryCookInternal.h"

#include <cstdint>
#include <vector>

#include "Assets/Models/Processing/HIKARI_ModelGeometryPostprocess.h"
#include "Core/Math/HIKARI_NormalMatrix.h"

namespace HIKARI::ASSETS::GEOMETRY::COOKING {

using RENDER3D::CLUSTER::ClusterMorphDelta;
using RENDER3D::CLUSTER::ClusterMorphSurface;

void AppendSurfaceMorphTargets(const MeshPrimitive& primitive, const MATH::Mat4& matrix,
                               ClusteredGeometryAsset& asset) {
    if (primitive.morphTargets.empty() || asset.surfaces.empty()) {
        return;
    }
    ClusterSurface& surface = asset.surfaces.back();
    if (!RENDER3D::CLUSTER::HasFlag(surface.flags, ClusterSurfaceFlags::MorphTargets)) {
        return;
    }
    // 簇頂点と同じ変換：蒙皮の表面は bind 姿勢の模型空間のまま法線だけ正規化し、静的な表面は節点の変換を焼く。
    const bool skinned = RENDER3D::CLUSTER::HasFlag(surface.flags, ClusterSurfaceFlags::Skinned);
    const MATH::Mat4 normalTransform = skinned ? MATH::Mat4::Identity() : MATH::BuildNormalMatrixFromWorld(matrix);
    const uint32_t sourceVertexCount =
        static_cast<uint32_t>(skinned ? primitive.skinnedVertices.size() : primitive.staticVertices.size());

    ClusterMorphSurface morph{};
    morph.surfaceIndex = static_cast<uint32_t>(asset.surfaces.size() - 1u);
    morph.targetCount = static_cast<uint32_t>(primitive.morphTargets.size());
    morph.sourceVertexCount = sourceVertexCount;
    morph.firstSourceVertex = static_cast<uint32_t>(asset.packedMorphSourceVertices.size());
    morph.firstDeltaRange = static_cast<uint32_t>(asset.morphDeltaRanges.size());
    for (uint32_t vertex = 0; vertex < surface.vertexCount; ++vertex) {
        asset.packedMorphSourceVertices.push_back(asset.packedVertices[surface.firstVertex + vertex].sourceVertex);
    }

    // 目標ごとの疎な列を、元の頂点ごとの区間（中は目標の番号順）に並べ直す。
    std::vector<uint32_t> cursor(static_cast<size_t>(sourceVertexCount) + 1u, 0u);
    for (const MorphTargetDeltas& target : primitive.morphTargets) {
        for (const uint32_t vertex : target.vertexIndices) {
            ++cursor[vertex];
        }
    }
    uint32_t next = static_cast<uint32_t>(asset.morphDeltas.size());
    for (uint32_t vertex = 0; vertex <= sourceVertexCount; ++vertex) {
        const uint32_t count = cursor[vertex];
        cursor[vertex] = next;
        asset.morphDeltaRanges.push_back(next);
        next += count;
    }
    asset.morphDeltas.resize(next);
    for (uint32_t targetIndex = 0; targetIndex < morph.targetCount; ++targetIndex) {
        const MorphTargetDeltas& target = primitive.morphTargets[targetIndex];
        for (size_t entry = 0; entry < target.vertexIndices.size(); ++entry) {
            const uint32_t vertex = target.vertexIndices[entry];
            const MATH::Vec3 baseNormal =
                skinned ? primitive.skinnedVertices[vertex].normal : primitive.staticVertices[vertex].normal;
            ClusterMorphDelta& delta = asset.morphDeltas[cursor[vertex]++];
            delta.targetIndex = targetIndex;
            delta.position =
                skinned ? target.positionDeltas[entry] : MATH::TransformVector(matrix, target.positionDeltas[entry]);
            delta.normal = MODELS::TransformMorphNormalDelta(normalTransform, baseNormal, target.normalDeltas[entry]);
        }
    }

    surface.morphIndex = static_cast<uint32_t>(asset.morphSurfaces.size());
    asset.morphSurfaces.push_back(morph);
}

} // namespace HIKARI::ASSETS::GEOMETRY::COOKING
