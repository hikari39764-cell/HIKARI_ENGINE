#pragma once

#include "Editor/Views/Director/HIKARI_EditorDirectorCameraController.h"
#include "Editor/Views/HIKARI_EditorViewInputGate.h"
#include "Editor/Views/HIKARI_EditorViewInputRouter.h"

namespace HIKARI::EDITOR {

// 視口の画像（Image / InvisibleButton）を描いた直後に呼ぶ。マウスボタン・Alt・入力ブロックは ImGui の今の状態から読み、
// visible / focused / hovered は呼び出し側の判断をそのまま渡す。pointerBlocked に足したい条件があれば戻り値へ後から足す。
EditorViewInputSubmission BuildEditorViewInputSubmission(const EditorViewInputRect& rect, bool visible, bool focused,
                                                         bool hovered, const EditorViewInputBlockState& block);

// ルーターの判定結果（どのボタンが視口を掴んでいるか）と ImGui のマウス移動・ホイール・WASDQE から相機の入力を作る。
// ホイールは Shift 押下中に shiftWheelScale 倍（等倍なら 1）。
EditorDirectorCameraInput BuildEditorViewCameraInput(const EditorViewInputState& state, float shiftWheelScale);

} // namespace HIKARI::EDITOR
