// ゲーム層のサービス（卡 2 の最小版）：Input / Physics::Move・Teleport・OverlapCircleByTag / Vfx::Play /
// Scene::Spawn・Restart・IsPlaying・Quit / Time / Debug::Log。既存の View の上に作り、次の卡で全部の服務に広げる。
#include "Runtime/Game/HIKARI_GameHost.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>

#include "Core/HIKARI_Logger.h"
#include "HIKARI/Project/ActionViews.h"
#include "HIKARI/Project/GameFlowViews.h"
#include "HIKARI/Project/ProjectLog.h"
#include "HIKARI/Project/VfxView.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI {
namespace {

using GAME::CurrentHost;
using GAME::GameHost;

// ゲーム層の移動の出所（運動学の動きの要求に付ける番号）。
constexpr uint64_t kGameMotionSourceId = 0x48494B4152494741ull;

WorldView ViewOf(GameHost* host) noexcept {
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    return world != nullptr ? PROJECT::MakeGameWorldView(*world) : WorldView{};
}

// "Move" のように前置きを省いた名前は "Gameplay.Move" も試す。
bool ReadAction(std::string_view action, GameProjectInputActionState& outState, const char* service) noexcept {
    outState = {};
    GameHost* host = CurrentHost(service);
    if (host == nullptr || action.empty()) {
        return false;
    }
    const InputView input = ViewOf(host).GetInput();
    if (input.GetAction(action, outState)) {
        return true;
    }
    if (action.find('.') != std::string_view::npos) {
        return false;
    }
    try {
        return input.GetAction("Gameplay." + std::string(action), outState);
    } catch (...) {
        return false;
    }
}

bool HasKinematicBody(const GameObject& object) noexcept {
    for (const auto& component : object.GetComponents()) {
        if (component != nullptr && component->GetTypeName() == "PhysicsBodyComponent") {
            return true;
        }
    }
    return false;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Input
// ------------------------------------------------------------------------------------------------
namespace Input {

bool Down(std::string_view action) {
    GameProjectInputActionState state{};
    return ReadAction(action, state, "Input::Down") && state.down != 0u;
}

bool Pressed(std::string_view action) {
    GameProjectInputActionState state{};
    return ReadAction(action, state, "Input::Pressed") && state.pressed != 0u;
}

bool Released(std::string_view action) {
    GameProjectInputActionState state{};
    return ReadAction(action, state, "Input::Released") && state.released != 0u;
}

float Value(std::string_view action) {
    GameProjectInputActionState state{};
    return ReadAction(action, state, "Input::Value") ? state.x : 0.0f;
}

Vec3 Move(std::string_view action) {
    GameProjectInputActionState state{};
    if (!ReadAction(action, state, "Input::Move")) {
        return {};
    }
    Vec3 move{state.x, 0.0f, state.y};
    const float lengthSq = move.LengthSq();
    return lengthSq > 1.0f ? move / std::sqrt(lengthSq) : move;
}

Vec3 MoveCamera(std::string_view action) {
    const Vec3 move = Move(action);
    if (move.LengthSq() <= 0.0f) {
        return move;
    }
    GameHost* host = CurrentHost("Input::MoveCamera");
    GameProjectCameraPose pose{};
    if (host == nullptr || !ViewOf(host).GetCamera().GetRenderedPose(pose)) {
        return move;
    }
    const Vec3 forward = Vec3{pose.target.x - pose.eye.x, 0.0f, pose.target.z - pose.eye.z};
    if (forward.LengthSq() <= 1.0e-8f) {
        return move;
    }
    return Quat::Yaw(std::atan2(forward.x, forward.z)) * move;
}

float HeldSeconds(std::string_view action) {
    GameProjectInputActionState state{};
    return ReadAction(action, state, "Input::HeldSeconds") ? state.heldSeconds : 0.0f;
}

} // namespace Input

// ------------------------------------------------------------------------------------------------
// Physics
// ------------------------------------------------------------------------------------------------
namespace Physics {

void Move(Entity entity, Vec3 velocity) {
    GameHost* host = CurrentHost("Physics::Move");
    GameObject* object = host != nullptr ? host->ResolveObject(entity.Raw()) : nullptr;
    if (object == nullptr || !std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z)) {
        return;
    }
    if (HasKinematicBody(*object)) {
        // 運動学の体：壁で滑る、地面に乗る。水平の速度だけを渡し、上下は重力に任せる。
        GameProjectKinematicMove move{};
        move.objectHandle = object->GetRuntimeHandle().ToValue();
        move.sourceId = kGameMotionSourceId;
        move.fixedTickIndex = host->MotionTickIndex();
        move.horizontalVelocity = {velocity.x, 0.0f, velocity.z};
        (void)ViewOf(host).GetMotion().SubmitKinematicMove(move);
        return;
    }
    // 体の無い物体：位置をそのまま進める。
    const float dt = host->IsPhysicsFrame() ? host->FixedDelta() : host->Frame().gameDt;
    entity.SetPosition(entity.Position() + velocity * dt);
}

void Teleport(Entity entity, Vec3 position) {
    GameHost* host = CurrentHost("Physics::Teleport");
    GameObject* object = host != nullptr ? host->ResolveObject(entity.Raw()) : nullptr;
    if (object == nullptr) {
        return;
    }
    if (HasKinematicBody(*object)) {
        const Quat rotation = entity.Rotation();
        GameProjectKinematicTeleport teleport{};
        teleport.objectHandle = object->GetRuntimeHandle().ToValue();
        teleport.sourceId = kGameMotionSourceId;
        teleport.position = {position.x, position.y, position.z};
        teleport.rotation = {rotation.x, rotation.y, rotation.z, rotation.w};
        if (ViewOf(host).GetMotion().RequestTeleport(teleport)) {
            return;
        }
    }
    entity.SetPosition(position);
}

uint32_t OverlapCircleByTag(Vec3 center, float radius, std::string_view tag, std::span<Entity> out) {
    GameHost* host = CurrentHost("Physics::OverlapCircleByTag");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    if (world == nullptr || tag.empty() || !(radius >= 0.0f)) {
        return 0u;
    }
    uint32_t written = 0u;
    const float radiusSq = radius * radius;
    for (const RuntimeObjectHandle handle : world->FindObjectsByTag(tag)) {
        if (written >= out.size()) {
            break;
        }
        const Entity candidate = SdkAccess::MakeEntity(handle.ToValue());
        if (!host->IsEntityAlive(handle.ToValue())) {
            continue;
        }
        if ((candidate.Position() - center).Flat().LengthSq() <= radiusSq) {
            out[written++] = candidate;
        }
    }
    return written;
}

} // namespace Physics

// ------------------------------------------------------------------------------------------------
// Vfx
// ------------------------------------------------------------------------------------------------
namespace Vfx {

Handle Play(const VfxAsset& asset, Vec3 position, Quat rotation) {
    Handle handle{};
    GameHost* host = CurrentHost("Vfx::Play");
    if (host == nullptr || !asset.IsSet()) {
        return handle;
    }
    GameProjectVfxPlayRequest request{};
    const size_t length = strnlen(asset.guid, sizeof(asset.guid));
    std::memcpy(request.asset.assetGuid, asset.guid, (std::min)(length, sizeof(request.asset.assetGuid) - 1u));
    request.transform.position = {position.x, position.y, position.z};
    const Quat normalized = rotation.Normalized();
    request.transform.rotation = {normalized.x, normalized.y, normalized.z, normalized.w};
    const GameProjectVfxPlaybackHandle playback = ViewOf(host).GetVfx().Play(request);
    if (playback.slot != GameProjectVfxPlaybackHandle::kInvalidSlot) {
        SdkAccess::IdOf(handle) =
            host->StoreVfxHandle(playback.playbackNamespace, (static_cast<uint64_t>(playback.generation) << 32u) |
                                                                 static_cast<uint64_t>(playback.slot));
    }
    return handle;
}

namespace {

bool LoadPlayback(GameHost* host, uint64_t id, GameProjectVfxPlaybackHandle& out) noexcept {
    uint64_t playbackNamespace = 0u;
    uint64_t slotGeneration = 0u;
    if (host == nullptr || !host->FindVfxHandle(id, playbackNamespace, slotGeneration)) {
        return false;
    }
    out.playbackNamespace = playbackNamespace;
    out.slot = static_cast<uint32_t>(slotGeneration);
    out.generation = static_cast<uint32_t>(slotGeneration >> 32u);
    return true;
}

} // namespace

void Handle::Stop() const {
    GameHost* host = CurrentHost("Vfx::Handle::Stop");
    GameProjectVfxPlaybackHandle playback{};
    if (LoadPlayback(host, id_, playback)) {
        (void)ViewOf(host).GetVfx().Stop(playback);
    }
}

bool Handle::IsActive() const {
    GameHost* host = CurrentHost("Vfx::Handle::IsActive");
    GameProjectVfxPlaybackHandle playback{};
    return LoadPlayback(host, id_, playback) && ViewOf(host).GetVfx().IsActive(playback);
}

} // namespace Vfx

// ------------------------------------------------------------------------------------------------
// Scene
// ------------------------------------------------------------------------------------------------
namespace Scene {

Entity Spawn(const Prefab& prefab, Vec3 position, Quat rotation) {
    GameHost* host = CurrentHost("Scene::Spawn");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    if (world == nullptr || !prefab.IsSet()) {
        return {};
    }
    Transform3D transform{};
    transform.position = {position.x, position.y, position.z};
    const Quat normalized = rotation.Normalized();
    transform.rotation = {normalized.x, normalized.y, normalized.z, normalized.w};
    const PROJECT::GamePrefabSpawn spawn = PROJECT::RequestGamePrefabSpawn(
        *world, std::string_view(prefab.guid, strnlen(prefab.guid, sizeof(prefab.guid))), transform);
    if (!spawn.root.IsValid()) {
        HIKARI_LOG_WARN("[Game] Scene::Spawn could not instantiate prefab " +
                        std::string(prefab.guid, strnlen(prefab.guid, sizeof(prefab.guid))));
        return {};
    }
    host->TrackPrefabRequest(spawn.request);
    return SdkAccess::MakeEntity(spawn.root.ToValue());
}

void Restart() {
    GameHost* host = CurrentHost("Scene::Restart");
    if (host == nullptr) {
        return;
    }
    const SceneFlowView flow = ViewOf(host).GetSceneFlow();
    std::array<char, 128> guid{};
    uint32_t length = 0u;
    if (!flow.IsTransitioning() &&
        flow.GetCurrentSceneAssetGuid(guid.data(), static_cast<uint32_t>(guid.size()), length)) {
        (void)flow.RequestScene(std::string_view(guid.data(), length), {}, {}, 0u, 0u);
    }
}

bool IsPlaying() {
    GameHost* host = CurrentHost("Scene::IsPlaying");
    return host != nullptr && host->IsPlayActive();
}

void Quit() {
    if (GameHost* host = CurrentHost("Scene::Quit")) {
        (void)ViewOf(host).GetRuntimeSession().RequestEndSession();
    }
}

} // namespace Scene

// ------------------------------------------------------------------------------------------------
// Time
// ------------------------------------------------------------------------------------------------
namespace Time {

float Delta() {
    GameHost* host = CurrentHost("Time::Delta");
    return host != nullptr ? host->Frame().gameDt : 0.0f;
}

float FixedDelta() {
    GameHost* host = CurrentHost("Time::FixedDelta");
    return host != nullptr ? host->FixedDelta() : 0.0f;
}

float Unscaled() {
    GameHost* host = CurrentHost("Time::Unscaled");
    return host != nullptr ? host->Frame().unscaledDt : 0.0f;
}

double Now() {
    GameHost* host = CurrentHost("Time::Now");
    return host != nullptr ? host->Now() : 0.0;
}

uint64_t Frame() {
    GameHost* host = CurrentHost("Time::Frame");
    return host != nullptr ? host->Frame().frameIndex : 0u;
}

Random& Rand() {
    if (GameHost* host = CurrentHost("Time::Rand")) {
        return host->Rand();
    }
    thread_local Random fallback{};
    return fallback;
}

} // namespace Time

// ------------------------------------------------------------------------------------------------
// Debug
// ------------------------------------------------------------------------------------------------
namespace Debug {
namespace {

void Write(GameProjectLogLevel level, std::string_view text) noexcept {
    // 部品・システムの回呼の中なら、行の頭に物体と型を付ける。
    std::string category = "Game";
    try {
        if (const GAME::GameCallScope* scope = GAME::CurrentCallScope()) {
            if (scope->component != nullptr) {
                const GameObject* owner = scope->component->GetOwner();
                category = (owner != nullptr ? owner->GetName() : std::string("?")) + "/" +
                           scope->component->GetType().typeName;
            } else if (scope->system != nullptr) {
                category = scope->system->GetType().systemId;
            }
        }
    } catch (...) {
    }
    WriteProjectLog(level, category, text);
}

} // namespace

void Log(std::string_view text) { Write(GameProjectLogLevel::Info, text); }
void Warn(std::string_view text) { Write(GameProjectLogLevel::Warning, text); }
void Error(std::string_view text) { Write(GameProjectLogLevel::Error, text); }

} // namespace Debug

} // namespace HIKARI
