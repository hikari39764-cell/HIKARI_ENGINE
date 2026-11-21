#include "RenderContracts/Geometry/HIKARI_ClusterGeometryPacked.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <DirectXPackedVector.h>

#include "Core/Numeric/HIKARI_IntegerConversion.h"
#include "Core/Serialization/Binary/HIKARI_BinaryBuffer.h"
#include "RenderContracts/Model/HIKARI_ModelBounds.h"

namespace HIKARI::RENDER3D::CLUSTER {

namespace {
using SERIALIZATION::BINARY::BUFFER::AppendTrivial;
using SERIALIZATION::BINARY::BUFFER::OverwriteTrivial;

static_assert(kHcmeshMaxVerticesPerMeshlet <= 256u,
              "Packed meshlet primitive indices require 8-bit local vertex indices.");

uint32_t AlignUp(uint32_t value, uint32_t alignment) { return (value + alignment - 1u) & ~(alignment - 1u); }

uint16_t PackSnorm16(float value) {
    const float clamped = std::clamp(value, -1.0f, 1.0f);
    const int32_t quantized = static_cast<int32_t>(std::round(clamped * 32767.0f));
    return static_cast<uint16_t>(static_cast<int16_t>(std::clamp(quantized, -32767, 32767)));
}

uint16_t PackHalf16(float value) { return static_cast<uint16_t>(DirectX::PackedVector::XMConvertFloatToHalf(value)); }

uint16_t PackUnorm16(float value) {
    return static_cast<uint16_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 65535.0f));
}

// UV の組が全頂点で 0〜1 に収まるか（書き出しの丸めで僅かに外れる分は許す）。
bool FitsUnitRange(const std::vector<ClusterVertex>& vertices, MATH::Vec2 ClusterVertex::* uv) {
    constexpr float kTolerance = 1.0e-5f;
    return std::all_of(vertices.begin(), vertices.end(), [uv](const ClusterVertex& vertex) {
        const MATH::Vec2& value = vertex.*uv;
        return value.x >= -kTolerance && value.x <= 1.0f + kTolerance && value.y >= -kTolerance &&
               value.y <= 1.0f + kTolerance;
    });
}

uint16_t PackUv16(float value, bool unorm) { return unorm ? PackUnorm16(value) : PackHalf16(value); }

uint32_t PackPair16(uint16_t low, uint16_t high) {
    return static_cast<uint32_t>(low) | (static_cast<uint32_t>(high) << 16u);
}

MATH::Vec4 BoundsMin4(const Bounds& bounds) { return {bounds.min.x, bounds.min.y, bounds.min.z, 1.0f}; }

MATH::Vec4 BoundsMax4(const Bounds& bounds) { return {bounds.max.x, bounds.max.y, bounds.max.z, 1.0f}; }

const Bounds& ResolveLodMetricBounds(const ClusterSurfaceSection& section) {
    return BOUNDS::IsUsable(section.lodMetricBounds) ? section.lodMetricBounds : section.localBounds;
}

uint32_t AlignSection(std::vector<uint8_t>& bytes) {
    const uint32_t offset = NUMERIC::SaturateToUint32(bytes.size());
    const uint32_t alignedOffset = AlignUp(offset, kClusterGeometryGpuSectionAlignment);
    bytes.resize(alignedOffset);
    return alignedOffset;
}
// --- GPU 形式への変換関数群 ---
ClusterGeometrySurfaceRange ToSurfaceRange(uint32_t surfaceIndex, const ClusterSurface& source) {
    ClusterGeometrySurfaceRange range{};
    range.surfaceIndex = surfaceIndex;
    range.nodeIndex = source.nodeIndex;
    range.meshIndex = source.meshIndex;
    range.primitiveIndex = source.primitiveIndex;
    range.materialIndex = source.materialIndex;
    range.firstCluster = source.firstCluster;
    range.clusterCount = source.clusterCount;
    range.flags = source.flags;
    range.firstIndex = source.firstIndex;
    range.indexCount = source.indexCount;
    range.firstVertex = source.firstVertex;
    range.vertexCount = source.vertexCount;
    range.firstPage = source.firstPage;
    range.pageCount = source.pageCount;
    range.firstPrimitive = source.firstPrimitive;
    range.primitiveCount = source.primitiveCount;
    range.firstLodRange = source.firstLodRange;
    range.lodRangeCount = source.lodRangeCount;
    range.morphIndex = source.morphIndex;
    return range;
}

