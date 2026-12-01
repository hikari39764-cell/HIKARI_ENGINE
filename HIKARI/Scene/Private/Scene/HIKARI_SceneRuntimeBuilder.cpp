#include "Scene/HIKARI_SceneRuntimeBuilder.h"

#include <algorithm>
#include <map>
#include <cctype>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

#include "RenderContracts/Asset/HIKARI_AssetRegistry.h"
#include "Assets/Material/HIKARI_MaterialBuiltInAssets.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "RenderContracts/Model/HIKARI_ModelAssetLookup.h"
#include "RenderContracts/Model/HIKARI_ModelMaterialSlot.h"
#include "Assets/Material/Compiler/HIKARI_MaterialCompiler.h"
#include "Assets/Models/MaterialBindings/HIKARI_ModelMaterialBindingResolver.h"
#include "Assets/Sprite/HIKARI_SpriteAssetStore.h"
#include "Assets/Sprite/HIKARI_SpriteMaterialStore.h"
#include "Core/Text/HIKARI_AsciiCase.h"
#include "Project/Paths/HIKARI_ProjectPath.h"
#include "Core/HIKARI_Logger.h"
#include "Assets/Models/HIKARI_ModelManager.h"
#include "Render3D/Core/HIKARI_Material.h"
#include "Render3D/GpuDriven/HIKARI_GpuSceneSurfaceRecord.h"
#include "Render3D/Lighting/HIKARI_LightingRuntimeLoader.h"
#include "Render3D/Lighting/HIKARI_SkyManager.h"
#include "Render3D/Material/HIKARI_MaterialRuntimeBuilder.h"
#include "Render3D/Material/HIKARI_MaterialTextureUsage.h"
#include "Render3D/Material/Program/HIKARI_MaterialParameterProjection.h"
#include "Render3D/Reflection/HIKARI_ReflectionProbeRuntime.h"
#include "Render3D/Reflection/HIKARI_ReflectionProbeRuntimeConversion.h"
#include "Scene/Lighting/HIKARI_SceneLightingSet.h"
#include "Render3D/Resources/HIKARI_ClusterGeometryResourceSystem.h"
#include "Render3D/Resources/HIKARI_SceneTextureAssetRequest.h"
#include "RenderCore/Resources/HIKARI_TextureResourceSystem.h"
#include "Scene/Components/HIKARI_IComponent.h"
#include "Scene/Components/Rendering/Model/HIKARI_ModelComponent.h"
#include "Scene/Components/Rendering/Model/HIKARI_ModelRenderableAssetResolver.h"
#include "Scene/Components/Rendering/WorldSprite/HIKARI_WorldSpriteComponent.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_SceneDocument.h"
#include "Scene/HIKARI_SceneDocumentQueries.h"
#include "Scene/HIKARI_World.h"
#include "Assets/Vfx/HIKARI_VfxProgram.h"

