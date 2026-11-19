#include "Scene/Vfx/HIKARI_FluidObstacleSystem.h"

#include <algorithm>

#include "Core/HIKARI_MathConfig.h"
#include "HIKARI/Project/FrameContext.h"
#include "Scene/Components/Rendering/Vfx/HIKARI_FluidObstacleComponent.h"
#include "Scene/Geometry/HIKARI_PrimitiveShapeScale.h"
#include "Scene/HIKARI_World.h"
#include "Scene/Vfx/HIKARI_FluidInteractionService.h"
#include "Scene/Vfx/HIKARI_FluidObstaclePrimitive.h"
#include "Scene/Vfx/HIKARI_VfxAttachmentResolver.h"

namespace HIKARI {
namespace {
using RENDER3D::FLUID::FluidInteraction;
using RENDER3D::FLUID::FluidInteractionKind;
using RENDER3D::FLUID::FluidInteractionShape;

FluidObstaclePrimitive ToPrimitive(const FluidObstacleShape& authored) {
    FluidObstaclePrimitive primitive{};
    primitive.shape = authored.shape;
    primitive.center = authored.center;
    primitive.rotationEulerDegrees = authored.rotation;
    primitive.size = authored.size;
    primitive.radius = authored.radius;
    primitive.height = (std::max)(authored.height, 2.0f * authored.radius);
    return primitive;
}

// 付け先の局所の形を、付け先の拡縮を掛けて世界へ置く。
FluidInteraction Place(const FluidObstaclePrimitive& local, const VFX::VfxWorldTransform& anchor) {
    const PrimitiveShapeExtent scaled =
        ScalePrimitiveShape({local.center, local.size, local.radius, local.height},
                            local.shape == FluidObstacleShapeType::Sphere, anchor.scale);
    const MATH::Vec3& degrees = local.rotationEulerDegrees;
    FluidInteraction interaction{};
    interaction.kind = FluidInteractionKind::Obstacle;
    interaction.worldPosition = anchor.position + MATH::RotateVector(anchor.rotation, scaled.center);
    interaction.worldRotation =
        MATH::MultiplyQ(anchor.rotation, MATH::Quat::FromEulerXYZ(degrees.x * MATH::kDegreesToRadians,
                                                                  degrees.y * MATH::kDegreesToRadians,
                                                                  degrees.z * MATH::kDegreesToRadians));
    switch (local.shape) {
    case FluidObstacleShapeType::Sphere:
        interaction.shape = FluidInteractionShape::Sphere;
        interaction.extents = {scaled.radius, scaled.radius, scaled.radius};
        break;
    case FluidObstacleShapeType::Capsule:
        interaction.shape = FluidInteractionShape::Capsule;
        interaction.extents = {scaled.radius, (std::max)(0.5f * scaled.height - scaled.radius, 0.0f), scaled.radius};
        break;
    default:
        interaction.shape = FluidInteractionShape::Box;
        interaction.extents = scaled.size * 0.5f;
        break;
    }
    return interaction;
}
} // namespace

void ResolveFluidObstacles(const World& world, const GameObject& object, const FluidObstacleComponent& component,
                           std::vector<FluidObstacleInstance>& out) {
    const FluidObstacleSettings& settings = component.Settings();
    if (!settings.enabled)
        return;
    const RuntimeObjectHandle handle = object.GetRuntimeHandle();
    const size_t first = out.size();
    const auto setChannels = [&] {
        for (size_t index = first; index < out.size(); ++index)
            out[index].interaction.channels = RENDER3D::FLUID::FluidChannelMask(settings.channel);
    };
    for (size_t index = 0; index < settings.shapes.size(); ++index) {
        const FluidObstacleShape& authored = settings.shapes[index];
        VFX::VfxWorldTransform anchor{};
        if (VFX::ResolveVfxAnimationAttachment(world, handle, authored.socket, anchor))
            out.push_back({index + 1u, Place(ToPrimitive(authored), anchor)});
    }
    setChannels();
    if (!settings.useColliders)
        return;
    VFX::VfxWorldTransform anchor{};
    if (!VFX::ResolveVfxAnimationAttachment(world, handle, {}, anchor))
        return;
    // 碰撞器の形は碰撞器を知る層の来源から受ける（触发器と碰撞资产の形は来源が含めない）。来源の無い世界では使わない。
    const IFluidObstacleColliderSource* source = world.Services().Find<IFluidObstacleColliderSource>();
    if (source == nullptr)
        return;
    // 毎フレーム物体ごとに呼ばれるので、作業用の列は使い回す。
    static thread_local std::vector<FluidObstaclePrimitive> primitives;
    primitives.clear();
    source->CollectColliderPrimitives(object, primitives);
    uint64_t instance = kFluidObstacleColliderInstanceBase;
    for (const FluidObstaclePrimitive& primitive : primitives)
        out.push_back({instance++, Place(primitive, anchor)});
    setChannels();
}

void FluidObstacleSystem::PreRender(World& world, const FrameContext& frame) {
    auto* service = world.Services().Find<FluidInteractionService>();
    if (service == nullptr)
        return;
    world.ForEachObjectWith<FluidObstacleComponent>([&](GameObject& object, FluidObstacleComponent& component) {
        obstacles_.clear();
        ResolveFluidObstacles(world, object, component, obstacles_);
        const uint64_t owner = object.GetRuntimeHandle().ToValue();
        for (const FluidObstacleInstance& obstacle : obstacles_)
            (void)service->Submit(FluidInteractionSource::Component, owner, obstacle.instance, obstacle.interaction,
                                  frame.frameIndex);
    });
}

} // namespace HIKARI
