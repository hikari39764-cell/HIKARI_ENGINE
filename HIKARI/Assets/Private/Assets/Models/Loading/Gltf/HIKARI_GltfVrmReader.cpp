#include "Assets/Models/Loading/Gltf/HIKARI_GltfVrmReader.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace HIKARI::ASSETS::MODELS::GLTF {

namespace {

ExpressionOverrideMode ReadOverride(const Json& expression, const char* key) {
    const std::string value = expression.value(key, std::string("none"));
    if (value == "block") {
        return ExpressionOverrideMode::Block;
    }
    return value == "blend" ? ExpressionOverrideMode::Blend : ExpressionOverrideMode::None;
}

void ReadExpression(const std::string& name, const Json& source, ModelAsset& asset, uint32_t& droppedBinds,
                    uint32_t& materialBinds) {
    if (!source.is_object()) {
        return;
    }
    ModelExpression expression{};
    expression.name = name;
    expression.isBinary = source.value("isBinary", false);
    expression.overrideBlink = ReadOverride(source, "overrideBlink");
    expression.overrideLookAt = ReadOverride(source, "overrideLookAt");
    expression.overrideMouth = ReadOverride(source, "overrideMouth");
    if (const auto binds = source.find("morphTargetBinds"); binds != source.end() && binds->is_array()) {
        for (const Json& bind : *binds) {
            const int node = bind.value("node", -1);
            const int index = bind.value("index", -1);
            const float weight = bind.value("weight", 0.0f);
            const int mesh = node >= 0 && node < static_cast<int>(asset.nodes.size())
                                 ? asset.nodes[static_cast<size_t>(node)].meshIndex
                                 : -1;
            if (mesh < 0 || mesh >= static_cast<int>(asset.meshes.size()) || index < 0 ||
                index >= static_cast<int>(asset.meshes[static_cast<size_t>(mesh)].morphTargetNames.size()) ||
                !std::isfinite(weight)) {
                ++droppedBinds;
                continue;
            }
            expression.morphTargetBinds.push_back({static_cast<uint32_t>(mesh), static_cast<uint32_t>(index), weight});
        }
    }
    for (const char* key : {"materialColorBinds", "textureTransformBinds"}) {
        if (const auto binds = source.find(key); binds != source.end() && binds->is_array()) {
            materialBinds += static_cast<uint32_t>(binds->size());
        }
    }
    asset.expressions.push_back(std::move(expression));
}

MATH::Vec3 ReadVec3(const Json& source, const char* key, const MATH::Vec3& fallback) {
    const auto found = source.find(key);
    if (found == source.end() || !found->is_array() || found->size() != 3u) {
        return fallback;
    }
    for (const Json& component : *found) {
        if (!component.is_number()) {
            return fallback;
        }
    }
    return {(*found)[0].get<float>(), (*found)[1].get<float>(), (*found)[2].get<float>()};
}

bool IsFiniteNonNegative(float value) { return std::isfinite(value) && value >= 0.0f; }

} // namespace

void ReadVrmExpressions(const Json& root, ModelAsset& asset) {
    const auto extensions = root.find("extensions");
    if (extensions == root.end() || !extensions->is_object()) {
        return;
    }
    const auto vrm = extensions->find("VRMC_vrm");
    if (vrm == extensions->end() || !vrm->is_object()) {
        return;
    }
    uint32_t droppedBinds = 0u;
    uint32_t materialBinds = 0u;
    if (const auto expressions = vrm->find("expressions"); expressions != vrm->end() && expressions->is_object()) {
        for (const char* group : {"preset", "custom"}) {
            const auto entries = expressions->find(group);
            if (entries == expressions->end() || !entries->is_object()) {
                continue;
            }
            for (auto it = entries->begin(); it != entries->end(); ++it) {
                ReadExpression(it.key(), it.value(), asset, droppedBinds, materialBinds);
            }
        }
    }
    asset.importDiagnostics.messages.push_back(
        "[VRM] expressions imported=" + std::to_string(asset.expressions.size()) + " droppedMorphBinds=" +
        std::to_string(droppedBinds) + " ignoredMaterialBinds=" + std::to_string(materialBinds) +
        " (humanoid, lookAt and firstPerson are not imported)");
    if (droppedBinds > 0u || materialBinds > 0u) {
        ++asset.importDiagnostics.unsupportedFeatureCount;
    }
}