ClusterGeometryGpuSurface ToGpuSurface(const ClusterSurface& source) {
    ClusterGeometryGpuSurface gpu{};
    gpu.nodeIndex = source.nodeIndex;
    gpu.meshIndex = source.meshIndex;
    gpu.primitiveIndex = source.primitiveIndex;
    gpu.materialIndex = source.materialIndex;
    gpu.firstCluster = source.firstCluster;
    gpu.clusterCount = source.clusterCount;
    gpu.firstIndex = source.firstIndex;
    gpu.indexCount = source.indexCount;
    gpu.firstVertex = source.firstVertex;
    gpu.vertexCount = source.vertexCount;
    gpu.flags = source.flags;
    gpu.firstPage = source.firstPage;
    gpu.pageCount = source.pageCount;
    gpu.firstPrimitive = source.firstPrimitive;
    gpu.primitiveCount = source.primitiveCount;
    gpu.firstLodRange = source.firstLodRange;
    gpu.lodRangeCount = source.lodRangeCount;
    gpu.firstSection = source.firstSection;
    gpu.sectionCount = source.sectionCount;
    gpu.morphIndex = source.morphIndex;
    gpu.boundsMin = BoundsMin4(source.localBounds);
    gpu.boundsMax = BoundsMax4(source.localBounds);
    return gpu;
}

template <typename Destination>
Destination BuildSurfaceLodRangeRecord(const ClusterSurfaceLodRange& source) {
    Destination range{};
    range.surfaceIndex = source.surfaceIndex;
    range.lodIndex = source.lodIndex;
    range.firstCluster = source.firstCluster;
    range.clusterCount = source.clusterCount;
    range.firstIndex = source.firstIndex;
    range.indexCount = source.indexCount;
    range.firstVertex = source.firstVertex;
    range.vertexCount = source.vertexCount;
    range.firstPage = source.firstPage;
    range.pageCount = source.pageCount;
    range.firstPrimitive = source.firstPrimitive;
    range.primitiveCount = source.primitiveCount;
    range.geometricError = source.geometricError;
    range.minScreenRadius = source.minScreenRadius;
    range.flags = source.flags;
    range.sectionIndex = source.sectionIndex;
    return range;
}

template <typename Destination>
Destination BuildSurfaceSectionRecord(const ClusterSurfaceSection& source) {
    Destination section{};
    section.surfaceIndex = source.surfaceIndex;
    section.sectionIndex = source.sectionIndex;
    section.firstCluster = source.firstCluster;
    section.clusterCount = source.clusterCount;
    section.firstIndex = source.firstIndex;
    section.indexCount = source.indexCount;
    section.firstVertex = source.firstVertex;
    section.vertexCount = source.vertexCount;
    section.firstPage = source.firstPage;
    section.pageCount = source.pageCount;
    section.firstPrimitive = source.firstPrimitive;
    section.primitiveCount = source.primitiveCount;
    section.firstLodRange = source.firstLodRange;
    section.lodRangeCount = source.lodRangeCount;
    section.flags = source.flags;
    section.boundsMin = BoundsMin4(source.localBounds);
    section.boundsMax = BoundsMax4(source.localBounds);
    section.lodMetricCenterRadius = BOUNDS::ComputeCenterRadius(ResolveLodMetricBounds(source));
    section.lodErrorBudgetNdc = source.lodErrorBudgetNdc;
    return section;
}

ClusterGeometryGpuCluster ToGpuCluster(const MeshCluster& source) {
    ClusterGeometryGpuCluster gpu{};
    gpu.surfaceIndex = source.surfaceIndex;
    gpu.firstIndex = source.firstIndex;
    gpu.indexCount = source.indexCount;
    gpu.firstVertex = source.firstVertex;
    gpu.vertexCount = source.vertexCount;
    gpu.triangleCount = source.triangleCount;
    gpu.flags = source.flags;
    gpu.firstPrimitive = source.firstPrimitive;
    gpu.boundsMin = BoundsMin4(source.localBounds);
    gpu.boundsMax = BoundsMax4(source.localBounds);
    gpu.sphereCenterRadius = {source.sphereCenter.x, source.sphereCenter.y, source.sphereCenter.z, source.sphereRadius};
    gpu.coneApex = {source.coneApex.x, source.coneApex.y, source.coneApex.z, source.coneReserved};
    gpu.coneAxisCutoff = {source.coneAxis.x, source.coneAxis.y, source.coneAxis.z, source.coneCutoff};
    return gpu;
}