namespace HIKARI {

namespace {
struct RuntimeClusterGeometryLoadRequest {
    std::filesystem::path path{};
};

struct RuntimeAssetLoadPlan {
    std::vector<std::string> modelAssetIds{};
    std::vector<RENDER3D::TextureResourceLoadRequest> textureRequests{};
    std::vector<RuntimeClusterGeometryLoadRequest> clusterGeometryRequests{};
    std::unordered_set<std::string> textureKeys{};
    std::unordered_set<std::string> clusterGeometryKeys{};
};

std::string NormalizePlanPathKey(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    TEXT::ToLowerAsciiInPlace(value);
    return value;
}

const std::string& SelectRuntimeTexturePath(const TextureAsset3D& texture) {
    return texture.resolvedPath.empty() ? texture.sourcePath : texture.resolvedPath;
}

void AddTextureRequest(RuntimeAssetLoadPlan& plan, std::string name, std::string path,
                       RENDER3D::TextureResourceColorSpace colorSpace) {
    if (path.empty()) {
        return;
    }

    const std::string key = NormalizePlanPathKey(path) + "|" + std::to_string(static_cast<int>(colorSpace));
    if (!plan.textureKeys.insert(key).second) {
        return;
    }

    plan.textureRequests.push_back(RENDER3D::TextureResourceLoadRequest{std::move(name), std::move(path), colorSpace});
}

void AddModelTextureSlot(RuntimeAssetLoadPlan& plan, const ModelAsset& asset, const MaterialAsset& material,
                         const TextureSlot& slot, MaterialTextureUsage usage) {
    const TextureAsset3D* texture = ASSETS::MODELS::FindModelTexture(asset, slot);
    if (texture == nullptr) {
        return;
    }

    const std::string& path = SelectRuntimeTexturePath(*texture);
    AddTextureRequest(plan,
                      "runtime_model/" + asset.GetName() + "/" + material.name + "/" + MaterialTextureUsageName(usage),
                      path, MaterialTextureColorSpace(usage));
}

void CollectModelTextureRequests(RuntimeAssetLoadPlan& plan, const ModelAsset& asset) {
    for (const MaterialAsset& material : asset.materials) {
        AddModelTextureSlot(plan, asset, material, material.baseColorTexture, MaterialTextureUsage::BaseColor);
        AddModelTextureSlot(plan, asset, material, material.normalTexture, MaterialTextureUsage::Normal);
        AddModelTextureSlot(plan, asset, material, material.metallicRoughnessTexture,
                            MaterialTextureUsage::MetallicRoughness);
        AddModelTextureSlot(plan, asset, material, material.occlusionTexture, MaterialTextureUsage::Occlusion);
        AddModelTextureSlot(plan, asset, material, material.emissiveTexture, MaterialTextureUsage::Emissive);
        AddModelTextureSlot(plan, asset, material, material.specularTexture, MaterialTextureUsage::Specular);
        AddModelTextureSlot(plan, asset, material, material.specularColorTexture, MaterialTextureUsage::SpecularColor);
    }
}

void AddMaterialTextureSlot(RuntimeAssetLoadPlan& plan, const AssetRegistry& assetRegistry,
                            const std::string& materialId, const MaterialTextureSlotData& slot,
                            MaterialTextureUsage usage) {
    if (!slot.useTexture || !slot.textureAssetGuid.IsValid()) {
        return;
    }

    const auto* texture = assetRegistry.FindAs<TextureAssetDescriptor>(slot.textureAssetGuid);
    if (texture == nullptr || texture->sourcePath.empty()) {
        return;
    }

    AddTextureRequest(plan, "runtime_material/" + materialId + "/" + MaterialTextureUsageName(usage),
                      texture->sourcePath, MaterialTextureColorSpace(usage));
}

void CollectMaterialTextureRequests(RuntimeAssetLoadPlan& plan, const AssetRegistry& assetRegistry,
                                    const MaterialAssetDescriptor& descriptor) {
    AddMaterialTextureSlot(plan, assetRegistry, descriptor.id.value, descriptor.data.baseColorTexture,
                           MaterialTextureUsage::BaseColor);
    AddMaterialTextureSlot(plan, assetRegistry, descriptor.id.value, descriptor.data.normalTexture,
                           MaterialTextureUsage::Normal);
    AddMaterialTextureSlot(plan, assetRegistry, descriptor.id.value, descriptor.data.metallicRoughnessTexture,
                           MaterialTextureUsage::MetallicRoughness);
    AddMaterialTextureSlot(plan, assetRegistry, descriptor.id.value, descriptor.data.occlusionTexture,
                           MaterialTextureUsage::Occlusion);
    AddMaterialTextureSlot(plan, assetRegistry, descriptor.id.value, descriptor.data.emissiveTexture,
                           MaterialTextureUsage::Emissive);
    AddMaterialTextureSlot(plan, assetRegistry, descriptor.id.value, descriptor.data.specularTexture,
                           MaterialTextureUsage::Specular);
    AddMaterialTextureSlot(plan, assetRegistry, descriptor.id.value, descriptor.data.specularColorTexture,
                           MaterialTextureUsage::SpecularColor);
}

void AddClusterGeometryRequest(RuntimeAssetLoadPlan& plan, const std::filesystem::path& projectRoot,
                               const ModelAssetDescriptor& descriptor) {
    const std::string renderPath = RENDER3D::ResolveModelClusteredGeometryPath(descriptor, projectRoot);
    if (renderPath.empty()) {
        return;
    }

    const std::filesystem::path resolvedPath = renderPath;
    const std::string sourceKey = RENDER3D::BuildClusterGeometryResourceSourceKey(resolvedPath);
    if (sourceKey.empty()) {
        return;
    }

    if (!plan.clusterGeometryKeys.insert(sourceKey).second) {
        return;
    }

    plan.clusterGeometryRequests.push_back(RuntimeClusterGeometryLoadRequest{resolvedPath});
}

void ExecuteRuntimeAssetLoadPlan(RuntimeAssetLoadPlan& plan) {
    if (!plan.textureRequests.empty()) {
        RENDER3D::TextureResourceBatchLoadStats textureStats{};
        RENDER3D::PreloadTextureResourcesWithColorSpace(plan.textureRequests, &textureStats);

        HIKARI_LOG_INFO("[SceneRuntimeBuilder][LoadPlan][Texture] requested=" + std::to_string(textureStats.requested) +
                        " cacheHits=" + std::to_string(textureStats.cacheHits) +
                        " uploaded=" + std::to_string(textureStats.uploaded) + " registered=" +
                        std::to_string(textureStats.registered) + " failed=" + std::to_string(textureStats.failed) +
                        " uploadBytes=" + std::to_string(textureStats.uploadedBytes) +
                        " submissions=" + std::to_string(textureStats.submissions) +
                        " peakPreparedBytes=" + std::to_string(textureStats.peakPreparedBytes) +
                        " peakUploadBytes=" + std::to_string(textureStats.peakUploadBytes));
    }

    uint32_t clusterLoaded = 0;
    uint32_t clusterFailed = 0;
    for (const RuntimeClusterGeometryLoadRequest& request : plan.clusterGeometryRequests) {
        const RENDER3D::ClusterGeometryResourceHandle handle = RENDER3D::LoadClusterGeometryResource(request.path);
        if (handle) {
            ++clusterLoaded;
        } else {
            ++clusterFailed;
        }
    }
    if (!plan.clusterGeometryRequests.empty()) {
        HIKARI_LOG_INFO("[SceneRuntimeBuilder][LoadPlan][ClusterGeometry] requested=" +
                        std::to_string(plan.clusterGeometryRequests.size()) +
                        " loaded=" + std::to_string(clusterLoaded) + " failed=" + std::to_string(clusterFailed));
    }
}

void EnsureModelLoaded(ModelManager& modelManager, const ModelAssetDescriptor& descriptor) {
    ModelAsset* existing = modelManager.FindAsset(descriptor.id.value);
    if (existing != nullptr) {
        if (existing->GetSourcePath() == descriptor.sourcePath && existing->GetState() == ModelAsset::State::Loaded) {
            return;
        }

        if (existing->GetSourcePath() == descriptor.sourcePath && existing->GetState() == ModelAsset::State::Unloaded) {
            modelManager.LoadAssetNow(descriptor.id.value);
            return;
        }
    }

    modelManager.RegisterAsset(descriptor.id.value, descriptor.sourcePath);
    modelManager.LoadAssetNow(descriptor.id.value);
}

ModelAsset* ResolveModelAssetNowInternal(ModelManager& modelManager, const AssetRegistry& assetRegistry,
                                         const std::string& assetId) {
    if (assetId.empty()) {
        return nullptr;
    }

    const auto* descriptor = assetRegistry.FindAs<ModelAssetDescriptor>(AssetGuid{assetId});
    if (descriptor != nullptr) {
        EnsureModelLoaded(modelManager, *descriptor);
        return modelManager.FindAsset(assetId);
    }

    ModelAsset* existing = modelManager.FindAsset(assetId);
    if (existing != nullptr && existing->GetState() == ModelAsset::State::Unloaded) {
        modelManager.LoadAssetNow(assetId);
    }
    return modelManager.FindAsset(assetId);
}

// 一回の世界の構築の中で同じ材質を作り直さない。描述からの構築は重く（1 個数百マイクロ秒）、大量の物体が同じ材質を
// 使う。物体ごとに書き換えられるので、実体は写しを渡す。
class RuntimeMaterialBuildCache {
public:
    std::unique_ptr<Material> Make(const AssetRegistry& assetRegistry, const MaterialAssetDescriptor& descriptor,
                                   bool inheritModelTextures) {
        const auto key = std::make_pair(&descriptor, inheritModelTextures);
        const auto found = built_.find(key);
        if (found != built_.end()) {
            return std::make_unique<Material>(*found->second);
        }
        std::unique_ptr<Material> material =
            BuildRuntimeMaterialOverride(assetRegistry, descriptor, inheritModelTextures);
        if (material != nullptr) {
            built_.emplace(key, std::make_unique<Material>(*material));
        }
        return material;
    }

