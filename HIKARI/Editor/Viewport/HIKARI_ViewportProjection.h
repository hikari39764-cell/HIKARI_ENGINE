#pragma once

#include "Core/Math/HIKARI_Math3D.h"

struct ImVec2;

namespace HIKARI {

class Camera3D;

namespace EDITOR {

struct ViewportProjectionOptions {
    // clip.w がこの値以下（カメラの後ろ・カメラの面上）の点は写さない。
    float minimumW = 1.0e-5f;
    // true なら NDC の深度が [0, 1] の外（近・遠平面の外）の点も写さない。
    bool requireDepthRange = true;
};

// 世界の点を、視口 [origin, origin + size] の画面座標（ピクセル）へ写す。
// 写せない（カメラの後ろ・深度範囲外・結果が有限でない）時は false を返し、outScreen は変えない。
// 視口の内側かどうか・縁の余白は判断しない（呼び出し側が自分の画面座標で判断する）。
bool ProjectWorldToViewport(const MATH::Mat4& viewProjection, const MATH::Vec3& worldPosition, const ImVec2& origin,
                            const ImVec2& size, ImVec2& outScreen,
                            const ViewportProjectionOptions& options = {}) noexcept;
bool ProjectWorldToViewport(const Camera3D& camera, const MATH::Vec3& worldPosition, const ImVec2& origin,
                            const ImVec2& size, ImVec2& outScreen,
                            const ViewportProjectionOptions& options = {}) noexcept;

} // namespace EDITOR
} // namespace HIKARI