void ReadVrmSpringBones(const Json& root, ModelAsset& asset) {
    const auto extensions = root.find("extensions");
    if (extensions == root.end() || !extensions->is_object()) {
        return;
    }
    const auto spring = extensions->find("VRMC_springBone");
    if (spring == extensions->end() || !spring->is_object()) {
        return;
    }
    const int nodeCount = static_cast<int>(asset.nodes.size());
    uint32_t dropped = 0u;
    SpringBoneSetup setup{};

    // 碰撞体の番号は glTF の並びのまま組から引くので、落とした碰撞体の後ろは番号を詰め直す。
    std::vector<int> colliderRemap{};
    if (const auto colliders = spring->find("colliders"); colliders != spring->end() && colliders->is_array()) {
        for (const Json& source : *colliders) {
            SpringBoneCollider collider{};
            collider.node = source.value("node", -1);
            const auto shape = source.find("shape");
            const Json* sphere = nullptr;
            const Json* capsule = nullptr;
            if (shape != source.end() && shape->is_object()) {
                if (const auto found = shape->find("sphere"); found != shape->end() && found->is_object()) {
                    sphere = &*found;
                }
                if (const auto found = shape->find("capsule"); found != shape->end() && found->is_object()) {
                    capsule = &*found;
                }
            }
            const Json* body = sphere != nullptr ? sphere : capsule;
            if (collider.node < 0 || collider.node >= nodeCount || body == nullptr) {
                colliderRemap.push_back(-1);
                ++dropped;
                continue;
            }
            collider.shape = sphere != nullptr ? SpringBoneColliderShape::Sphere : SpringBoneColliderShape::Capsule;
            collider.offset = ReadVec3(*body, "offset", {});
            collider.radius = body->value("radius", 0.0f);
            collider.tail = ReadVec3(*body, "tail", collider.offset);
            if (!IsFiniteNonNegative(collider.radius)) {
                colliderRemap.push_back(-1);
                ++dropped;
                continue;
            }
            colliderRemap.push_back(static_cast<int>(setup.colliders.size()));
            setup.colliders.push_back(collider);
        }
    }

    std::vector<int> groupRemap{};
    if (const auto groups = spring->find("colliderGroups"); groups != spring->end() && groups->is_array()) {
        for (const Json& source : *groups) {
            SpringBoneColliderGroup group{};
            group.name = source.value("name", std::string{});
            if (const auto members = source.find("colliders"); members != source.end() && members->is_array()) {
                for (const Json& member : *members) {
                    const int index = member.is_number_integer() ? member.get<int>() : -1;
                    if (index < 0 || index >= static_cast<int>(colliderRemap.size()) ||
                        colliderRemap[static_cast<size_t>(index)] < 0) {
                        ++dropped;
                        continue;
                    }
                    group.colliders.push_back(static_cast<uint32_t>(colliderRemap[static_cast<size_t>(index)]));
                }
            }
            groupRemap.push_back(static_cast<int>(setup.colliderGroups.size()));
            setup.colliderGroups.push_back(std::move(group));
        }
    }

    if (const auto springs = spring->find("springs"); springs != spring->end() && springs->is_array()) {
        for (const Json& source : *springs) {
            SpringBoneChain chain{};
            chain.name = source.value("name", std::string{});
            chain.center = source.value("center", -1);
            if (chain.center >= nodeCount) {
                chain.center = -1;
                ++dropped;
            }
            if (const auto joints = source.find("joints"); joints != source.end() && joints->is_array()) {
                for (const Json& jointSource : *joints) {
                    SpringBoneJoint joint{};
                    joint.node = jointSource.value("node", -1);
                    joint.hitRadius = jointSource.value("hitRadius", 0.0f);
                    joint.stiffness = jointSource.value("stiffness", 1.0f);
                    joint.gravityPower = jointSource.value("gravityPower", 0.0f);
                    joint.gravityDir = MATH::Normalize(ReadVec3(jointSource, "gravityDir", {0.0f, -1.0f, 0.0f}));
                    joint.dragForce = jointSource.value("dragForce", 0.5f);
                    if (joint.node < 0 || joint.node >= nodeCount || !IsFiniteNonNegative(joint.hitRadius) ||
                        !IsFiniteNonNegative(joint.stiffness) || !IsFiniteNonNegative(joint.gravityPower) ||
                        !std::isfinite(joint.dragForce)) {
                        ++dropped;
                        continue;
                    }
                    joint.dragForce = std::clamp(joint.dragForce, 0.0f, 1.0f);
                    chain.joints.push_back(joint);
                }
            }
            if (const auto groups = source.find("colliderGroups"); groups != source.end() && groups->is_array()) {
                for (const Json& member : *groups) {
                    const int index = member.is_number_integer() ? member.get<int>() : -1;
                    if (index < 0 || index >= static_cast<int>(groupRemap.size())) {
                        ++dropped;
                        continue;
                    }
                    chain.colliderGroups.push_back(static_cast<uint32_t>(groupRemap[static_cast<size_t>(index)]));
                }
            }
            if (chain.joints.size() < 2u) {
                ++dropped;
                continue;
            }
            setup.springs.push_back(std::move(chain));
        }
    }

    size_t jointCount = 0u;
    for (const SpringBoneChain& chain : setup.springs) {
        jointCount += chain.joints.size();
    }
    asset.importDiagnostics.messages.push_back(
        "[VRM] spring bones imported springs=" + std::to_string(setup.springs.size()) +
        " joints=" + std::to_string(jointCount) + " colliders=" + std::to_string(setup.colliders.size()) +
        " dropped=" + std::to_string(dropped));
    if (dropped > 0u) {
        ++asset.importDiagnostics.unsupportedFeatureCount;
    }
    asset.springBones = std::move(setup);
}

} // namespace HIKARI::ASSETS::MODELS::GLTF
