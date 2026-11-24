#include "Editor/Viewport/HIKARI_ViewportProjection.h"

#include "Core/Math/HIKARI_MathValidation.h"
#include "Render3D/Core/HIKARI_Camera3D.h"

#include "imgui.h"

namespace HIKARI::EDITOR {

bool ProjectWorldToViewport(const MATH::Mat4& viewProjection, const MATH::Vec3& worldPosition, const ImVec2& origin,
                            const ImVec2& size, ImVec2& outScreen, const ViewportProjectionOptions& options) noexcept {
    const MATH::Vec4 clip = viewProjection.TransformPoint({worldPosition.x, worldPosition.y, worldPosition.z, 1.0f});
    if (clip.w <= options.minimumW) {
        return false;
    }
    const float inverseW = 1.0f / clip.w;
    const float ndcX = clip.x * inverseW;
    const float ndcY = clip.y * inverseW;
    if (options.requireDepthRange) {
        const float ndcZ = clip.z * inverseW;
        if (ndcZ < 0.0f || ndcZ > 1.0f) {
            return false;
        }
    }
    if (!MATH::IsFinite(ndcX) || !MATH::IsFinite(ndcY)) {
        return false;
    }
    outScreen.x = origin.x + (ndcX * 0.5f + 0.5f) * size.x;
    outScreen.y = origin.y + (-ndcY * 0.5f + 0.5f) * size.y;
    return true;
}

bool ProjectWorldToViewport(const Camera3D& camera, const MATH::Vec3& worldPosition, const ImVec2& origin,
                            const ImVec2& size, ImVec2& outScreen, const ViewportProjectionOptions& options) noexcept {
    return ProjectWorldToViewport(camera.GetViewProj(), worldPosition, origin, size, outScreen, options);
}

} // namespace HIKARI::EDITOR
