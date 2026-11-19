#pragma once

#include <vector>

#include "Core/Math/HIKARI_Math3D.h"
#include "Scene/Components/Rendering/Vfx/HIKARI_FluidObstacleComponent.h"

namespace HIKARI {

class GameObject;

// 障碍物として置く基本形。作者の形と、ほかの部品（碰撞器など）が持つ形の両方がこれに直る。
struct FluidObstaclePrimitive {
    FluidObstacleShapeType shape = FluidObstacleShapeType::Box;
    MATH::Vec3 center{};
    // オイラー角（度）。
    MATH::Vec3 rotationEulerDegrees{};
    MATH::Vec3 size{1.0f, 1.0f, 1.0f};
    float radius = 0.5f;
    float height = 1.0f;
};

// 物体の碰撞器の形を障碍物の基本形として出す役。碰撞器を知る層が実装し、World の service として登録する。
// 未登録の世界では、物体の碰撞器は障碍物にならない。
class IFluidObstacleColliderSource {
public:
    virtual ~IFluidObstacleColliderSource() = default;
    // 触发器・無効・碰撞资产の碰撞器は含めない。順序は部品と形の並びのまま。out の既存の条目は残す。
    virtual void CollectColliderPrimitives(const GameObject& object,
                                           std::vector<FluidObstaclePrimitive>& out) const = 0;
};

} // namespace HIKARI
