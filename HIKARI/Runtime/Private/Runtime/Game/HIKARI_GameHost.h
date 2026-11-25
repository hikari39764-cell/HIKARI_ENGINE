#pragma once

// 引擎の中では短いマクロ（FIELD / STATE）を使わない（引擎の識別子とぶつけない）。
#if !defined(HIKARI_NO_SHORT_MACROS)
#define HIKARI_NO_SHORT_MACROS
#endif

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <json.hpp>

// 引擎のヘッダーを HIKARI/Game.h より先に読む。引擎の項目表（JSONFIELDS の Range・Group・Color）を using する
// ヘッダーが Game.h の後に来ると、同じ名前が曖昧になる。
#include "HIKARI/Project/FrameContext.h"
#include "Scene/Components/HIKARI_IComponent.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_ISystem.h"
#include "Scene/HIKARI_RuntimeObjectHandle.h"
#include "Scene/HIKARI_SystemTypeRegistry.h"
#include "Scene/HIKARI_World.h"

#include "HIKARI/Game.h"
#include "Runtime/Game/HIKARI_GameEventBus.h"

namespace HIKARI {

class GameObject;
class IInspectorBuilder;
class World;

} // namespace HIKARI

namespace HIKARI::GAME {

class GameHost;

// 登録の時に DLL の記述子から写した型の記録。関数ポインタはモジュールが読まれている間だけ使う
// （登録表と一緒に、モジュールを差し替える前に捨てられる）。
struct GameComponentType {
    std::string typeName{}; // モジュール名.型名
    const void* token = nullptr;
    RunIn runIn = RunIn::Play;
    uint32_t callbacks = 0u;
    Component* (*create)() noexcept = nullptr;
    void (*destroy)(Component* component) noexcept = nullptr;
    void (*describe)(PropertyFields& fields, Component* component) = nullptr;
};

struct GameSystemType {
    std::string systemId{}; // モジュール名.型名
    const void* token = nullptr;
    RunIn runIn = RunIn::Play;
    uint32_t callbacks = 0u;
    int order = 0; // HIKARI_AFTER を解いた後の順
    System* (*create)() noexcept = nullptr;
    void (*destroy)(System* system) noexcept = nullptr;
};

// 物体に付く新しい部品の器。ゲームの Component（DLL が作った物）を持ち、世界への出入りを GameHost へ伝える。
// 保存・読込・検査器は型の describe（FIELD の表）で行う。Update は持たない（GameHost が型ごとにまとめて呼ぶ）。
class GameComponentAdapter final : public IComponent {
public:
    GameComponentAdapter(std::shared_ptr<const GameComponentType> type, Component* component) noexcept;
    ~GameComponentAdapter() override;

    std::string_view GetTypeName() const override;
    void OnAttach() override;
    void OnDetach() override;
    void Serialize(nlohmann::json& out) const override;
    void Deserialize(const nlohmann::json& in) override;
    bool TryDeserialize(const nlohmann::json& in, std::string& outDiagnostic) override;
    void BuildInspector(IInspectorBuilder& builder) override;

    Component* GetComponent() const noexcept { return component_; }
    const GameComponentType& GetType() const noexcept { return *type_; }

    // GameHost の記帳。
    GameHost* host = nullptr;
    uint64_t entity = 0u;
    bool started = false;

private:
    bool Describe(PropertyFieldsMode mode, const nlohmann::json* load, nlohmann::json* save,
                  IInspectorBuilder* inspector, bool watch) const;

    std::shared_ptr<const GameComponentType> type_{};
    Component* component_ = nullptr;
};

// 世界の予定表に入る新しいシステムの器。予定表の段では何もせず、GameHost が段ごとに呼ぶ。
class GameSystemAdapter final : public ISystem {
public:
    GameSystemAdapter(std::shared_ptr<const GameSystemType> type, System* system) noexcept;
    ~GameSystemAdapter() override;

    std::string_view GetName() const override;
    void OnWorldAttached(World& world) override;
    void OnWorldDetached(World& world) override;

