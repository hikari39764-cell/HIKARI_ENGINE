#include "Input/Platform/HIKARI_Win32InputBackend.h"

#include <algorithm>
#include <cmath>
#include <string>

#include <Windows.h>
#include <Xinput.h>
#pragma comment(lib, "xinput9_1_0.lib")
#undef min
#undef max

#include "Input/Platform/HIKARI_Win32KeyNames.h"
#include "Platform/HIKARI_Win32Window.h"

namespace HIKARI::INPUT {
namespace {

float NormalizeThumb(short value) {
    return value < 0 ? static_cast<float>(value) / 32768.0f : static_cast<float>(value) / 32767.0f;
}

bool IsHostActive(HWND host) {
    if (host == nullptr)
        return false;
    const HWND foreground = ::GetForegroundWindow();
    return foreground == host || ::IsChild(host, foreground) != FALSE;
}

} // namespace

Win32InputBackend::~Win32InputBackend() {
    SetPointerCursorVisible(true);
    ReleaseRelativeMouseCapture();
}

void Win32InputBackend::SetHostWindow(void* nativeWindow) {
    if (hostWindow_ != nativeWindow) {
        SetPointerCursorVisible(true);
        ReleaseRelativeMouseCapture();
        hostWindow_ = nativeWindow;
        hasPreviousMouse_ = false;
        relativeMousePrimed_ = false;
        pendingImeCaretAnchor_ = {};
        appliedImeCaretAnchor_ = {};
        hasPendingImeCaretAnchor_ = false;
    }
}

bool Win32InputBackend::HasInputFocus() const noexcept { return IsHostActive(static_cast<HWND>(hostWindow_)); }

void Win32InputBackend::SetMouseCaptureMode(MouseCaptureMode mode) {
    if (mouseCaptureMode_ == mode)
        return;
    ReleaseRelativeMouseCapture();
    mouseCaptureMode_ = mode;
    hasPreviousMouse_ = false;
    relativeMousePrimed_ = false;
}

void Win32InputBackend::SetMouseCaptureRegion(const MouseCaptureRegion& region) {
    if (!region.IsValid()) {
        ClearMouseCaptureRegion();
        return;
    }
    if (mouseCaptureRegion_ && mouseCaptureRegion_->left == region.left && mouseCaptureRegion_->top == region.top &&
        mouseCaptureRegion_->right == region.right && mouseCaptureRegion_->bottom == region.bottom) {
        return;
    }
    ReleaseRelativeMouseCapture();
    mouseCaptureRegion_ = region;
}

void Win32InputBackend::ClearMouseCaptureRegion() {
    if (!mouseCaptureRegion_)
        return;
    ReleaseRelativeMouseCapture();
    mouseCaptureRegion_.reset();
}

void Win32InputBackend::SetExternalMouseWheel(float delta) { externalWheel_ += delta; }

void Win32InputBackend::ResetTextInput() noexcept {
    PLATFORM::Win32Window::ResetTextInputForWindow(static_cast<HWND>(hostWindow_));
    pendingImeCaretAnchor_ = {};
    hasPendingImeCaretAnchor_ = true;
}

void Win32InputBackend::SetImeCaretAnchor(ImeCaretAnchor anchor) noexcept {
    pendingImeCaretAnchor_ = anchor;
    hasPendingImeCaretAnchor_ = true;
}

void Win32InputBackend::ApplyImeCaretAnchor() noexcept {
    if (!hasPendingImeCaretAnchor_) {
        return;
    }
    hasPendingImeCaretAnchor_ = false;
    if (pendingImeCaretAnchor_.clientX == appliedImeCaretAnchor_.clientX &&
        pendingImeCaretAnchor_.clientY == appliedImeCaretAnchor_.clientY &&
        pendingImeCaretAnchor_.valid == appliedImeCaretAnchor_.valid) {
        return;
    }

    appliedImeCaretAnchor_ = pendingImeCaretAnchor_;
    PLATFORM::Win32Window::ApplyImeCaretAnchorForWindow(static_cast<HWND>(hostWindow_), appliedImeCaretAnchor_);
}

void Win32InputBackend::SetPointerCursorVisible(bool visible) {
    const HWND window = ::GetForegroundWindow();
    POINT point{};
    RECT rect{};
    const bool inside = window && ::GetWindowThreadProcessId(window, nullptr) == ::GetCurrentThreadId() &&
                        ::GetCursorPos(&point) && ::ScreenToClient(window, &point) && ::GetClientRect(window, &rect) &&
                        ::PtInRect(&rect, point);
    const bool hidden = !visible && inside;
    if (hidden == pointerCursorHidden_)
        return;
    (void)::ShowCursor(hidden ? FALSE : TRUE);
    pointerCursorHidden_ = hidden;
}

void Win32InputBackend::Reset() {
    SetPointerCursorVisible(true);
    ReleaseRelativeMouseCapture();
    mouseCaptureMode_ = MouseCaptureMode::Free;
    mouseCaptureRegion_.reset();
    externalWheel_ = 0.0f;
    hasPreviousMouse_ = false;
    previousMouseX_ = 0;
    previousMouseY_ = 0;
    nextGamepadProbeMs_ = {};
}

void Win32InputBackend::ReleaseRelativeMouseCapture() noexcept {
    if (relativeMouseActive_) {
        (void)::ClipCursor(nullptr);
        relativeMouseActive_ = false;
    }
    if (cursorHiddenByBackend_) {
        (void)::ShowCursor(TRUE);
        cursorHiddenByBackend_ = false;
    }
    relativeMousePrimed_ = false;
    hasPreviousMouse_ = false;
}

void Win32InputBackend::Poll(InputDeviceState& out) {
    ApplyImeCaretAnchor();
    out = {};
    const HWND host = static_cast<HWND>(hostWindow_);
    const bool active = IsHostActive(host);
    if (active) {
        for (int vk = 1; vk < 256; ++vk) {
            out.keyboard[static_cast<size_t>(vk)] = (::GetAsyncKeyState(vk) & 0x8000) != 0 ? 1u : 0u;
        }
        out.mouseButtons[0] = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        out.mouseButtons[1] = (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        out.mouseButtons[2] = (::GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
        out.mouseButtons[3] = (::GetAsyncKeyState(VK_XBUTTON1) & 0x8000) != 0;
        out.mouseButtons[4] = (::GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0;

        POINT cursor{};
        if (::GetCursorPos(&cursor) != FALSE) {
            if (mouseCaptureMode_ == MouseCaptureMode::Relative && host != nullptr) {
                RECT clientRect{};
                if (::GetClientRect(host, &clientRect) != FALSE && clientRect.right > clientRect.left &&
                    clientRect.bottom > clientRect.top) {
                    POINT corners[2] = {
                        {clientRect.left, clientRect.top},
                        {clientRect.right, clientRect.bottom},
                    };
                    (void)::MapWindowPoints(host, nullptr, corners, 2);
                    RECT hostClipRect{
                        corners[0].x,
                        corners[0].y,
                        corners[1].x,
                        corners[1].y,
                    };
                    RECT clipRect = hostClipRect;
                    if (mouseCaptureRegion_) {
                        const RECT requested{
                            mouseCaptureRegion_->left,
                            mouseCaptureRegion_->top,
                            mouseCaptureRegion_->right,
                            mouseCaptureRegion_->bottom,
                        };
                        if (::IntersectRect(&clipRect, &hostClipRect, &requested) == FALSE) {
                            ReleaseRelativeMouseCapture();
                            externalWheel_ = 0.0f;
                            return;
                        }
                    }
                    POINT center{
                        (clipRect.left + clipRect.right) / 2,
                        (clipRect.top + clipRect.bottom) / 2,
                    };

                    if (!relativeMouseActive_) {
                        (void)::ClipCursor(&clipRect);
                        relativeMouseActive_ = true;
                        if (!cursorHiddenByBackend_) {
                            (void)::ShowCursor(FALSE);
                            cursorHiddenByBackend_ = true;
                        }
                        relativeMousePrimed_ = false;
                    } else {
                        // Keep the confinement rectangle synchronized with a
                        // resizable or moving game window.
                        (void)::ClipCursor(&clipRect);
                    }

                    POINT clientCenter = center;
                    (void)::ScreenToClient(host, &clientCenter);
                    out.mouseX = static_cast<float>(clientCenter.x);
                    out.mouseY = static_cast<float>(clientCenter.y);
                    if (relativeMousePrimed_) {
                        out.mouseDeltaX = static_cast<float>(cursor.x - center.x);
                        out.mouseDeltaY = static_cast<float>(cursor.y - center.y);
                    }
                    (void)::SetCursorPos(center.x, center.y);
                    relativeMousePrimed_ = true;
                    previousMouseX_ = center.x;
                    previousMouseY_ = center.y;
                    hasPreviousMouse_ = true;
                } else {
                    ReleaseRelativeMouseCapture();
                }
            } else {
                POINT client = cursor;
                if (host != nullptr) {
                    (void)::ScreenToClient(host, &client);
                }
                out.mouseX = static_cast<float>(client.x);
                out.mouseY = static_cast<float>(client.y);
                if (hasPreviousMouse_) {
                    out.mouseDeltaX = static_cast<float>(cursor.x - previousMouseX_);
                    out.mouseDeltaY = static_cast<float>(cursor.y - previousMouseY_);
                }
                previousMouseX_ = cursor.x;
                previousMouseY_ = cursor.y;
                hasPreviousMouse_ = true;
            }
        }
        out.mouseWheel = externalWheel_;
    } else {
        ReleaseRelativeMouseCapture();
        if (::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr) != ::GetCurrentThreadId())
            SetPointerCursorVisible(true);
    }
    externalWheel_ = 0.0f;

    const uint64_t nowMs = ::GetTickCount64();
    for (DWORD index = 0; index < out.gamepads.size(); ++index) {
        if (nowMs < nextGamepadProbeMs_[index])
            continue;
        XINPUT_STATE state{};
        if (::XInputGetState(index, &state) != ERROR_SUCCESS) {
            // 抜き差しは約 1 秒で拾えれば足りる。
            nextGamepadProbeMs_[index] = nowMs + 1000u;
            continue;
        }
        nextGamepadProbeMs_[index] = 0u;
        GamepadState& gamepad = out.gamepads[index];
        gamepad.connected = true;
        gamepad.buttons = state.Gamepad.wButtons;
        gamepad.leftX = NormalizeThumb(state.Gamepad.sThumbLX);
        gamepad.leftY = NormalizeThumb(state.Gamepad.sThumbLY);
        gamepad.rightX = NormalizeThumb(state.Gamepad.sThumbRX);
        gamepad.rightY = NormalizeThumb(state.Gamepad.sThumbRY);
        gamepad.leftTrigger = state.Gamepad.bLeftTrigger / 255.0f;
        gamepad.rightTrigger = state.Gamepad.bRightTrigger / 255.0f;
    }
    // Platform polling owns only raw state. InputService compares consecutive
    // frames and is the single authority for last-active-device arbitration.
    out.lastActiveDevice = InputDeviceKind::None;
}

float Win32InputBackend::ReadControl(const InputDeviceState& state, InputBindingSource source, std::string_view control,
                                     uint32_t gamepadIndex) const {
    switch (source) {
    case InputBindingSource::Keyboard: {
        const int vk = WIN32KEYS::VirtualKeyFromName(control);
        return vk > 0 && vk < 256 ? static_cast<float>(state.keyboard[vk]) : 0.0f;
    }
    case InputBindingSource::MouseButton: {
        const int index = WIN32KEYS::MouseButtonIndex(control);
        return index >= 0 ? static_cast<float>(state.mouseButtons[index]) : 0.0f;
    }
    case InputBindingSource::MouseDeltaX: return state.mouseDeltaX;
    case InputBindingSource::MouseDeltaY: return state.mouseDeltaY;
    case InputBindingSource::MouseWheel: return state.mouseWheel;
    case InputBindingSource::GamepadButton: {
        if (gamepadIndex >= state.gamepads.size())
            return 0.0f;
        const uint16_t mask = WIN32KEYS::GamepadButtonMask(control);
        return mask != 0 && (state.gamepads[gamepadIndex].buttons & mask) != 0 ? 1.0f : 0.0f;
    }
    case InputBindingSource::GamepadAxis: {
        if (gamepadIndex >= state.gamepads.size())
            return 0.0f;
        const GamepadState& pad = state.gamepads[gamepadIndex];
        if (control == "LeftX")
            return pad.leftX;
        if (control == "LeftY")
            return pad.leftY;
        if (control == "RightX")
            return pad.rightX;
        if (control == "RightY")
            return pad.rightY;
        if (control == "LeftTrigger")
            return pad.leftTrigger;
        if (control == "RightTrigger")
            return pad.rightTrigger;
        return 0.0f;
    }
    default: return 0.0f;
    }
}

bool Win32InputBackend::SetGamepadVibration(uint32_t gamepadIndex, float lowFrequency, float highFrequency) {
    if (gamepadIndex >= XUSER_MAX_COUNT)
        return false;
    XINPUT_VIBRATION vibration{};
    vibration.wLeftMotorSpeed = static_cast<WORD>((std::clamp)(lowFrequency, 0.0f, 1.0f) * 65535.0f);
    vibration.wRightMotorSpeed = static_cast<WORD>((std::clamp)(highFrequency, 0.0f, 1.0f) * 65535.0f);
    return ::XInputSetState(gamepadIndex, &vibration) == ERROR_SUCCESS;
}

} // namespace HIKARI::INPUT
