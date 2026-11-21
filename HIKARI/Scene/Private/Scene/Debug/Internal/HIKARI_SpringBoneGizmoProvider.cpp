#include "Scene/Debug/Internal/HIKARI_SpringBoneGizmoProvider.h"

#include <array>
#include <memory>
#include <vector>

#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "RenderContracts/Model/HIKARI_PoseNodeMatrices.h"
#include "Render3D/Debug/HIKARI_Renderer3D_Debug.h"
#include "Scene/Animation/HIKARI_AnimationPoseService.h"
#include "Scene/Components/Rendering/Model/HIKARI_ModelComponent.h"
#include "Scene/Debug/HIKARI_ComponentGizmoRegistry.h"
#include "Scene/Debug/Internal/HIKARI_ComponentGizmoDrawing.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI {
namespace {
namespace DRAW = COMPONENT_GIZMO_DRAW;

constexpr unsigned int kChainColor = 0xFF9F40FFu;
constexpr unsigned int kStoppedChainColor = 0x8A8A8AFFu;
constexpr unsigned int kColliderColor = 0x55D6FFFFu;

MATH::Vec3 PositionOf(const MATH::Mat4& matrix) { return MATH::TransformPoint(matrix, {0.0f, 0.0f, 0.0f}); }

float ScaleOf(const MATH::Mat4& matrix) { return MATH::Length(MATH::TransformVector(matrix, {1.0f, 0.0f, 0.0f})); }

void SubmitSphere(const MATH::Vec3& center, float radius, unsigned int color) {
    RENDERER3D::DEBUG::WireSphere3D sphere{};
    sphere.center = center;
    sphere.radius = radius;
    sphere.rgba = color;
    sphere.depthMode = RENDERER3D::DEBUG::DebugDepthMode::XRay;
    RENDERER3D::DEBUG::SubmitWireSphere3D(sphere);
}

// 胶囊は両端の球と、軸に直交する 4 方向の側線で描く。
void SubmitCapsule(const MATH::Vec3& a, const MATH::Vec3& b, float radius, unsigned int color) {
    SubmitSphere(a, radius, color);
    SubmitSphere(b, radius, color);
    const MATH::Vec3 axis = MATH::Normalize(b - a);
    if (MATH::Length(axis) <= 0.5f) {
        return;
    }
    MATH::Vec3 side = MATH::Cross(axis, {0.0f, 1.0f, 0.0f});
    if (MATH::Length(side) <= 1.0e-3f) {
        side = MATH::Cross(axis, {1.0f, 0.0f, 0.0f});
    }
    side = MATH::Normalize(side) * radius;
    const MATH::Vec3 other = MATH::Normalize(MATH::Cross(axis, side)) * radius;
    for (const MATH::Vec3& offset : std::array<MATH::Vec3, 4>{side, side * -1.0f, other, other * -1.0f}) {
        DRAW::SubmitStroke(a + offset, b + offset, color, DRAW::kNormalStrokePixels,
                           RENDERER3D::DEBUG::DebugDepthMode::XRay);
    }
}

// 選んだ人物の摆動骨：鎖（関節を結ぶ線と命中半径の球。止めた鎖は灰色）と碰撞体を、今発行中の姿勢で描く。
void DrawSpringBones(const GameObject& object, const ComponentGizmoDrawContext& context) {
    if (object.GetDocumentId() != context.selectedObjectId) {
        return;
    }
    const ModelComponent* component = object.GetComponent<ModelComponent>();
    const ModelAsset* model = component != nullptr ? component->GetModelAsset() : nullptr;
    if (model == nullptr || model->springBones.Empty()) {
        return;
    }
    const ANIMATION::AnimationPoseService* poses =
        context.world != nullptr ? context.world->Services().Find<ANIMATION::AnimationPoseService>() : nullptr;
    const std::shared_ptr<const ANIMATION::AnimationPoseSnapshot> pose =
        poses != nullptr ? poses->Find(object.GetRuntimeHandle()) : nullptr;
    const bool posed = pose != nullptr && pose->localPose.IsValidFor(model->nodes.size());
    const std::vector<MATH::Mat4> globals =
        ANIMATION::POSE_EVALUATION::BuildNodeGlobalMatrices(*model, posed ? &pose->localPose : nullptr);
    const MATH::Mat4 objectWorld = object.GetTransform().GetWorldMatrix();
    const auto worldOf = [&](int node) { return objectWorld * globals[static_cast<size_t>(node)]; };
    const int nodeCount = static_cast<int>(model->nodes.size());

    for (const SpringBoneChain& chain : model->springBones.springs) {
        const unsigned int color = component->ResolveSpringChain(chain.name).enabled ? kChainColor : kStoppedChainColor;
        for (size_t index = 0; index < chain.joints.size(); ++index) {
            const int node = chain.joints[index].node;
            if (node < 0 || node >= nodeCount) {
                continue;
            }
            const MATH::Mat4 world = worldOf(node);
            if (chain.joints[index].hitRadius > 0.0f) {
                SubmitSphere(PositionOf(world), chain.joints[index].hitRadius * ScaleOf(world), color);
            }
            const int next = index + 1u < chain.joints.size() ? chain.joints[index + 1u].node : -1;
            if (next >= 0 && next < nodeCount) {
                DRAW::SubmitStroke(PositionOf(world), PositionOf(worldOf(next)), color, DRAW::kSelectedStrokePixels,
                                   RENDERER3D::DEBUG::DebugDepthMode::XRay);
            }
        }
    }
    for (const SpringBoneCollider& collider : model->springBones.colliders) {
        if (collider.node < 0 || collider.node >= nodeCount) {
            continue;
        }
        const MATH::Mat4 world = worldOf(collider.node);
        const float radius = collider.radius * ScaleOf(world);
        if (collider.shape == SpringBoneColliderShape::Capsule) {
            SubmitCapsule(MATH::TransformPoint(world, collider.offset), MATH::TransformPoint(world, collider.tail),
                          radius, kColliderColor);
        } else {
            SubmitSphere(MATH::TransformPoint(world, collider.offset), radius, kColliderColor);
        }
    }
}

} // namespace

void RegisterSpringBoneGizmoProvider(ComponentGizmoRegistry& registry) {
    (void)registry.Register(ComponentGizmoProvider{"scene.springBones", "Spring Bones", true, DrawSpringBones});
}

} // namespace HIKARI