    System* GetSystem() const noexcept { return system_; }
    const GameSystemType& GetType() const noexcept { return *type_; }

    GameHost* host = nullptr;
    bool started = false;

private:
    std::shared_ptr<const GameSystemType> type_{};
    System* system_ = nullptr;
};

// 今の呼び出しの場（スレッドごと）。サービスの自由関数はここから世界と持ち主を取る。
struct GameCallScope {
    GameHost* host = nullptr;
    GameComponentAdapter* component = nullptr;
    GameSystemAdapter* system = nullptr;
    const char* callback = "";
};

class GameCallScopeGuard {
public:
    explicit GameCallScopeGuard(const GameCallScope& scope) noexcept;
    ~GameCallScopeGuard();
    GameCallScopeGuard(const GameCallScopeGuard&) = delete;
    GameCallScopeGuard& operator=(const GameCallScopeGuard&) = delete;

private:
    GameCallScope scope_{};
    const GameCallScope* previous_ = nullptr;
};

const GameCallScope* CurrentCallScope() noexcept;
// 回呼の中なら今の世界の GameHost。外なら nullptr（「回呼の外で呼んだ」を一度だけ記録する）。
GameHost* CurrentHost(const char* service) noexcept;

// 世界ごとのゲーム層：新しい部品・システムの登録表、段の呼び出し、イベント、時間の予約、フレーム末の消去と生成。
// 世界のサービスとして登録され、所有者は DocumentSceneRuntimeState。
class GameHost {
public:
    struct Stats {
        uint64_t componentCallbacks = 0u;
        uint32_t stoppedComponents = 0u;
        uint32_t stoppedSystems = 0u;
    };

    GameHost();
    ~GameHost();
    GameHost(const GameHost&) = delete;
    GameHost& operator=(const GameHost&) = delete;

    void BindWorld(World* world) noexcept { world_ = world; }
    World* GetWorld() const noexcept { return world_; }

    // 一フレームの段（DocumentSceneBase::Update の順）。
    void BeginFrame(const FrameContext& frame, bool playActive);
    void PreUpdate(const FrameContext& frame);
    void FixedUpdate(const FrameContext& fixedFrame);
    void DispatchTriggers(const FrameContext& fixedFrame);
    void Update(const FrameContext& frame);
    void DeliverEvents();
    void PostUpdate(const FrameContext& frame);
    void EndFrame();
    // 世界が空になった後（作り直し・場面を出る・モジュールの差し替えの前）：DLL を指す物を全部外す。
    void Reset() noexcept;

    // 器からの出入り。
    void AttachComponent(GameComponentAdapter& adapter);
    void DetachComponent(GameComponentAdapter& adapter) noexcept;
    void AttachSystem(GameSystemAdapter& adapter);
    void DetachSystem(GameSystemAdapter& adapter) noexcept;

    // SDK の入口が使う。
    bool IsPlayActive() const noexcept { return playActive_; }
    bool IsPhysicsFrame() const noexcept { return inFixedStep_; }
    GameObject* ResolveObject(uint64_t entity) const noexcept;
    uint64_t ResolveEntity(uint64_t entity) const noexcept; // 場面の物体 ID の印を実行中の手綱へ
    bool IsEntityAlive(uint64_t entity) const noexcept;
    void RequestDestroy(uint64_t entity);
    void RequestDestroyAfter(uint64_t entity, float seconds);
    Component* FindComponent(uint64_t entity, const void* token) const noexcept;
    Component* AddComponent(uint64_t entity, const void* token);
    Component* FirstComponent(const void* token) const noexcept;
    uint32_t CountComponents(const void* token) const noexcept;
    uint32_t VisitComponents(const void* token, void* context, detail::VisitComponentFn visit);
    uint64_t StartTimer(detail::OwnerKind kind, void* owner, float seconds, bool repeat,
                        const detail::GameCallback& callback);
    void CancelTimer(uint64_t timer) noexcept;
    bool IsTimerActive(uint64_t timer) const noexcept;
    void TrackPrefabRequest(uint64_t request);
    // Vfx::Handle の番号と引擎の再生の手綱の対応（Play を始め直すと空になる）。
    uint64_t StoreVfxHandle(uint64_t playbackNamespace, uint64_t slotGeneration);
    bool FindVfxHandle(uint64_t id, uint64_t& outNamespace, uint64_t& outSlotGeneration) const noexcept;
    GameEventBus& Events() noexcept { return events_; }
    const GameEventBus& Events() const noexcept { return events_; }
    Random& Rand() noexcept { return random_; }
    double Now() const noexcept { return playSeconds_; }
    const FrameContext& Frame() const noexcept { return frame_; }
    float FixedDelta() const noexcept { return fixedDt_; }
    uint64_t MotionTickIndex() const noexcept;
    uint64_t EntityOf(detail::OwnerKind kind, void* owner) const noexcept;
    const Stats& GetStats() const noexcept { return stats_; }