ClusterGeometryGpuPage ToGpuPage(const ClusterPage& source) {
    ClusterGeometryGpuPage gpu{};
    gpu.firstCluster = source.firstCluster;
    gpu.clusterCount = source.clusterCount;
    gpu.firstIndex = source.firstIndex;
    gpu.indexCount = source.indexCount;
    gpu.firstVertex = source.firstVertex;
    gpu.vertexCount = source.vertexCount;
    gpu.firstPrimitive = source.firstPrimitive;
    gpu.primitiveCount = source.primitiveCount;
    gpu.boundsMin = BoundsMin4(source.localBounds);
    gpu.boundsMax = BoundsMax4(source.localBounds);
    return gpu;
}

ClusterGeometryGpuMeshletPrimitive ToGpuMeshletPrimitive(const MeshletPrimitive& source) {
    ClusterGeometryGpuMeshletPrimitive gpu{};
    gpu.packedIndices = (source.i0 & 0xffu) | ((source.i1 & 0xffu) << 8u) | ((source.i2 & 0xffu) << 16u) |
                        ((source.reserved0 & 0xffu) << 24u);
    return gpu;
}

ClusterGeometryGpuVertexPosition ToGpuVertexPosition(const ClusterVertex& source) {
    ClusterGeometryGpuVertexPosition gpu{};
    gpu.position = {source.position.x, source.position.y, source.position.z};
    return gpu;
}

ClusterGeometryGpuVertexAttributes ToGpuVertexAttributes(const ClusterVertex& source, uint32_t geometryFlags) {
    const bool unormUv0 = HasFlag(geometryFlags, ClusteredGeometryFlags::UnormUv0);
    const bool unormUv1 = HasFlag(geometryFlags, ClusteredGeometryFlags::UnormUv1);
    ClusterGeometryGpuVertexAttributes gpu{};
    gpu.normalXY = PackPair16(PackSnorm16(source.normal.x), PackSnorm16(source.normal.y));
    gpu.normalZ_TangentW = PackPair16(PackSnorm16(source.normal.z), PackSnorm16(source.tangent.w));
    gpu.tangentXY = PackPair16(PackSnorm16(source.tangent.x), PackSnorm16(source.tangent.y));
    gpu.tangentZ_Uv0X = PackPair16(PackSnorm16(source.tangent.z), PackUv16(source.uv0.x, unormUv0));
    gpu.uv0Y_Uv1X = PackPair16(PackUv16(source.uv0.y, unormUv0), PackUv16(source.uv1.x, unormUv1));
    gpu.uv1Y_Reserved0 = PackPair16(PackUv16(source.uv1.y, unormUv1), 0u);
    return gpu;
}

ClusterGeometryGpuMorphDelta ToGpuMorphDelta(const ClusterMorphDelta& source) {
    ClusterGeometryGpuMorphDelta gpu{};
    gpu.position = source.position;
    gpu.normalXY = PackPair16(PackHalf16(source.normal.x), PackHalf16(source.normal.y));
    gpu.normalZ_TargetIndex = PackPair16(PackHalf16(source.normal.z), static_cast<uint16_t>(source.targetIndex));
    return gpu;
}

// 形態目標の記録は表面の数だけ。差分の区間が差分列に収まり、目標の番号が 16 bit に入る時だけ詰める。
bool AreMorphStreamsPackable(const ClusteredGeometryAsset& asset) {
    for (const ClusterMorphSurface& morph : asset.morphSurfaces) {
        if (morph.surfaceIndex >= asset.surfaces.size() || morph.targetCount > 0x10000u ||
            static_cast<uint64_t>(morph.firstSourceVertex) + asset.surfaces[morph.surfaceIndex].vertexCount >
                asset.packedMorphSourceVertices.size() ||
            static_cast<uint64_t>(morph.firstDeltaRange) + morph.sourceVertexCount + 1u >
                asset.morphDeltaRanges.size()) {
            return false;
        }
    }
    return std::all_of(asset.morphDeltaRanges.begin(), asset.morphDeltaRanges.end(),
                       [&asset](uint32_t range) { return range <= asset.morphDeltas.size(); });
}

