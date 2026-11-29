// ゲーム層 SDK の入口：Entity、探す、部品の参照、イベントと時間の予約。引擎の世界は呼び出しの場から取る。
#include "Runtime/Game/HIKARI_GameHost.h"

#include <algorithm>
#include <string>

#include "Core/Math/HIKARI_Transform3D.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI {
namespace {

using GAME::CurrentHost;
using GAME::GameHost;

constexpr uint64_t kSceneObjectIdTag = 1ull << 63u;

Vec3 ToGame(const MATH::Vec3& value) noexcept { return {value.x, value.y, value.z}; }
Quat ToGame(const MATH::Quat& value) noexcept { return {value.x, value.y, value.z, value.w}; }
MATH::Vec3 ToEngine(Vec3 value) noexcept { return {value.x, value.y, value.z}; }
MATH::Quat ToEngine(Quat value) noexcept { return {value.x, value.y, value.z, value.w}; }

struct ResolvedEntity {
    GameHost* host = nullptr;
    GameObject* object = nullptr;
    RuntimeObjectHandle handle{};
};

ResolvedEntity Resolve(uint64_t entity, const char* service) noexcept {
    ResolvedEntity resolved{};
    if (entity == 0u) {
        return resolved;
    }
    resolved.host = CurrentHost(service);
    if (resolved.host == nullptr) {
        return resolved;
    }
    // フレーム末に消える予定の物体も、そのフレームの間は読める（IsAlive だけが先に false になる）。
    const uint64_t value = resolved.host->ResolveEntity(entity);
    resolved.object = resolved.host->ResolveObject(value);
    resolved.handle = RuntimeObjectHandle::FromValue(value);
    return resolved;
}

bool ReadTransform(const ResolvedEntity& resolved, Transform3D& out) noexcept {
    World* world = resolved.host != nullptr ? resolved.host->GetWorld() : nullptr;
    return resolved.object != nullptr && world != nullptr && world->TryGetWorldTransform(resolved.handle, out);
}

void WriteTransform(const ResolvedEntity& resolved, const Transform3D& transform) noexcept {
    World* world = resolved.host != nullptr ? resolved.host->GetWorld() : nullptr;
    if (resolved.object != nullptr && world != nullptr) {
        (void)world->SetWorldTransform(resolved.handle, transform);
    }
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Entity
// ------------------------------------------------------------------------------------------------
bool Entity::IsAlive() const {
    if (handle_ == 0u) {
        return false;
    }
    GameHost* host = CurrentHost("Entity::IsAlive");
    return host != nullptr && host->IsEntityAlive(handle_);
}

std::string_view Entity::Name() const {
    const ResolvedEntity resolved = Resolve(handle_, "Entity::Name");
    return resolved.object != nullptr ? std::string_view(resolved.object->GetName()) : std::string_view{};
}

bool Entity::HasTag(std::string_view tag) const {
    const ResolvedEntity resolved = Resolve(handle_, "Entity::HasTag");
    World* world = resolved.host != nullptr ? resolved.host->GetWorld() : nullptr;
    return resolved.object != nullptr && world != nullptr && world->ObjectHasTag(resolved.handle, tag);
}

Entity Entity::Parent() const {
    const ResolvedEntity resolved = Resolve(handle_, "Entity::Parent");
    const GameObject* parent = resolved.object != nullptr ? resolved.object->GetParent() : nullptr;
    return parent != nullptr ? SdkAccess::MakeEntity(parent->GetRuntimeHandle().ToValue()) : Entity{};
}

Vec3 Entity::Position() const {
    Transform3D transform{};
    return ReadTransform(Resolve(handle_, "Entity::Position"), transform) ? ToGame(transform.position) : Vec3{};
}

void Entity::SetPosition(Vec3 position) const {
    const ResolvedEntity resolved = Resolve(handle_, "Entity::SetPosition");
    Transform3D transform{};
    if (ReadTransform(resolved, transform)) {
        transform.position = ToEngine(position);
        WriteTransform(resolved, transform);
    }
}

Quat Entity::Rotation() const {
    Transform3D transform{};
    return ReadTransform(Resolve(handle_, "Entity::Rotation"), transform) ? ToGame(transform.rotation) : Quat{};
}

void Entity::SetRotation(Quat rotation) const {
    const ResolvedEntity resolved = Resolve(handle_, "Entity::SetRotation");
    Transform3D transform{};
    if (ReadTransform(resolved, transform)) {
        transform.rotation = ToEngine(rotation.Normalized());
        WriteTransform(resolved, transform);
    }
}

Transform Entity::GetTransform() const {
    Transform3D transform{};
    if (!ReadTransform(Resolve(handle_, "Entity::GetTransform"), transform)) {
        return {};
    }
    return Transform{ToGame(transform.position), ToGame(transform.rotation), ToGame(transform.scale)};
}

void Entity::SetTransform(const Transform& value) const {
    const ResolvedEntity resolved = Resolve(handle_, "Entity::SetTransform");
    Transform3D transform{};
    if (ReadTransform(resolved, transform)) {
        transform.position = ToEngine(value.position);
        transform.rotation = ToEngine(value.rotation.Normalized());
        transform.scale = ToEngine(value.scale);
        WriteTransform(resolved, transform);
    }
}

void Entity::Destroy() const {
    if (GameHost* host = CurrentHost("Entity::Destroy"); host != nullptr && handle_ != 0u) {
        host->RequestDestroy(handle_);
    }
}

void Entity::DestroyAfter(float seconds) const {
    if (GameHost* host = CurrentHost("Entity::DestroyAfter"); host != nullptr && handle_ != 0u) {
        host->RequestDestroyAfter(handle_, seconds);
    }
}

// ------------------------------------------------------------------------------------------------
// 探す
// ------------------------------------------------------------------------------------------------
Entity Find(std::string_view name) {
    GameHost* host = CurrentHost("Find");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    if (world == nullptr || name.empty()) {
        return {};
    }
    for (const auto& object : world->GetObjects()) {
        if (object != nullptr && object->GetName() == name) {
            const uint64_t handle = object->GetRuntimeHandle().ToValue();
            if (host->IsEntityAlive(handle)) {
                return SdkAccess::MakeEntity(handle);
            }
        }
    }
    return {};
}

Entity FindByTag(std::string_view tag) {
    GameHost* host = CurrentHost("FindByTag");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    if (world == nullptr || tag.empty()) {
        return {};
    }
    for (const RuntimeObjectHandle handle : world->FindObjectsByTag(tag)) {
        if (host->IsEntityAlive(handle.ToValue())) {
            return SdkAccess::MakeEntity(handle.ToValue());
        }
    }
    return {};
}

uint32_t FindAllByTag(std::string_view tag, std::span<Entity> out) {
    GameHost* host = CurrentHost("FindAllByTag");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    if (world == nullptr || tag.empty()) {
        return 0u;
    }
    uint32_t written = 0u;
    for (const RuntimeObjectHandle handle : world->FindObjectsByTag(tag)) {
        if (written >= out.size()) {
            break;
        }
        if (host->IsEntityAlive(handle.ToValue())) {
            out[written++] = SdkAccess::MakeEntity(handle.ToValue());
        }
    }
    return written;
}

// ------------------------------------------------------------------------------------------------
// 購読と時間の予約の控え
// ------------------------------------------------------------------------------------------------
void Subscription::Cancel() {
    if (id_ != 0u) {
        detail::CancelSubscriptionRaw(id_);
        id_ = 0u;
    }
}

void Timer::Cancel() {
    if (id_ != 0u) {
        detail::CancelTimerRaw(id_);
        id_ = 0u;
    }
}

bool Timer::IsActive() const { return id_ != 0u && detail::IsTimerActiveRaw(id_); }

namespace detail {

void EmitEventRaw(const EventTypeDesc& type, const void* event, OwnerKind ownerKind, void* owner, uint64_t to,
                  bool directed) {
    GameHost* host = CurrentHost("Emit/Send");
    if (host == nullptr) {
        return;
    }
    const uint64_t target = directed ? host->ResolveEntity(to) : 0u;
    // 出したのがシステムなら、その型名を流水に出す。
    const std::string_view senderSystem =
        ownerKind == OwnerKind::System && owner != nullptr
            ? std::string_view(static_cast<GAME::GameSystemAdapter*>(owner)->GetType().systemId)
            : std::string_view{};
    if (directed && target == 0u) {
        host->Events().RecordDropped(type, host->EntityOf(ownerKind, owner), to, true, host->Frame().frameIndex,
                                     GAME::EventOutcome::DroppedDeadTarget, senderSystem);
        return;
    }
    const uint64_t from = host->EntityOf(ownerKind, owner);
    if (host->Events().Emit(type, event, from, target, directed, host->Frame().frameIndex, senderSystem)) {
        GAME::ForwardSignal(*host, type, event, from);
    }
}

uint64_t SubscribeRaw(const EventTypeDesc& type, OwnerKind ownerKind, void* owner, GameCallback callback) {
    GameHost* host = owner != nullptr ? CurrentHost("On") : nullptr;
    if (host == nullptr) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
        return 0u;
    }
    int order = 0;
    if (ownerKind == OwnerKind::System) {
        order = static_cast<GAME::GameSystemAdapter*>(owner)->GetType().order;
    }
    return host->Events().Subscribe(type, ownerKind, owner, host->EntityOf(ownerKind, owner), order, callback);
}

void CancelSubscriptionRaw(uint64_t subscription) {
    if (GameHost* host = CurrentHost("Subscription::Cancel")) {
        if ((subscription & GameHost::kAnimSubscriptionTag) != 0u) {
            host->CancelAnimEvent(subscription); // Anim::OnEvent の購読
        } else {
            host->Events().Cancel(subscription);
        }
    }
}

uint64_t StartTimerRaw(OwnerKind ownerKind, void* owner, float seconds, bool repeat, GameCallback callback) {
    GameHost* host = owner != nullptr ? CurrentHost("After/Every") : nullptr;
    if (host == nullptr) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
        return 0u;
    }
    return host->StartTimer(ownerKind, owner, seconds, repeat, callback);
}

void CancelTimerRaw(uint64_t timer) {
    if (GameHost* host = CurrentHost("Timer::Cancel")) {
        host->CancelTimer(timer);
    }
}

bool IsTimerActiveRaw(uint64_t timer) {
    GameHost* host = CurrentHost("Timer::IsActive");
    return host != nullptr && host->IsTimerActive(timer);
}

Component* FindComponentRaw(uint64_t entity, const void* typeToken) {
    GameHost* host = entity != 0u ? CurrentHost("Entity::Get") : nullptr;
    return host != nullptr ? host->FindComponent(entity, typeToken) : nullptr;
}

Component* AddComponentRaw(uint64_t entity, const void* typeToken) {
    GameHost* host = entity != 0u ? CurrentHost("Entity::Add") : nullptr;
    return host != nullptr ? host->AddComponent(entity, typeToken) : nullptr;
}

Component* FirstComponentRaw(const void* typeToken) {
    GameHost* host = CurrentHost("First / FindComponent");
    return host != nullptr ? host->FirstComponent(typeToken) : nullptr;
}

uint32_t CountComponentsRaw(const void* typeToken) {
    GameHost* host = CurrentHost("Count");
    return host != nullptr ? host->CountComponents(typeToken) : 0u;
}

uint32_t VisitComponentsRaw(const void* typeToken, void* context, VisitComponentFn visit) {
    GameHost* host = CurrentHost("Each / ForEach");
    return host != nullptr ? host->VisitComponents(typeToken, context, visit) : 0u;
}

uint64_t EntityToSceneObjectId(uint64_t entity) {
    if (entity == 0u) {
        return 0u;
    }
    if ((entity & kSceneObjectIdTag) != 0u) {
        return entity & ~kSceneObjectIdTag;
    }
    const GAME::GameCallScope* scope = GAME::CurrentCallScope();
    GameHost* host = scope != nullptr ? scope->host : nullptr;
    const GameObject* object = host != nullptr ? host->ResolveObject(entity) : nullptr;
    return object != nullptr ? object->GetDocumentId().value : 0u;
}

uint64_t EntityFromSceneObjectId(uint64_t sceneObjectId) {
    return sceneObjectId != 0u ? (sceneObjectId | kSceneObjectIdTag) : 0u;
}

} // namespace detail

} // namespace HIKARI

