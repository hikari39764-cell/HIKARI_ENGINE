#pragma once

#include "Core/Math/HIKARI_Math3D.h"
#include "Scene/Camera/HIKARI_GameplayCameraSafety.h"
#include "Scene/HIKARI_SceneObjectId.h"

namespace HIKARI {
class World;
class GameObject;
class Camera3D;
class CameraFollowComponent;
namespace PHYSICS {
class PhysicsWorldService;
}
namespace CAMERA {
bool ResolveGameplayCameraSafety(const World& world, SceneObjectId cameraObjectId, Camera3D& camera,
                                 GameplayCameraSafetyResult* outResult = nullptr,
                                 const CameraFollowComponent* previewComponent = nullptr);

// 物理の形状キャスト／レイキャストで遊戯カメラを遮蔽物の手前へ直す実装。
// World の service 表へは IGameplayCameraSafetyService として登録する。
class PhysicsGameplayCameraSafetyService final : public IGameplayCameraSafetyService {
public:
    bool Resolve(const World& world, SceneObjectId cameraObjectId, Camera3D& camera,
                 GameplayCameraSafetyResult* outResult) const override;
};
namespace FOLLOW {
float ResolveCollisionDistance(const PHYSICS::PhysicsWorldService* physics, const CameraFollowComponent& component,
                               const GameObject& target, const MATH::Vec3& pivot, const MATH::Vec3& direction,
                               float desiredDistance, bool& outLimited, float queryRadius = 0.0f);
}
} // namespace CAMERA
} // namespace HIKARI
