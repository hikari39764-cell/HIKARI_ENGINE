#include "Input/Platform/HIKARI_Win32InputBackend.h"
#include "Input/Platform/HIKARI_Win32KeyNames.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>

#include <Windows.h>
#include <Xinput.h>

namespace HIKARI::INPUT {
bool Win32InputBackend::IsAnyControlActive(const InputDeviceState& state, float axisThreshold) const {
    if (std::any_of(state.keyboard.begin(), state.keyboard.end(), [](uint8_t value) { return value != 0; }) ||
        std::any_of(state.mouseButtons.begin(), state.mouseButtons.end(), [](uint8_t value) { return value != 0; })) {
        return true;
    }
    for (const GamepadState& gamepad : state.gamepads) {
        if (!gamepad.connected)
            continue;
        if (gamepad.buttons != 0 || std::abs(gamepad.leftX) >= axisThreshold ||
            std::abs(gamepad.leftY) >= axisThreshold || std::abs(gamepad.rightX) >= axisThreshold ||
            std::abs(gamepad.rightY) >= axisThreshold || gamepad.leftTrigger >= axisThreshold ||
            gamepad.rightTrigger >= axisThreshold) {
            return true;
        }
    }
    return false;
}

void Win32InputBackend::EnumerateNewControls(const InputDeviceState& previous, const InputDeviceState& current,
                                             float axisThreshold, bool includeMouseMotion,
                                             std::vector<InputControlActuation>& outCandidates) const {
    outCandidates.clear();
    for (int vk = 1; vk < 256; ++vk) {
        if (current.keyboard[vk] == 0 || previous.keyboard[vk] != 0)
            continue;
        std::string name = WIN32KEYS::VirtualKeyName(vk);
        if (!name.empty()) {
            outCandidates.push_back(InputControlActuation{InputBindingSource::Keyboard, std::move(name), 1.0f});
        }
    }

    for (size_t index = 0; index < current.mouseButtons.size(); ++index) {
        if (current.mouseButtons[index] != 0 && previous.mouseButtons[index] == 0) {
            outCandidates.push_back(InputControlActuation{InputBindingSource::MouseButton,
                                                          std::string(WIN32KEYS::kMouseButtonNames[index]), 1.0f});
        }
    }
    if (std::abs(current.mouseWheel) > 0.0f) {
        outCandidates.push_back(InputControlActuation{InputBindingSource::MouseWheel, "Wheel", current.mouseWheel});
    }
    if (includeMouseMotion) {
        constexpr float threshold = 2.0f;
        if (std::abs(current.mouseDeltaX) >= threshold) {
            outCandidates.push_back(
                InputControlActuation{InputBindingSource::MouseDeltaX, "DeltaX", current.mouseDeltaX});
        }
        if (std::abs(current.mouseDeltaY) >= threshold) {
            outCandidates.push_back(
                InputControlActuation{InputBindingSource::MouseDeltaY, "DeltaY", current.mouseDeltaY});
        }
    }

    for (size_t padIndex = 0; padIndex < current.gamepads.size(); ++padIndex) {
        const GamepadState& oldPad = previous.gamepads[padIndex];
        const GamepadState& pad = current.gamepads[padIndex];
        if (!pad.connected)
            continue;
        for (const WIN32KEYS::GamepadButtonName& button : WIN32KEYS::kGamepadButtons) {
            if ((pad.buttons & button.mask) != 0 && (oldPad.buttons & button.mask) == 0) {
                outCandidates.push_back(
                    InputControlActuation{InputBindingSource::GamepadButton, std::string(button.name), 1.0f});
            }
        }

        const std::array<std::pair<const char*, float>, 6> axes{{
            {"LeftX", pad.leftX},
            {"LeftY", pad.leftY},
            {"RightX", pad.rightX},
            {"RightY", pad.rightY},
            {"LeftTrigger", pad.leftTrigger},
            {"RightTrigger", pad.rightTrigger},
        }};
        const std::array<float, 6> oldAxes{oldPad.leftX,  oldPad.leftY,       oldPad.rightX,
                                           oldPad.rightY, oldPad.leftTrigger, oldPad.rightTrigger};
        for (size_t axisIndex = 0; axisIndex < axes.size(); ++axisIndex) {
            const float value = axes[axisIndex].second;
            if (std::abs(value) >= axisThreshold && std::abs(oldAxes[axisIndex]) < axisThreshold) {
                outCandidates.push_back(
                    InputControlActuation{InputBindingSource::GamepadAxis, axes[axisIndex].first, value});
            }
        }
    }
}

} // namespace HIKARI::INPUT
