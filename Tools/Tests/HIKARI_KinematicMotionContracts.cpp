#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "HIKARI/Project/FrameContext.h"
#include "Physics/Backends/Jolt/HIKARI_JoltPhysicsBackend.h"
#include "Physics/Fluid/HIKARI_ColliderFluidObstacleSource.h"
#include "Physics/HIKARI_KinematicMotionService.h"
#include "Physics/HIKARI_PhysicsSystem.h"
#include "Physics/HIKARI_PhysicsRuntimeStatusService.h"
#include "Physics/HIKARI_PhysicsWorldService.h"
#include "Physics/Components/HIKARI_ColliderComponent.h"
#include "Physics/Components/HIKARI_PhysicsBodyComponent.h"
#include "Scene/Components/Rendering/Vfx/HIKARI_FluidObstacleComponent.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_RuntimeWorldServices.h"
#include "Scene/HIKARI_World.h"
#include "Scene/Vfx/HIKARI_FluidObstacleSystem.h"

namespace {
using namespace HIKARI;
using namespace HIKARI::PHYSICS;

void Require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct MotionFixture {
    World world;
    PhysicsWorldService physics;
    KinematicMotionService motion;
    PhysicsRuntimeStatusService status;
    PhysicsSystem system;
    bool playing = true;
    RuntimePlayStateService play{&playing};
    GameObject* actor = nullptr;
    FrameContext frame{};
    KinematicMotionRequest request{};

    MotionFixture() {
        Require(physics.InstallBackend(CreateJoltPhysicsBackend()), "install Jolt backend");
        world.Services().Register(physics);
        world.Services().Register(motion);
        world.Services().Register(status);
        world.Services().Register(play);
        actor = world.CreateObject("TraversalActor");
        Require(actor->SetLocalPosition({0, .8f, 0}), "set actor pose");
        actor->AddComponent<PhysicsBodyComponent>()->SetMotionType(PhysicsMotionType::Kinematic);
        actor->AddComponent<ColliderComponent>()->Deserialize(
            {{"shape", "Capsule"}, {"radius", .3f}, {"height", 1.6f}});
        system.OnWorldAttached(world);
        frame.fixedDt = 1.f / 60.f;
    }

    ~MotionFixture() { system.OnWorldDetached(world); }

    void Box(MATH::Vec3 position, MATH::Vec3 halfExtents, MATH::Quat rotation = MATH::Quat::Identity()) {
        PhysicsBodyCreateInfo body;
        body.body.object = world.CreateObject("SupportGeometry")->GetRuntimeHandle();
        body.body.motionType = PhysicsMotionType::Static;
        body.initialPose.position = position;
        body.initialPose.rotation = rotation;
        body.shapes.push_back({});
        body.shapes.back().halfExtents = halfExtents;
        Require(physics.CreateBody(body).Succeeded(), "create support geometry");
    }

    KinematicMotionState Tick(float speed, bool submit = true) {
        ++frame.frameIndex;
        ++frame.fixedTickIndex;
        request.horizontalVelocity = {speed, 0, 0};
        if (submit)
            motion.SubmitMove(actor->GetRuntimeHandle(), 1, 0, request, frame.fixedTickIndex);
        system.PreFixedUpdate(world, frame);
        system.FixedUpdate(world, frame);
        system.PostFixedUpdate(world, frame);
        const auto* state = motion.FindState(actor->GetRuntimeHandle());
        if (state == nullptr) {
            if (const auto* error = motion.FindStatus(actor->GetRuntimeHandle()))
                throw std::runtime_error("motion state: " + error->message);
            if (const auto* error = status.FindBodyStatus(actor->GetRuntimeHandle()))
                throw std::runtime_error("physics body: " + error->message);
            throw std::runtime_error("motion solver publishes no state or body status");
        }
        return *state;
    }
};

enum class SupportCase { LowCorner, TallSide, Cliff, DeepDrop, SmallDrop, SteepSlope };

void CheckGravityOverride() {
    MotionFixture fixture;
    auto* body = fixture.actor->GetComponent<PhysicsBodyComponent>();
    nlohmann::json authored;
    body->Serialize(authored);
    authored["gravityScale"] = 2.f;
    body->Deserialize(authored);
    fixture.request.overrideVerticalGravity = true;
    fixture.request.verticalGravityAcceleration = -12.f;
    auto state = fixture.Tick(0);
    Require(std::abs(state.velocity.y + 12.f * fixture.frame.fixedDt) < 1e-4f,
            "override applies actual downward acceleration once, without authored gravityScale");
    float previousVelocity = state.velocity.y;
    fixture.request.verticalGravityAcceleration = 0.f;
    state = fixture.Tick(0);
    Require(std::abs(state.velocity.y - previousVelocity) < 1e-4f,
            "enabled zero gravity preserves in-flight velocity rather than falling back to authored gravity");
    fixture.request.verticalGravityAcceleration = 18.f;
    state = fixture.Tick(0);
    Require(std::abs(state.velocity.y - previousVelocity - 18.f * fixture.frame.fixedDt) < 1e-4f,
            "positive override accelerates upward");
    previousVelocity = state.velocity.y;
    fixture.request.overrideVerticalGravity = false;
    state = fixture.Tick(0);
    Require(std::abs(state.velocity.y - previousVelocity -
                     PhysicsWorldSettings{}.gravity.y * 2.f * fixture.frame.fixedDt) < 1e-4f,
            "disabled override restores authored world gravity times body scale");
    const auto beforeMissingMove = state;
    state = fixture.Tick(0, false);
    Require(std::abs(state.velocity.y - beforeMissingMove.velocity.y) < 1e-4f,
            "missing move does not replay the previous gravity request");
    nlohmann::json after;
    body->Serialize(after);
    Require(after == authored, "runtime gravity never changes authored PhysicsBody properties");
}

void CheckSupportCase(SupportCase test) {
    MotionFixture fixture;
    const bool ledge = test == SupportCase::Cliff || test == SupportCase::DeepDrop || test == SupportCase::SmallDrop;
    fixture.Box(ledge ? MATH::Vec3{-5, -.5f, 0} : MATH::Vec3{0, -.5f, 0},
                ledge ? MATH::Vec3{5.3f, .5f, 5} : MATH::Vec3{5, .5f, 5});
    if (test == SupportCase::LowCorner)
        fixture.Box({1.11f, .08f, 0}, {.5f, .08f, 1});
    if (test == SupportCase::TallSide)
        fixture.Box({1.11f, 1, 0}, {.5f, 1, 1});
    if (test == SupportCase::DeepDrop || test == SupportCase::SmallDrop) {
        const float drop = test == SupportCase::DeepDrop ? 1.f : .2f;
        fixture.Box({0, -.5f - drop, 0}, {5, .5f, 5});
    }
    if (test == SupportCase::SteepSlope)
        fixture.Box({.45f, .2f, 0}, {.25f, .025f, 1}, {0, 0, .5f, .8660254f});

    KinematicMotionState start;
    for (int tick = 0; tick < 6; ++tick)
        start = fixture.Tick(0);
    Require(start.IsGrounded(), "fixture starts on walkable ground");

    // Establish the actual Jolt query geometry before exercising the production motion system.
    const auto& settings = fixture.request.controller;
    const float reach =
        std::max(settings.stepUpHeight, std::tan(settings.maximumSlopeAngleRadians) * settings.edgeProbeDistance) +
        settings.characterPadding;
    PhysicsRaycastQuery ray;
    ray.origin = start.groundPosition + MATH::Vec3{settings.edgeProbeDistance, reach, 0};
    ray.direction = {0, -1, 0};
    ray.maxDistance = reach + settings.maximumGroundedDrop + settings.characterPadding;
    ray.filter.ignoredObject = fixture.actor->GetRuntimeHandle();
    PhysicsShapeCastQuery sweep;
    sweep.shape.type = PhysicsShapeType::Sphere;
    sweep.shape.radius = settings.edgeProbeRadius;
    sweep.startPose.position = ray.origin + MATH::Vec3{0, sweep.shape.radius, 0};
    sweep.direction = ray.direction;
    sweep.maxDistance = ray.maxDistance + sweep.shape.radius * 2;
    sweep.filter = ray.filter;
    PhysicsHit sphereHit{}, rayHit{};
    const bool sphereFound = fixture.physics.ShapeCast(sweep, sphereHit);
    const bool rayFound = fixture.physics.Raycast(ray, rayHit);
    if (test == SupportCase::LowCorner || test == SupportCase::TallSide) {
        Require(sphereFound && sphereHit.normal.y < std::cos(settings.maximumSlopeAngleRadians),
                "sphere first touches an unwalkable side/corner");
        Require(rayFound && rayHit.normal.y > .99f && std::abs(rayHit.position.y) < .01f,
                "center ray finds the unobstructed floor");
    }
    if (test == SupportCase::Cliff || test == SupportCase::DeepDrop)
        Require(!rayFound, "no support within permitted ledge drop");
    if (test == SupportCase::SteepSlope)
        Require(rayFound && rayHit.normal.y < .6f, "nearest ray support remains a steep slope");

    const bool shouldAdvance =
        test == SupportCase::LowCorner || test == SupportCase::TallSide || test == SupportCase::SmallDrop;
    auto result = fixture.Tick(3);
    if (shouldAdvance)
        Require(result.pose.position.x > start.pose.position.x + .025f,
                "valid center support must not prematurely zero horizontal movement");
    else
        Require(std::abs(result.pose.position.x - start.pose.position.x) < .005f && result.hitWall,
                "true cliff, excessive drop and steep support remain guarded");
    if (test == SupportCase::TallSide) {
        for (int tick = 0; tick < 30; ++tick)
            result = fixture.Tick(3);
        Require(result.pose.position.x < .34f, "secondary support check must not bypass real wall collision");
    }
}
// 流体の障碍物の解決：作者の形と碰撞器の形が、物体の拡縮・回転を受けて世界の障碍物になる結果（実例の番号・順序・位置・
// 向き・形・大きさ・通道）を手計算の値で確かめる。物体は位置 (10,20,30)、Y 軸まわりに 90°、拡縮 (2,3,0.5)。
// Y 軸まわり 90° は (x, y, z) を (z, y, -x) へ移し、局所の X・Y・Z 軸は世界の (0,0,-1)・(0,1,0)・(1,0,0) へ行く。
// 向きは四元数の符号に左右されないよう、局所の軸が向かう世界の向きで比べる。
using RENDER3D::FLUID::FluidInteractionKind;
using RENDER3D::FLUID::FluidInteractionShape;

// 通道 Channel3 の集合（bit 3）。
constexpr uint32_t kFluidTestChannelMask = 8u;

struct ExpectedObstacle {
    uint64_t instance = 0u;
    FluidInteractionShape shape = FluidInteractionShape::Box;
    MATH::Vec3 position{};
    MATH::Vec3 extents{};
    // 局所の X・Y・Z 軸が向かう世界の向き。
    MATH::Vec3 axisX{}, axisY{}, axisZ{};
};

bool Near(const MATH::Vec3& a, const MATH::Vec3& b) {
    return std::abs(a.x - b.x) < 5e-4f && std::abs(a.y - b.y) < 5e-4f && std::abs(a.z - b.z) < 5e-4f;
}

void RequireObstacle(const std::vector<FluidObstacleInstance>& out, size_t index, const ExpectedObstacle& expected,
                     uint32_t channels, const char* label) {
    const std::string name = std::string(label) + " [" + std::to_string(index) + "]";
    const auto check = [&](bool ok, const char* what) {
        if (!ok)
            throw std::runtime_error("fluid obstacle " + name + ": " + what);
    };
    check(index < out.size(), "entry is missing");
    const FluidObstacleInstance& actual = out[index];
    const auto& interaction = actual.interaction;
    check(actual.instance == expected.instance, "instance id");
    check(interaction.kind == FluidInteractionKind::Obstacle, "kind");
    check(interaction.shape == expected.shape, "shape");
    check(Near(interaction.worldPosition, expected.position), "world position");
    check(Near(interaction.extents, expected.extents), "extents");
    check(Near(MATH::RotateVector(interaction.worldRotation, {1.f, 0.f, 0.f}), expected.axisX), "rotation X axis");
    check(Near(MATH::RotateVector(interaction.worldRotation, {0.f, 1.f, 0.f}), expected.axisY), "rotation Y axis");
    check(Near(MATH::RotateVector(interaction.worldRotation, {0.f, 0.f, 1.f}), expected.axisZ), "rotation Z axis");
    check(interaction.channels == channels, "channels");
}

struct FluidObstacleFixture {
    ColliderFluidObstacleSource colliderSource;
    World world;
    GameObject* object = nullptr;
    FluidObstacleComponent* obstacle = nullptr;