ClusterGeometryGpuSkinVertex ToGpuSkinVertex(const ClusterSkinVertex& source) {
    ClusterGeometryGpuSkinVertex gpu{};
    gpu.joints01 = PackPair16(source.joints[0], source.joints[1]);
    gpu.joints23 = PackPair16(source.joints[2], source.joints[3]);
    gpu.weights01 = PackPair16(PackHalf16(source.weights[0]), PackHalf16(source.weights[1]));
    gpu.weights23 = PackPair16(PackHalf16(source.weights[2]), PackHalf16(source.weights[3]));
    return gpu;
}
} // namespace

ClusterGeometryPackedLayout MakeClusterGeometryPackedLayout(const ClusterGeometryGpuHeader& geometryHeader,
                                                            const ClusterGeometryGpuHeader& metadataHeader) noexcept {
    ClusterGeometryPackedLayout layout{};
    layout.surfaceCount = metadataHeader.surfaceCount;
    layout.surfaceLodRangeCount = metadataHeader.surfaceLodRangeCount;
    layout.surfaceSectionCount = metadataHeader.surfaceSectionCount;
    layout.clusterCount = metadataHeader.clusterCount;
    layout.pageCount = metadataHeader.pageCount;
    layout.vertexCount = geometryHeader.vertexCount;
    layout.skinVertexCount = geometryHeader.skinVertexCount;
    layout.indexCount = geometryHeader.indexCount;
    layout.materialSlotCount = geometryHeader.materialSlotCount;
    layout.surfaceOffsetBytes = metadataHeader.surfaceOffsetBytes;
    layout.surfaceLodRangeOffsetBytes = metadataHeader.surfaceLodRangeOffsetBytes;
    layout.surfaceSectionOffsetBytes = metadataHeader.surfaceSectionOffsetBytes;
    layout.clusterOffsetBytes = metadataHeader.clusterOffsetBytes;
    layout.pageOffsetBytes = metadataHeader.pageOffsetBytes;
    layout.vertexOffsetBytes = geometryHeader.vertexOffsetBytes;
    layout.skinVertexOffsetBytes = geometryHeader.skinVertexOffsetBytes;
    layout.indexOffsetBytes = geometryHeader.indexOffsetBytes;
    layout.materialSlotOffsetBytes = geometryHeader.materialSlotOffsetBytes;
    layout.meshletPrimitiveCount = geometryHeader.meshletPrimitiveCount;
    layout.meshletPrimitiveOffsetBytes = geometryHeader.meshletPrimitiveOffsetBytes;
    layout.morphSurfaceCount = geometryHeader.morphSurfaceCount;
    layout.morphSurfaceOffsetBytes = geometryHeader.morphSurfaceOffsetBytes;
    layout.morphDeltaCount = geometryHeader.morphDeltaCount;
    layout.morphDeltaOffsetBytes = geometryHeader.morphDeltaOffsetBytes;
    layout.totalTriangleCount = metadataHeader.totalTriangleCount;
    layout.totalVertexCount = metadataHeader.totalVertexCount;
    layout.flags = metadataHeader.flags;
    layout.byteSize = geometryHeader.byteSize;
    layout.localBoundsMin = metadataHeader.localBoundsMin;
    layout.localBoundsMax = metadataHeader.localBoundsMax;
    return layout;
}

