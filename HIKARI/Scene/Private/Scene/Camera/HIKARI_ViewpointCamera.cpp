#include "Scene/Camera/HIKARI_ViewpointCamera.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "Core/Math/HIKARI_MathValidation.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_PresentationTransformService.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI::CAMERA {

bool SameViewpoint(const ViewCameraOverride& left, const ViewCameraOverride& right) {
    return left.orbit == right.orbit && left.fovDegrees == right.fovDegrees &&
           (left.orbit ? left.objectId.value == right.objectId.value && left.azimuthDegrees == right.azimuthDegrees &&
                             left.elevationDegrees == right.elevationDegrees && left.distance == right.distance
                       : left.position == right.position && left.target == right.target);
}

// 中心から見る人への向き（方位 0 が +Z、90 が +X、仰角は上向きが正）。
MATH::Vec3 ViewpointOrbitDirection(float azimuthDegrees, float elevationDegrees) {
    const float yaw = azimuthDegrees * std::numbers::pi_v<float> / 180.0f;
    const float elevation = elevationDegrees * std::numbers::pi_v<float> / 180.0f;
    return {std::sin(yaw) * std::cos(elevation), std::sin(elevation), std::cos(yaw) * std::cos(elevation)};
}

Camera3D MakeViewpointCamera(const MATH::Vec3& eye, const MATH::Vec3& look, float fovYRadians, float aspect) {
    const float range = MATH::Length(look - eye);
    Camera3D camera;
    camera.SetPerspective(fovYRadians, aspect, (std::max)(0.01f, range * 0.001f), (std::max)(1000.0f, range * 50.0f));
    // 真上・真下から見る時は上方向を奥へ倒して退化を避ける。
    const MATH::Vec3 forward = MATH::Normalize(look - eye);
    const MATH::Vec3 up = std::abs(forward.y) > 0.98f ? MATH::Vec3{0.0f, 0.0f, -1.0f} : MATH::Vec3{0.0f, 1.0f, 0.0f};
    camera.SetLookAt(eye, look, up);
    return camera;
}

std::optional<Camera3D> ResolveViewCameraOverride(const ViewCameraOverride& value, const World& world,
                                                  const Camera3D& gameCamera, float aspect) {
    MATH::Vec3 eye = value.position;
    MATH::Vec3 look = value.target;
    if (value.orbit) {
        const GameObject* object = world.FindObject(value.objectId);
        if (object == nullptr)
            return std::nullopt;
        // 跟随相机と同じく、物理の補間後の表示姿勢を中心にする。
        MATH::Mat4 objectWorld = object->GetTransform().GetWorldMatrix();
        if (const auto* presentation = world.Services().Find<PresentationTransformService>())
            (void)presentation->TryGetWorldMatrix(object->GetRuntimeHandle(), objectWorld);
        look = {objectWorld.m[3][0], objectWorld.m[3][1], objectWorld.m[3][2]};
        eye = look + ViewpointOrbitDirection(value.azimuthDegrees, std::clamp(value.elevationDegrees, -89.0f, 89.0f)) *
                         std::clamp(value.distance, 0.1f, 10000.0f);
    }
    if (!MATH::IsFinite(eye) || !MATH::IsFinite(look) || !(MATH::Length(look - eye) > 1.0e-3f))
        return std::nullopt;
    const float fovYRadians =
        value.fovDegrees > 0.0f ? value.fovDegrees * std::numbers::pi_v<float> / 180.0f : gameCamera.GetFovYRad();
    Camera3D camera = MakeViewpointCamera(eye, look, fovYRadians, aspect);
    // 近・遠はゲームの相机に合わせる（機位までの距離で決めると、同じ tick のゲーム画面にある遠景が切れる）。
    if (!gameCamera.IsOrthographic())
        camera.SetPerspective(fovYRadians, aspect, gameCamera.GetNearZ(), gameCamera.GetFarZ());
    // レンズ（景深・運動ブラー）もゲームの相机のまま。指定機位の截图がゲーム画面と同じ後処理になる（無いと景深が消える）。
    // 景深の焦点距離はゲームの相机の位置から測った値のまま使う。
    camera.SetDepthOfFieldSettings(gameCamera.GetDepthOfFieldSettings());
    camera.SetMotionBlurSettings(gameCamera.GetMotionBlurSettings());
    return camera;
}

} // namespace HIKARI::CAMERA