    FluidObstacleFixture() {
        Require(world.Services().Register<IFluidObstacleColliderSource>(colliderSource), "register collider source");
        object = world.CreateObject("FluidObstacleOwner");
        Transform3D pose{};
        pose.position = {10.f, 20.f, 30.f};
        constexpr float kHalfSqrt2 = 0.70710678f;
        pose.rotation = {0.f, kHalfSqrt2, 0.f, kHalfSqrt2};
        pose.scale = {2.f, 3.f, .5f};
        Require(object->SetLocalTransform(pose), "set obstacle owner pose");
        obstacle = object->AddComponent<FluidObstacleComponent>();
        // 碰撞器の並び：箱、触发器（飛ばす）、球、無効（飛ばす）、碰撞资产（飛ばす）、カプセル。
        const auto addCollider = [&](const nlohmann::json& settings) {
            object->AddComponent<ColliderComponent>()->Deserialize(settings);
        };
        addCollider({{"shape", "Box"}, {"center", {0.f, 1.f, 0.f}}, {"size", {1.f, 2.f, 3.f}}});
        addCollider({{"shape", "Box"}, {"trigger", true}, {"center", {5.f, 5.f, 5.f}}});
        addCollider({{"shape", "Sphere"}, {"center", {1.f, 0.f, 0.f}}, {"radius", .5f}});
        addCollider({{"shape", "Sphere"}, {"enabled", false}, {"center", {7.f, 7.f, 7.f}}});
        addCollider({{"fitMode", "CollisionAsset"},
                     {"collisionAssetId", "collision-source-model"},
                     {"center", {9.f, 9.f, 9.f}}});
        addCollider({{"shape", "Capsule"},
                     {"center", {0.f, -1.f, 0.f}},
                     {"rotation", {0.f, 0.f, 90.f}},
                     {"radius", .3f},
                     {"height", 1.2f}});
        Require(object->GetComponents().size() == 7u, "obstacle owner has the obstacle and six colliders");
    }

