#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Input/Runtime/HIKARI_InputTypes.h"

namespace HIKARI::INPUT {
class InputActionMap;
struct InputActionDefinition;
}

namespace HIKARI::EDITOR {

// 入力動作の選択欄の中身（ImGui を使わない部分）。
struct InputActionFieldModel {
    // allowedTypes のどれかの値型の動作。表示名（無ければ ID）の順。
    std::vector<const INPUT::InputActionDefinition*> choices{};
    // 今の値が指す動作。ゲーム層と同じく "Jump" のように "Gameplay." を省いた名前も引く（FindGameAction）。
    const INPUT::InputActionDefinition* selected = nullptr;
    std::string preview{};
};

InputActionFieldModel BuildInputActionFieldModel(const INPUT::InputActionMap& actionMap,
                                                 std::span<const INPUT::InputActionValueType> allowedTypes,
                                                 std::string_view actionId);

// 選んだ時は動作の ID（"Gameplay.Jump"）を書く。選ばない限り今の値（短い名前のままでも）は変えない。
bool DrawInputActionField(const INPUT::InputActionMap& actionMap, std::string_view label,
                          std::span<const INPUT::InputActionValueType> allowedTypes, std::string& inOutActionId);

} // namespace HIKARI::EDITOR
