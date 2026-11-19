#pragma once

#include "Scene/Vfx/HIKARI_FluidObstaclePrimitive.h"

namespace HIKARI::PHYSICS {

// 物体の ColliderComponent の形を流体の障碍物の基本形として出す。World の service へは IFluidObstacleColliderSource として
// 登録する（状態を持たない）。
class ColliderFluidObstacleSource final : public IFluidObstacleColliderSource {
public:
    void CollectColliderPrimitives(const GameObject& object, std::vector<FluidObstaclePrimitive>& out) const override;
};

} // namespace HIKARI::PHYSICS
