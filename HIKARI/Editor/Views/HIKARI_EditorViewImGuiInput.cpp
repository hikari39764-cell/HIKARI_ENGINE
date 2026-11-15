#include "Editor/Views/HIKARI_EditorViewImGuiInput.h"

#include "imgui.h"

namespace HIKARI::EDITOR {

EditorViewInputSubmission BuildEditorViewInputSubmission(const EditorViewInputRect& rect, bool visible, bool focused,
                                                         bool hovered, const EditorViewInputBlockState& block) {
    EditorViewInputSubmission submission{};
    submission.rect = rect;
    submission.visible = visible;
    submission.focused = focused;
    submission.hovered = hovered;
    submission.rightMouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Right);
    submission.rightMouseClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    submission.middleMouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Middle);
    submission.middleMouseClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Middle);
    submission.leftMouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    submission.leftMouseClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    submission.altDown = ImGui::GetIO().KeyAlt;
    submission.pointerBlocked = block.pointer;
    submission.keyboardBlocked = block.keyboard;
    return submission;
}

EditorDirectorCameraInput BuildEditorViewCameraInput(const EditorViewInputState& state, float shiftWheelScale) {
    const ImGuiIO& io = ImGui::GetIO();
    EditorDirectorCameraInput input{};
    input.lookActive = state.rightMouseCaptured;
    input.orbitActive = state.orbitMouseCaptured;
    input.panActive = state.middleMouseCaptured;
    input.mouseDeltaX = io.MouseDelta.x;
    input.mouseDeltaY = io.MouseDelta.y;
    input.wheelDelta = state.AcceptsWheel() ? io.MouseWheel * (io.KeyShift ? shiftWheelScale : 1.0f) : 0.0f;
    input.fast = io.KeyShift;
    if (state.rightMouseCaptured) {
        input.moveForward = ImGui::IsKeyDown(ImGuiKey_W);
        input.moveBackward = ImGui::IsKeyDown(ImGuiKey_S);
        input.moveRight = ImGui::IsKeyDown(ImGuiKey_D);
        input.moveLeft = ImGui::IsKeyDown(ImGuiKey_A);
        input.moveUp = ImGui::IsKeyDown(ImGuiKey_E);
        input.moveDown = ImGui::IsKeyDown(ImGuiKey_Q);
    }
    return input;
}

} // namespace HIKARI::EDITOR