namespace HIKARI::GAME {
namespace {
// FIELD の Entity を読んだ直後の値：場面の物体 ID に印を付けた物。使う時に実行中の手綱へ引く。
constexpr uint64_t kSceneObjectIdTag = 1ull << 63u;
} // namespace

// ------------------------------------------------------------------------------------------------
// 物体と部品
// ------------------------------------------------------------------------------------------------
uint64_t GameHost::ResolveEntity(uint64_t entity) const noexcept {
    if ((entity & kSceneObjectIdTag) == 0u || world_ == nullptr) {
        return entity;
    }
    const GameObject* object = world_->FindObject(SceneObjectId{entity & ~kSceneObjectIdTag});
    return object != nullptr ? object->GetRuntimeHandle().ToValue() : 0u;
}

GameObject* GameHost::ResolveObject(uint64_t entity) const noexcept {
    const uint64_t resolved = ResolveEntity(entity);
    return world_ != nullptr && resolved != 0u ? world_->FindObject(RuntimeObjectHandle::FromValue(resolved)) : nullptr;
}

bool GameHost::IsEntityAlive(uint64_t entity) const noexcept {
    const uint64_t resolved = ResolveEntity(entity);
    return resolved != 0u && ResolveObject(resolved) != nullptr && !destroyRequested_.contains(resolved);
}

void GameHost::RequestDestroy(uint64_t entity) {
    const uint64_t resolved = ResolveEntity(entity);
    if (ResolveObject(resolved) == nullptr) {
        return;
    }
    if (destroyRequested_.insert(resolved).second) {
        destroyRequests_.push_back(resolved);
    }
}

void GameHost::RequestDestroyAfter(uint64_t entity, float seconds) {
    const uint64_t resolved = ResolveEntity(entity);
    if (ResolveObject(resolved) != nullptr) {
        delayedDestroys_.push_back(DelayedDestroy{resolved, (std::max)(seconds, 0.0f)});
    }
}

Component* GameHost::FindComponent(uint64_t entity, const void* token) const noexcept {
    const uint64_t resolved = ResolveEntity(entity);
    GameObject* object = ResolveObject(resolved);
    if (object == nullptr || destroyRequested_.contains(resolved)) {
        return nullptr;
    }
    for (const auto& component : object->GetComponents()) {
        const auto* adapter = dynamic_cast<const GameComponentAdapter*>(component.get());
        if (adapter != nullptr && adapter->GetType().token == token) {
            return adapter->GetComponent();
        }
    }
    return nullptr;
}

Component* GameHost::AddComponent(uint64_t entity, const void* token) {
    const uint64_t resolved = ResolveEntity(entity);
    GameObject* object = ResolveObject(resolved);
    const ComponentRegistry* registry = world_ != nullptr ? world_->GetComponentRegistry() : nullptr;
    if (object == nullptr || registry == nullptr || destroyRequested_.contains(resolved)) {
        return nullptr;
    }
    for (const ComponentTypeInfo* info : registry->GetTypeInfos()) {
        if (info == nullptr || info->gameProjectTypeToken != token || !info->factory) {
            continue;
        }
        std::unique_ptr<IComponent> created = info->factory();
        if (created == nullptr) {
            return nullptr;
        }
        IComponent* added = object->AddComponentInstance(std::move(created), info->typeId);
        const auto* adapter = dynamic_cast<const GameComponentAdapter*>(added);
        return adapter != nullptr ? adapter->GetComponent() : nullptr;
    }
    return nullptr;
}

Component* GameHost::FirstComponent(const void* token) const noexcept {
    const Bucket* bucket = FindBucket(token);
    if (bucket == nullptr) {
        return nullptr;
    }
    for (const GameComponentAdapter* adapter : bucket->members) {
        if (adapter != nullptr && adapter->host == this && !destroyRequested_.contains(adapter->entity)) {
            return adapter->GetComponent();
        }
    }
    return nullptr;
}

uint32_t GameHost::CountComponents(const void* token) const noexcept {
    const Bucket* bucket = FindBucket(token);
    if (bucket == nullptr) {
        return 0u;
    }
    return static_cast<uint32_t>(
        std::count_if(bucket->members.begin(), bucket->members.end(), [this](const GameComponentAdapter* adapter) {
            return adapter != nullptr && adapter->host == this && !destroyRequested_.contains(adapter->entity);
        }));
}

uint32_t GameHost::VisitComponents(const void* token, void* context, detail::VisitComponentFn visit) {
    Bucket* bucket = FindBucket(token);
    if (bucket == nullptr || visit == nullptr) {
        return 0u;
    }
    uint32_t visited = 0u;
    ++iterating_;
    const size_t count = bucket->members.size();
    for (size_t index = 0u; index < count; ++index) {
        GameComponentAdapter* adapter = bucket->members[index];
        if (adapter == nullptr || adapter->host != this || destroyRequested_.contains(adapter->entity)) {
            continue;
        }
        ++visited;
        if (!visit(context, adapter->entity, adapter->GetComponent())) {
            break;
        }
    }
    --iterating_;
    CompactBuckets();
    return visited;
}

uint64_t GameHost::StoreVfxHandle(uint64_t playbackNamespace, uint64_t slotGeneration) {
    const uint64_t id = nextVfxHandleId_++;
    vfxHandles_.emplace(id, std::make_pair(playbackNamespace, slotGeneration));
    return id;
}

bool GameHost::FindVfxHandle(uint64_t id, uint64_t& outNamespace, uint64_t& outSlotGeneration) const noexcept {
    const auto found = vfxHandles_.find(id);
    if (found == vfxHandles_.end()) {
        return false;
    }
    outNamespace = found->second.first;
    outSlotGeneration = found->second.second;
    return true;
}

void GameHost::TrackPrefabRequest(uint64_t request) {
    if (request != 0u) {
        prefabRequests_.push_back(request);
    }
}

uint64_t GameHost::MotionTickIndex() const noexcept { return inFixedStep_ ? lastFixedTick_ : lastFixedTick_ + 1u; }

uint64_t GameHost::EntityOf(detail::OwnerKind kind, void* owner) const noexcept {
    return kind == detail::OwnerKind::Component && owner != nullptr ? static_cast<GameComponentAdapter*>(owner)->entity
                                                                    : 0u;
}

} // namespace HIKARI::GAME
