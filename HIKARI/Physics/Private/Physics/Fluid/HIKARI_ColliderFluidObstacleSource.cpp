#include "Physics/Fluid/HIKARI_ColliderFluidObstacleSource.h"

#include "Physics/Components/HIKARI_ColliderComponent.h"
#include "Scene/HIKARI_GameObject.h"

namespace HIKARI::PHYSICS {
namespace {
FluidObstacleShapeType ToObstacleShape(PhysicsShapeType type) {
    switch (type) {
    case PhysicsShapeType::Sphere: return FluidObstacleShapeType::Sphere;
    case PhysicsShapeType::Capsule: return FluidObstacleShapeType::Capsule;
    default: return FluidObstacleShapeType::Box;
    }
}
} // namespace

void ColliderFluidObstacleSource::CollectColliderPrimitives(const GameObject& object,
                                                            std::vector<FluidObstaclePrimitive>& out) const {
    // 触发器は烟を通し、碰撞资产の形は物理の実行時にしか展開されないので使わない。
    object.ForEachComponent<ColliderComponent>([&](const ColliderComponent& collider) {
        if (!collider.IsEnabled() || collider.IsTrigger() || collider.UsesCollisionGeometryAsset())
            return;
        for (const ResolvedColliderShape& shape : collider.ResolveShapes())
            out.push_back({ToObstacleShape(shape.type), shape.center, shape.rotationEulerDegrees, shape.size,
                           shape.radius, shape.height});
    });
}

} // namespace HIKARI::PHYSICS
