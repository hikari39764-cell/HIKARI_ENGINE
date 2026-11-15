#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include <Windows.h>
#include <Xinput.h>

// Win32 の仮想キー・マウスボタン・XInput ボタンの名前表。入力の読み取り（名前→値）と
// 「次に押されたものを割り当てる」捕捉（値→名前）の両方向でこの一つの表を使う。
namespace HIKARI::INPUT::WIN32KEYS {

struct KeyName {
    int vk;
    std::string_view name;
    // false は名前→VK だけに使う別名・左右別。VK→名前（捕捉）では返さない。
    bool capturable;
};

// A-Z・0-9・F1-F24・NumPad0-9 は範囲で扱うので、ここには無い。
inline constexpr KeyName kKeyNames[] = {
    {VK_SPACE, "Space", true},
    {VK_RETURN, "Enter", true},
    {VK_ESCAPE, "Escape", true},
    {VK_ESCAPE, "Esc", false},
    {VK_TAB, "Tab", true},
    {VK_BACK, "Backspace", true},
    {VK_LEFT, "Left", true},
    {VK_RIGHT, "Right", true},
    {VK_UP, "Up", true},
    {VK_DOWN, "Down", true},
    {VK_SHIFT, "Shift", true},
    {VK_LSHIFT, "LeftShift", false},
    {VK_RSHIFT, "RightShift", false},
    {VK_CONTROL, "Ctrl", true},
    {VK_LCONTROL, "LeftCtrl", false},
    {VK_RCONTROL, "RightCtrl", false},
    {VK_MENU, "Alt", true},
    {VK_LMENU, "LeftAlt", false},
    {VK_RMENU, "RightAlt", false},
    {VK_HOME, "Home", true},
    {VK_END, "End", true},
    {VK_DELETE, "Delete", true},
    {VK_INSERT, "Insert", true},
    {VK_PRIOR, "PageUp", true},
    {VK_NEXT, "PageDown", true},
    {VK_OEM_MINUS, "Minus", true},
    {VK_OEM_PLUS, "Equals", true},
    {VK_OEM_4, "LBracket", true},
    {VK_OEM_6, "RBracket", true},
    {VK_OEM_1, "Semicolon", true},
    {VK_OEM_7, "Quote", true},
    {VK_OEM_COMMA, "Comma", true},
    {VK_OEM_PERIOD, "Period", true},
    {VK_OEM_2, "Slash", true},
    {VK_OEM_5, "Backslash", true},
    {VK_ADD, "NumPadAdd", true},
    {VK_SUBTRACT, "NumPadSub", true},
    {VK_MULTIPLY, "NumPadMul", true},
    {VK_DIVIDE, "NumPadDiv", true},
};

// 仮想キー → 名前。捕捉できないキー（表に無い・別名だけのもの）は空文字列。
inline std::string VirtualKeyName(int vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::string(1, static_cast<char>(vk));
    }
    for (const KeyName& key : kKeyNames) {
        if (key.capturable && key.vk == vk) {
            return std::string(key.name);
        }
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return "F" + std::to_string(vk - VK_F1 + 1);
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return "NumPad" + std::to_string(vk - VK_NUMPAD0);
    }
    return {};
}

// 名前 → 仮想キー。別名・左右別も引ける。無ければ 0。
inline int VirtualKeyFromName(std::string_view name) {
    if (name.size() == 1) {
        char value = name.front();
        if (value >= 'a' && value <= 'z') {
            value = static_cast<char>(value - 'a' + 'A');
        }
        if ((value >= 'A' && value <= 'Z') || (value >= '0' && value <= '9')) {
            return static_cast<unsigned char>(value);
        }
    }
    for (const KeyName& key : kKeyNames) {
        if (key.name == name) {
            return key.vk;
        }
    }
    if (name.size() >= 2 && name.front() == 'F') {
        int number = 0;
        for (size_t index = 1; index < name.size(); ++index) {
            if (name[index] < '0' || name[index] > '9')
                return 0;
            number = number * 10 + (name[index] - '0');
        }
        if (number >= 1 && number <= 24)
            return VK_F1 + number - 1;
    }
    if (name.size() == 7 && name.starts_with("NumPad") && name[6] >= '0' && name[6] <= '9') {
        return VK_NUMPAD0 + (name[6] - '0');
    }
    return 0;
}

// 添字がマウスボタンの番号（InputDeviceState::mouseButtons の添字）。
inline constexpr std::array<std::string_view, 5> kMouseButtonNames{"Left", "Right", "Middle", "X1", "X2"};

inline int MouseButtonIndex(std::string_view name) {
    for (size_t index = 0; index < kMouseButtonNames.size(); ++index) {
        if (kMouseButtonNames[index] == name) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

struct GamepadButtonName {
    uint16_t mask;
    std::string_view name;
};

inline constexpr GamepadButtonName kGamepadButtons[] = {
    {XINPUT_GAMEPAD_A, "A"},
    {XINPUT_GAMEPAD_B, "B"},
    {XINPUT_GAMEPAD_X, "X"},
    {XINPUT_GAMEPAD_Y, "Y"},
    {XINPUT_GAMEPAD_LEFT_SHOULDER, "LeftShoulder"},
    {XINPUT_GAMEPAD_RIGHT_SHOULDER, "RightShoulder"},
    {XINPUT_GAMEPAD_BACK, "Back"},
    {XINPUT_GAMEPAD_START, "Start"},
    {XINPUT_GAMEPAD_LEFT_THUMB, "LeftStick"},
    {XINPUT_GAMEPAD_RIGHT_THUMB, "RightStick"},
    {XINPUT_GAMEPAD_DPAD_UP, "DPadUp"},
    {XINPUT_GAMEPAD_DPAD_DOWN, "DPadDown"},
    {XINPUT_GAMEPAD_DPAD_LEFT, "DPadLeft"},
    {XINPUT_GAMEPAD_DPAD_RIGHT, "DPadRight"},
};

inline uint16_t GamepadButtonMask(std::string_view name) {
    for (const GamepadButtonName& button : kGamepadButtons) {
        if (button.name == name) {
            return button.mask;
        }
    }
    return 0;
}

} // namespace HIKARI::INPUT::WIN32KEYS
