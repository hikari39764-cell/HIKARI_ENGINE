#pragma once

#include "Scene/HIKARI_SceneObjectId.h"

namespace HIKARI {
class World;
class Camera3D;
namespace CAMERA {
struct GameplayCameraSafetyResult {
    bool evaluated = false;
    bool collisionLimited = false;
    bool primaryVisible = false;
    bool usedFollowFallback = false;
    bool emergencyContraction = false;
    float desiredDistance = 0.0f;
    float resolvedDistance = 0.0f;
};

// 遊戯カメラの最終姿勢を遮蔽物の手前へ直す役。衝突の問い合わせを知る層が実装し、World の service として登録する。
// 補正の対象でない時は Resolve が false を返し、カメラは変わらない。service の無い世界では、呼ぶ側が補正なしとして扱う。
class IGameplayCameraSafetyService {
public:
    virtual ~IGameplayCameraSafetyService() = default;
    virtual bool Resolve(const World& world, SceneObjectId cameraObjectId, Camera3D& camera,
                         GameplayCameraSafetyResult* outResult) const = 0;
};
} // namespace CAMERA
} // namespace HIKARI
