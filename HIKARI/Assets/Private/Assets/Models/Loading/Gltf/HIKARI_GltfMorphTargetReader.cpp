#include "Assets/Models/Loading/Gltf/HIKARI_GltfMorphTargetReader.h"

#include <cstddef>

namespace HIKARI::ASSETS::MODELS::GLTF {

namespace {
// これより小さい差分は動いていないものとして落とす（位置は 1 µm、法線は向きの差として見えない量）。
constexpr float kMinPositionDeltaSquared = 1.0e-12f;
constexpr float kMinNormalDeltaSquared = 1.0e-10f;

float LengthSquared(const float* value) { return value[0] * value[0] + value[1] * value[1] + value[2] * value[2]; }

bool ReadTargetAttribute(const Json& target, const char* attribute, const Json& accessors, const Json& bufferViews,
                         const BufferStorage& buffers, uint32_t vertexCount, std::vector<float>& out) {
    out.clear();
    if (!target.contains(attribute)) {
        return true;
    }
    int count = 0;
    return target[attribute].is_number_integer() &&
           ReadFloatAccessor(accessors, bufferViews, buffers, target[attribute].get<int>(), 3, out, &count) &&
           count == static_cast<int>(vertexCount);
}
} // namespace

bool ReadPrimitiveMorphTargets(const Json& primitive, const Json& accessors, const Json& bufferViews,
                               const BufferStorage& buffers, uint32_t vertexCount,
                               std::vector<MorphTargetDeltas>& outTargets, std::string& outMessage) {
    outTargets.clear();
    outMessage.clear();
    const auto targets = primitive.find("targets");
    if (targets == primitive.end() || !targets->is_array()) {
        return true;
    }
    outTargets.resize(targets->size());
    std::vector<float> positions;
    std::vector<float> normals;
    for (size_t targetIndex = 0; targetIndex < targets->size(); ++targetIndex) {
        const Json& target = (*targets)[targetIndex];
        if (!target.is_object() ||
            !ReadTargetAttribute(target, "POSITION", accessors, bufferViews, buffers, vertexCount, positions) ||
            !ReadTargetAttribute(target, "NORMAL", accessors, bufferViews, buffers, vertexCount, normals)) {
            outTargets.clear();
            outMessage = "target " + std::to_string(targetIndex) +
                         " has an unreadable POSITION/NORMAL accessor (FLOAT VEC3 with the primitive vertex count)";
            return false;
        }
        MorphTargetDeltas& deltas = outTargets[targetIndex];
        for (uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
            const size_t offset = static_cast<size_t>(vertex) * 3u;
            const float* position = positions.empty() ? nullptr : positions.data() + offset;
            const float* normal = normals.empty() ? nullptr : normals.data() + offset;
            const bool moves = (position != nullptr && LengthSquared(position) > kMinPositionDeltaSquared) ||
                               (normal != nullptr && LengthSquared(normal) > kMinNormalDeltaSquared);
            if (!moves) {
                continue;
            }
            deltas.vertexIndices.push_back(vertex);
            deltas.positionDeltas.push_back(position != nullptr ? MATH::Vec3{position[0], position[1], position[2]}
                                                                : MATH::Vec3{});
            deltas.normalDeltas.push_back(normal != nullptr ? MATH::Vec3{normal[0], normal[1], normal[2]}
                                                            : MATH::Vec3{});
        }
    }
    return true;
}

void ReadMeshMorphTargetInfo(const Json& mesh, size_t targetCount, MeshAsset& outMesh) {
    outMesh.morphTargetNames.clear();
    outMesh.morphDefaultWeights.assign(targetCount, 0.0f);
    if (targetCount == 0u) {
        return;
    }
    const Json* names = nullptr;
    if (const auto extras = mesh.find("extras"); extras != mesh.end() && extras->is_object()) {
        if (const auto found = extras->find("targetNames"); found != extras->end() && found->is_array()) {
            names = &*found;
        }
    }
    outMesh.morphTargetNames.reserve(targetCount);
    for (size_t index = 0; index < targetCount; ++index) {
        const bool named = names != nullptr && index < names->size() && (*names)[index].is_string();
        outMesh.morphTargetNames.push_back(named ? (*names)[index].get<std::string>()
                                                 : "Target" + std::to_string(index));
    }
    if (const auto weights = mesh.find("weights"); weights != mesh.end() && weights->is_array()) {
        for (size_t index = 0; index < targetCount && index < weights->size(); ++index) {
            if ((*weights)[index].is_number()) {
                outMesh.morphDefaultWeights[index] = (*weights)[index].get<float>();
            }
        }
    }
}

} // namespace HIKARI::ASSETS::MODELS::GLTF
