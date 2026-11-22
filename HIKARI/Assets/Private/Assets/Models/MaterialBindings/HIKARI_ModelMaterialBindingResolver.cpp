#include "Assets/Models/MaterialBindings/HIKARI_ModelMaterialBindingResolver.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "Assets/Material/Authoring/HIKARI_MaterialSemanticNodeFactory.h"
#include "RenderContracts/Asset/HIKARI_AssetRegistry.h"
#include "RenderContracts/Asset/HIKARI_AssetTypes.h"
#include "RenderContracts/Material/HIKARI_MaterialAssetTypes.h"

namespace HIKARI::ASSETS::MODELS {
namespace {

// 応答の節点（既製で漫反射の応答を出すもの）。通れば graph に節点の引数を足す。
std::optional<MaterialGraphNodeData> MakeResponseNode(const std::string& name, MaterialAssetData& graph) {
    MaterialNodeKind kind{};
    if (!TryParseMaterialNodeKind(name, kind) || !MATERIAL::IsReadyMadeMaterialNode(kind)) {
        return std::nullopt;
    }
    MaterialGraphNodeData node{};
    node.id = "node.response";
    node.kind = kind;
    node.position = {-340.0f, 900.0f};
    MATERIAL::InitializeReadyMadeMaterialNode(graph, node);
    if (node.valueType != MaterialValueType::DiffuseResponse) {
        return std::nullopt;
    }
    return node;
}

bool BindingDescriptorLess(const ModelMaterialBindingAssetDescriptor* left,
                           const ModelMaterialBindingAssetDescriptor* right) {
    if (left->sourcePath != right->sourcePath) {
        return left->sourcePath < right->sourcePath;
    }
    return left->id.value < right->id.value;
}
} // namespace

uint32_t NormalizeImportedMaterialResponse(MaterialResponse& response, std::string& outError) {
    outError.clear();
    MaterialAssetData scratch{};
    const std::optional<MaterialGraphNodeData> node = MakeResponseNode(response.node, scratch);
    if (!node) {
        outError = "'" + response.node + "' is not a ready-made diffuse response node";
        return 0u;
    }
    const auto owned = MATERIAL::GetMaterialNodeOwnedParameterIds(node->kind);
    const size_t before = response.parameters.size();
    std::erase_if(response.parameters, [&](const std::pair<std::string, MATH::Vec4>& parameter) {
        const MATH::Vec4& value = parameter.second;
        return std::find(owned.begin(), owned.end(), std::string_view(parameter.first)) == owned.end() ||
               !std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z) || !std::isfinite(value.w);
    });
    return static_cast<uint32_t>(before - response.parameters.size());
}

std::optional<MaterialAssetData> BuildImportedResponseMaterial(const MaterialAsset& source) {
    if (source.response.Empty()) {
        return std::nullopt;
    }
    PbrMaterialAssetData pbr{};
    // 貼り図は図に入れない（貼り図の標本の節点は資産を要る）。描く時に材質の貼り図の槽が模型の貼り図を継承し、
    // 基本色などは固定の経路が「係数 × 模型の貼り図」で求める（取り込み材質の写しと同じ）。
    pbr.materialName = source.name;
    pbr.baseColorFactor = source.baseColorFactor;
    pbr.metallicFactor = source.metallicFactor;
    pbr.roughnessFactor = source.roughnessFactor;
    pbr.specularFactor = source.specularFactor;
    pbr.specularColorFactor = source.specularColorFactor;
    pbr.normalScale = source.normalTexture.scale;
    pbr.occlusionStrength = source.occlusionTexture.strength;
    pbr.emissiveFactor = source.emissiveFactor;
    pbr.emissiveStrength = source.emissiveStrength;
    pbr.doubleSided = source.doubleSided;
    MaterialAssetData data = MakeStandardPbrMaterialAssetData(pbr);
    data.templateId = MaterialTemplateId::Custom;
    data.surface.alphaMode = source.alphaMode == AlphaMode::Mask    ? MaterialAlphaMode::Mask
                             : source.alphaMode == AlphaMode::Blend ? MaterialAlphaMode::Blend
                                                                    : MaterialAlphaMode::Opaque;
    data.surface.alphaCutoff = source.alphaCutoff;
    std::optional<MaterialGraphNodeData> node = MakeResponseNode(source.response.node, data);
    if (!node) {
        return std::nullopt;
    }
    data.graph.nodes.push_back(std::move(*node));
    data.graph.edges.push_back({"edge.response", "node.response", "Response", "node.standardPbr", "DiffuseResponse"});
    for (const auto& [id, value] : source.response.parameters) {
        const auto parameter =
            std::find_if(data.graph.parameters.begin(), data.graph.parameters.end(),
                         [&id](const MaterialGraphParameterData& candidate) { return candidate.id == id; });
        if (parameter != data.graph.parameters.end()) {
            parameter->defaultValue.numeric = value;
        }
    }
    return data;
}

