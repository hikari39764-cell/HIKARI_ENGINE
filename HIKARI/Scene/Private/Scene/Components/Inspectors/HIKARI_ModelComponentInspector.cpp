// Inspector の項目記述はオーサリング専用。Shipping では IComponent の既定実装を使う。
#if defined(HIKARI_WITH_EDITOR)

#include "Scene/Components/Rendering/Model/HIKARI_ModelComponent.h"

#include <algorithm>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "RenderContracts/Asset/HIKARI_AssetTypes.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "RenderContracts/Model/HIKARI_ModelMaterialSlot.h"
#include "Authoring/HIKARI_FieldInspector.h"
#include "Authoring/HIKARI_IModelMaterialSlotProvider.h"
#include "Core/Text/HIKARI_Localization.h"

namespace HIKARI {

void ModelComponent::BuildInspector(IInspectorBuilder& builder) {
    ModelSettings next = settings_;
    if (InspectFields(builder, next, kModelFields)) {
        // モデルを替えると、材質セットと上書きは前のモデルのスロットを指すので捨てる。SetAssetId が前のモデルと比べて
        // 捨てるので、ここでは前の ID を残したまま他の項目を置き換える。
        std::string assetId = std::move(next.assetId);
        next.assetId = settings_.assetId;
        settings_ = NormalizeModelSettings(std::move(next));
        SetAssetId(std::move(assetId));
    }

    // ここから先は、モデルの材質スロットごとに決まる欄（材質セットの選択と、スロットごとの上書き）。
    std::vector<ModelMaterialSlotAuthoringView> runtimeSlots{};
    std::span<const ModelMaterialSlotAuthoringView> materialSlots{};
    std::string slotDiagnostic{};
    std::span<const ModelMaterialSetAuthoringView> materialSets{};
    std::string materialSetDiagnostic{};
    const InspectorContext& context = builder.GetContext();
    const std::string& assetId = settings_.assetId;
    if (context.modelMaterialSlotProvider != nullptr && context.assetDatabase != nullptr && !assetId.empty()) {
        materialSlots = context.modelMaterialSlotProvider->ResolveMaterialSlots(*context.assetDatabase,
                                                                                AssetGuid{assetId}, slotDiagnostic);
        materialSets = context.modelMaterialSlotProvider->ResolveCompatibleMaterialSets(
            *context.assetDatabase, AssetGuid{assetId}, materialSetDiagnostic);
    } else if (asset_ != nullptr) {
        runtimeSlots.reserve(asset_->materials.size());
        for (size_t materialIndex = 0u; materialIndex < asset_->materials.size(); ++materialIndex) {
            const MaterialAsset& imported = asset_->materials[materialIndex];
            runtimeSlots.push_back(ModelMaterialSlotAuthoringView{
                static_cast<uint32_t>(materialIndex), imported.slotId,
                imported.name.empty() ? TEXT::Localize("ui.inspector.model.unnamed") : imported.name,
                imported.baseColorTexture.textureIndex >= 0});
        }
        materialSlots = runtimeSlots;
    }

    const bool proceduralMaterialSlots = assetId.empty() && context.proceduralMeshSettings != nullptr;
    if (proceduralMaterialSlots) {
        runtimeSlots.push_back(ModelMaterialSlotAuthoringView{
            0u,
            ASSETS::MODELS::MakeMaterialSlotId(ASSETS::MODELS::MaterialSlotImporterSemantic::Procedural,
                                               "Procedural Default", 0u),
            TEXT::Localize("ui.inspector.model.proceduralMaterial"), true});
        materialSlots = runtimeSlots;
    }

    const bool oldMaterialSetSelectionAuthored = materialSetSelectionAuthored_;
    const AssetGuid oldMaterialSetAssetGuid = materialSetAssetGuid_;
    if (!assetId.empty()) {
        std::vector<std::string> materialSetLabels{};
        std::vector<std::string> materialSetIds{};
        materialSetLabels.reserve(materialSets.size() + 3u);
        materialSetIds.reserve(materialSets.size() + 3u);
        materialSetLabels.push_back(TEXT::Localize("ui.inspector.model.importedModelMaterials"));
        materialSetIds.emplace_back();
        int selectedSetIndex = 0;
        const bool modelDefaultSelection = !materialSetSelectionAuthored_;
        if (modelDefaultSelection) {
            materialSetLabels.push_back(TEXT::Localize("ui.inspector.model.modelDefault"));
            materialSetIds.push_back("__model_default");
            selectedSetIndex = 1;
        }
        const size_t materialSetChoiceOffset = modelDefaultSelection ? 2u : 1u;
        for (size_t index = 0u; index < materialSets.size(); ++index) {
            const ModelMaterialSetAuthoringView& materialSet = materialSets[index];
            materialSetLabels.push_back(
                materialSet.name.empty() ? TEXT::Localize("ui.inspector.model.unnamedMaterialSet") : materialSet.name);
            materialSetIds.push_back(materialSet.assetGuid.value);
            if (materialSet.assetGuid == materialSetAssetGuid_) {
                selectedSetIndex = static_cast<int>(index + materialSetChoiceOffset);
            }
        }
        if (materialSetAssetGuid_.IsValid() && selectedSetIndex == 0) {
            materialSetLabels.push_back(TEXT::Localize("ui.inspector.model.missingMaterialSet"));
            materialSetIds.push_back(materialSetAssetGuid_.value);
            selectedSetIndex = static_cast<int>(materialSetLabels.size() - 1u);
        }
        std::vector<AuthoringChoice> materialSetChoices{};
        materialSetChoices.reserve(materialSetLabels.size());
        for (size_t index = 0u; index < materialSetLabels.size(); ++index) {
            materialSetChoices.push_back({materialSetIds[index], materialSetLabels[index]});
        }
        if (builder.Choice(AuthoringFieldDescriptor{"materialSetAssetGuid",
                                                    TEXT::Localize("ui.inspector.model.materialSet"),
                                                    "Compatible whole-model Material Set asset GUID."},
                           selectedSetIndex, materialSetChoices)) {
            if (selectedSetIndex == 0) {
                UseImportedModelMaterials();
            } else if (modelDefaultSelection && selectedSetIndex == 1) {
                // 明示的な Material Set を選ぶまでモデル既定のバインディングを使う。
            } else {
                const size_t setIndex = static_cast<size_t>(selectedSetIndex) - materialSetChoiceOffset;
                if (setIndex < materialSets.size()) {
                    SetMaterialSetAssetGuid(materialSets[setIndex].assetGuid);
                } else {
                    UseImportedModelMaterials();
                }
            }
        }
        if (materialSets.empty() && !materialSetDiagnostic.empty()) {
            builder.Text(materialSetDiagnostic);
        }
    }

    const auto drawMaterialSlotOverride = [this, &builder](const ModelMaterialSlotAuthoringView& imported) {
        const uint32_t slotIndex = imported.slotIndex;
        std::string materialOverrideGuid{};
        for (const ModelMaterialOverrideSlot& slot : materialOverrides_) {
            if (imported.slotId.IsValid() && slot.slotId == imported.slotId) {
                materialOverrideGuid = slot.materialAssetGuid.value;
                break;
            }
        }

        builder.Text(TEXT::Localize("ui.inspector.model.material") + " [" + std::to_string(slotIndex) + "] " +
                     imported.name);
        builder.Text(imported.hasBaseColorTexture
                         ? TEXT::Localize("ui.inspector.model.importedDefaultBaseColorTexture")
                         : TEXT::Localize("ui.inspector.model.importedDefaultBaseColorFactor"));
        const std::string pickerLabel =
            TEXT::Localize("ui.inspector.model.overrideMaterial") + "##ModelMaterialSlot" + std::to_string(slotIndex);
        if (!imported.slotId.IsValid()) {
            return;
        }
        const std::string materialOverridePropertyId =
            "materialOverrides." + ASSETS::MODELS::MaterialSlotIdToString(imported.slotId);
        if (!builder.AssetIdPicker(AuthoringFieldDescriptor{materialOverridePropertyId, pickerLabel,
                                                            "Per-instance Material asset override for this "
                                                            "stable model slot. Empty restores the "
                                                            "inherited material."},
                                   AssetType::Material, materialOverrideGuid)) {
            if (!materialOverrideGuid.empty() && builder.Button(TEXT::Localize("ui.inspector.model.restoreImported") +
                                                                "##ModelMaterialSlot" + std::to_string(slotIndex))) {
                ClearMaterialOverride(imported.slotId);
            }
            return;
        }
        if (materialOverrideGuid.empty()) {
            ClearMaterialOverride(imported.slotId);
        } else {
            SetMaterialOverride(imported.slotId, AssetGuid{materialOverrideGuid});
        }
    };

    if (proceduralMaterialSlots) {
        // プロシージャル形状のマテリアルは Model コンポーネントでは
        // 管理しない。ProceduralMeshComponent 側の選択が所有する。
        builder.Text(TEXT::Localize("ui.inspector.model.proceduralMaterialInProcedural"));
    } else if (!materialSlots.empty() &&
               builder.Section(TEXT::Localize("ui.inspector.model.advancedSlotOverrides"), false)) {
        builder.Text(TEXT::Localize("ui.inspector.model.slotOverridesHint"));
        for (const ModelMaterialSlotAuthoringView& imported : materialSlots) {
            drawMaterialSlotOverride(imported);
        }
    } else if (materialSlots.empty()) {
        builder.Text(slotDiagnostic.empty() ? TEXT::Localize("ui.inspector.model.selectImportedHint") : slotDiagnostic);
    }

    if (oldMaterialSetAssetGuid != materialSetAssetGuid_ ||
        oldMaterialSetSelectionAuthored != materialSetSelectionAuthored_) {
        NotifyRenderStateDirty();
    }

    BuildMorphWeightInspector(builder);
    BuildSpringBoneInspector(builder);
}

// 摆動骨の鎖ごとの調整（場面に保存する作者の値）。ID は springChains.<鎖>.<enabled|stiffnessScale|dragScale|gravityScale>。
void ModelComponent::BuildSpringBoneInspector(IInspectorBuilder& builder) {
    if (asset_ == nullptr || asset_->springBones.Empty() ||
        !builder.Section(TEXT::Localize("ui.inspector.model.springBones"), false)) {
        return;
    }
    for (const SpringBoneChain& chain : asset_->springBones.springs) {
        SpringChainSetting setting = ResolveSpringChain(chain.name);
        const SpringChainSetting before = setting;
        const std::string prefix = "springChains." + chain.name + ".";
        builder.Text(chain.name);
        const std::string enabledId = prefix + "enabled";
        const std::string stiffnessId = prefix + "stiffnessScale";
        const std::string dragId = prefix + "dragScale";
        const std::string gravityId = prefix + "gravityScale";
        const std::string enabledLabel = TEXT::Localize("ui.inspector.model.springEnabled") + "##" + enabledId;
        const std::string stiffnessLabel = TEXT::Localize("ui.inspector.model.springStiffness") + "##" + stiffnessId;
        const std::string dragLabel = TEXT::Localize("ui.inspector.model.springDrag") + "##" + dragId;
        const std::string gravityLabel = TEXT::Localize("ui.inspector.model.springGravity") + "##" + gravityId;
        (void)builder.Bool(AuthoringFieldDescriptor{enabledId, enabledLabel, "Simulate this spring chain."},
                           setting.enabled);
        (void)builder.FloatRange(
            AuthoringFieldDescriptor{stiffnessId, stiffnessLabel, "Multiplier on every joint stiffness.", true, true},
            setting.stiffnessScale, 0.0f, 4.0f, 0.01f);
        (void)builder.FloatRange(
            AuthoringFieldDescriptor{dragId, dragLabel, "Multiplier on every joint drag force.", true, true},
            setting.dragScale, 0.0f, 4.0f, 0.01f);
        (void)builder.FloatRange(
            AuthoringFieldDescriptor{gravityId, gravityLabel, "Multiplier on every joint gravity power.", true, true},
            setting.gravityScale, 0.0f, 4.0f, 0.01f);
        if (!(setting == before)) {
            (void)SetSpringChain(setting);
        }
    }
}

// 表情と形態目標の重み（場面に保存する作者の値）。ID は morphWeights.<expression|target>.<名前>。
void ModelComponent::BuildMorphWeightInspector(IInspectorBuilder& builder) {
    if (asset_ == nullptr) {
        return;
    }
    std::vector<std::string> targetNames{};
    for (const MeshAsset& mesh : asset_->meshes) {
        for (const std::string& name : mesh.morphTargetNames) {
            if (std::find(targetNames.begin(), targetNames.end(), name) == targetNames.end()) {
                targetNames.push_back(name);
            }
        }
    }
    if (asset_->expressions.empty() && targetNames.empty()) {
        return;
    }
    const auto authoredWeight = [this](MorphWeightSettingKind kind, const std::string& name) {
        const auto found = std::find_if(morphWeights_.begin(), morphWeights_.end(),
                                        [&](const MorphWeightSetting& s) { return s.kind == kind && s.name == name; });
        return found != morphWeights_.end() ? found->weight : 0.0f;
    };
    const auto drawWeight = [&](MorphWeightSettingKind kind, const char* prefix, const std::string& name) {
        float weight = authoredWeight(kind, name);
        const std::string id = std::string("morphWeights.") + prefix + "." + name;
        if (builder.FloatRange(AuthoringFieldDescriptor{id, name, "Authored weight saved with the scene.", true, true},
                               weight, 0.0f, 1.0f, 0.01f)) {
            (void)SetMorphWeight(kind, name, weight);
        }
    };
    if (!asset_->expressions.empty() && builder.Section(TEXT::Localize("ui.inspector.model.expressions"), false)) {
        for (const ModelExpression& expression : asset_->expressions) {
            drawWeight(MorphWeightSettingKind::Expression, "expression", expression.name);
        }
    }
    if (!targetNames.empty() && builder.Section(TEXT::Localize("ui.inspector.model.morphTargets"), false)) {
        for (const std::string& name : targetNames) {
            drawWeight(MorphWeightSettingKind::Target, "target", name);
        }
    }
    if (!morphWeights_.empty() && builder.Button(TEXT::Localize("ui.inspector.model.clearMorphWeights"))) {
        ClearMorphWeights();
    }
}

} // namespace HIKARI

#endif // defined(HIKARI_WITH_EDITOR)