    // 作者の形：球、高さが半径の 2 倍に足りないカプセル、挂点の解けない形（飛ばす）、カプセル、箱。
    void Author(bool useColliders, bool enabled = true) {
        const nlohmann::json shapes =
            nlohmann::json::array({{{"shape", "Sphere"}, {"center", {1.f, 2.f, 3.f}}, {"radius", .5f}},
                                   {{"shape", "Capsule"},
                                    {"center", {0.f, .5f, 0.f}},
                                    {"rotation", {90.f, 0.f, 0.f}},
                                    {"radius", .4f},
                                    {"height", .5f}},
                                   {{"socket", "NoSuchBone"}, {"shape", "Capsule"}, {"radius", .2f}, {"height", 1.f}},
                                   {{"shape", "Capsule"}, {"radius", .25f}, {"height", 1.5f}},
                                   {{"shape", "Box"},
                                    {"center", {-1.f, 0.f, 2.f}},
                                    {"rotation", {0.f, 0.f, 90.f}},
                                    {"size", {.2f, .4f, .6f}}}});
        obstacle->Deserialize(
            {{"enabled", enabled}, {"useColliders", useColliders}, {"channel", "Channel3"}, {"shapes", shapes}});
    }

    std::vector<FluidObstacleInstance> Resolve() const {
        std::vector<FluidObstacleInstance> out;
        ResolveFluidObstacles(world, *object, *obstacle, out);
        return out;
    }
};

std::vector<ExpectedObstacle> AuthoredObstacles() {
    using Shape = FluidInteractionShape;
    return {
        {1u, Shape::Sphere, {11.5f, 26.f, 28.f}, {1.5f, 1.5f, 1.5f}, {0, 0, -1}, {0, 1, 0}, {1, 0, 0}},
        {2u, Shape::Capsule, {10.f, 21.5f, 30.f}, {.8f, .4f, .8f}, {0, 0, -1}, {1, 0, 0}, {0, -1, 0}},
        {4u, Shape::Capsule, {10.f, 20.f, 30.f}, {.5f, 1.75f, .5f}, {0, 0, -1}, {0, 1, 0}, {1, 0, 0}},
        {5u, Shape::Box, {11.f, 20.f, 32.f}, {.2f, .6f, .15f}, {0, 1, 0}, {0, 0, 1}, {1, 0, 0}},
    };
}

std::vector<ExpectedObstacle> ColliderObstacles() {
    using Shape = FluidInteractionShape;
    return {
        {0x10000u, Shape::Box, {10.f, 23.f, 30.f}, {1.f, 3.f, .75f}, {0, 0, -1}, {0, 1, 0}, {1, 0, 0}},
        {0x10001u, Shape::Sphere, {10.f, 20.f, 28.f}, {1.5f, 1.5f, 1.5f}, {0, 0, -1}, {0, 1, 0}, {1, 0, 0}},
        {0x10002u, Shape::Capsule, {10.f, 17.f, 30.f}, {.6f, 1.2f, .6f}, {0, 1, 0}, {0, 0, 1}, {1, 0, 0}},
    };
}

void CheckFluidObstacles() {
    FluidObstacleFixture fixture;
    const std::vector<ExpectedObstacle> authored = AuthoredObstacles();
    const std::vector<ExpectedObstacle> colliders = ColliderObstacles();
    Require(fixture.object->GetComponent<ColliderComponent>() != nullptr, "owner has colliders");

    // 碰撞器を使わない：作者の形だけ。挂点の解けない形は飛ばすが、番号は並びのまま（3 が抜ける）。
    fixture.Author(false);
    std::vector<FluidObstacleInstance> out = fixture.Resolve();
    Require(out.size() == authored.size(), "useColliders off yields only the authored shapes");
    for (size_t index = 0; index < authored.size(); ++index)
        RequireObstacle(out, index, authored[index], kFluidTestChannelMask, "authored only");

    // 碰撞器を使う：作者の形の後ろに、有効で触发器でなく碰撞资产でもない碰撞器の形が 0x10000 から並ぶ。
    fixture.Author(true);
    out = fixture.Resolve();
    Require(out.size() == authored.size() + colliders.size(), "useColliders appends enabled non-trigger colliders");
    for (size_t index = 0; index < authored.size(); ++index)
        RequireObstacle(out, index, authored[index], kFluidTestChannelMask, "authored");
    for (size_t index = 0; index < colliders.size(); ++index)
        RequireObstacle(out, authored.size() + index, colliders[index], kFluidTestChannelMask, "collider");

    // 無効な障碍物は何も出さず、出力先の既存の条目と通道には触らない。
    fixture.Author(true, false);
    out = fixture.Resolve();
    Require(out.empty(), "disabled obstacle component yields nothing");
    fixture.Author(true);
    std::vector<FluidObstacleInstance> existing(1);
    existing[0].instance = 77u;
    ResolveFluidObstacles(fixture.world, *fixture.object, *fixture.obstacle, existing);
    Require(existing.size() == 1u + authored.size() + colliders.size(), "existing entries are kept");
    Require(existing[0].instance == 77u &&
                existing[0].interaction.channels == RENDER3D::FLUID::kFluidDefaultChannelMask,
            "existing entries keep their instance id and channels");
    RequireObstacle(existing, 1u, authored[0], kFluidTestChannelMask, "after existing");
    RequireObstacle(existing, existing.size() - 1u, colliders.back(), kFluidTestChannelMask, "after existing");

    // 拡縮が不均一でカプセルの線分が潰れる時：半径は XZ の大きい方、高さは Y で、線分の半分は 0 に丸める。
    GameObject* squashed = fixture.world.CreateObject("SquashedObstacleOwner");
    Transform3D squashedPose{};
    squashedPose.scale = {4.f, .5f, 1.f};
    Require(squashed->SetLocalTransform(squashedPose), "set squashed owner pose");
    auto* squashedObstacle = squashed->AddComponent<FluidObstacleComponent>();
    squashedObstacle->Deserialize(
        {{"shapes", nlohmann::json::array({{{"shape", "Capsule"}, {"radius", .5f}, {"height", 1.f}}})}});
    std::vector<FluidObstacleInstance> squashedOut;
    ResolveFluidObstacles(fixture.world, *squashed, *squashedObstacle, squashedOut);
    Require(squashedOut.size() == 1u, "squashed owner yields its one authored shape");
    RequireObstacle(
        squashedOut, 0u,
        {1u, FluidInteractionShape::Capsule, {0.f, 0.f, 0.f}, {2.f, 0.f, 2.f}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
        RENDER3D::FLUID::kFluidDefaultChannelMask, "squashed");
}
} // namespace

bool RunKinematicMotionContracts() {
    bool passed = true;
    try {
        CheckGravityOverride();
        std::cout
            << "Kinematic gravity: negative/zero/positive override, authored fallback and no persistence passed.\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: kinematic gravity override: " << error.what() << '\n';
        passed = false;
    }
    for (const auto test : {SupportCase::LowCorner, SupportCase::TallSide, SupportCase::Cliff, SupportCase::DeepDrop,
                            SupportCase::SmallDrop, SupportCase::SteepSlope}) {
        try {
            CheckSupportCase(test);
        } catch (const std::exception& error) {
            std::cerr << "FAIL: kinematic support case " << static_cast<int>(test) << ": " << error.what() << '\n';
            passed = false;
        }
    }
    try {
        CheckFluidObstacles();
        std::cout << "Fluid obstacles: authored shapes, collider shapes, skipped colliders, instance ids and "
                     "channels passed.\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: fluid obstacles: " << error.what() << '\n';
        passed = false;
    }
    return passed;
}