DefaultModelMaterialBindingResolution ResolveModelMaterialBindings(const AssetRegistry& registry,
                                                                   const AssetGuid& modelAssetGuid,
                                                                   const AssetGuid& materialSetAssetGuid,
                                                                   const std::vector<MaterialAsset>& importedMaterials,
                                                                   bool allowModelDefault) {
    DefaultModelMaterialBindingResolution result{};
    if (!modelAssetGuid.IsValid() || importedMaterials.empty()) {
        return result;
    }

    std::vector<const ModelMaterialBindingAssetDescriptor*> candidates{};
    if (materialSetAssetGuid.IsValid()) {
        const auto* explicitSet = registry.FindAs<ModelMaterialBindingAssetDescriptor>(materialSetAssetGuid);
        if (explicitSet == nullptr) {
            result.diagnostics.push_back("selected Material Set is unavailable: " + materialSetAssetGuid.value);
            return result;
        }
        if (explicitSet->data.modelAssetGuid != modelAssetGuid) {
            result.diagnostics.push_back("selected Material Set belongs to model " +
                                         explicitSet->data.modelAssetGuid.value + " and was rejected for model " +
                                         modelAssetGuid.value);
            return result;
        }
        candidates.push_back(explicitSet);
    } else if (allowModelDefault) {
        for (const AssetDescriptor* descriptor : registry.CollectByType(AssetType::ModelMaterialBinding)) {
            const auto* binding = dynamic_cast<const ModelMaterialBindingAssetDescriptor*>(descriptor);
            if (binding != nullptr && binding->data.modelAssetGuid == modelAssetGuid) {
                candidates.push_back(binding);
            }
        }
        std::sort(candidates.begin(), candidates.end(), BindingDescriptorLess);
    }
    result.matchingAssetCount = static_cast<uint32_t>(candidates.size());
    if (candidates.empty()) {
        return result;
    }

    if (!materialSetAssetGuid.IsValid() && candidates.size() > 1u) {
        result.diagnostics.push_back(
            "multiple Material Sets match this model; an explicit component selection is required");
        return result;
    }

    result.bindingDescriptor = candidates.front();

    result.bindings.reserve(result.bindingDescriptor->data.bindings.size());
    for (const ModelMaterialBindingEntry& authored : result.bindingDescriptor->data.bindings) {
        const std::optional<uint32_t> slot = FindMaterialSlotIndex(importedMaterials, authored.slotId);
        if (!slot.has_value()) {
            result.diagnostics.push_back("default material binding references a missing stable slot " +
                                         MaterialSlotIdToString(authored.slotId));
            continue;
        }
        const auto* material = registry.FindAs<MaterialAssetDescriptor>(authored.materialAssetGuid);
        if (material == nullptr) {
            result.diagnostics.push_back("default material binding references an unavailable material " +
                                         authored.materialAssetGuid.value);
            continue;
        }
        result.bindings.push_back(
            ResolvedDefaultModelMaterialBinding{authored.slotId, *slot, authored.materialAssetGuid, material});
    }
    std::sort(result.bindings.begin(), result.bindings.end(),
              [](const auto& left, const auto& right) { return left.materialIndex < right.materialIndex; });
    return result;
}

DefaultModelMaterialBindingResolution ResolveDefaultModelMaterialBindings(
    const AssetRegistry& registry, const AssetGuid& modelAssetGuid,
    const std::vector<MaterialAsset>& importedMaterials) {
    return ResolveModelMaterialBindings(registry, modelAssetGuid, {}, importedMaterials);
}

} // namespace HIKARI::ASSETS::MODELS