bool PackClusterGeometryForGpu(const ClusteredGeometryAsset& asset, const ClusterGeometryPackOptions& options,
                               ClusterGeometryPackedBytes& outPacked, std::string* outMessage) {
    outPacked = {};
    if (!asset.valid || asset.surfaces.empty() || asset.clusters.empty() || asset.packedVertices.empty() ||
        asset.meshletPrimitives.empty()) {
        if (outMessage != nullptr) {
            *outMessage = "[ClusterGeometryPack] invalid source asset";
        }
        return false;
    }
    if (options.includeFallbackIndices && asset.packedIndices.empty()) {
        if (outMessage != nullptr) {
            *outMessage = "[ClusterGeometryPack] fallback index data is required but missing";
        }
        return false;
    }
    const bool hasSkinningData = (asset.flags & static_cast<uint32_t>(ClusteredGeometryFlags::SkinningData)) != 0u;
    if (hasSkinningData && asset.packedSkinningVertices.size() != asset.packedVertices.size()) {
        if (outMessage != nullptr) {
            *outMessage = "[ClusterGeometryPack] skin stream must be parallel to the packed vertex stream";
        }
        return false;
    }
    const bool hasMorphData = (asset.flags & static_cast<uint32_t>(ClusteredGeometryFlags::MorphData)) != 0u;
    if (hasMorphData != !asset.morphSurfaces.empty() || !AreMorphStreamsPackable(asset)) {
        if (outMessage != nullptr) {
            *outMessage = "[ClusterGeometryPack] morph target streams are inconsistent";
        }
        return false;
    }

    ClusterGeometryPackedBytes packed{};
    packed.metadataBytes.resize(sizeof(ClusterGeometryGpuHeader));
    packed.geometryBytes.resize(sizeof(ClusterGeometryGpuHeader));

    ClusterGeometryGpuHeader metadataHeader{};
    metadataHeader.flags = asset.flags;
    if (FitsUnitRange(asset.packedVertices, &ClusterVertex::uv0)) {
        AddFlag(metadataHeader.flags, ClusteredGeometryFlags::UnormUv0);
    }
    if (FitsUnitRange(asset.packedVertices, &ClusterVertex::uv1)) {
        AddFlag(metadataHeader.flags, ClusteredGeometryFlags::UnormUv1);
    }
    metadataHeader.surfaceCount = NUMERIC::SaturateToUint32(asset.surfaces.size());
    metadataHeader.surfaceLodRangeCount = NUMERIC::SaturateToUint32(asset.surfaceLodRanges.size());
    metadataHeader.surfaceSectionCount = NUMERIC::SaturateToUint32(asset.surfaceSections.size());
    metadataHeader.clusterCount = NUMERIC::SaturateToUint32(asset.clusters.size());
    metadataHeader.pageCount = NUMERIC::SaturateToUint32(asset.pages.size());
    metadataHeader.vertexCount = NUMERIC::SaturateToUint32(asset.packedVertices.size());
    metadataHeader.skinVertexCount =
        hasSkinningData ? NUMERIC::SaturateToUint32(asset.packedSkinningVertices.size()) : 0u;
    metadataHeader.indexCount =
        options.includeFallbackIndices ? NUMERIC::SaturateToUint32(asset.packedIndices.size()) : 0u;
    metadataHeader.materialSlotCount = NUMERIC::SaturateToUint32(asset.materialSlotMapping.size());
    metadataHeader.meshletPrimitiveCount = NUMERIC::SaturateToUint32(asset.meshletPrimitives.size());
    metadataHeader.totalTriangleCount = asset.totalTriangleCount;
    metadataHeader.totalVertexCount = asset.totalVertexCount;
    metadataHeader.localBoundsMin = BoundsMin4(asset.localBounds);
    metadataHeader.localBoundsMax = BoundsMax4(asset.localBounds);

    ClusterGeometryGpuHeader geometryHeader = metadataHeader;

    metadataHeader.surfaceOffsetBytes = AlignSection(packed.metadataBytes);
    packed.surfaceRanges.reserve(asset.surfaces.size());
    for (size_t surfaceIndex = 0; surfaceIndex < asset.surfaces.size(); ++surfaceIndex) {
        const ClusterSurface& surface = asset.surfaces[surfaceIndex];
        AppendTrivial(packed.metadataBytes, ToGpuSurface(surface));
        packed.surfaceRanges.push_back(ToSurfaceRange(NUMERIC::SaturateToUint32(surfaceIndex), surface));
    }

    metadataHeader.surfaceLodRangeOffsetBytes = AlignSection(packed.metadataBytes);
    packed.surfaceLodRanges.reserve(asset.surfaceLodRanges.size());
    for (const ClusterSurfaceLodRange& lodRange : asset.surfaceLodRanges) {
        AppendTrivial(packed.metadataBytes, BuildSurfaceLodRangeRecord<ClusterGeometryGpuSurfaceLodRange>(lodRange));
        packed.surfaceLodRanges.push_back(BuildSurfaceLodRangeRecord<ClusterGeometrySurfaceLodRange>(lodRange));
    }

    metadataHeader.surfaceSectionOffsetBytes = AlignSection(packed.metadataBytes);
    packed.surfaceSections.reserve(asset.surfaceSections.size());
    for (const ClusterSurfaceSection& section : asset.surfaceSections) {
        AppendTrivial(packed.metadataBytes, BuildSurfaceSectionRecord<ClusterGeometryGpuSurfaceSection>(section));
        packed.surfaceSections.push_back(BuildSurfaceSectionRecord<ClusterGeometrySurfaceSection>(section));
    }

    metadataHeader.clusterOffsetBytes = AlignSection(packed.metadataBytes);
    for (const MeshCluster& cluster : asset.clusters) {
        AppendTrivial(packed.metadataBytes, ToGpuCluster(cluster));
    }

    metadataHeader.pageOffsetBytes = AlignSection(packed.metadataBytes);
    for (const ClusterPage& page : asset.pages) {
        AppendTrivial(packed.metadataBytes, ToGpuPage(page));
    }

    geometryHeader.vertexOffsetBytes = AlignSection(packed.geometryBytes);
    for (const ClusterVertex& vertex : asset.packedVertices) {
        AppendTrivial(packed.geometryBytes, ToGpuVertexPosition(vertex));
    }

    // 属性列は position 列の直後に隙間なく続ける。HLSL 側は
    // vertexOffsetBytes + vertexCount * POSITION_BYTES で属性先頭を導出する
    // (HikariClusterVertexAttributeOffset) ため、ここに padding を入れてはならない。
    for (const ClusterVertex& vertex : asset.packedVertices) {
        AppendTrivial(packed.geometryBytes, ToGpuVertexAttributes(vertex, metadataHeader.flags));
    }

    if (hasSkinningData) {
        geometryHeader.skinVertexOffsetBytes = AlignSection(packed.geometryBytes);
        for (const ClusterSkinVertex& vertex : asset.packedSkinningVertices) {
            AppendTrivial(packed.geometryBytes, ToGpuSkinVertex(vertex));
        }
    }

    if (options.includeFallbackIndices) {
        geometryHeader.indexOffsetBytes = AlignSection(packed.geometryBytes);
        std::vector<uint16_t> gpuIndices(asset.packedIndices.size(), 0u);
        for (const MeshCluster& cluster : asset.clusters) {
            const uint32_t indexEnd = cluster.firstIndex + cluster.indexCount;
            if (indexEnd > asset.packedIndices.size()) {
                continue;
            }
            for (uint32_t indexOffset = 0; indexOffset < cluster.indexCount; ++indexOffset) {
                const uint32_t sourceIndex = cluster.firstIndex + indexOffset;
                gpuIndices[sourceIndex] = static_cast<uint16_t>(asset.packedIndices[sourceIndex] & 0xffffu);
            }
        }
        for (const uint16_t index : gpuIndices) {
            AppendTrivial(packed.geometryBytes, index);
        }
    }

    geometryHeader.meshletPrimitiveOffsetBytes = AlignSection(packed.geometryBytes);
    for (const MeshletPrimitive& primitive : asset.meshletPrimitives) {
        AppendTrivial(packed.geometryBytes, ToGpuMeshletPrimitive(primitive));
    }

    geometryHeader.materialSlotOffsetBytes = AlignSection(packed.geometryBytes);
    for (const uint32_t materialSlot : asset.materialSlotMapping) {
        AppendTrivial(packed.geometryBytes, materialSlot);
    }

    if (hasMorphData) {
        const uint32_t sourceVertexOffsetBytes = AlignSection(packed.geometryBytes);
        for (const uint32_t sourceVertex : asset.packedMorphSourceVertices) {
            AppendTrivial(packed.geometryBytes, sourceVertex);
        }
        const uint32_t deltaRangeOffsetBytes = AlignSection(packed.geometryBytes);
        for (const uint32_t range : asset.morphDeltaRanges) {
            AppendTrivial(packed.geometryBytes, range);
        }
        geometryHeader.morphDeltaCount = NUMERIC::SaturateToUint32(asset.morphDeltas.size());
        geometryHeader.morphDeltaOffsetBytes = AlignSection(packed.geometryBytes);
        for (const ClusterMorphDelta& delta : asset.morphDeltas) {
            AppendTrivial(packed.geometryBytes, ToGpuMorphDelta(delta));
        }
        geometryHeader.morphSurfaceCount = NUMERIC::SaturateToUint32(asset.morphSurfaces.size());
        geometryHeader.morphSurfaceOffsetBytes = AlignSection(packed.geometryBytes);
        for (const ClusterMorphSurface& morph : asset.morphSurfaces) {
            ClusterGeometryGpuMorphSurface gpu{};
            gpu.surfaceIndex = morph.surfaceIndex;
            gpu.targetCount = morph.targetCount;
            gpu.sourceVertexCount = morph.sourceVertexCount;
            gpu.sourceVertexOffsetBytes =
                sourceVertexOffsetBytes + morph.firstSourceVertex * static_cast<uint32_t>(sizeof(uint32_t));
            gpu.deltaRangeOffsetBytes =
                deltaRangeOffsetBytes + morph.firstDeltaRange * static_cast<uint32_t>(sizeof(uint32_t));
            gpu.firstVertex = asset.surfaces[morph.surfaceIndex].firstVertex;
            gpu.vertexCount = asset.surfaces[morph.surfaceIndex].vertexCount;
            AppendTrivial(packed.geometryBytes, gpu);
        }
    }

    packed.metadataBytes.resize(
        AlignUp(NUMERIC::SaturateToUint32(packed.metadataBytes.size()), kClusterGeometryGpuSectionAlignment));
    packed.geometryBytes.resize(
        AlignUp(NUMERIC::SaturateToUint32(packed.geometryBytes.size()), kClusterGeometryGpuSectionAlignment));

    metadataHeader.vertexOffsetBytes = geometryHeader.vertexOffsetBytes;
    metadataHeader.skinVertexCount = geometryHeader.skinVertexCount;
    metadataHeader.skinVertexOffsetBytes = geometryHeader.skinVertexOffsetBytes;
    metadataHeader.indexOffsetBytes = geometryHeader.indexOffsetBytes;
    metadataHeader.materialSlotOffsetBytes = geometryHeader.materialSlotOffsetBytes;
    metadataHeader.meshletPrimitiveOffsetBytes = geometryHeader.meshletPrimitiveOffsetBytes;
    metadataHeader.morphSurfaceCount = geometryHeader.morphSurfaceCount;
    metadataHeader.morphSurfaceOffsetBytes = geometryHeader.morphSurfaceOffsetBytes;
    metadataHeader.morphDeltaCount = geometryHeader.morphDeltaCount;
    metadataHeader.morphDeltaOffsetBytes = geometryHeader.morphDeltaOffsetBytes;
    metadataHeader.byteSize = NUMERIC::SaturateToUint32(packed.metadataBytes.size());

    geometryHeader.surfaceOffsetBytes = metadataHeader.surfaceOffsetBytes;
    geometryHeader.surfaceLodRangeOffsetBytes = metadataHeader.surfaceLodRangeOffsetBytes;
    geometryHeader.surfaceSectionOffsetBytes = metadataHeader.surfaceSectionOffsetBytes;
    geometryHeader.clusterOffsetBytes = metadataHeader.clusterOffsetBytes;
    geometryHeader.pageOffsetBytes = metadataHeader.pageOffsetBytes;
    geometryHeader.byteSize = NUMERIC::SaturateToUint32(packed.geometryBytes.size());

    if (!OverwriteTrivial(std::span<uint8_t>(packed.metadataBytes.data(), packed.metadataBytes.size()), 0u,
                          metadataHeader) ||
        !OverwriteTrivial(std::span<uint8_t>(packed.geometryBytes.data(), packed.geometryBytes.size()), 0u,
                          geometryHeader)) {
        if (outMessage != nullptr) {
            *outMessage = "[ClusterGeometryPack] failed to write packed headers";
        }
        return false;
    }

    packed.layout = MakeClusterGeometryPackedLayout(geometryHeader, metadataHeader);
    packed.metadataByteSize = metadataHeader.byteSize;

    outPacked = std::move(packed);
    if (outMessage != nullptr) {
        *outMessage = "[ClusterGeometryPack] packed GPU-ready cluster geometry";
    }
    return true;
}

} // namespace HIKARI::RENDER3D::CLUSTER
