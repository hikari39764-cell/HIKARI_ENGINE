#include "Assets/Models/Loading/Gltf/HIKARI_GltfVrmReader.h"

#include <cmath>
#include <string>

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

} // namespace HIKARI::ASSETS::MODELS::GLTF