    // 持ち主の回呼を、場を設定し例外を受けて呼ぶ。失敗した持ち主は止める。
    template <class F>
    bool InvokeComponent(GameComponentAdapter& adapter, const char* callback, F&& function);
    template <class F>
    bool InvokeSystem(GameSystemAdapter& adapter, const char* callback, F&& function);
    void InvokeSubscriber(const GameEventBus::Subscriber& subscriber, const void* payload, const EventInfo& info);

private:
    struct Bucket {
        const void* token = nullptr;
        std::string typeName{};
        uint32_t callbacks = 0u;
        RunIn runIn = RunIn::Play;
        std::vector<GameComponentAdapter*> members{};
        bool hasHoles = false;
    };
    struct TimerRecord {
        uint64_t id = 0u;
        detail::OwnerKind kind = detail::OwnerKind::None;
        void* owner = nullptr;
        float interval = 0.0f;
        float remaining = 0.0f;
        bool repeat = false;
        bool active = true;
        detail::GameCallback callback{};
    };
    struct DelayedDestroy {
        uint64_t entity = 0u;
        float remaining = 0.0f;
    };

    bool IsComponentRunnable(const GameComponentAdapter& adapter) const noexcept;
    bool IsSystemRunnable(const GameSystemAdapter& adapter) const noexcept;
    void ProcessStarts();
    void StopComponent(GameComponentAdapter& adapter, std::string_view callback, std::string_view reason) noexcept;
    void StopSystem(GameSystemAdapter& adapter, std::string_view callback, std::string_view reason) noexcept;
    void ReleaseOwner(void* owner) noexcept;
    void CompactBuckets() noexcept;
    void CollectTimers() noexcept;
    void TickTimers(float dt);
    Bucket* FindBucket(const void* token) const noexcept;
    template <class Callback>
    void ForEachRunnable(uint32_t callbackBit, Callback&& callback);
    void ReportFailure(std::string_view owner, std::string_view callback, std::string_view reason) noexcept;

    World* world_ = nullptr;
    FrameContext frame_{};
    bool playActive_ = false;
    bool inFixedStep_ = false;
    uint64_t lastFixedTick_ = 0u;
    float fixedDt_ = 1.0f / 60.0f;
    uint32_t iterating_ = 0u;
    double playSeconds_ = 0.0;
    Random random_{};
    std::vector<std::unique_ptr<Bucket>> buckets_{};
    std::unordered_map<const void*, Bucket*> bucketByToken_{};
    std::vector<GameComponentAdapter*> pendingStarts_{};
    std::vector<GameSystemAdapter*> systems_{};
    std::vector<GameSystemAdapter*> pendingSystemStarts_{};
    std::vector<TimerRecord> timers_{};
    std::vector<DelayedDestroy> delayedDestroys_{};
    std::vector<uint64_t> destroyRequests_{};
    std::unordered_set<uint64_t> destroyRequested_{};
    std::vector<uint64_t> prefabRequests_{};
    std::unordered_map<uint64_t, std::pair<uint64_t, uint64_t>> vfxHandles_{};
    uint64_t nextVfxHandleId_ = 1u;
    uint64_t nextTimerId_ = 1u;
    GameEventBus events_{};
    Stats stats_{};
};

} // namespace HIKARI::GAME
