#include "Render3D/GpuDriven/HIKARI_GpuScenePoseBuilder.h"

#include <bit>
#include <cstring>

#include "Render3D/Resources/HIKARI_ClusterGeometryResourceSystem.h"
#include "RenderContracts/Model/HIKARI_PoseNodeMatrices.h"

namespace HIKARI::RENDER3D::GPUDRIVEN {

namespace {
bool BuildJointPalette(const ModelAsset& model, int skinIndex, const std::vector<MATH::Mat4>& localNodeGlobals,
                       std::vector<MATH::Mat4>& outPalette) {
    outPalette.clear();
    const SkeletonAsset* skin = model.FindSkin(skinIndex);
    if (skin == nullptr) {
        return false;
    }

    outPalette.resize(skin->joints.size(), MATH::Mat4::Identity());
    for (size_t jointIndex = 0; jointIndex < skin->joints.size(); ++jointIndex) {
        const SkeletonJoint& joint = skin->joints[jointIndex];
        if (joint.nodeIndex < 0 || joint.nodeIndex >= static_cast<int>(localNodeGlobals.size())) {
            continue;
        }
        outPalette[jointIndex] = localNodeGlobals[static_cast<size_t>(joint.nodeIndex)] * joint.inverseBindMatrix;
    }
    return true;
}
} // namespace

GpuScenePoseBuilder::PoseEntry* GpuScenePoseBuilder::ResolvePoseEntry(const GpuSceneSurfaceRecord& record) {
    if (record.model == nullptr) {
        return nullptr;
    }

    for (PoseEntry& entry : entries_) {
        if (entry.objectId == record.objectId && entry.objectVersion == record.objectVersion &&
            entry.model == record.model) {
            return &entry;
        }
    }

    PoseEntry entry{};
    entry.objectId = record.objectId;
    entry.objectVersion = record.objectVersion;
    entry.model = record.model;
    ANIMATION::AnimationLocalPose bindPose{};
    const ANIMATION::AnimationLocalPose* pose = nullptr;
    if (record.animationPose != nullptr && record.animationPose->localPose.IsValidFor(record.model->nodes.size())) {
        pose = &record.animationPose->localPose;
    } else {
        bindPose.nodes.reserve(record.model->nodes.size());
        for (const ModelNode& node : record.model->nodes) {
            bindPose.nodes.push_back(node.localTransform);
        }
        pose = &bindPose;
    }
    (void)ANIMATION::POSE_EVALUATION::BuildNodeGlobalMatrices(*record.model, pose, entry.localNodeGlobals);

    entries_.push_back(std::move(entry));
    return &entries_.back();
}

const std::vector<MATH::Mat4>* GpuScenePoseBuilder::ResolveJointPalette(const GpuSceneSurfaceRecord& record) {
    if (record.model == nullptr || record.surface == nullptr) {
        return nullptr;
    }
    const int skinIndex = record.surface->skinIndex;
    if (skinIndex < 0) {
        return nullptr;
    }

    PoseEntry* entry = ResolvePoseEntry(record);
    if (entry == nullptr) {
        return nullptr;
    }

    auto found = entry->palettesBySkin.find(skinIndex);
    if (found != entry->palettesBySkin.end()) {
        return &found->second;
    }

    std::vector<MATH::Mat4>& palette = entry->palettesBySkin[skinIndex];
    if (!BuildJointPalette(*record.model, skinIndex, entry->localNodeGlobals, palette)) {
        entry->palettesBySkin.erase(skinIndex);
        return nullptr;
    }
    return &palette;
}

bool GpuScenePoseBuilder::BuildMorphWeightBlock(const GpuSceneSurfaceRecord& record,
                                                std::vector<MATH::Mat4>& outBlock) {
    outBlock.clear();
    if (record.model == nullptr || !record.key.resources.clusterGeometry) {
        return false;
    }
    const ClusterGeometryResourceRecord* resource = GetClusterGeometryResource(record.key.resources.clusterGeometry);
    if (resource == nullptr || !resource->ready || resource->layout.morphSurfaceCount == 0u) {
        return false;
    }
    const uint32_t count = resource->layout.morphSurfaceCount;
    std::vector<uint32_t> words(1u + 2u * static_cast<size_t>(count), 0u);
    words[0] = count;
    bool active = false;
    for (const CLUSTER::ClusterGeometrySurfaceRange& range : resource->surfaceRanges) {
        if (range.morphIndex >= count || range.meshIndex >= record.model->meshes.size() ||
            words[2u + 2u * static_cast<size_t>(range.morphIndex)] != 0u) {
            continue;
        }
        const std::vector<float>& weights =
            record.morphWeights != nullptr && range.meshIndex < record.morphWeights->meshes.size()
                ? record.morphWeights->meshes[range.meshIndex]
                : record.model->meshes[range.meshIndex].morphDefaultWeights;
        words[1u + 2u * static_cast<size_t>(range.morphIndex)] = static_cast<uint32_t>(words.size() * sizeof(uint32_t));
        words[2u + 2u * static_cast<size_t>(range.morphIndex)] = static_cast<uint32_t>(weights.size());
        for (const float weight : weights) {
            words.push_back(std::bit_cast<uint32_t>(weight));
            active = active || weight != 0.0f;
        }
    }
    if (!active) {
        return false;
    }
    constexpr size_t kWordsPerMatrix = sizeof(MATH::Mat4) / sizeof(uint32_t);
    words.resize((words.size() + kWordsPerMatrix - 1u) / kWordsPerMatrix * kWordsPerMatrix, 0u);
    outBlock.resize(words.size() / kWordsPerMatrix);
    std::memcpy(outBlock.data(), words.data(), words.size() * sizeof(uint32_t));
    return true;
}

bool GpuScenePoseBuilder::IsMorphTargetSurface(const GpuSceneSurfaceRecord& record) {
    const CLUSTER::ClusterGeometrySurfaceRange* range = FindClusterGeometrySurfaceRange(
        record.key.resources.clusterGeometry, record.nodeIndex, record.meshIndex, record.primitiveIndex);
    return range != nullptr && range->morphIndex != CLUSTER::kInvalidClusterIndex;
}

} // namespace HIKARI::RENDER3D::GPUDRIVEN
