#include "Scene/Components/Rendering/Model/HIKARI_ModelComponentAuthoring.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>

#include "Core/HIKARI_AssetGuid.h"
#include "RenderContracts/Model/HIKARI_ModelMaterialSlot.h"
#include "Scene/Components/Rendering/Model/HIKARI_ModelComponent.h"

namespace HIKARI {

namespace {

AuthoringCommandResult ModelCommandFailure(std::string code, std::string message) {
    AuthoringCommandResult result{};
    result.code = std::move(code);
    result.message = std::move(message);
    return result;
}

ModelComponent* ResolveModelComponent(IComponent& component) { return dynamic_cast<ModelComponent*>(&component); }

AuthoringCommandParameter Parameter(std::string name, AuthoringCommandParameterType type, bool required,
                                    std::string description) {
    return AuthoringCommandParameter{std::move(name), type, required, std::move(description)};
}

} // namespace

std::vector<ComponentAuthoringCommandDefinition> BuildModelComponentAuthoringCommands() {
    using ParameterType = AuthoringCommandParameterType;
    std::vector<ComponentAuthoringCommandDefinition> commands{};

    commands.push_back(
        {"model.material_override.bind",
         "Bind a material asset to a stable model material slot.",
         {Parameter("slotId", ParameterType::String, true, "Stable MaterialSlotId returned by the model slot query."),
          Parameter("materialGuid", ParameterType::String, true, "Material asset GUID.")},
         [](IComponent& component, const nlohmann::json& arguments) {
             ModelComponent* model = ResolveModelComponent(component);
             if (model == nullptr) {
                 return ModelCommandFailure("COMPONENT_TYPE_MISMATCH", "The command requires ModelComponent.");
             }
             const std::optional<MaterialSlotId> slotId =
                 ASSETS::MODELS::ParseMaterialSlotId(arguments.value("slotId", std::string{}));
             if (!slotId.has_value()) {
                 return ModelCommandFailure("INVALID_MATERIAL_SLOT_ID", "slotId is not a valid MaterialSlotId.");
             }
             const std::string materialGuid = arguments.value("materialGuid", std::string{});
             if (!IsValidAssetGuid(materialGuid)) {
                 return ModelCommandFailure("INVALID_ASSET_GUID", "materialGuid is not a valid asset GUID.");
             }
             model->SetMaterialOverride(*slotId, AssetGuid{materialGuid});
             AuthoringCommandResult result{};
             result.ok = true;
             result.message = "Model material override bound.";
             result.data = {{"slotId", arguments["slotId"]}, {"materialGuid", materialGuid}};
             return result;
         }});

    commands.push_back(
        {"model.material_override.clear",
         "Clear the authored material override for a stable model slot.",
         {Parameter("slotId", ParameterType::String, true,
                    "Stable MaterialSlotId to restore to its inherited material.")},
         [](IComponent& component, const nlohmann::json& arguments) {
             ModelComponent* model = ResolveModelComponent(component);
             if (model == nullptr) {
                 return ModelCommandFailure("COMPONENT_TYPE_MISMATCH", "The command requires ModelComponent.");
             }
             const std::optional<MaterialSlotId> slotId =
                 ASSETS::MODELS::ParseMaterialSlotId(arguments.value("slotId", std::string{}));
             if (!slotId.has_value()) {
                 return ModelCommandFailure("INVALID_MATERIAL_SLOT_ID", "slotId is not a valid MaterialSlotId.");
             }
             model->ClearMaterialOverride(*slotId);
             AuthoringCommandResult result{};
             result.ok = true;
             result.message = "Model material override cleared.";
             result.data = {{"slotId", arguments["slotId"]}};
             return result;
         }});

    commands.push_back(
        {"model.material_set.select",
         "Select a compatible Model Material Set asset.",
         {Parameter("materialSetGuid", ParameterType::String, true, "ModelMaterialBinding asset GUID.")},
         [](IComponent& component, const nlohmann::json& arguments) {
             ModelComponent* model = ResolveModelComponent(component);
             if (model == nullptr) {
                 return ModelCommandFailure("COMPONENT_TYPE_MISMATCH", "The command requires ModelComponent.");
             }
             const std::string guid = arguments.value("materialSetGuid", std::string{});
             if (!IsValidAssetGuid(guid)) {
                 return ModelCommandFailure("INVALID_ASSET_GUID", "materialSetGuid is not a valid asset GUID.");
             }
             model->SetMaterialSetAssetGuid(AssetGuid{guid});
             AuthoringCommandResult result{};
             result.ok = true;
             result.message = "Model Material Set selected.";
             result.data = {{"materialSetGuid", guid}};
             return result;
         }});

    const auto setMorphWeight = [](MorphWeightSettingKind kind, const char* what) {
        return [kind, what](IComponent& component, const nlohmann::json& arguments) {
            ModelComponent* model = ResolveModelComponent(component);
            if (model == nullptr) {
                return ModelCommandFailure("COMPONENT_TYPE_MISMATCH", "The command requires ModelComponent.");
            }
            const nlohmann::json* weight = arguments.contains("weight") ? &arguments["weight"] : nullptr;
            const std::string name = arguments.value("name", std::string{});
            if (weight == nullptr || !weight->is_number() || !model->SetMorphWeight(kind, name, weight->get<float>())) {
                return ModelCommandFailure("INVALID_MORPH_WEIGHT",
                                           std::string("name must be a non-empty ") + what +
                                               " name (at most 255 bytes) and weight a finite number.");
            }
            AuthoringCommandResult result{};
            result.ok = true;
            result.message = std::string("Model ") + what + " weight set.";
            result.data = {{"name", name}, {"weight", weight->get<float>()}};
            return result;
        };
    };
    commands.push_back(
        {"model.expression.set",
         "Set the authored weight (0..1) of a model expression such as a VRM preset (happy, blink, aa) or custom "
         "expression. The scene keeps it; project code can layer runtime weights on top.",
         {Parameter("name", ParameterType::String, true, "Expression name from the imported model."),
          Parameter("weight", ParameterType::Float, true, "Expression weight; clamped to 0..1 when rendered.")},
         setMorphWeight(MorphWeightSettingKind::Expression, "expression")});
    commands.push_back(
        {"model.morph_target.set",
         "Set the authored weight of a morph target (blend shape) by name on every mesh that has it. Applied after "
         "expressions.",
         {Parameter("name", ParameterType::String, true, "Morph target name from the imported model."),
          Parameter("weight", ParameterType::Float, true, "Morph target weight (1 is the full authored shape).")},
         setMorphWeight(MorphWeightSettingKind::Target, "morph target")});
    commands.push_back({"model.morph_weights.clear",
                        "Clear all authored expression and morph target weights.",
                        {},
                        [](IComponent& component, const nlohmann::json&) {
                            ModelComponent* model = ResolveModelComponent(component);
                            if (model == nullptr) {
                                return ModelCommandFailure("COMPONENT_TYPE_MISMATCH",
                                                           "The command requires ModelComponent.");
                            }
                            model->ClearMorphWeights();
                            AuthoringCommandResult result{};
                            result.ok = true;
                            result.message = "Model expression and morph target weights cleared.";
                            return result;
                        }});

    commands.push_back({"model.materials.use_imported",
                        "Restore all model slots to imported model materials.",
                        {},
                        [](IComponent& component, const nlohmann::json&) {
                            ModelComponent* model = ResolveModelComponent(component);
                            if (model == nullptr) {
                                return ModelCommandFailure("COMPONENT_TYPE_MISMATCH",
                                                           "The command requires ModelComponent.");
                            }
                            model->UseImportedModelMaterials();
                            AuthoringCommandResult result{};
                            result.ok = true;
                            result.message = "Imported model materials restored.";
                            return result;
                        }});

    return commands;
}

} // namespace HIKARI
