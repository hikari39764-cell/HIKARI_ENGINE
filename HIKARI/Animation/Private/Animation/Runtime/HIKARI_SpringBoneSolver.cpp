#include "Animation/Runtime/HIKARI_SpringBoneSolver.h"

#include <algorithm>
#include <cmath>

#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "RenderContracts/Model/HIKARI_PoseNodeMatrices.h"

namespace HIKARI::ANIMATION {

namespace {

constexpr float kStepSeconds = 1.0f / 60.0f;
constexpr int kMaxStepsPerFrame = 4;

MATH::Quat Conjugate(const MATH::Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }

// 単位ベクトル from を to へ回す最短の回転。
MATH::Quat FromToRotation(const MATH::Vec3& from, const MATH::Vec3& to) {
    const float dot = MATH::Dot(from, to);
    if (dot >= 1.0f - 1.0e-6f) {
        return MATH::Quat::Identity();
    }
    if (dot <= -1.0f + 1.0e-6f) {
        MATH::Vec3 axis = MATH::Cross({1.0f, 0.0f, 0.0f}, from);
        if (MATH::Length(axis) <= 1.0e-4f) {
            axis = MATH::Cross({0.0f, 1.0f, 0.0f}, from);
        }
        axis = MATH::Normalize(axis);
        return {axis.x, axis.y, axis.z, 0.0f};
    }
    const MATH::Vec3 cross = MATH::Cross(from, to);
    return MATH::NormalizeQ({cross.x, cross.y, cross.z, 1.0f + dot});
}

MATH::Quat RotationOf(const MATH::Mat4& matrix) {
    MATH::Vec3 translation{};
    MATH::Vec3 scale{};
    MATH::Quat rotation = MATH::Quat::Identity();
    return MATH::DecomposeTRS(matrix, translation, rotation, scale) ? rotation : MATH::Quat::Identity();
}

MATH::Vec3 PositionOf(const MATH::Mat4& matrix) { return MATH::TransformPoint(matrix, {0.0f, 0.0f, 0.0f}); }

float ScaleOf(const MATH::Mat4& matrix) { return MATH::Length(MATH::TransformVector(matrix, {1.0f, 0.0f, 0.0f})); }

MATH::Vec3 ClosestPointOnSegment(const MATH::Vec3& a, const MATH::Vec3& b, const MATH::Vec3& point) {
    const MATH::Vec3 ab = b - a;
    const float lengthSquared = MATH::Dot(ab, ab);
    if (lengthSquared <= 1.0e-12f) {
        return a;
    }
    const float t = std::clamp(MATH::Dot(point - a, ab) / lengthSquared, 0.0f, 1.0f);
    return a + ab * t;
}

struct WorldCollider {
    MATH::Vec3 a{};
    MATH::Vec3 b{};
    float radius = 0.0f;
};

// 世界空間の碰撞体（このフレームの動画の姿勢で。碰撞体の節点は摆動骨の関節でない前提）。
std::vector<WorldCollider> BuildWorldColliders(const SpringBoneSetup& setup, const std::vector<MATH::Mat4>& globals,
                                               const MATH::Mat4& objectWorld) {
    std::vector<WorldCollider> colliders(setup.colliders.size());
    for (size_t index = 0; index < setup.colliders.size(); ++index) {
        const SpringBoneCollider& source = setup.colliders[index];
        if (source.node < 0 || static_cast<size_t>(source.node) >= globals.size()) {
            continue;
        }
        const MATH::Mat4 world = objectWorld * globals[static_cast<size_t>(source.node)];
        colliders[index].a = MATH::TransformPoint(world, source.offset);
        colliders[index].b = source.shape == SpringBoneColliderShape::Capsule ? MATH::TransformPoint(world, source.tail)
                                                                              : colliders[index].a;
        colliders[index].radius = source.radius * ScaleOf(world);
    }
    return colliders;
}

// 尾を碰撞体の外へ押し出す。
void ResolveCollisions(const SpringBoneSetup& setup, const SpringBoneChain& chain,
                       const std::vector<WorldCollider>& colliders, float hitRadius, MATH::Vec3& tail) {
    for (const uint32_t groupIndex : chain.colliderGroups) {
        if (groupIndex >= setup.colliderGroups.size()) {
            continue;
        }
        for (const uint32_t colliderIndex : setup.colliderGroups[groupIndex].colliders) {
            if (colliderIndex >= colliders.size()) {
                continue;
            }
            const WorldCollider& collider = colliders[colliderIndex];
            const MATH::Vec3 nearest = ClosestPointOnSegment(collider.a, collider.b, tail);
            const MATH::Vec3 offset = tail - nearest;
            const float radius = collider.radius + hitRadius;
            const float distance = MATH::Length(offset);
            if (distance < radius && distance > 1.0e-6f) {
                tail = nearest + offset * (radius / distance);
            }
        }
    }
}

// 祖先から descendant までの節点の行列を、局所姿勢から引き直す（ancestor の行列は最新である前提）。
void RefreshPath(const ModelAsset& model, const AnimationLocalPose& pose, int ancestor, int descendant,
                 std::vector<MATH::Mat4>& globals) {
    std::vector<int> path{};
    for (int node = descendant; node >= 0 && node != ancestor; node = model.nodes[static_cast<size_t>(node)].parent) {
        path.push_back(node);
        if (path.size() > model.nodes.size()) {
            return;
        }
    }
    for (auto it = path.rbegin(); it != path.rend(); ++it) {
        const int parent = model.nodes[static_cast<size_t>(*it)].parent;
        const MATH::Mat4 parentGlobal = parent >= 0 ? globals[static_cast<size_t>(parent)] : MATH::Mat4::Identity();
        globals[static_cast<size_t>(*it)] =
            parentGlobal * POSE_EVALUATION::GetNodeLocalMatrix(model, static_cast<size_t>(*it), &pose);
    }
}

size_t CountJoints(const SpringBoneSetup& setup) {
    size_t count = 0u;
    for (const SpringBoneChain& chain : setup.springs) {
        count += chain.joints.size();
    }
    return count;
}

} // namespace

bool SolveSpringBones(const ModelAsset& model, const MATH::Mat4& objectWorld, float deltaSeconds,
                      std::span<const SpringChainControl> controls, uint64_t resetRevision,
                      AnimationLocalPose& inOutPose, SpringBoneState& state) {
    const SpringBoneSetup& setup = model.springBones;
    if (setup.Empty() || !inOutPose.IsValidFor(model.nodes.size())) {
        return false;
    }
    std::vector<MATH::Mat4> globals{};
    (void)POSE_EVALUATION::BuildNodeGlobalMatrices(model, &inOutPose, globals);

    const size_t jointCount = CountJoints(setup);
    if (state.model != &model || state.modelRevision != model.sourceRevision ||
        state.currentTails.size() != jointCount || state.resetRevision != resetRevision) {
        state = {};
        state.model = &model;
        state.modelRevision = model.sourceRevision;
        state.resetRevision = resetRevision;
        state.chainActive.assign(setup.springs.size(), 0u);
        state.currentTails.resize(jointCount);
        state.previousTails.resize(jointCount);
    }

    int steps = 0;
    if (std::isfinite(deltaSeconds) && deltaSeconds > 0.0f) {
        state.accumulatedSeconds =
            (std::min)(state.accumulatedSeconds + deltaSeconds, kStepSeconds * static_cast<float>(kMaxStepsPerFrame));
        steps = static_cast<int>(state.accumulatedSeconds / kStepSeconds);
        state.accumulatedSeconds -= kStepSeconds * static_cast<float>(steps);
    }
    const std::vector<WorldCollider> colliders = BuildWorldColliders(setup, globals, objectWorld);
    const int nodeCount = static_cast<int>(model.nodes.size());

    size_t first = 0u;
    for (size_t chainIndex = 0; chainIndex < setup.springs.size(); ++chainIndex) {
        const SpringBoneChain& chain = setup.springs[chainIndex];
        const SpringChainControl control = chainIndex < controls.size() ? controls[chainIndex] : SpringChainControl{};
        // 止めた鎖は動画の姿勢のまま。動き出す時に尾を今の姿勢から取り直す。
        const bool reset = state.chainActive[chainIndex] == 0u;
        state.chainActive[chainIndex] = control.active ? 1u : 0u;
        if (!control.active) {
            first += chain.joints.size();
            continue;
        }
        const MATH::Mat4 space = chain.center >= 0 && chain.center < nodeCount
                                     ? objectWorld * globals[static_cast<size_t>(chain.center)]
                                     : MATH::Mat4::Identity();
        const MATH::Mat4 spaceInverse = MATH::Inverse(space);
        for (size_t index = 0; index + 1u < chain.joints.size(); ++index) {
            const SpringBoneJoint& joint = chain.joints[index];
            const int head = joint.node;
            const int tail = chain.joints[index + 1u].node;
            if (head < 0 || head >= nodeCount || tail < 0 || tail >= nodeCount ||
                model.nodes[static_cast<size_t>(head)].hasLocalMatrix) {
                continue;
            }
            if (index > 0u) {
                RefreshPath(model, inOutPose, chain.joints[index - 1u].node, head, globals);
            }
            const int parent = model.nodes[static_cast<size_t>(head)].parent;
            const MATH::Mat4 parentGlobal = parent >= 0 ? globals[static_cast<size_t>(parent)] : MATH::Mat4::Identity();
            RefreshPath(model, inOutPose, head, tail, globals);
            const MATH::Vec3 tailLocal = MATH::TransformPoint(MATH::Inverse(globals[static_cast<size_t>(head)]),
                                                              PositionOf(globals[static_cast<size_t>(tail)]));

            // 関節を初めの局所回転に戻した時の尾の向き（VRM の parentRotation * localRotation * boneAxis）。
            Transform3D restLocal = inOutPose.nodes[static_cast<size_t>(head)];
            restLocal.rotation = model.nodes[static_cast<size_t>(head)].localTransform.rotation;
            const MATH::Mat4 restWorld = objectWorld * parentGlobal * restLocal.GetLocalMatrix();
            const MATH::Vec3 headWorld = PositionOf(restWorld);
            const MATH::Vec3 restTail = MATH::TransformPoint(restWorld, tailLocal);
            const float length = MATH::Length(restTail - headWorld);
            if (length <= 1.0e-6f) {
                continue;
            }
            const MATH::Vec3 restDirection = (restTail - headWorld) * (1.0f / length);

            const size_t slot = first + index;
            if (reset) {
                const MATH::Vec3 posedTail =
                    MATH::TransformPoint(spaceInverse, PositionOf(objectWorld * globals[static_cast<size_t>(tail)]));
                state.currentTails[slot] = posedTail;
                state.previousTails[slot] = posedTail;
            }
            MATH::Vec3 tailWorld = MATH::TransformPoint(space, state.currentTails[slot]);
            const float hitRadius = joint.hitRadius * ScaleOf(restWorld);
            const float dragForce = std::clamp(joint.dragForce * control.dragScale, 0.0f, 1.0f);
            for (int step = 0; step < steps; ++step) {
                const MATH::Vec3 current = MATH::TransformPoint(space, state.currentTails[slot]);
                const MATH::Vec3 previous = MATH::TransformPoint(space, state.previousTails[slot]);
                MATH::Vec3 next = current + (current - previous) * (1.0f - dragForce) +
                                  restDirection * (joint.stiffness * control.stiffnessScale * kStepSeconds) +
                                  joint.gravityDir * (joint.gravityPower * control.gravityScale * kStepSeconds);
                next = headWorld + MATH::Normalize(next - headWorld) * length;
                ResolveCollisions(setup, chain, colliders, hitRadius, next);
                next = headWorld + MATH::Normalize(next - headWorld) * length;
                state.previousTails[slot] = state.currentTails[slot];
                state.currentTails[slot] = MATH::TransformPoint(spaceInverse, next);
                tailWorld = next;
            }

            // 尾へ向けた関節の回転（世界で restDirection を尾の向きへ回し、親の回転を外して局所へ）。
            const MATH::Vec3 direction = MATH::Normalize(tailWorld - headWorld);
            if (MATH::Length(direction) <= 0.5f) {
                continue;
            }
            const MATH::Quat worldDelta = FromToRotation(restDirection, direction);
            const MATH::Quat parentRotation = RotationOf(objectWorld * parentGlobal);
            const MATH::Quat restRotation = MATH::MultiplyQ(parentRotation, restLocal.rotation);
            inOutPose.nodes[static_cast<size_t>(head)].rotation =
                MATH::MultiplyQ(Conjugate(parentRotation), MATH::MultiplyQ(worldDelta, restRotation));
            globals[static_cast<size_t>(head)] =
                parentGlobal * inOutPose.nodes[static_cast<size_t>(head)].GetLocalMatrix();
        }
        first += chain.joints.size();
    }
    return true;
}

} // namespace HIKARI::ANIMATION
