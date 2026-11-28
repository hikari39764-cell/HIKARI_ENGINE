#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Widgets/HIKARI_InputActionFieldWidget.h"

#include <algorithm>
#include <string>
#include <vector>

#include "Input/Assets/HIKARI_InputActionMap.h"

#if defined(HIKARI_ENABLE_IMGUI)
#include "imgui.h"
#endif

namespace HIKARI::EDITOR {

InputActionFieldModel BuildInputActionFieldModel(const INPUT::InputActionMap& actionMap,
                                                 std::span<const INPUT::InputActionValueType> allowedTypes,
                                                 std::string_view actionId) {
    const auto allowed = [allowedTypes](INPUT::InputActionValueType type) {
        return std::find(allowedTypes.begin(), allowedTypes.end(), type) != allowedTypes.end();
    };
    InputActionFieldModel model{};
    model.choices.reserve(actionMap.actions.size());
    for (const INPUT::InputActionDefinition& action : actionMap.actions) {
        if (allowed(action.valueType)) {
            model.choices.push_back(&action);
        }
    }
    std::sort(model.choices.begin(), model.choices.end(), [](const auto* lhs, const auto* rhs) {
        if (lhs->displayName != rhs->displayName) {
            return lhs->displayName < rhs->displayName;
        }
        return lhs->actionId < rhs->actionId;
    });

    model.selected = actionMap.FindGameAction(actionId);
    if (model.selected == nullptr) {
        model.preview = actionId.empty() ? "<select action>" : "Missing: " + std::string(actionId);
    } else if (!allowed(model.selected->valueType)) {
        model.preview = "Wrong type: " + model.selected->displayName;
    } else {
        model.preview = model.selected->displayName.empty() ? model.selected->actionId : model.selected->displayName;
    }
    return model;
}

bool DrawInputActionField(const INPUT::InputActionMap& actionMap, std::string_view label,
                          std::span<const INPUT::InputActionValueType> allowedTypes, std::string& inOutActionId) {
#if defined(HIKARI_ENABLE_IMGUI)
    const InputActionFieldModel model = BuildInputActionFieldModel(actionMap, allowedTypes, inOutActionId);
    bool changed = false;
    const std::string labelText(label);
    if (ImGui::BeginCombo(labelText.c_str(), model.preview.c_str())) {
        for (const INPUT::InputActionDefinition* action : model.choices) {
            const bool isSelected = action == model.selected;
            const std::string itemLabel = (action->displayName.empty() ? action->actionId : action->displayName) +
                                          "  [" + action->actionId + "]##" + action->actionId;
            if (ImGui::Selectable(itemLabel.c_str(), isSelected)) {
                changed = inOutActionId != action->actionId;
                inOutActionId = action->actionId;
            }
            if (isSelected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        if (model.choices.empty()) {
            std::string typeNames{};
            for (const INPUT::InputActionValueType type : allowedTypes) {
                typeNames += (typeNames.empty() ? "" : "/") + std::string(INPUT::ToString(type));
            }
            ImGui::TextDisabled(TEXT::Localize("editor.ui.no.s.actions.7da3c1").c_str(), typeNames.c_str());
        }
        ImGui::EndCombo();
    }
    return changed;
#else
    (void)actionMap;
    (void)label;
    (void)allowedTypes;
    (void)inOutActionId;
    return false;
#endif
}

} // namespace HIKARI::EDITOR
