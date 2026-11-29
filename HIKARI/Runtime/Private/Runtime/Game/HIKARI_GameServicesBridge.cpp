// ゲーム層のサービス：Input（固定ステップの溜め）/ Physics / Vfx / Scene / Time / Debug。既存の View の上に作る。
// Anim・Audio・Ui は HIKARI_GameServicesPresentation.cpp、Params・Save は HIKARI_GameServicesData.cpp、
// Time の遅れと Camera は HIKARI_GameFeedback.cpp。
// 引擎の資産のヘッダーは HIKARI/Game.h（GameHost.h が読む）より先に読む（項目表 JSONFIELDS と名前がぶつかる）。
#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/HIKARI_AssetRecord.h"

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

// "Move" のように前置きを省いた名前は "Gameplay.Move" も試す（検査器の選択欄も同じ引き方：InputActionMap::FindGameAction）。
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
    const bool pressed = ReadAction(action, state, "Input::Pressed") && state.pressed != 0u;
    GameHost* host = GAME::CurrentCallScope() != nullptr ? GAME::CurrentCallScope()->host : nullptr;
    return host != nullptr && host->IsPhysicsFrame() ? host->ReadInputLatch(action, false, pressed) : pressed;
}

bool Released(std::string_view action) {
    GameProjectInputActionState state{};
    const bool released = ReadAction(action, state, "Input::Released") && state.released != 0u;
    GameHost* host = GAME::CurrentCallScope() != nullptr ? GAME::CurrentCallScope()->host : nullptr;
    return host != nullptr && host->IsPhysicsFrame() ? host->ReadInputLatch(action, true, released) : released;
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

void Rumble(float low, float high, float seconds) {
    if (GameHost* host = CurrentHost("Input::Rumble")) {
        (void)ViewOf(host).GetInput().SetGamepadVibration(std::clamp(low, 0.0f, 1.0f), std::clamp(high, 0.0f, 1.0f),
                                                          (std::max)(seconds, 0.0f));
    }
}

void SetContext(std::string_view context, bool active) {
    if (GameHost* host = CurrentHost("Input::SetContext")) {
        (void)ViewOf(host).GetInput().SetContextActive(context, static_cast<uint8_t>(active ? 1u : 0u));
    }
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

namespace {

GameProjectPhysicsQueryFilter MakeFilter(uint32_t layerMask) noexcept {
    GameProjectPhysicsQueryFilter filter{};
    filter.layerMask = layerMask;
    filter.includeTriggers = 1u;
    return filter;
}

void FillHit(const GameProjectPhysicsHit& hit, Hit& out) noexcept {
    out.entity = SdkAccess::MakeEntity(hit.objectHandle);
    out.point = {hit.position.x, hit.position.y, hit.position.z};
    out.normal = {hit.normal.x, hit.normal.y, hit.normal.z};
    out.distance = hit.distance;
}

bool IsFinite(Vec3 value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

} // namespace

bool Raycast(Vec3 from, Vec3 direction, float maxDistance, Hit& out, uint32_t layerMask) {
    out = {};
    GameHost* host = CurrentHost("Physics::Raycast");
    const Vec3 normalized = direction.Normalized();
    if (host == nullptr || !IsFinite(from) || normalized.LengthSq() <= 0.0f || !(maxDistance > 0.0f)) {
        return false;
    }
    GameProjectPhysicsRaycastQuery query{};
    query.origin = {from.x, from.y, from.z};
    query.direction = {normalized.x, normalized.y, normalized.z};
    query.maxDistance = maxDistance;
    query.filter = MakeFilter(layerMask);
    GameProjectPhysicsHit hit{};
    if (!ViewOf(host).GetPhysicsQueries().Raycast(query, hit)) {
        return false;
    }
    FillHit(hit, out);
    return true;
}

bool SphereCast(Vec3 from, float radius, Vec3 direction, float maxDistance, Hit& out, uint32_t layerMask) {
    out = {};
    GameHost* host = CurrentHost("Physics::SphereCast");
    const Vec3 normalized = direction.Normalized();
    if (host == nullptr || !IsFinite(from) || normalized.LengthSq() <= 0.0f || !(maxDistance > 0.0f) ||
        !(radius > 0.0f)) {
        return false;
    }
    GameProjectPhysicsShapeCastQuery query{};
    query.shape.type = GameProjectPhysicsShapeType::Sphere;
    query.shape.radius = radius;
    query.startPosition = {from.x, from.y, from.z};
    query.direction = {normalized.x, normalized.y, normalized.z};
    query.maxDistance = maxDistance;
    query.filter = MakeFilter(layerMask);
    GameProjectPhysicsHit hit{};
    if (!ViewOf(host).GetPhysicsQueries().ShapeCast(query, hit)) {
        return false;
    }
    FillHit(hit, out);
    return true;
}

uint32_t OverlapSphere(Vec3 center, float radius, std::span<Entity> out, uint32_t layerMask) {
    GameHost* host = CurrentHost("Physics::OverlapSphere");
    if (host == nullptr || out.empty() || !IsFinite(center) || !(radius > 0.0f)) {
        return 0u;
    }
    GameProjectPhysicsOverlapQuery query{};
    query.shape.type = GameProjectPhysicsShapeType::Sphere;
    query.shape.radius = radius;
    query.position = {center.x, center.y, center.z};
    query.filter = MakeFilter(layerMask);
    std::array<GameProjectPhysicsHit, 64> hits{};
    const uint32_t count =
        ViewOf(host).GetPhysicsQueries().Overlap(query, hits.data(), static_cast<uint32_t>(hits.size()));
    // 同じ物体の当たり形が幾つも当たっても一度だけ書く。
    uint32_t written = 0u;
    for (uint32_t index = 0u; index < count && index < hits.size() && written < out.size(); ++index) {
        const uint64_t object = hits[index].objectHandle;
        if (object == 0u || !host->IsEntityAlive(object)) {
            continue;
        }
        bool seen = false;
        for (uint32_t prior = 0u; prior < written; ++prior) {
            seen = seen || out[prior].Raw() == object;
        }
        if (!seen) {
            out[written++] = SdkAccess::MakeEntity(object);
        }
    }
    return written;
}

bool IsGrounded(Entity entity) {
    GameHost* host = CurrentHost("Physics::IsGrounded");
    GameObject* object = host != nullptr ? host->ResolveObject(entity.Raw()) : nullptr;
    if (object == nullptr) {
        return false;
    }
    GameProjectKinematicState state{};
    return ViewOf(host).GetMotion().GetKinematicState(object->GetRuntimeHandle().ToValue(), state) &&
           state.grounded != 0u;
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

void Handle::Move(Vec3 position, Quat rotation) const {
    GameHost* host = CurrentHost("Vfx::Handle::Move");
    GameProjectVfxPlaybackHandle playback{};
    if (!LoadPlayback(host, id_, playback)) {
        return;
    }
    GameProjectVfxUpdateRequest request{};
    request.updateTransform = 1u;
    request.transform.position = {position.x, position.y, position.z};
    const Quat normalized = rotation.Normalized();
    request.transform.rotation = {normalized.x, normalized.y, normalized.z, normalized.w};
    (void)ViewOf(host).GetVfx().Update(playback, request);
}

void Handle::SetVelocity(Vec3 velocity) const {
    GameHost* host = CurrentHost("Vfx::Handle::SetVelocity");
    GameProjectVfxPlaybackHandle playback{};
    if (LoadPlayback(host, id_, playback)) {
        (void)ViewOf(host).GetVfx().SetVelocity(playback, GameProjectFloat3{velocity.x, velocity.y, velocity.z});
    }
}

void Handle::SetParam(std::string_view name, float value) const {
    GameHost* host = CurrentHost("Vfx::Handle::SetParam");
    GameProjectVfxPlaybackHandle playback{};
    if (!LoadPlayback(host, id_, playback) || name.empty() || name.size() >= kGameProjectVfxInputIdCapacity) {
        return;
    }
    GameProjectVfxUpdateRequest request{};
    request.updateParameters = 1u;
    request.parameters.count = 1u;
    std::memcpy(request.parameters.values[0].inputId, name.data(), name.size());
    request.parameters.values[0].value.type = GameProjectBindingValueType::Float;
    request.parameters.values[0].value.numeric[0] = value;
    (void)ViewOf(host).GetVfx().Update(playback, request);
}

Handle PlayOn(const VfxAsset& asset, Entity attachTo, std::string_view socket) {
    Handle handle{};
    GameHost* host = CurrentHost("Vfx::PlayOn");
    GameObject* object = host != nullptr ? host->ResolveObject(attachTo.Raw()) : nullptr;
    if (object == nullptr || !asset.IsSet()) {
        return handle;
    }
    GameProjectVfxPlayRequest request{};
    const size_t length = strnlen(asset.guid, sizeof(asset.guid));
    std::memcpy(request.asset.assetGuid, asset.guid, (std::min)(length, sizeof(request.asset.assetGuid) - 1u));
    request.ownerObjectHandle = object->GetRuntimeHandle().ToValue();
    Transform at = attachTo.GetTransform();
    if (!socket.empty()) {
        at = Anim::Socket(attachTo, socket);
    }
    request.transform.position = {at.position.x, at.position.y, at.position.z};
    request.transform.rotation = {at.rotation.x, at.rotation.y, at.rotation.z, at.rotation.w};
    const GameProjectVfxPlaybackHandle playback = ViewOf(host).GetVfx().Play(request);
    if (playback.slot != GameProjectVfxPlaybackHandle::kInvalidSlot) {
        SdkAccess::IdOf(handle) =
            host->StoreVfxHandle(playback.playbackNamespace, (static_cast<uint64_t>(playback.generation) << 32u) |
                                                                 static_cast<uint64_t>(playback.slot));
    }
    return handle;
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
    // 今ここで世界へ入れる（部品がすぐ作られ、Get<T>() で値を変えられる。OnStart はフレーム末）。
    // 世界がその時動かせなければ列に残り、フレーム末に入る。
    (void)world->ApplyQueuedPrefabRequestNow(spawn.request);
    return SdkAccess::MakeEntity(spawn.root.ToValue());
}

Entity SpawnEmpty(std::string_view name, Vec3 position) {
    GameHost* host = CurrentHost("Scene::SpawnEmpty");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    if (world == nullptr || !world->CanMutateStructure()) {
        if (host != nullptr) {
            HIKARI_LOG_WARN("[Game] Scene::SpawnEmpty is not available while the world structure is locked");
        }
        return {};
    }
    GameObject* object = world->CreateObject(std::string(name.empty() ? std::string_view("Object") : name));
    if (object == nullptr) {
        return {};
    }
    const Entity entity = SdkAccess::MakeEntity(object->GetRuntimeHandle().ToValue());
    entity.SetPosition(position);
    return entity;
}

void Load(std::string_view sceneNameOrGuid, std::string_view spawnPoint) {
    GameHost* host = CurrentHost("Scene::Load");
    if (host == nullptr || sceneNameOrGuid.empty()) {
        return;
    }
    // GUID でなければ、場面の資産のファイル名（拡張子なし）か表示名で探す。
    std::string guid(sceneNameOrGuid);
    if (const AssetDatabase* database = host->GetAssetDatabase();
        database != nullptr && database->FindByGuid(AssetGuid{guid}) == nullptr) {
        for (const AssetRecord* record : database->CollectByType(AssetType::Scene)) {
            if (record == nullptr) {
                continue;
            }
            std::string stem = record->sourcePath.filename().generic_string();
            stem = stem.substr(0, stem.find('.'));
            if (stem == sceneNameOrGuid || record->displayName == sceneNameOrGuid) {
                guid = record->guid.value;
                break;
            }
        }
    }
    if (!ViewOf(host).GetSceneFlow().RequestScene(guid, spawnPoint, {}, 0u, 1u)) {
        HIKARI_LOG_WARN("[Game] Scene::Load was not accepted: " + std::string(sceneNameOrGuid));
    }
}

std::string Current() {
    GameHost* host = CurrentHost("Scene::Current");
    if (host == nullptr) {
        return {};
    }
    std::array<char, 128> guid{};
    uint32_t length = 0u;
    return ViewOf(host).GetSceneFlow().GetCurrentSceneAssetGuid(guid.data(), static_cast<uint32_t>(guid.size()), length)
               ? std::string(guid.data(), length)
               : std::string{};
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

namespace HIKARI::GAME {

// FixedUpdate の Pressed / Released：一度聞かれた動作は毎フレーム（固定ステップの前）押し・離しを溜め、固定ステップの
// 終わりに空にする。固定ステップの無いフレームの押しも、次の固定ステップで一度だけ読める。
void SampleGameInputLatches(GameHost& host) {
    if (host.InputLatches().empty() || host.GetWorld() == nullptr) {
        return;
    }
    const GameCallScope scope{&host, nullptr, nullptr, "InputLatch"};
    GameCallScopeGuard guard(scope);
    for (auto& [action, latch] : host.InputLatches()) {
        GameProjectInputActionState state{};
        if (ReadAction(action, state, "Input")) {
            latch.pressed = latch.pressed || state.pressed != 0u;
            latch.released = latch.released || state.released != 0u;
        }
    }
}

bool GameHost::ReadInputLatch(std::string_view action, bool released, bool currentFrame) {
    const std::string key(action);
    const auto found = inputLatches_.find(key);
    if (found == inputLatches_.end()) {
        InputLatch latch{};
        (released ? latch.released : latch.pressed) = currentFrame;
        inputLatches_.emplace(key, latch);
        return currentFrame;
    }
    return released ? found->second.released : found->second.pressed;
}

} // namespace HIKARI::GAME
