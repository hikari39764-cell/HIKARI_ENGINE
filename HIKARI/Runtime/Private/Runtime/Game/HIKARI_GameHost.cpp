#include "Runtime/Game/HIKARI_GameHost.h"
#include "Runtime/Game/HIKARI_GameDiagnostics.h"
#include "Runtime/Game/HIKARI_GameLayer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <type_traits>
#include <string>
#include <utility>

#include "Core/HIKARI_Logger.h"
#include "Physics/HIKARI_PhysicsTypes.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_SystemScheduler.h"
#include "Scene/HIKARI_World.h"
#include "Scene/HIKARI_WorldCommands.h"
#include "Scene/HIKARI_WorldServiceRegistry.h"

namespace HIKARI::GAME {
namespace {

thread_local const GameCallScope* tCurrentScope = nullptr;
template <class F>
struct GuardedInvocation {
    F* function = nullptr;
    GameFault* fault = nullptr;
};

// C++ の例外はここで受ける（SEH は外側の CallWithStructuredGuard が受ける）。
template <class F>
void GuardedThunk(void* context) {
    auto& invocation = *static_cast<GuardedInvocation<F>*>(context);
    try {
        (*invocation.function)();
    } catch (const detail::CheckFailure& failure) {
        *invocation.fault = MakeCheckFault(failure.file, failure.line, failure.expression, failure.message);
    } catch (const std::exception& exception) {
        invocation.fault->kind = GameFault::Kind::Exception;
        invocation.fault->message = std::string("exception: ") + exception.what();
    } catch (...) {
        invocation.fault->kind = GameFault::Kind::Exception;
        invocation.fault->message = "unknown exception";
    }
}

// ゲームの代码を呼ぶ唯一の守り：C++ 例外も SEH（アクセス違反・零除算・スタック溢れ）も受け、stop(fault) を呼ぶ。
template <class Stop, class F>
bool GuardedCall(Stop&& stop, F&& function) {
    using Function = std::remove_reference_t<F>;
    GameFault fault{};
    GuardedInvocation<Function> invocation{&function, &fault};
    const bool returned = CallWithStructuredGuard(&GuardedThunk<Function>, &invocation, fault);
    if (returned && fault.kind == GameFault::Kind::None) {
        return true;
    }
    if (fault.kind == GameFault::Kind::Structured) {
        ResolveFaultLocation(fault);
    }
    stop(fault);
    return false;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// 呼び出しの場
// ------------------------------------------------------------------------------------------------
GameCallScopeGuard::GameCallScopeGuard(const GameCallScope& scope) noexcept : scope_(scope), previous_(tCurrentScope) {
    tCurrentScope = &scope_;
}

GameCallScopeGuard::~GameCallScopeGuard() { tCurrentScope = previous_; }

const GameCallScope* CurrentCallScope() noexcept { return tCurrentScope; }

GameHost* FindGameHost(World& world) noexcept {
    try {
        return world.Services().Find<GameHost>();
    } catch (...) {
        return nullptr;
    }
}

LegacyCallScope::LegacyCallScope(World& world, const char* callback) noexcept
    : guard_(GameCallScope{FindGameHost(world), nullptr, nullptr, callback}) {}

GameHost* CurrentHost(const char* service) noexcept {
    if (tCurrentScope != nullptr && tCurrentScope->host != nullptr) {
        return tCurrentScope->host;
    }
    static std::atomic_bool reported{false};
    if (!reported.exchange(true)) {
        HIKARI_LOG_WARN(std::string("[Game] ") + (service != nullptr ? service : "a game service") +
                        " was called outside a game callback and returned a default value "
                        "(this warning is shown once)");
    }
    return nullptr;
}

// ------------------------------------------------------------------------------------------------
// 器
// ------------------------------------------------------------------------------------------------
GameComponentAdapter::GameComponentAdapter(std::shared_ptr<const GameComponentType> type, Component* component) noexcept
    : type_(std::move(type)), component_(component) {}

GameComponentAdapter::~GameComponentAdapter() {
    if (host != nullptr) {
        host->DetachComponent(*this);
    }
    if (component_ != nullptr && type_ != nullptr && type_->destroy != nullptr) {
        type_->destroy(component_);
    }
    component_ = nullptr;
}

std::string_view GameComponentAdapter::GetTypeName() const { return type_->typeName; }

void GameComponentAdapter::OnAttach() {
    GameObject* owner = GetOwner();
    World* world = owner != nullptr ? owner->GetWorld() : nullptr;
    GameHost* gameHost = world != nullptr ? world->Services().Find<GameHost>() : nullptr;
    if (gameHost != nullptr && component_ != nullptr) {
        gameHost->AttachComponent(*this);
    }
}

void GameComponentAdapter::OnDetach() {
    if (host != nullptr) {
        host->DetachComponent(*this);
    }
}

bool GameComponentAdapter::Describe(PropertyFieldsMode mode, const nlohmann::json* load, nlohmann::json* save,
                                    IInspectorBuilder* inspector, bool watch) const {
    if (component_ == nullptr || type_->describe == nullptr) {
        return false;
    }
    PropertyFields fields = PROJECT::MakeGamePropertyFields(mode, load, save, inspector, watch);
    // 世界に付いている間は場を設定する（Entity の項目が物体 ID へ戻せる、STATE の表示が名前を引ける）。
    const GameCallScope scope{host, const_cast<GameComponentAdapter*>(this), nullptr, "Fields"};
    const GameCallScope* outer = host != nullptr ? &scope : CurrentCallScope();
    GameCallScopeGuard guard(outer != nullptr ? *outer : GameCallScope{});
    return GuardedCall(
        [this](const GameFault& fault) {
            HIKARI_LOG_ERROR("[Game] " + type_->typeName + " fields failed: " + DescribeFault(fault));
        },
        [&]() { type_->describe(fields, component_); });
}

void GameComponentAdapter::Serialize(nlohmann::json& out) const {
    out = nlohmann::json::object();
    (void)Describe(PropertyFieldsMode::Save, nullptr, &out, nullptr, false);
}

void GameComponentAdapter::Deserialize(const nlohmann::json& in) {
    std::string diagnostic{};
    (void)TryDeserialize(in, diagnostic);
}

bool GameComponentAdapter::TryDeserialize(const nlohmann::json& in, std::string& outDiagnostic) {
    const bool loaded = Describe(PropertyFieldsMode::Load, &in, nullptr, nullptr, false);
    outDiagnostic = loaded ? std::string{} : "game component fields could not be read; see the engine log";
    return loaded;
}

void GameComponentAdapter::BuildInspector(IInspectorBuilder& builder) {
    (void)Describe(PropertyFieldsMode::Inspect, nullptr, nullptr, &builder, host != nullptr && host->IsPlayActive());
}

GameSystemAdapter::GameSystemAdapter(std::shared_ptr<const GameSystemType> type, System* system) noexcept
    : type_(std::move(type)), system_(system) {}

GameSystemAdapter::~GameSystemAdapter() {
    if (host != nullptr) {
        host->DetachSystem(*this);
    }
    if (system_ != nullptr && type_ != nullptr && type_->destroy != nullptr) {
        type_->destroy(system_);
    }
    system_ = nullptr;
}

std::string_view GameSystemAdapter::GetName() const { return type_->systemId; }

void GameSystemAdapter::OnWorldAttached(World& world) {
    if (GameHost* gameHost = world.Services().Find<GameHost>(); gameHost != nullptr && system_ != nullptr) {
        gameHost->AttachSystem(*this);
    }
}

void GameSystemAdapter::OnWorldDetached(World&) {
    if (host != nullptr) {
        host->DetachSystem(*this);
    }
}

// ------------------------------------------------------------------------------------------------
// GameHost
// ------------------------------------------------------------------------------------------------
GameHost::GameHost() { events_.BindHost(this); }

GameHost::~GameHost() { Reset(); }

template <class F>
bool GameHost::InvokeComponent(GameComponentAdapter& adapter, const char* callback, F&& function) {
    Component* component = adapter.GetComponent();
    if (component == nullptr || SdkAccess::StoppedOf(*component)) {
        return false;
    }
    GameCallScopeGuard scope(GameCallScope{this, &adapter, nullptr, callback});
    ++stats_.componentCallbacks;
    const auto started = std::chrono::steady_clock::now();
    const bool succeeded = GuardedCall([&](const GameFault& fault) { StopComponent(adapter, callback, fault); },
                                       std::forward<F>(function));
    AddTiming(&adapter.GetType(), adapter.GetType().typeName,
              std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    return succeeded;
}

template <class F>
bool GameHost::InvokeSystem(GameSystemAdapter& adapter, const char* callback, F&& function) {
    System* system = adapter.GetSystem();
    if (system == nullptr || SdkAccess::StoppedOf(*system)) {
        return false;
    }
    GameCallScopeGuard scope(GameCallScope{this, nullptr, &adapter, callback});
    const auto started = std::chrono::steady_clock::now();
    const bool succeeded =
        GuardedCall([&](const GameFault& fault) { StopSystem(adapter, callback, fault); }, std::forward<F>(function));
    AddTiming(&adapter.GetType(), adapter.GetType().systemId,
              std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    return succeeded;
}

void GameHost::AddTiming(const void* type, const std::string& typeName, double seconds) noexcept {
    if (!playActive_) {
        return;
    }
    try {
        GameTypeTiming& timing = timings_[type];
        if (timing.typeName.empty()) {
            timing.typeName = typeName;
        }
        timing.seconds += seconds;
        ++timing.calls;
    } catch (...) {
    }
}

std::vector<GameTypeTiming> GameHost::GetTypeTimings() const {
    std::vector<GameTypeTiming> timings{};
    timings.reserve(timings_.size());
    for (const auto& [type, timing] : timings_) {
        timings.push_back(timing);
    }
    std::sort(timings.begin(), timings.end(),
              [](const GameTypeTiming& left, const GameTypeTiming& right) { return left.seconds > right.seconds; });
    return timings;
}

bool GameHost::InvokeOwnerRaw(detail::OwnerKind kind, void* owner, const char* callback, void (*thunk)(void* context),
                              void* context) {
    if (owner == nullptr || thunk == nullptr) {
        return false;
    }
    if (kind == detail::OwnerKind::Component) {
        return InvokeComponent(*static_cast<GameComponentAdapter*>(owner), callback,
                               [thunk, context]() { thunk(context); });
    }
    if (kind == detail::OwnerKind::System) {
        return InvokeSystem(*static_cast<GameSystemAdapter*>(owner), callback, [thunk, context]() { thunk(context); });
    }
    return false;
}

void GameHost::ReportFailure(GameFaultRecord record) noexcept {
    try {
        // 問題一覧（play.run と無頭実行の problems は Logger の Warn 以上を読む）と同じ文面：物体/型、回呼、場所、理由。
        std::string text = "[Game] ";
        text += record.object.empty() ? record.owner : record.object + "/" + record.owner;
        text += " stopped in " + record.callback;
        if (!record.location.empty()) {
            text += " at " + record.location;
        }
        if (!record.function.empty()) {
            text += " (" + record.function + ")";
        }
        text += ", frame " + std::to_string(record.frame) + ": " + record.reason +
                ". Other components keep running; restart Play to run it again.";
        HIKARI_LOG_ERROR(text);
        constexpr size_t kMaxFaults = 256u;
        if (faults_.size() < kMaxFaults) {
            faults_.push_back(std::move(record));
        }
    } catch (...) {
    }
}

void GameHost::StopComponent(GameComponentAdapter& adapter, std::string_view callback,
                             const GameFault& fault) noexcept {
    Component* component = adapter.GetComponent();
    if (component == nullptr || SdkAccess::StoppedOf(*component)) {
        return;
    }
    SdkAccess::StoppedOf(*component) = true;
    ++stats_.stoppedComponents;
    ReleaseOwner(&adapter);
    try {
        GameFaultRecord record{};
        const GameObject* owner = adapter.GetOwner();
        record.object = owner != nullptr ? owner->GetName() : std::string("(no object)");
        record.owner = adapter.GetType().typeName;
        record.callback = std::string(callback);
        record.location = FaultLocation(fault);
        record.function = fault.function;
        record.reason = fault.message;
        record.frame = frame_.frameIndex;
        record.entity = adapter.entity;
        ReportFailure(std::move(record));
    } catch (...) {
    }
}

void GameHost::StopSystem(GameSystemAdapter& adapter, std::string_view callback, const GameFault& fault) noexcept {
    System* system = adapter.GetSystem();
    if (system == nullptr || SdkAccess::StoppedOf(*system)) {
        return;
    }
    SdkAccess::StoppedOf(*system) = true;
    ++stats_.stoppedSystems;
    ReleaseOwner(&adapter);
    try {
        GameFaultRecord record{};
        record.owner = adapter.GetType().systemId;
        record.callback = std::string(callback);
        record.location = FaultLocation(fault);
        record.function = fault.function;
        record.reason = fault.message;
        record.frame = frame_.frameIndex;
        record.system = true;
        ReportFailure(std::move(record));
    } catch (...) {
    }
}

void GameHost::ReleaseOwner(void* owner) noexcept {
    events_.CancelOwner(owner);
    for (TimerRecord& timer : timers_) {
        if (timer.owner == owner) {
            timer.active = false;
        }
    }
    CollectTimers();
    // 持ち主の協程は待っている所で壊す（走っている物は止まった所で壊す）。動画の印の購読も外す。
    CancelTasksOf(owner);
    for (const std::unique_ptr<AnimListener>& listener : animListeners_) {
        if (listener->owner == owner) {
            listener->active = false;
        }
    }
}

bool GameHost::IsComponentRunnable(const GameComponentAdapter& adapter) const noexcept {
    const Component* component = adapter.GetComponent();
    return adapter.host == this && adapter.started && component != nullptr && !component->IsStopped() &&
           (playActive_ || adapter.GetType().runIn == RunIn::PlayAndEditor) &&
           !destroyRequested_.contains(adapter.entity);
}

bool GameHost::IsSystemRunnable(const GameSystemAdapter& adapter) const noexcept {
    const System* system = adapter.GetSystem();
    return adapter.host == this && adapter.started && system != nullptr && !system->IsStopped() &&
           (playActive_ || adapter.GetType().runIn == RunIn::PlayAndEditor);
}

GameHost::Bucket* GameHost::FindBucket(const void* token) const noexcept {
    const auto found = bucketByToken_.find(token);
    return found != bucketByToken_.end() ? found->second : nullptr;
}

void GameHost::AttachComponent(GameComponentAdapter& adapter) {
    if (adapter.host == this) {
        return;
    }
    Component* component = adapter.GetComponent();
    GameObject* owner = adapter.GetOwner();
    adapter.host = this;
    adapter.started = false;
    adapter.entity = owner != nullptr ? owner->GetRuntimeHandle().ToValue() : 0u;
    SdkAccess::SelfOf(*component) = SdkAccess::MakeEntity(adapter.entity);
    SdkAccess::HostOf(*component) = &adapter;
    SdkAccess::StoppedOf(*component) = false;

    const GameComponentType& type = adapter.GetType();
    Bucket* bucket = FindBucket(type.token);
    if (bucket == nullptr) {
        auto created = std::make_unique<Bucket>();
        created->token = type.token;
        created->typeName = type.typeName;
        created->callbacks = type.callbacks;
        created->runIn = type.runIn;
        bucket = created.get();
        buckets_.push_back(std::move(created));
        bucketByToken_.emplace(type.token, bucket);
    }
    bucket->members.push_back(&adapter);
    pendingStarts_.push_back(&adapter);
}

void GameHost::DetachComponent(GameComponentAdapter& adapter) noexcept {
    if (adapter.host != this) {
        return;
    }
    Component* component = adapter.GetComponent();
    if (adapter.started && component != nullptr && !SdkAccess::StoppedOf(*component) &&
        (adapter.GetType().callbacks & detail::kComponentOnDestroy) != 0u) {
        try {
            (void)InvokeComponent(adapter, "OnDestroy", [component]() { component->OnDestroy(); });
        } catch (...) {
        }
    }
    ReleaseOwner(&adapter);
    std::replace(pendingStarts_.begin(), pendingStarts_.end(), &adapter, static_cast<GameComponentAdapter*>(nullptr));
    if (Bucket* bucket = FindBucket(adapter.GetType().token)) {
        const auto found = std::find(bucket->members.begin(), bucket->members.end(), &adapter);
        if (found != bucket->members.end()) {
            if (iterating_ != 0u) {
                *found = nullptr;
                bucket->hasHoles = true;
            } else {
                bucket->members.erase(found);
            }
        }
    }
    if (component != nullptr) {
        SdkAccess::HostOf(*component) = nullptr;
    }
    adapter.host = nullptr;
    adapter.started = false;
}

void GameHost::AttachSystem(GameSystemAdapter& adapter) {
    if (adapter.host == this) {
        return;
    }
    adapter.host = this;
    adapter.started = false;
    SdkAccess::HostOf(*adapter.GetSystem()) = &adapter;
    SdkAccess::StoppedOf(*adapter.GetSystem()) = false;
    const auto position = std::upper_bound(systems_.begin(), systems_.end(), adapter.GetType().order,
                                           [](int order, const GameSystemAdapter* system) {
                                               return system != nullptr && order < system->GetType().order;
                                           });
    systems_.insert(position, &adapter);
    pendingSystemStarts_.push_back(&adapter);
}

void GameHost::DetachSystem(GameSystemAdapter& adapter) noexcept {
    if (adapter.host != this) {
        return;
    }
    System* system = adapter.GetSystem();
    if (adapter.started && system != nullptr && !SdkAccess::StoppedOf(*system) &&
        (adapter.GetType().callbacks & detail::kSystemOnDestroy) != 0u) {
        try {
            (void)InvokeSystem(adapter, "OnDestroy", [system]() { system->OnDestroy(); });
        } catch (...) {
        }
    }
    ReleaseOwner(&adapter);
    std::replace(pendingSystemStarts_.begin(), pendingSystemStarts_.end(), &adapter,
                 static_cast<GameSystemAdapter*>(nullptr));
    const auto found = std::find(systems_.begin(), systems_.end(), &adapter);
    if (found != systems_.end()) {
        if (iterating_ != 0u) {
            *found = nullptr;
        } else {
            systems_.erase(found);
        }
    }
    if (system != nullptr) {
        SdkAccess::HostOf(*system) = nullptr;
    }
    adapter.host = nullptr;
    adapter.started = false;
}

void GameHost::CompactBuckets() noexcept {
    if (iterating_ != 0u) {
        return;
    }
    for (const std::unique_ptr<Bucket>& bucket : buckets_) {
        if (bucket->hasHoles) {
            std::erase(bucket->members, static_cast<GameComponentAdapter*>(nullptr));
            bucket->hasHoles = false;
        }
    }
    std::erase(systems_, static_cast<GameSystemAdapter*>(nullptr));
}

void GameHost::ProcessStarts() {
    ++iterating_;
    // システムを先に（場面の部品の OnStart が出したイベントをシステムが受けられる）。OnStart の中で増えた分は次の回。
    const size_t systemCount = pendingSystemStarts_.size();
    for (size_t index = 0u; index < systemCount; ++index) {
        GameSystemAdapter* adapter = pendingSystemStarts_[index];
        if (adapter == nullptr || adapter->host != this ||
            (!playActive_ && adapter->GetType().runIn != RunIn::PlayAndEditor)) {
            continue;
        }
        pendingSystemStarts_[index] = nullptr;
        adapter->started = true;
        if ((adapter->GetType().callbacks & detail::kSystemOnStart) != 0u) {
            System* system = adapter->GetSystem();
            (void)InvokeSystem(*adapter, "OnStart", [system]() { system->OnStart(); });
        }
    }
    const size_t componentCount = pendingStarts_.size();
    for (size_t index = 0u; index < componentCount; ++index) {
        GameComponentAdapter* adapter = pendingStarts_[index];
        if (adapter == nullptr || adapter->host != this ||
            (!playActive_ && adapter->GetType().runIn != RunIn::PlayAndEditor)) {
            continue;
        }
        pendingStarts_[index] = nullptr;
        adapter->started = true;
        if ((adapter->GetType().callbacks & detail::kComponentOnStart) != 0u) {
            Component* component = adapter->GetComponent();
            (void)InvokeComponent(*adapter, "OnStart", [component]() { component->OnStart(); });
        }
    }
    --iterating_;
    std::erase(pendingSystemStarts_, static_cast<GameSystemAdapter*>(nullptr));
    std::erase(pendingStarts_, static_cast<GameComponentAdapter*>(nullptr));
    CompactBuckets();
}

template <class Callback>
void GameHost::ForEachRunnable(uint32_t callbackBit, Callback&& callback) {
    ++iterating_;
    const size_t bucketCount = buckets_.size();
    for (size_t bucketIndex = 0u; bucketIndex < bucketCount; ++bucketIndex) {
        Bucket& bucket = *buckets_[bucketIndex];
        if ((bucket.callbacks & callbackBit) == 0u) {
            continue;
        }
        const size_t memberCount = bucket.members.size();
        for (size_t index = 0u; index < memberCount; ++index) {
            GameComponentAdapter* adapter = buckets_[bucketIndex]->members[index];
            if (adapter != nullptr && IsComponentRunnable(*adapter)) {
                callback(*adapter);
            }
        }
    }
    --iterating_;
    CompactBuckets();
}

void GameHost::BeginFrame(const FrameContext& frame, bool playActive) {
    if (playActive && !playActive_) {
        playSeconds_ = 0.0;
        random_ = Random{};
        // Play を始め直した：止まった物の記録と時間の集計は新しく始める。
        faults_.clear();
        timings_.clear();
        timedFrames_ = 0u;
        events_.ClearLog();
    }
    if (playActive) {
        ++timedFrames_;
    }
    if (!playActive && playActive_) {
        // Play が終わった：Params は消え、顿帧・カメラの一跳ね・光りは戻す。
        ClearGameParams(world_);
        ResetFeedback();
        // Play が終わった：場面をまたぐシステムも壊す（OnDestroy）。顿帧の優先度も既定へ。
        DestroySessionSystems();
        hitStopPriority_ = kDefaultHitStopPriority;
    }
    playActive_ = playActive;
    frame_ = frame;
    AgeDebugDraw(frame.unscaledDt);
    if (playActive_ && !sessionSystemsStarted_) {
        StartSessionSystems();
    }
    realSeconds_ += static_cast<double>(frame.unscaledDt);
    uiOrder_ = 0u;
    if (playActive_) {
        SampleGameInputLatches(*this);
        SyncParams();
    }
    ProcessStarts();
}

void GameHost::PreUpdate(const FrameContext& frame) {
    frame_ = frame;
    ++iterating_;
    const size_t count = systems_.size();
    for (size_t index = 0u; index < count; ++index) {
        GameSystemAdapter* adapter = systems_[index];
        if (adapter != nullptr && IsSystemRunnable(*adapter) &&
            (adapter->GetType().callbacks & detail::kSystemPreUpdate) != 0u) {
            System* system = adapter->GetSystem();
            (void)InvokeSystem(*adapter, "PreUpdate", [system, &frame]() { system->PreUpdate(frame.gameDt); });
        }
    }
    --iterating_;
    CompactBuckets();
}

void GameHost::FixedUpdate(const FrameContext& fixedFrame) {
    if (!playActive_) {
        return;
    }
    inFixedStep_ = true;
    fixedFrame_ = fixedFrame;
    inFixedPhase_ = true;
    lastFixedTick_ = fixedFrame.fixedTickIndex;
    fixedDt_ = fixedFrame.fixedDt;
    const float dt = fixedFrame.fixedDt;
    ForEachRunnable(detail::kComponentFixedUpdate, [this, dt](GameComponentAdapter& adapter) {
        Component* component = adapter.GetComponent();
        (void)InvokeComponent(adapter, "FixedUpdate", [component, dt]() { component->FixedUpdate(dt); });
    });
    ++iterating_;
    const size_t count = systems_.size();
    for (size_t index = 0u; index < count; ++index) {
        GameSystemAdapter* adapter = systems_[index];
        if (adapter != nullptr && IsSystemRunnable(*adapter) &&
            (adapter->GetType().callbacks & detail::kSystemFixedUpdate) != 0u) {
            System* system = adapter->GetSystem();
            (void)InvokeSystem(*adapter, "FixedUpdate", [system, dt]() { system->FixedUpdate(dt); });
        }
    }
    --iterating_;
    CompactBuckets();
}

void GameHost::DispatchTriggers(const FrameContext&) {
    if (!playActive_ || world_ == nullptr) {
        inFixedStep_ = false;
        inFixedPhase_ = false;
        return;
    }
    const auto contacts = world_->FixedEvents().Read<PHYSICS::PhysicsContactEvent>();
    const std::vector<PHYSICS::PhysicsContactEvent> events(contacts.begin(), contacts.end());
    const auto dispatch = [this](RuntimeObjectHandle self, RuntimeObjectHandle other, TriggerPhase phase,
                                 const MATH::Vec3& point, const MATH::Vec3& normal) {
        GameObject* object = world_ != nullptr ? world_->FindObject(self) : nullptr;
        if (object == nullptr) {
            return;
        }
        std::vector<GameComponentAdapter*> targets{};
        for (const auto& component : object->GetComponents()) {
            auto* adapter = dynamic_cast<GameComponentAdapter*>(component.get());
            if (adapter != nullptr && (adapter->GetType().callbacks & detail::kComponentOnTrigger) != 0u) {
                targets.push_back(adapter);
            }
        }
        const Trigger trigger{SdkAccess::MakeEntity(other.ToValue()), phase, Vec3{point.x, point.y, point.z},
                              Vec3{normal.x, normal.y, normal.z}};
        for (GameComponentAdapter* adapter : targets) {
            if (adapter->host == this && IsComponentRunnable(*adapter)) {
                Component* component = adapter->GetComponent();
                (void)InvokeComponent(*adapter, "OnTrigger",
                                      [component, &trigger]() { component->OnTrigger(trigger); });
            }
        }
    };
    ++iterating_;
    for (const PHYSICS::PhysicsContactEvent& event : events) {
        if (!event.isTrigger) {
            continue;
        }
        const TriggerPhase phase = event.phase == PHYSICS::PhysicsContactPhase::Begin     ? TriggerPhase::Enter
                                   : event.phase == PHYSICS::PhysicsContactPhase::Persist ? TriggerPhase::Stay
                                                                                          : TriggerPhase::Exit;
        dispatch(event.objectA, event.objectB, phase, event.position, event.normal);
        dispatch(event.objectB, event.objectA, phase, event.position,
                 MATH::Vec3{-event.normal.x, -event.normal.y, -event.normal.z});
    }
    --iterating_;
    CompactBuckets();
    inFixedStep_ = false;
    // WaitFixed の協程（物理を進めた後。ここで出した Physics::Move は次の固定ステップで効く）。
    ResumeTasks(true);
    inFixedPhase_ = false;
    // 固定ステップが Pressed / Released を読み終えた：溜めを空にする。
    for (auto& [action, latch] : inputLatches_) {
        latch = {};
    }
}

void GameHost::Update(const FrameContext& frame) {
    frame_ = frame;
    if (playActive_ && !frame.paused) {
        playSeconds_ += static_cast<double>(frame.gameDt);
    }
    const float dt = frame.gameDt;
    ForEachRunnable(detail::kComponentUpdate, [this, dt](GameComponentAdapter& adapter) {
        Component* component = adapter.GetComponent();
        (void)InvokeComponent(adapter, "Update", [component, dt]() { component->Update(dt); });
    });
    TickTimers(dt);
    // 動画の印の購読 → 協程を続ける（Update の後の決まった所）→ 手応えの一跳ねを出す。
    UpdateAnimListeners();
    ResumeTasks(false);
    UpdateFeedback(frame);
    if (!delayedDestroys_.empty()) {
        for (DelayedDestroy& delayed : delayedDestroys_) {
            delayed.remaining -= dt;
            if (delayed.remaining <= 0.0f) {
                RequestDestroy(delayed.entity);
            }
        }
        std::erase_if(delayedDestroys_, [](const DelayedDestroy& delayed) { return delayed.remaining <= 0.0f; });
    }
}

void GameHost::DeliverEvents() { events_.Deliver(*this); }

void GameHost::PostUpdate(const FrameContext& frame) {
    ++iterating_;
    const size_t count = systems_.size();
    for (size_t index = 0u; index < count; ++index) {
        GameSystemAdapter* adapter = systems_[index];
        if (adapter != nullptr && IsSystemRunnable(*adapter) &&
            (adapter->GetType().callbacks & detail::kSystemPostUpdate) != 0u) {
            System* system = adapter->GetSystem();
            (void)InvokeSystem(*adapter, "PostUpdate", [system, &frame]() { system->PostUpdate(frame.gameDt); });
        }
    }
    --iterating_;
    CompactBuckets();
}

// LateUpdate・PreRender の段：PostUpdate と同じく、動いている（止まっていない）システムのうち、その回呼を書いて、実行順
// （HIKARI_LATE_ORDER）が lateOrder の物を HIKARI_AFTER の順（systems_ の並び）に呼ぶ。出錯は PostUpdate と同じ入口
// （InvokeSystem）で隔離し、耗時にも数える。
void GameHost::RunSystemStage(uint32_t callbackBit, const char* callbackName, const FrameContext& frame,
                              int lateOrder) {
    ++iterating_;
    const size_t count = systems_.size();
    const float dt = frame.gameDt;
    for (size_t index = 0u; index < count; ++index) {
        GameSystemAdapter* adapter = systems_[index];
        if (adapter != nullptr && adapter->GetType().lateOrder == lateOrder && IsSystemRunnable(*adapter) &&
            (adapter->GetType().callbacks & callbackBit) != 0u) {
            System* system = adapter->GetSystem();
            (void)InvokeSystem(*adapter, callbackName, [system, callbackBit, dt]() {
                if (callbackBit == detail::kSystemLateUpdate) {
                    system->LateUpdate(dt);
                } else {
                    system->PreRender(dt);
                }
            });
        }
    }
    --iterating_;
    CompactBuckets();
}

void GameHost::LateUpdateSystems(const FrameContext& frame, int lateOrder) {
    RunSystemStage(detail::kSystemLateUpdate, "LateUpdate", frame, lateOrder);
}

void GameHost::PreRenderSystems(const FrameContext& frame, int lateOrder) {
    RunSystemStage(detail::kSystemPreRender, "PreRender", frame, lateOrder);
}

void GameHost::EndFrame() {
    if (world_ == nullptr) {
        return;
    }
    // 消去 → 世界の命令を流す（湧きの反映、部品の付け外し。消える物体の OnDestroy は外れる時に呼ばれる）→ OnStart。
    for (const uint64_t entity : destroyRequests_) {
        const RuntimeObjectHandle handle = RuntimeObjectHandle::FromValue(entity);
        if (world_->FindObject(handle) != nullptr) {
            (void)world_->SubmitDestroy(handle);
        }
    }
    destroyRequests_.clear();
    (void)world_->FlushQueuedCommands(WorldCommandPhase::FrameEnd);
    std::erase_if(destroyRequested_, [this](uint64_t entity) {
        return world_->FindObject(RuntimeObjectHandle::FromValue(entity)) == nullptr;
    });
    std::erase_if(prefabRequests_,
                  [this](uint64_t request) { return PROJECT::ReleaseFinishedGamePrefabRequest(*world_, request); });
    ProcessStarts();
    CollectTimers();
    CollectTasks();
    // OnStart や協程が出した Debug::Text も含めて、このフレームの UI へ。
    SubmitDebugTexts();
}

bool GameHost::IsSessionOwner(const void* owner) const noexcept {
    if (owner == nullptr) {
        return false;
    }
    for (const std::unique_ptr<GameSystemAdapter>& adapter : sessionSystems_) {
        if (adapter.get() == owner) {
            return true;
        }
    }
    return false;
}

void GameHost::StartSessionSystems() {
    sessionSystemsStarted_ = true;
    if (systemTypes_ == nullptr || world_ == nullptr) {
        return;
    }
    std::vector<std::unique_ptr<GameSystemAdapter>> created{};
    for (const std::string& systemId : systemTypes_->GetTypeNames()) {
        const SystemTypeInfo* info = systemTypes_->Find(systemId);
        if (info == nullptr || !info->sessionPersistent) {
            continue;
        }
        std::unique_ptr<ISystem> system = systemTypes_->Create(systemId, nlohmann::json::object());
        auto* adapter = dynamic_cast<GameSystemAdapter*>(system.get());
        if (adapter == nullptr) {
            HIKARI_LOG_ERROR("[Game] HIKARI_PERSIST system " + systemId + " could not be created");
            continue;
        }
        (void)system.release();
        created.emplace_back(adapter);
    }
    // HIKARI_AFTER を解いた順（登録の順）に並べる。AttachSystem も順で差し込むが、作る順を決めておく。
    std::stable_sort(
        created.begin(), created.end(),
        [](const std::unique_ptr<GameSystemAdapter>& left, const std::unique_ptr<GameSystemAdapter>& right) {
            return left->GetType().order < right->GetType().order;
        });
    for (std::unique_ptr<GameSystemAdapter>& adapter : created) {
        AttachSystem(*adapter);
        sessionSystems_.push_back(std::move(adapter));
    }
}

void GameHost::DestroySessionSystems() noexcept {
    sessionSystemsStarted_ = false;
    // 後から作った物から壊す（OnDestroy は持ち主の場で走り、その持ち物は DetachSystem が外す）。
    while (!sessionSystems_.empty()) {
        std::unique_ptr<GameSystemAdapter> adapter = std::move(sessionSystems_.back());
        sessionSystems_.pop_back();
        try {
            adapter.reset();
        } catch (...) {
        }
    }
}

void GameHost::Reset(bool keepSessionSystems) noexcept {
    if (!keepSessionSystems) {
        // 場面をまたぐシステムは DLL の物：協程・購読・時間の予約を片付ける前に、持ち主の場で OnDestroy して壊す。
        DestroySessionSystems();
    }
    // 協程の枠・動画の印の購読は DLL の物：イベントの購読より先に片付ける（WaitEvent の購読は協程が持つ）。
    ResetTasks(keepSessionSystems);
    ResetFeedback();
    inputLatches_.clear();
    if (keepSessionSystems) {
        // 届く前のイベントは捨てる。残す購読は場面をまたぐシステムの物と、その協程の WaitEvent（ResetTasks が
        // 他の協程の購読を外し終えているので、ここに残る Task の購読は残す協程の物）。
        events_.ClearExcept([this](const GameEventBus::Subscriber& subscriber) {
            return subscriber.kind == detail::OwnerKind::Task || IsSessionOwner(subscriber.owner);
        });
    } else {
        events_.Clear();
    }
    for (TimerRecord& timer : timers_) {
        if (keepSessionSystems && timer.active && IsSessionOwner(timer.owner)) {
            continue;
        }
        if (timer.callback.destroy != nullptr) {
            timer.callback.destroy(timer.callback.context);
        }
        timer.callback = {};
        timer.active = false;
    }
    std::erase_if(timers_, [](const TimerRecord& timer) { return !timer.active; });
    for (const std::unique_ptr<Bucket>& bucket : buckets_) {
        for (GameComponentAdapter* adapter : bucket->members) {
            if (adapter != nullptr && adapter->host == this) {
                if (Component* component = adapter->GetComponent()) {
                    SdkAccess::HostOf(*component) = nullptr;
                }
                adapter->host = nullptr;
                adapter->started = false;
            }
        }
    }
    for (GameSystemAdapter* adapter : systems_) {
        if (adapter != nullptr && adapter->host == this && !(keepSessionSystems && IsSessionOwner(adapter))) {
            if (System* system = adapter->GetSystem()) {
                SdkAccess::HostOf(*system) = nullptr;
            }
            adapter->host = nullptr;
            adapter->started = false;
        }
    }
    buckets_.clear();
    bucketByToken_.clear();
    pendingStarts_.clear();
    std::erase_if(systems_, [this, keepSessionSystems](const GameSystemAdapter* adapter) {
        return !(keepSessionSystems && IsSessionOwner(adapter));
    });
    std::erase_if(pendingSystemStarts_, [this, keepSessionSystems](const GameSystemAdapter* adapter) {
        return !(keepSessionSystems && IsSessionOwner(adapter));
    });
    delayedDestroys_.clear();
    destroyRequests_.clear();
    destroyRequested_.clear();
    prefabRequests_.clear();
    vfxHandles_.clear();
    ClearDebugDraw();
    iterating_ = 0u;
    inFixedStep_ = false;
    if (!keepSessionSystems) {
        playSeconds_ = 0.0;
        random_ = Random{};
        stats_ = {};
    }
}

void GameHost::InvokeSubscriber(const GameEventBus::Subscriber& subscriber, const void* payload,
                                const EventInfo& info) {
    if (subscriber.callback.invoke == nullptr) {
        return;
    }
    if (subscriber.kind == detail::OwnerKind::Component) {
        auto* adapter = static_cast<GameComponentAdapter*>(subscriber.owner);
        if (adapter != nullptr && IsComponentRunnable(*adapter)) {
            (void)InvokeComponent(*adapter, "On<Event>", [&subscriber, payload, &info]() {
                subscriber.callback.invoke(subscriber.callback.context, payload, &info);
            });
        }
    } else if (subscriber.kind == detail::OwnerKind::System) {
        auto* adapter = static_cast<GameSystemAdapter*>(subscriber.owner);
        if (adapter != nullptr && IsSystemRunnable(*adapter)) {
            (void)InvokeSystem(*adapter, "On<Event>", [&subscriber, payload, &info]() {
                subscriber.callback.invoke(subscriber.callback.context, payload, &info);
            });
        }
    } else if (subscriber.kind == detail::OwnerKind::Task) {
        DeliverToTask(subscriber, payload, info);
    }
}

// ------------------------------------------------------------------------------------------------
// 時間の予約
// ------------------------------------------------------------------------------------------------
uint64_t GameHost::StartTimer(detail::OwnerKind kind, void* owner, float seconds, bool repeat,
                              const detail::GameCallback& callback) {
    if (owner == nullptr || callback.invoke == nullptr) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
        return 0u;
    }
    TimerRecord timer{};
    timer.id = nextTimerId_++;
    timer.kind = kind;
    timer.owner = owner;
    timer.interval = (std::max)(seconds, 0.0f);
    timer.remaining = timer.interval;
    timer.repeat = repeat;
    timer.callback = callback;
    try {
        timers_.push_back(timer);
    } catch (...) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
        throw;
    }
    return timer.id;
}

void GameHost::CancelTimer(uint64_t timer) noexcept {
    for (TimerRecord& record : timers_) {
        if (record.id == timer) {
            record.active = false;
        }
    }
    CollectTimers();
}

bool GameHost::IsTimerActive(uint64_t timer) const noexcept {
    return std::any_of(timers_.begin(), timers_.end(),
                       [timer](const TimerRecord& record) { return record.id == timer && record.active; });
}

void GameHost::CollectTimers() noexcept {
    if (iterating_ != 0u) {
        return;
    }
    for (TimerRecord& timer : timers_) {
        if (!timer.active && timer.callback.destroy != nullptr) {
            timer.callback.destroy(timer.callback.context);
            timer.callback = {};
        }
    }
    std::erase_if(timers_, [](const TimerRecord& timer) { return !timer.active; });
}

void GameHost::TickTimers(float dt) {
    ++iterating_;
    const size_t count = timers_.size();
    for (size_t index = 0u; index < count; ++index) {
        if (!timers_[index].active) {
            continue;
        }
        const detail::OwnerKind kind = timers_[index].kind;
        void* owner = timers_[index].owner;
        auto* component = kind == detail::OwnerKind::Component ? static_cast<GameComponentAdapter*>(owner) : nullptr;
        auto* system = kind == detail::OwnerKind::System ? static_cast<GameSystemAdapter*>(owner) : nullptr;
        if ((component != nullptr && !IsComponentRunnable(*component)) ||
            (system != nullptr && !IsSystemRunnable(*system))) {
            continue;
        }
        timers_[index].remaining -= dt;
        for (uint32_t fired = 0u; fired < 8u && timers_[index].active && timers_[index].remaining <= 0.0f; ++fired) {
            const bool repeat = timers_[index].repeat;
            if (repeat) {
                timers_[index].remaining += (std::max)(timers_[index].interval, 1.0e-3f);
            }
            const detail::GameCallback callback = timers_[index].callback;
            const auto invoke = [callback]() { callback.invoke(callback.context, nullptr, nullptr); };
            if (component != nullptr) {
                (void)InvokeComponent(*component, repeat ? "Every" : "After", invoke);
            } else if (system != nullptr) {
                (void)InvokeSystem(*system, repeat ? "Every" : "After", invoke);
            }
            if (!repeat) {
                timers_[index].active = false;
            }
        }
    }
    --iterating_;
    CollectTimers();
}

// ------------------------------------------------------------------------------------------------
// 場面からの入口（HIKARI_GameLayer.h）
// ------------------------------------------------------------------------------------------------
void GameHostDeleter::operator()(GameHost* host) const noexcept { delete host; }

GameHostPtr CreateGameHost() { return GameHostPtr(new GameHost()); }

namespace {

// 予定表の一つのシステム。LateUpdate・PreRender の段が来たら、GameHost の新しい層のシステムのうち、自分の実行順の物へ
// 回す（他の段は何もしない）。持ち主は場面（DocumentSceneRuntimeState）で、GameHost はこの予定表より長く生きる。
class GameLayerPhaseSystem final : public ISystem {
public:
    GameLayerPhaseSystem(GameHost& host, int lateOrder)
        : host_(&host), lateOrder_(lateOrder), name_(GameLayerPhaseSystemId(lateOrder)) {}

    std::string_view GetName() const override { return name_; }
    void LateUpdate(World&, const FrameContext& frame) override { host_->LateUpdateSystems(frame, lateOrder_); }
    void PreRender(World&, const FrameContext& frame) override { host_->PreRenderSystems(frame, lateOrder_); }

private:
    GameHost* host_ = nullptr;
    int lateOrder_ = detail::kDefaultLateOrder;
    std::string name_{};
};

} // namespace

std::string GameLayerPhaseSystemId(int lateOrder) { return "HIKARI.GameLayerPhases." + std::to_string(lateOrder); }

bool InstallGameLayerPhaseSystems(SystemScheduler& scheduler, GameHost& host, const SystemTypeRegistry& systemTypes) {
    // ゲーム層のシステムの型が選んだ実行順を、重ならないように集める（小さい順。入口の足す順は予定表の順に関係しない）。
    std::vector<int> orders{};
    for (const std::string& systemId : systemTypes.GetTypeNames()) {
        const SystemTypeInfo* info = systemTypes.Find(systemId);
        if (info != nullptr && info->gameLateOrder.has_value() &&
            std::find(orders.begin(), orders.end(), *info->gameLateOrder) == orders.end()) {
            orders.push_back(*info->gameLateOrder);
        }
    }
    std::sort(orders.begin(), orders.end());
    bool installed = true;
    for (const int order : orders) {
        installed = scheduler.AddSystem(GameLayerPhaseSystemId(order), order,
                                        std::make_unique<GameLayerPhaseSystem>(host, order)) &&
                    installed;
    }
    return installed;
}

bool RegisterGameHostService(GameHost& host, World& world, WorldServiceRegistry& services) {
    host.BindWorld(&world);
    return services.Register(host);
}

void BindGameAssetDatabase(GameHost& host, const AssetDatabase* database) noexcept { host.BindAssetDatabase(database); }
void BindGameSystemTypes(GameHost& host, const SystemTypeRegistry* registry) noexcept {
    host.BindSystemTypes(registry);
}
void BeginGameFrame(GameHost& host, const FrameContext& frame, bool playActive) { host.BeginFrame(frame, playActive); }
void PreUpdateGame(GameHost& host, const FrameContext& frame) { host.PreUpdate(frame); }
void FixedUpdateGame(GameHost& host, const FrameContext& fixedFrame) { host.FixedUpdate(fixedFrame); }
void DispatchGameTriggers(GameHost& host, const FrameContext& fixedFrame) { host.DispatchTriggers(fixedFrame); }
void UpdateGame(GameHost& host, const FrameContext& frame) { host.Update(frame); }
void DeliverGameEvents(GameHost& host) { host.DeliverEvents(); }
void PostUpdateGame(GameHost& host, const FrameContext& frame) { host.PostUpdate(frame); }
void EndGameFrame(GameHost& host) { host.EndFrame(); }
void SubmitGameDebugDraw(GameHost& host) { host.SubmitDebugStrokes(); }
void ResetGame(GameHost& host, bool keepSessionSystems) noexcept { host.Reset(keepSessionSystems); }

namespace {

const char* OutcomeName(EventOutcome outcome) noexcept {
    return outcome == EventOutcome::Delivered ? "delivered" : "dropped";
}

// 破棄の理由（送達した時は空）。
const char* OutcomeReason(EventOutcome outcome) noexcept {
    switch (outcome) {
    case EventOutcome::Delivered: return "";
    case EventOutcome::DroppedDeadTarget: return "deadTarget";
    case EventOutcome::DroppedDepth: return "depthLimit";
    case EventOutcome::DroppedOverflow: return "frameLimit";
    case EventOutcome::DroppedBadType: return "typeMismatch";
    }
    return "";
}

// 流水を JSON へ。物体名は記録の時に写した物（消えた後でも読める）。entity は今も居る時だけ付ける（選ぶ用）。
nlohmann::json DescribeEventLog(const GameHost& host) {
    std::vector<EventLogEntry> log{};
    host.Events().CopyLog(log);
    nlohmann::json events = nlohmann::json::array();
    for (const EventLogEntry& entry : log) {
        nlohmann::json item = {
            {"frame", entry.frame},
            {"round", entry.depth},
            {"type", std::string(entry.type)},
            {"from", entry.from != 0u ? std::string(entry.fromName) : std::string(entry.fromSystem)},
            {"fromKind", entry.from != 0u ? "object" : (entry.fromSystem.empty() ? "none" : "system")},
            {"to", entry.directed ? std::string(entry.toName) : std::string()},
            {"toKind", entry.directed ? "object" : "broadcast"},
            {"components", entry.components},
            {"systems", entry.systems},
            {"tasks", entry.tasks},
            {"outcome", OutcomeName(entry.outcome)},
            {"reason", OutcomeReason(entry.outcome)}};
        if (entry.from != 0u && host.IsEntityAlive(entry.from)) {
            item["fromEntity"] = entry.from;
        }
        if (entry.directed && entry.to != 0u && host.IsEntityAlive(entry.to)) {
            item["toEntity"] = entry.to;
        }
        events.push_back(std::move(item));
    }
    return events;
}

} // namespace

nlohmann::json DescribeGameRuntime(World& world) {
    const GameHost* host = world.Services().Find<GameHost>();
    if (host == nullptr) {
        return nullptr;
    }
    nlohmann::json stopped = nlohmann::json::array();
    for (const GameFaultRecord& fault : host->GetFaults()) {
        stopped.push_back({{"object", fault.object},
                           {"owner", fault.owner},
                           {"callback", fault.callback},
                           {"location", fault.location},
                           {"function", fault.function},
                           {"reason", fault.reason},
                           {"frame", fault.frame},
                           {"entity", fault.entity},
                           {"system", fault.system}});
    }
    const uint64_t frames = (std::max)(host->GetTimedFrames(), uint64_t{1});
    nlohmann::json timings = nlohmann::json::array();
    for (const GameTypeTiming& timing : host->GetTypeTimings()) {
        timings.push_back({{"type", timing.typeName},
                           {"msPerFrame", timing.seconds * 1000.0 / static_cast<double>(frames)},
                           {"calls", timing.calls}});
    }
    const GameEventBus::Stats& eventStats = host->Events().GetStats();
    return {{"stopped", std::move(stopped)},
            {"timings", std::move(timings)},
            {"frames", host->GetTimedFrames()},
            {"events", DescribeEventLog(*host)},
            {"eventTotals",
             {{"logged", host->Events().GetLoggedTotal()},
              {"delivered", eventStats.delivered},
              {"droppedDeadTarget", eventStats.droppedDeadTarget},
              {"droppedDepth", eventStats.droppedDepth},
              {"droppedOverflow", eventStats.droppedOverflow}}}};
}

} // namespace HIKARI::GAME