    // 取り込み材質に応答（例 CharacterToon）が付いている時の材質：標準 PBR に応答の節点を足した図を編訳して作る。
    // 貼り図は模型から継承する。図を作れない・編訳できない時は nullptr（取り込み材質のまま描く）。
    std::unique_ptr<Material> MakeImportedResponse(const ModelAsset& model, uint32_t materialIndex) {
        const auto key = std::make_pair(&model, materialIndex);
        const auto found = responses_.find(key);
        if (found != responses_.end()) {
            return found->second != nullptr ? std::make_unique<Material>(*found->second) : nullptr;
        }
        std::unique_ptr<Material> material{};
        const MaterialAsset& source = model.materials[materialIndex];
        if (const std::optional<MaterialAssetData> data = ASSETS::MODELS::BuildImportedResponseMaterial(source)) {
            const MaterialCompileResult compiled = CompileMaterialAsset(*data);
            static const AssetRegistry kNoAssets{};
            auto built = std::make_unique<Material>();
            if (compiled.success && MaterialRuntimeBuilder{}.BuildRuntimeMaterial(
                                        *data, compiled, kNoAssets,
                                        RENDER3D::MATERIAL::GetRuntimeMaterialProgramRegistry(), *built, source.name)) {
                built->SetInheritModelTextures(true);
                material = std::move(built);
            } else {
                const std::string reason =
                    compiled.diagnostics.empty()
                        ? std::string{}
                        : " " + compiled.diagnostics.front().code + ": " + compiled.diagnostics.front().message;
                HIKARI_LOG_WARN("[MaterialRuntime][ImportedResponse] " + source.name + " (" + source.response.node +
                                ") could not be compiled; drawing the imported material." + reason);
            }
        } else if (!source.response.Empty()) {
            // 応答の節点が無い（例：その節点を登記する模块が入っていない）。
            HIKARI_LOG_WARN("[MaterialRuntime][ImportedResponse] " + source.name + ": response node " +
                            source.response.node + " is not available; drawing the imported material.");
        }
        responses_.emplace(key, material != nullptr ? std::make_unique<Material>(*material) : nullptr);
        return material;
    }

private:
    std::map<std::pair<const MaterialAssetDescriptor*, bool>, std::unique_ptr<Material>> built_{};
    std::map<std::pair<const ModelAsset*, uint32_t>, std::unique_ptr<Material>> responses_{};
};

void BuildModelMaterialOverrides(ModelComponent& modelComponent, const AssetRegistry& assetRegistry,
                                 const ModelAsset* modelAsset, const std::string* proceduralMaterialSelection,
                                 RuntimeMaterialBuildCache& materials) {
    modelComponent.ClearRuntimeMaterialOverrides();
    if (modelAsset == nullptr) {
        return;
    }

    const auto applyMaterial = [&modelComponent, &assetRegistry, &materials](uint32_t materialIndex,
                                                                             const MaterialAssetDescriptor& descriptor,
                                                                             bool inheritModelTextures) {
        auto runtimeMaterial = materials.Make(assetRegistry, descriptor, inheritModelTextures);
        if (runtimeMaterial == nullptr) {
            return false;
        }
        modelComponent.SetRuntimeMaterialOverride(materialIndex, std::move(runtimeMaterial));
        return true;
    };

    // プロシージャル形状は ProceduralMeshComponent がマテリアル選択を
    // 所有する。ModelComponent 側の既定/上書きは適用しない。
    if (proceduralMaterialSelection != nullptr) {
        if (!proceduralMaterialSelection->empty()) {
            const auto* descriptor =
                assetRegistry.FindAs<MaterialAssetDescriptor>(AssetGuid{*proceduralMaterialSelection});
            if (descriptor != nullptr) {
                (void)applyMaterial(0, *descriptor, false);
            } else {
                HIKARI_LOG_WARN("[MaterialRuntime][Procedural] material "
                                "selection not registered: " +
                                *proceduralMaterialSelection);
            }
        }
        return;
    }

    // imported -> explicit model-owned Material Set, or the model default binding when none is selected
    const auto defaults = ASSETS::MODELS::ResolveModelMaterialBindings(
        assetRegistry, AssetGuid{modelComponent.GetAssetId()}, modelComponent.GetMaterialSetAssetGuid(),
        modelAsset->materials, !modelComponent.HasAuthoredMaterialSetSelection());
    for (const std::string& diagnostic : defaults.diagnostics) {
        HIKARI_LOG_WARN("[MaterialRuntime][ModelDefault] " + diagnostic);
    }
    for (const auto& binding : defaults.bindings) {
        if (binding.materialDescriptor != nullptr) {
            (void)applyMaterial(binding.materialIndex, *binding.materialDescriptor, true);
        }
    }

    // imported material with a response from an import extension (when no Material Set binding covers the slot)
    for (uint32_t materialIndex = 0u; materialIndex < modelAsset->materials.size(); ++materialIndex) {
        if (modelAsset->materials[materialIndex].response.Empty() ||
            std::any_of(defaults.bindings.begin(), defaults.bindings.end(),
                        [materialIndex](const ASSETS::MODELS::ResolvedDefaultModelMaterialBinding& binding) {
                            return binding.materialIndex == materialIndex && binding.materialDescriptor != nullptr;
                        })) {
            continue;
        }
        if (auto material = materials.MakeImportedResponse(*modelAsset, materialIndex)) {
            modelComponent.SetRuntimeMaterialOverride(materialIndex, std::move(material));
        }
    }

    // model default binding -> scene instance override
    for (const ModelMaterialOverrideSlot& slot : modelComponent.GetMaterialOverrides()) {
        if (!slot.materialAssetGuid.IsValid()) {
            continue;
        }

        const auto* descriptor = assetRegistry.FindAs<MaterialAssetDescriptor>(slot.materialAssetGuid);
        if (!descriptor) {
            continue;
        }

        const std::optional<uint32_t> materialIndex =
            ASSETS::MODELS::FindMaterialSlotIndex(modelAsset->materials, slot.slotId);
        if (!materialIndex.has_value()) {
            HIKARI_LOG_WARN("[MaterialRuntime] model material slot is no longer present; "
                            "keeping imported material");
            continue;
        }
        (void)applyMaterial(*materialIndex, *descriptor, false);
    }
}

} // namespace

std::unique_ptr<Material> BuildRuntimeMaterialOverride(const AssetRegistry& assetRegistry,
                                                       const MaterialAssetDescriptor& descriptor,
                                                       bool inheritModelTextures) {
    auto runtimeMaterial = std::make_unique<Material>();
    MaterialRuntimeBuilder builder{};
    auto& programRegistry = RENDER3D::MATERIAL::GetRuntimeMaterialProgramRegistry();
    if (!builder.BuildRuntimeMaterial(descriptor.sourceData, descriptor.compileResult, assetRegistry, programRegistry,
                                      *runtimeMaterial, descriptor.id.value)) {
        return nullptr;
    }
    runtimeMaterial->SetInheritModelTextures(inheritModelTextures);
    return runtimeMaterial;
}

ModelAsset* ResolveModelAssetNow(ModelManager& modelManager, const AssetRegistry& assetRegistry,
                                 const std::string& assetId) {
    return ResolveModelAssetNowInternal(modelManager, assetRegistry, assetId);
}

bool SceneRuntimeBuilder::InitializeRuntimeComponentAssets(GameObject& object, IComponent& component,
                                                           const AssetRegistry& assetRegistry,
                                                           ModelManager& modelManager,
                                                           std::string& outDiagnostic) const {
    outDiagnostic.clear();
    if (auto* modelComponent = dynamic_cast<ModelComponent*>(&component)) {
        const std::string& assetId = modelComponent->GetAssetId();
        ModelAsset* asset = ResolveModelAssetNow(modelManager, assetRegistry, assetId);
        if (!assetId.empty() && (asset == nullptr || asset->GetState() != ModelAsset::State::Loaded)) {
            modelComponent->SetModelAsset(nullptr);
            outDiagnostic = "Required model asset could not be loaded: " + assetId;
            return false;
        }
        modelComponent->SetModelAsset(asset);
        return true;
    }
    if (auto* spriteComponent = dynamic_cast<WorldSpriteComponent*>(&component)) {
        const AssetGuid& spriteGuid = spriteComponent->GetSpriteAssetGuid();
        World* world = object.GetWorld();
        if (spriteGuid.IsValid()) {
            SPRITE::SpriteAssetStore* spriteAssets =
                world != nullptr ? world->Services().Find<SPRITE::SpriteAssetStore>() : nullptr;
            if (spriteAssets == nullptr) {
                outDiagnostic =
                    "SpriteAssetStore is unavailable while binding WorldSpriteComponent: " + spriteGuid.value;
                return false;
            }

            const WorldSpriteAnimationState previous = spriteComponent->GetAnimationState();
            const std::string initialClip(spriteComponent->GetAnimationClip());
            std::shared_ptr<const SPRITE::SpriteAssetData> asset = spriteAssets->Load(spriteGuid, outDiagnostic);
            if (asset == nullptr) {
                outDiagnostic = "Required Sprite asset could not be loaded: " + spriteGuid.value +
                                (outDiagnostic.empty() ? std::string{} : " (" + outDiagnostic + ")");
                return false;
            }
            if (!spriteComponent->BindSpriteAsset(spriteGuid, std::move(asset), initialClip)) {
                outDiagnostic = "Required Sprite clip could not be bound: " + spriteGuid.value;
                return false;
            }
            if (!spriteComponent->SetPlaybackSpeed(previous.speed) ||
                !spriteComponent->SeekAnimation(previous.timeMs) || !spriteComponent->SetPaused(previous.paused)) {
                outDiagnostic = "Serialized Sprite playback state is invalid: " + spriteGuid.value;
                return false;
            }
        }

        const AssetGuid& materialGuid = spriteComponent->GetMaterialAssetGuid();
        if (materialGuid.IsValid()) {
            SPRITE::SpriteMaterialStore* materials =
                world != nullptr ? world->Services().Find<SPRITE::SpriteMaterialStore>() : nullptr;
            if (materials == nullptr) {
                spriteComponent->SetMaterialDiagnostic("SpriteMaterialStore is unavailable in this World.");
            } else {
                std::string materialError{};
                auto binding = materials->Resolve(materialGuid, materialError);
                if (binding == nullptr || !spriteComponent->RefreshMaterialBinding(std::move(binding))) {
                    spriteComponent->SetMaterialDiagnostic(
                        materialError.empty() ? "Sprite material could not be resolved: " + materialGuid.value
                                              : "Sprite material could not be resolved: " + materialGuid.value + " (" +
                                                    materialError + ")");
                }
            }
        }
    }
    return true;
}

namespace {
void FinalizeObjectAssets(GameObject& object, const AssetRegistry& assetRegistry,
                          RuntimeMaterialBuildCache& materials) {
    for (const std::unique_ptr<IComponent>& component : object.GetComponents()) {
        if (auto* modelComponent = dynamic_cast<ModelComponent*>(component.get())) {
            const std::string* proceduralSelection = nullptr;
            if (const auto* procedural = object.GetComponent<ProceduralMeshComponent>()) {
                proceduralSelection = &procedural->GetMaterialSelection();
            }
            const ModelAsset* modelAsset = ResolveRenderableModelAsset(object, *modelComponent);
            BuildModelMaterialOverrides(*modelComponent, assetRegistry, modelAsset, proceduralSelection, materials);
            // プロシージャル形状の槽は取り込んだ材質を持たないので、写しを作る経路は使わない。
            ReapplyRuntimeMaterialWrites(*modelComponent, proceduralSelection != nullptr ? nullptr : modelAsset,
                                         assetRegistry);
        }
    }
}
} // namespace

void ReapplyRuntimeMaterialWrites(ModelComponent& model, const ModelAsset* modelAsset,
                                  const AssetRegistry& assetRegistry) {
    if (model.GetRuntimeMaterialWrites().empty()) {
        return;
    }
    MaterialRuntimeBuilder builder{};
    const std::vector<RuntimeMaterialWrite> writes = model.GetRuntimeMaterialWrites();
    for (const RuntimeMaterialWrite& write : writes) {
        Material* material = model.GetRuntimeMaterialOverride(write.materialIndex);
        if (material == nullptr && write.texture && modelAsset != nullptr &&
            write.materialIndex < modelAsset->materials.size()) {
            auto copy = std::make_unique<Material>();
            if (builder.BuildModelMaterialCopy(*modelAsset, write.materialIndex,
                                               RENDER3D::MATERIAL::GetRuntimeMaterialProgramRegistry(), *copy)) {
                model.SetRuntimeMaterialOverride(write.materialIndex, std::move(copy));
                material = model.GetRuntimeMaterialOverride(write.materialIndex);
            }
        }
        if (material == nullptr) {
            continue;
        }
        std::string error{};
        if (write.texture) {
            (void)builder.SetMaterialTexture(*material, write.id, write.textureGuid, assetRegistry, error);
        } else if (material->GetMaterialParameterProjection() != nullptr) {
            (void)RENDER3D::MATERIAL::SetMaterialProgramParameter(*material, write.id, write.value, error);
        }
    }
}

void SceneRuntimeBuilder::FinalizeRuntimeObjectAssets(GameObject& object, const AssetRegistry& assetRegistry) const {
    RuntimeMaterialBuildCache materials{};
    FinalizeObjectAssets(object, assetRegistry, materials);
}

void AddEnvironmentSkyDependencies(const SkySettings& sky, SceneDependencySet& dependencies) {
    dependencies.sky = sky;
    if (sky.source != SkySource::Atmosphere && !sky.asset.empty()) {
        dependencies.skyAssetIds.insert(sky.asset);
    }
    if (sky.source == SkySource::Panorama && !sky.panoramaCloudAsset.empty()) {
        dependencies.skyAssetIds.insert(sky.panoramaCloudAsset);
    }
}

SceneDependencySet SceneRuntimeBuilder::CollectDependencies(const SceneDocument& document,
                                                            const ComponentRegistry* enabledComponents) const {
    SceneDependencySet deps{};
    deps.lighting = LIGHTING_AUTHORING::BuildSceneLightingSet(document);

    for (const SceneObjectData& object : document.objects) {
        CollectObjectDependencies(object, enabledComponents, deps);
    }

    for (const auto& sequence : document.cinematics.sequences) {
        for (const auto& cue : sequence.presentationCueTrack.clips)
            if (cue.kind == SEQUENCER::PresentationCueKind::Vfx && cue.vfxAsset.IsValid())
                deps.vfxAssetIds.insert(cue.vfxAsset.value);
    }

    return deps;
}

void SceneRuntimeBuilder::CollectObjectDependencies(const SceneObjectData& object,
                                                    const ComponentRegistry* enabledComponents,
                                                    SceneDependencySet& dependencies) const {
    for (const SceneComponentData& component : object.components) {
        if (enabledComponents != nullptr && enabledComponents->Find(component.type) == nullptr) {
            continue;
        }
        if (component.type == "ModelComponent") {
            const std::string assetId = component.properties.value("assetId", std::string{});
            if (!assetId.empty()) {
                dependencies.modelAssetIds.insert(assetId);
            }
            const std::string materialSetGuid = component.properties.value("materialSetAssetGuid", std::string{});
            if (!materialSetGuid.empty()) {
                dependencies.modelMaterialSetAssetIds.insert(materialSetGuid);
            }
            if (component.properties.contains("materialOverrides") &&
                component.properties["materialOverrides"].is_array()) {
                for (const nlohmann::json& node : component.properties["materialOverrides"]) {
                    if (!node.is_object()) {
                        continue;
                    }
                    const std::string materialGuid = node.value("materialAssetGuid", std::string{});
                    if (!materialGuid.empty()) {
                        dependencies.materialAssetIds.insert(materialGuid);
                    }
                }
            }
        } else if (component.type == "ProceduralMeshComponent") {
            ProceduralMeshComponent procedural;
            procedural.Deserialize(component.properties);
            const std::string& materialSelection = procedural.GetMaterialSelection();
            if (!materialSelection.empty()) {
                dependencies.materialAssetIds.insert(materialSelection);
            }
        } else if (component.type == "WorldSpriteComponent") {
            const auto sprite = component.properties.find("spriteAssetGuid");
            if (sprite != component.properties.end() && sprite->is_string() &&
                !sprite->get_ref<const std::string&>().empty()) {
                dependencies.spriteAssetIds.insert(sprite->get_ref<const std::string&>());
            }
            const auto texture = component.properties.find("textureAssetGuid");
            if (texture != component.properties.end() && texture->is_string() &&
                !texture->get_ref<const std::string&>().empty()) {
                dependencies.textureAssetIds.insert(texture->get_ref<const std::string&>());
            }
            const auto material = component.properties.find("spriteMaterial");
            if (material != component.properties.end() && material->is_object()) {
                const auto guid = material->find("assetGuid");
                if (guid != material->end() && guid->is_string() && !guid->get_ref<const std::string&>().empty()) {
                    dependencies.spriteMaterialAssetIds.insert(guid->get_ref<const std::string&>());
                }
            }
        } else if (component.type == "LightComponent" || component.type == "DecalComponent") {
            // スポットのクッキーとデカールの色・法線は Texture 資産を直接引く。
            for (const char* key : {"cookie", "baseColorTexture", "normalTexture"}) {
                const std::string texture = component.properties.value(key, std::string{});
                if (!texture.empty()) {
                    dependencies.textureAssetIds.insert(texture);
                }
            }
        } else if (component.type == "VfxPlayerComponent") {
            const auto slots = component.properties.find("slots");
            if (slots == component.properties.end() || !slots->is_array()) {
                continue;
            }
            for (const nlohmann::json& slot : *slots) {
                if (!slot.is_object()) {
                    continue;
                }
                const std::string assetGuid = slot.value("effectAssetGuid", std::string{});
                if (!assetGuid.empty()) {
                    dependencies.vfxAssetIds.insert(assetGuid);
                }
            }
        }
    }
}

bool SceneRuntimeBuilder::PreloadDependencies(const SceneDependencySet& dependencies,
                                              const AssetRegistry& assetRegistry, ModelManager& modelManager,
                                              SkyManager& skyManager, const std::filesystem::path& projectRoot,
                                              const std::string& sceneGuid, bool loadLighting,
                                              const SPRITE::SpriteAssetStore* spriteAssetStore) const {
    RuntimeAssetLoadPlan loadPlan{};

    auto addModelToLoadPlan = [&](const std::string& modelId, const ModelAssetDescriptor& descriptor) {
        loadPlan.modelAssetIds.push_back(modelId);
        EnsureModelLoaded(modelManager, descriptor);
        if (const ModelAsset* asset = modelManager.FindAsset(modelId);
            asset != nullptr && asset->GetState() == ModelAsset::State::Loaded) {
            CollectModelTextureRequests(loadPlan, *asset);
        }
        AddClusterGeometryRequest(loadPlan, projectRoot, descriptor);
    };

    for (const std::string& modelId : dependencies.modelAssetIds) {
        const auto* descriptor = assetRegistry.FindAs<ModelAssetDescriptor>(AssetGuid{modelId});
        if (!descriptor) {
            continue;
        }
        addModelToLoadPlan(modelId, *descriptor);
        const ModelAsset* modelAsset = modelManager.FindAsset(modelId);
        if (modelAsset == nullptr) {
            continue;
        }
        const auto defaults = ASSETS::MODELS::ResolveDefaultModelMaterialBindings(assetRegistry, AssetGuid{modelId},
                                                                                  modelAsset->materials);
        for (const auto& binding : defaults.bindings) {
            if (binding.materialDescriptor != nullptr) {
                CollectMaterialTextureRequests(loadPlan, assetRegistry, *binding.materialDescriptor);
            }
        }
    }

    for (const std::string& materialSetId : dependencies.modelMaterialSetAssetIds) {
        const auto* materialSet = assetRegistry.FindAs<ModelMaterialBindingAssetDescriptor>(AssetGuid{materialSetId});
        if (materialSet == nullptr) {
            continue;
        }
        for (const auto& binding : materialSet->data.bindings) {
            const auto* material = assetRegistry.FindAs<MaterialAssetDescriptor>(binding.materialAssetGuid);
            if (material != nullptr) {
                CollectMaterialTextureRequests(loadPlan, assetRegistry, *material);
            }
        }
    }

    for (const std::string& textureId : dependencies.textureAssetIds) {
        if (std::optional<RENDER3D::TextureResourceLoadRequest> request =
                RENDER3D::FindSceneTextureAssetRequest(assetRegistry, textureId)) {
            AddTextureRequest(loadPlan, std::move(request->name), std::move(request->path), request->colorSpace);
        }
    }

    if (!dependencies.spriteAssetIds.empty() && spriteAssetStore == nullptr) {
        HIKARI_LOG_ERROR("[SceneRuntime] Sprite dependencies require a configured SpriteAssetStore.");
        return false;
    }
    for (const std::string& spriteId : dependencies.spriteAssetIds) {
        std::string spriteError{};
        const std::shared_ptr<const SPRITE::SpriteAssetData> spriteAsset =
            spriteAssetStore->Load(AssetGuid{spriteId}, spriteError);
        if (spriteAsset == nullptr) {
            HIKARI_LOG_ERROR("[SceneRuntime] required Sprite could not be loaded: " + spriteId +
                             (spriteError.empty() ? std::string{} : " (" + spriteError + ")"));
            return false;
        }
        for (const SPRITE::SpritePage& page : spriteAsset->pages) {
            const auto addSpritePageTexture = [&](std::string_view textureId, std::string name,
                                                  RENDER3D::TextureResourceColorSpace colorSpace) {
                if (textureId.empty()) {
                    return true;
                }
                const TextureAssetDescriptor* texture =
                    assetRegistry.FindAs<TextureAssetDescriptor>(AssetGuid{std::string(textureId)});
                if (texture == nullptr || texture->dimension != TextureAssetDimension::Texture2D ||
                    texture->sourcePath.empty()) {
                    return false;
                }
                AddTextureRequest(loadPlan, std::move(name), texture->sourcePath, colorSpace);
                return true;
            };
            if (!addSpritePageTexture(page.textureAssetId, "runtime_world_sprite/" + spriteId + "/" + page.id,
                                      RENDER3D::TextureResourceColorSpace::Srgb) ||
                !addSpritePageTexture(page.normalTextureAssetId,
                                      "runtime_world_sprite_normal/" + spriteId + "/" + page.id,
                                      RENDER3D::TextureResourceColorSpace::Linear)) {
                HIKARI_LOG_ERROR("[SceneRuntime] Sprite page texture descriptor is unavailable: " + spriteId + "/" +
                                 page.id);
                return false;
            }
        }
    }

    for (const std::string& skyId : dependencies.skyAssetIds) {
        const auto* descriptor = assetRegistry.FindAs<SkyAssetDescriptor>(AssetGuid{skyId});
        if (!descriptor) {
            if (const auto* textureDescriptor = assetRegistry.FindAs<TextureAssetDescriptor>(AssetGuid{skyId});
                textureDescriptor != nullptr && textureDescriptor->dimension == TextureAssetDimension::Texture2D) {
                const RENDER3D::TextureResourceColorSpace colorSpace =
                    textureDescriptor->colorSpace == TextureAssetColorSpace::Linear
                        ? RENDER3D::TextureResourceColorSpace::Linear
                        : RENDER3D::TextureResourceColorSpace::Srgb;
                AddTextureRequest(loadPlan, "runtime_sky_panorama/" + skyId, textureDescriptor->sourcePath, colorSpace);
            }
            continue;
        }

        if (!descriptor->meshAssetId.empty()) {
            if (const auto* meshDescriptor =
                    assetRegistry.FindAs<ModelAssetDescriptor>(AssetGuid{descriptor->meshAssetId})) {
                addModelToLoadPlan(descriptor->meshAssetId, *meshDescriptor);
            }
        }
    }

    for (const std::string& materialId : dependencies.materialAssetIds) {
        const auto* descriptor = assetRegistry.FindAs<MaterialAssetDescriptor>(AssetGuid{materialId});
        if (descriptor == nullptr) {
            continue;
        }
        CollectMaterialTextureRequests(loadPlan, assetRegistry, *descriptor);
    }

    for (const std::string& vfxId : dependencies.vfxAssetIds) {
        const auto* vfx = assetRegistry.FindAs<VfxAssetDescriptor>(AssetGuid{vfxId});
        if (vfx == nullptr || !vfx->program) {
            continue;
        }
        for (const VFX::VfxProgramEmitter& emitter : vfx->program->emitters) {
            if (emitter.render.materialMode != RENDER3D::PARTICLES::ParticleMaterialMode::StandardUnlit ||
                emitter.render.colorTextureAssetGuid.empty()) {
                continue;
            }
            const auto* texture =
                assetRegistry.FindAs<TextureAssetDescriptor>(AssetGuid{emitter.render.colorTextureAssetGuid});
            if (texture != nullptr && !texture->sourcePath.empty()) {
                AddTextureRequest(loadPlan, "runtime_vfx/" + vfxId + "/" + emitter.render.colorTextureAssetGuid,
                                  texture->sourcePath, RENDER3D::TextureResourceColorSpace::Srgb);
            }
        }
        for (const AssetGuid& materialGuid : vfx->program->dependencyGuids) {
            const auto* material = assetRegistry.FindAs<MaterialAssetDescriptor>(materialGuid);
            if (material != nullptr) {
                CollectMaterialTextureRequests(loadPlan, assetRegistry, *material);
                continue;
            }
            // 網格出力・流体源の模型：粒子 pass は描画中に読まないので、簇の幾何をここで先に読み込む。
            if (const auto* model = assetRegistry.FindAs<ModelAssetDescriptor>(materialGuid)) {
                AddClusterGeometryRequest(loadPlan, projectRoot, *model);
                continue;
            }
            const auto* texture = assetRegistry.FindAs<TextureAssetDescriptor>(materialGuid);
            if (texture != nullptr && !texture->sourcePath.empty()) {
                AddTextureRequest(loadPlan, "runtime_vfx/" + vfxId + "/" + materialGuid.value, texture->sourcePath,
                                  RENDER3D::TextureResourceColorSpace::Srgb);
            }
        }
    }

    HIKARI_LOG_INFO("[SceneRuntimeBuilder][LoadPlan] models=" + std::to_string(loadPlan.modelAssetIds.size()) +
                    " vfx=" + std::to_string(dependencies.vfxAssetIds.size()) +
                    " textures=" + std::to_string(loadPlan.textureRequests.size()) +
                    " clusterGeometry=" + std::to_string(loadPlan.clusterGeometryRequests.size()));
    ExecuteRuntimeAssetLoadPlan(loadPlan);

    if (!loadLighting) {
        return true;
    }

    RENDER3D::LIGHTING::LightingRuntimeLoadRequest request{};
    request.sceneGuid = sceneGuid;
    request.projectRoot = projectRoot;
    request.skyAssetIds = dependencies.skyAssetIds;
    request.sky = dependencies.sky;
    request.expectedSceneHash = dependencies.lightingSceneHash;
    request.expectedBakeAuthoringHashes = dependencies.lightingBakeAuthoringHashes;
    request.lighting = dependencies.lighting;

    // 照明リソースは runtime loader に委譲する。
    RENDER3D::LIGHTING::LightingRuntimeLoader loader{};
    const RENDER3D::LIGHTING::LightingRuntimeLoadResult lightingResult =
        loader.Load(request, assetRegistry, skyManager);
    for (const std::string& message : lightingResult.messages) {
        HIKARI_LOG_INFO(message);
    }
    return lightingResult.success;
}

namespace {
Transform3D ToLocalTransform(const TransformData& transform) {
    constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;
    Transform3D local{};
    local.position = transform.position;
    local.scale = transform.scale;
    local.rotation =
        MATH::Quat::FromEulerXYZ(transform.rotationEulerDeg.x * kDegToRad, transform.rotationEulerDeg.y * kDegToRad,
                                 transform.rotationEulerDeg.z * kDegToRad);
    return local;
}
} // namespace

bool SceneRuntimeBuilder::BuildWorldFromDocument(const SceneDocument& document, World& world,
                                                 const AssetRegistry& assetRegistry,
                                                 const ComponentRegistry& componentRegistry,
                                                 const WorldMassSchemaRegistry& massSchemaRegistry,
                                                 ModelManager& modelManager, SkyManager&) const try {
    world.Clear();
    if (!world.BindComponentRegistry(&componentRegistry)) {
        HIKARI_LOG_ERROR("[SceneRuntime] component registry binding rejected.");
        return false;
    }
    if (!world.BindMassSchemaRegistry(&massSchemaRegistry)) {
        HIKARI_LOG_ERROR("[SceneRuntime] mass schema registry binding rejected.");
        world.Clear();
        return false;
    }
    std::vector<const SceneObjectData*> objects{};
    objects.reserve(document.objects.size());
    for (const SceneObjectData& object : document.objects) {
        objects.push_back(&object);
    }
    if (!AddObjectsFromDocument(objects, world, assetRegistry, componentRegistry, modelManager)) {
        world.Clear();
        return false;
    }
    return true;
} catch (...) {
    HIKARI_LOG_ERROR("[SceneRuntime] World build failed with an exception.");
    try {
        world.Clear();
    } catch (...) {
        HIKARI_LOG_ERROR("[SceneRuntime] World cleanup also failed.");
    }
    return false;
}

bool SceneRuntimeBuilder::AddObjectsFromDocument(std::span<const SceneObjectData* const> objects, World& world,
                                                 const AssetRegistry& assetRegistry,
                                                 const ComponentRegistry& componentRegistry,
                                                 ModelManager& modelManager) const {
    RuntimeMaterialBuildCache materials{};
    std::vector<GameObject*> created{};
    created.reserve(objects.size());
    const auto fail = [&]() {
        for (GameObject* object : created) {
            (void)world.DestroyObject(object);
        }
        return false;
    };
    try {
        for (const SceneObjectData* objectData : objects) {
            GameObject* object = world.CreateObject(objectData->name);
            if (object == nullptr) {
                HIKARI_LOG_ERROR("[SceneRuntime] object creation failed: " + objectData->name);
                return fail();
            }
            created.push_back(object);
            if (!object->SetDocumentId(objectData->id)) {
                HIKARI_LOG_ERROR("[SceneRuntime] duplicate object id rejected: " +
                                 std::to_string(objectData->id.value));
                return fail();
            }
            (void)object->SetLocalTransform(ToLocalTransform(objectData->transform));
            if (!objectData->tags.empty()) {
                (void)world.SetObjectTags(object->GetRuntimeHandle(), objectData->tags);
            }
        }

        for (size_t index = 0u; index < objects.size(); ++index) {
            const SceneObjectData& objectData = *objects[index];
            if (!objectData.parent.has_value()) {
                continue;
            }
            GameObject* parent = world.FindObject(*objectData.parent);
            if (parent == nullptr || !created[index]->SetParent(parent)) {
                HIKARI_LOG_WARN(
                    "[SceneRuntime] invalid object hierarchy skipped: child=" + std::to_string(objectData.id.value) +
                    " parent=" + std::to_string(objectData.parent->value));
            }
        }

        for (size_t index = 0u; index < objects.size(); ++index) {
            const SceneObjectData& objectData = *objects[index];
            GameObject* object = created[index];
            for (const SceneComponentData& componentData : objectData.components) {
                const ComponentTypeInfo* componentInfo = componentRegistry.Find(componentData.type);
                if (componentInfo == nullptr) {
                    HIKARI_LOG_WARN("[SceneRuntime] unavailable component skipped: " + componentData.type +
                                    " objectId=" + std::to_string(objectData.id.value));
                    continue;
                }
                std::unique_ptr<IComponent> component = componentInfo->factory();
                if (component == nullptr) {
                    HIKARI_LOG_ERROR("[SceneRuntime] component factory failed: " + componentData.type);
                    return fail();
                }
                std::string deserializeDiagnostic{};
                if (!component->TryDeserialize(componentData.properties, deserializeDiagnostic)) {
                    HIKARI_LOG_ERROR("[SceneRuntime] component deserialize failed: " + componentData.type +
                                     " objectId=" + std::to_string(objectData.id.value) +
                                     " diagnostic=" + deserializeDiagnostic);
                    return fail();
                }
                IComponent* attached = object->AddComponentInstance(std::move(component), componentInfo->typeId);
                if (attached == nullptr) {
                    HIKARI_LOG_ERROR("[SceneRuntime] component attachment failed: " + componentData.type);
                    return fail();
                }

                std::string runtimeDiagnostic{};
                if (!InitializeRuntimeComponentAssets(*object, *attached, assetRegistry, modelManager,
                                                      runtimeDiagnostic)) {
                    HIKARI_LOG_WARN("[SceneRuntime] " + runtimeDiagnostic);
                }
            }

            // 全コンポーネント反映後、後続で追加された ProceduralMesh も含めて
            // レンダリング可能アセットとマテリアル上書きを確定する。
            FinalizeObjectAssets(*object, assetRegistry, materials);
        }
        return true;
    } catch (...) {
        HIKARI_LOG_ERROR("[SceneRuntime] adding document objects failed with an exception.");
        try {
            return fail();
        } catch (...) {
            HIKARI_LOG_ERROR("[SceneRuntime] cleanup of partially added objects also failed.");
        }
        return false;
    }
}

bool SceneRuntimeBuilder::UpdateObjectFromDocument(const SceneObjectData& object, GameObject& existing, World& world,
                                                   const AssetRegistry& assetRegistry,
                                                   const ComponentRegistry& componentRegistry,
                                                   ModelManager& modelManager) const {
    if (existing.GetName() != object.name) {
        existing.SetName(object.name);
    }
    (void)existing.SetLocalTransform(ToLocalTransform(object.transform));
    GameObject* parent = object.parent.has_value() ? world.FindObject(*object.parent) : nullptr;
    if (existing.GetParent() != parent && !existing.SetParent(parent)) {
        HIKARI_LOG_WARN("[SceneRuntime] invalid object hierarchy skipped: child=" + std::to_string(object.id.value));
    }

    // document の部品（登録済みの型だけ。未登録の部品は作られない）と今の部品を型で順に対応させる。
    std::vector<const SceneComponentData*> wanted{};
    for (const SceneComponentData& data : object.components) {
        if (componentRegistry.Find(data.type) != nullptr) {
            wanted.push_back(&data);
        }
    }
    const auto& owned = existing.GetComponents();
    std::vector<IComponent*> matched(wanted.size(), nullptr);
    std::vector<bool> used(owned.size(), false);
    for (size_t want = 0u; want < wanted.size(); ++want) {
        for (size_t index = 0u; index < owned.size(); ++index) {
            if (!used[index] && owned[index] != nullptr && owned[index]->GetTypeName() == wanted[want]->type) {
                used[index] = true;
                matched[want] = owned[index].get();
                break;
            }
        }
    }
    std::vector<IComponent*> stale{};
    for (size_t index = 0u; index < owned.size(); ++index) {
        if (!used[index] && owned[index] != nullptr) {
            stale.push_back(owned[index].get());
        }
    }
    bool componentsChanged = !stale.empty();
    for (IComponent* component : stale) {
        if (!existing.RemoveComponent(*component)) {
            HIKARI_LOG_ERROR("[SceneRuntime] component removal failed: objectId=" + std::to_string(object.id.value));
            return false;
        }
    }

    for (size_t want = 0u; want < wanted.size(); ++want) {
        const SceneComponentData& data = *wanted[want];
        IComponent* component = matched[want];
        std::string diagnostic{};
        if (component == nullptr) {
            const ComponentTypeInfo* info = componentRegistry.Find(data.type);
            std::unique_ptr<IComponent> created = info->factory();
            if (created == nullptr || !created->TryDeserialize(data.properties, diagnostic)) {
                HIKARI_LOG_ERROR("[SceneRuntime] component creation failed: " + data.type +
                                 " objectId=" + std::to_string(object.id.value) + " diagnostic=" + diagnostic);
                return false;
            }
            component = existing.AddComponentInstance(std::move(created), info->typeId);
            if (component == nullptr) {
                HIKARI_LOG_ERROR("[SceneRuntime] component attachment failed: " + data.type);
                return false;
            }
        } else {
            nlohmann::json current{};
            component->Serialize(current);
            if (current == data.properties) {
                continue;
            }
            if (!component->TryDeserialize(data.properties, diagnostic)) {
                HIKARI_LOG_ERROR("[SceneRuntime] component deserialize failed: " + data.type +
                                 " objectId=" + std::to_string(object.id.value) + " diagnostic=" + diagnostic);
                return false;
            }
        }
        std::string runtimeDiagnostic{};
        if (!InitializeRuntimeComponentAssets(existing, *component, assetRegistry, modelManager, runtimeDiagnostic)) {
            HIKARI_LOG_WARN("[SceneRuntime] " + runtimeDiagnostic);
        }
        componentsChanged = true;
    }
    if (componentsChanged) {
        FinalizeRuntimeObjectAssets(existing, assetRegistry);
        existing.MarkRenderStateDirty();
    }
    return true;
}

SceneObjectChanges SceneRuntimeBuilder::ClassifyObjectChanges(const SceneDocument& document,
                                                              const SceneObjectChanges& requested,
                                                              const World& world) const {
    SceneObjectChanges changes{};
    std::unordered_set<uint64_t> seen{};
    for (const std::vector<SceneObjectId>* ids : {&requested.added, &requested.changed, &requested.removed}) {
        for (SceneObjectId id : *ids) {
            if (!seen.insert(id.value).second) {
                continue;
            }
            const bool inDocument = FindSceneObjectData(document, id) != nullptr;
            const bool inWorld = world.FindObject(id) != nullptr;
            if (inDocument && inWorld) {
                changes.changed.push_back(id);
            } else if (inDocument) {
                changes.added.push_back(id);
            } else if (inWorld) {
                changes.removed.push_back(id);
            }
        }
    }
    return changes;
}

bool SceneRuntimeBuilder::ApplyObjectChanges(const SceneDocument& document, const SceneObjectChanges& changes,
                                             World& world, const AssetRegistry& assetRegistry,
                                             const ComponentRegistry& componentRegistry,
                                             ModelManager& modelManager) const {
    for (SceneObjectId id : changes.removed) {
        GameObject* object = world.FindObject(id);
        if (object != nullptr && world.DestroyObject(object) != WorldMutationResult::Success) {
            return false;
        }
    }
    std::vector<const SceneObjectData*> added{};
    added.reserve(changes.added.size());
    for (SceneObjectId id : changes.added) {
        const SceneObjectData* object = FindSceneObjectData(document, id);
        if (object == nullptr || world.FindObject(id) != nullptr) {
            return false;
        }
        added.push_back(object);
    }
    if (!added.empty() && !AddObjectsFromDocument(added, world, assetRegistry, componentRegistry, modelManager)) {
        return false;
    }
    for (SceneObjectId id : changes.changed) {
        const SceneObjectData* object = FindSceneObjectData(document, id);
        GameObject* existing = world.FindObject(id);
        if (object == nullptr || existing == nullptr ||
            !UpdateObjectFromDocument(*object, *existing, world, assetRegistry, componentRegistry, modelManager)) {
            return false;
        }
    }
    return true;
}

} // namespace HIKARI
