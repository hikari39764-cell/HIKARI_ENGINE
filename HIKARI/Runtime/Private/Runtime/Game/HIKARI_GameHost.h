#pragma once

// 引擎の中では短いマクロ（FIELD / STATE）を使わない（引擎の識別子とぶつけない）。
#if !defined(HIKARI_NO_SHORT_MACROS)
#define HIKARI_NO_SHORT_MACROS
#endif

#include <cstdint>
#include <functional>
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
#include "Runtime/Game/HIKARI_GameLayer.h"
#include "Runtime/Game/HIKARI_GameFault.h"

namespace HIKARI {

class AssetDatabase;
class GameObject;
class IInspectorBuilder;
class SystemTypeRegistry;
class World;

} // namespace HIKARI

namespace HIKARI::PROJECT {
struct GameAnimationSample;
} // namespace HIKARI::PROJECT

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
    int lateOrder = detail::kDefaultLateOrder; // LateUpdate・PreRender の実行順（HIKARI_LATE_ORDER）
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
    // STATE の行だけを inspector へ出す（Play 中の値。FIELD も渡るが、受け手が描かない。DescribeGameComponentState）。
    bool DescribeState(IInspectorBuilder& inspector) const {
        return Describe(PropertyFieldsMode::Inspect, nullptr, nullptr, &inspector, true);
    }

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

const GameCallScope* CurrentCallScope() noexcept;
// 回呼の中なら今の世界の GameHost。外なら nullptr（「回呼の外で呼んだ」を一度だけ記録する）。
GameHost* CurrentHost(const char* service) noexcept;

// HIKARI_GameServicesBridge.cpp：固定ステップの入力の溜めへ、このフレームの押し・離しを足す（Play 中、BeginFrame）。
void SampleGameInputLatches(GameHost& host);
// HIKARI_GameServicesData.cpp：Params を全部消す（Play の終わり）。world があればその結び付けの値からも外す。
void ClearGameParams(World* world) noexcept;
// HIKARI_GameServicesData.cpp：Signal を結び付けの事件の流れへも出す（目録に同じ名前・載荷なしの宣言がある時だけ入る）。
// from は出した物体の手綱（0 なら来源なし）。
void EmitBindingSignal(World* world, std::string_view name, uint64_t from) noexcept;
// 出されたイベントが Signal なら、結び付けの事件の流れへも出す（Emit / Send と Extend::EmitSignal が共に使う）。
void ForwardSignal(GameHost& host, const detail::EventTypeDesc& type, const void* event, uint64_t from) noexcept;
// 引擎が Signal を出す時の型の記述子（DLL の detail::kEventTypeDesc<Signal> と同じ型 ID・名前・大きさ）。
const detail::EventTypeDesc& SignalEventType() noexcept;

// 動画の再生位置の控え。印（marker）をまたいだかを前回と今回の位置で決める（フレームの速さに依らず一度だけ）。
struct AnimCursor {
    bool valid = false;
    uint64_t clipId = 0u;
    float time = 0.0f;
    float duration = 0.0f;
    bool loop = false;
};
// 前回 → 今回の間に markerTime を通ったか（(前回, 今回] に入る。輪の片は折り返しを含む。片が替わったら [0, 今回]）。
bool CrossedAnimMarker(const AnimCursor& previous, const AnimCursor& current, float markerTime) noexcept;

// 顿帧の重なり：同時に効いている物の中で一番遅い（scale の小さい）物が効き、時間（実時間）が切れたら外れる。
class HitStopStack {
public:
    void Add(float seconds, float scale);
    void Advance(float unscaledDt) noexcept;
    // 今効く強さと残り時間。何も無ければ false。
    bool Current(float& outScale, float& outRemaining) const noexcept;
    bool Empty() const noexcept { return entries_.empty(); }
    void Clear() noexcept { entries_.clear(); }

private:
    struct Entry {
        float scale = 0.0f;
        float remaining = 0.0f;
    };
    std::vector<Entry> entries_{};
};

// ゲーム全体の値（Params）。場面をまたいで残り、Play が終わると消える（引擎の中で一つ）。
struct GameParamValue {
    enum class Kind : uint8_t { Float, Int, Text, Bool, Vec3 };
    Kind kind = Kind::Float;
    float number = 0.0f;
    int integer = 0;
    bool flag = false;
    Vec3 vector{};
    std::string text{};
};

// 出錯で止まった部品・システムの記録（「ゲーム実行」面板と問題一覧。Play を始め直すと空になる）。
struct GameFaultRecord {
    std::string object{};   // 物体名（システムは空）
    std::string owner{};    // 部品・システムの型名（モジュール名.型名）
    std::string callback{}; // 回呼名（Update、OnStart、Task……）
    std::string location{}; // ファイル:行（分からなければモジュール+ずれ）
    std::string function{}; // SEH の起きた関数
    std::string reason{};
    uint64_t frame = 0u;
    uint64_t entity = 0u;
    bool system = false;
};

// Debug::Line / Sphere / Box / Text が覚える一件（世界座標。持続の計時はゲーム層が持つので、物体や部品が消えても残る）。
struct DebugDrawItem {
    enum class Kind : uint8_t { Line, Sphere, Box, Text };
    Kind kind = Kind::Line;
    ::HIKARI::Vec3 a{};  // 線の始点・球と箱の中心・文字の位置
    ::HIKARI::Vec3 b{};  // 線の終点・箱の半分の大きさ
    float radius = 0.0f; // 球の半径
    ::HIKARI::Color color{};
    float remaining = 0.0f; // 出してからの残り（実時間の秒）。一度描いた後のフレームごとに減る
    bool drawn = false;     // 一度は描いた（0 秒の物はこの後の最初のフレームで捨てる）
    std::string text{};     // Text の文字
};

// 型ごとのゲームの代码の時間（perf 付きの無頭実行の結果に出す）。
struct GameTypeTiming {
    std::string typeName{};
    double seconds = 0.0;
    uint64_t calls = 0u;
};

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
    // 引擎の予定表の LateUpdate・PreRender の段（GameLayerPhaseSystem から）。System::LateUpdate / PreRender を、その実行順
    // （HIKARI_LATE_ORDER）のシステムだけ、HIKARI_AFTER の順に呼ぶ。
    void LateUpdateSystems(const FrameContext& frame, int lateOrder);
    void PreRenderSystems(const FrameContext& frame, int lateOrder);
    void EndFrame();
    // 世界が空になった後（作り直し・場面を出る・モジュールの差し替えの前）：DLL を指す物を全部外す。
    // keepSessionSystems（Play の途中の場面の切り替え）：HIKARI_PERSIST のシステムと、その購読・時間の予約・協程は残す。
    void Reset(bool keepSessionSystems = false) noexcept;

    // --- HIKARI_PERSIST（Play の間、場面をまたいで一つ。HIKARI_GameHost.cpp）---
    // 型を引く登録表。Play の最初のフレームで、そこにある sessionPersistent の型を一つずつ作る。
    void BindSystemTypes(const SystemTypeRegistry* registry) noexcept { systemTypes_ = registry; }
    const std::vector<std::unique_ptr<GameSystemAdapter>>& GetSessionSystems() const noexcept {
        return sessionSystems_;
    }
    bool IsSessionOwner(const void* owner) const noexcept;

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
    // 今の回呼の時刻（Extend::CurrentFrame）：固定ステップの段（FixedUpdate から WaitFixed の協程まで）はその歩の物。
    const FrameContext& CurrentFrame() const noexcept { return inFixedPhase_ ? fixedFrame_ : frame_; }
    float FixedDelta() const noexcept { return fixedDt_; }
    uint64_t MotionTickIndex() const noexcept;
    uint64_t EntityOf(detail::OwnerKind kind, void* owner) const noexcept;
    const Stats& GetStats() const noexcept { return stats_; }
    double RealSeconds() const noexcept { return realSeconds_; }
    // 出錯で止まった物（Play を始め直すと空）。
    const std::vector<GameFaultRecord>& GetFaults() const noexcept { return faults_; }
    // 型ごとのゲームの代码の時間（Play の間の合計）と、その間のフレーム数。
    std::vector<GameTypeTiming> GetTypeTimings() const;
    uint64_t GetTimedFrames() const noexcept { return timedFrames_; }

    // --- 協程（HIKARI_GameTaskScheduler.cpp）---
    uint64_t StartTask(void* frame, detail::OwnerKind kind, void* owner);
    void SuspendTask(uint64_t task, void* frame, const detail::WaitDesc& wait);
    void* FinishTask(uint64_t task) noexcept;
    void FailTask(uint64_t task, const GameFault& fault) noexcept;
    bool IsTaskRunning(uint64_t task) const noexcept;
    void CancelTask(uint64_t task) noexcept;
    size_t GetLiveTaskCount() const noexcept;
    uint64_t SubscribeAnimEvent(uint64_t entity, std::string_view name, const detail::GameCallback& callback);
    void CancelAnimEvent(uint64_t subscription) noexcept;
    void DeliverToTask(const GameEventBus::Subscriber& subscriber, const void* payload, const EventInfo& info);
    // 試験用：動画の再生位置を引擎の動画の代わりに返す関数（空に戻すと引擎の動画を読む）。
    using AnimationSampler = std::function<bool(uint64_t entity, PROJECT::GameAnimationSample& out)>;
    void SetAnimationSamplerForTest(AnimationSampler sampler) { animationSampler_ = std::move(sampler); }
    static constexpr uint64_t kAnimSubscriptionTag = 1ull << 62u;

    // --- 入力の固定ステップの溜め（HIKARI_GameServicesBridge.cpp）---
    struct InputLatch {
        bool pressed = false;
        bool released = false;
    };
    // FixedUpdate の中の Pressed / Released：前の固定ステップから今までに起きたか。初めて聞かれた動作は今の状態を返す。
    bool ReadInputLatch(std::string_view action, bool released, bool currentFrame);
    std::unordered_map<std::string, InputLatch>& InputLatches() noexcept { return inputLatches_; }

    // --- 手応え（HIKARI_GameFeedback.cpp）：顿帧、カメラの一跳ね、光り、音楽の切り替え、追いかけカメラ ---
    void AddHitStop(float seconds, float scale);
    // 顿帧が TimeDilation に出す優先度（既定 kDefaultHitStopPriority。Play が終わると戻る）。
    static constexpr int32_t kDefaultHitStopPriority = 200;
    void SetHitStopPriority(int32_t priority) noexcept { hitStopPriority_ = priority; }
    int32_t GetHitStopPriority() const noexcept { return hitStopPriority_; }
    void SetTimeScale(float scale);
    void SetPaused(bool paused);
    void AddCameraShake(float amplitude, float seconds, float frequency);
    void AddCameraKick(::HIKARI::Vec3 offset, float seconds);
    void AddCameraFov(float radians, float seconds);
    void AddPostPulse(std::string effectId, uint32_t parameterIndex, float value, float seconds);
    void AddPostPulseByKey(std::string parameterKey, float value, float seconds);
    void FollowCamera(uint64_t entity, ::HIKARI::Vec3 offset, float smoothSeconds);
    void Flash(uint64_t entity, const ::HIKARI::Color& color, float strength, float seconds);
    uint64_t PlayMusic(uint64_t playback, float volume, float fadeSeconds);
    void StopMusic(float fadeSeconds);
    bool HasActiveFeedback() const noexcept;
    float CurrentHitStopScale() const noexcept; // 顿帧が効いていなければ 1

    // --- Debug の線・球・箱・文字（HIKARI_GameDebugDraw.cpp）---
    static constexpr size_t kMaxDebugDrawItems = 16384u;
    void AddDebugDraw(DebugDrawItem item);
    // 線・球・箱：引擎のデバッグ線の列（描画の始めに空にされる）へ、覚えている物を全部出す。DEBUG::Reset の後に呼ぶ。
    void SubmitDebugStrokes();
    // 文字：画面の位置へ写して Ui の文字として出す。UI を組む前（フレーム末）に呼ぶ。
    void SubmitDebugTexts();
    // 描いた後のフレームごとに実時間を引き、尽きた物を捨てる（フレームの頭）。
    void AgeDebugDraw(float unscaledDt) noexcept;
    void ClearDebugDraw() noexcept;
    size_t GetDebugDrawCount() const noexcept { return debugDraw_.size(); }

    // --- Params（HIKARI_GameServicesData.cpp）---
    void SetParam(std::string_view key, const GameParamValue& value);
    const GameParamValue* FindParam(std::string_view key) const noexcept;

    // --- 資産（音・字体・場面の名前を GUID から引く）---
    void BindAssetDatabase(const AssetDatabase* database) noexcept { assetDatabase_ = database; }
    const AssetDatabase* GetAssetDatabase() const noexcept { return assetDatabase_; }
    std::string& UiFont() noexcept { return uiFont_; }
    uint32_t NextUiOrder() noexcept { return uiOrder_++; }
    // Ui::Button：このフレームで主ボタンが押された瞬間か（一フレームに一度だけ読む）。
    bool PointerPressedThisFrame(bool down) noexcept;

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

    void RunSystemStage(uint32_t callbackBit, const char* callbackName, const FrameContext& frame, int lateOrder);
    bool IsComponentRunnable(const GameComponentAdapter& adapter) const noexcept;
    bool IsSystemRunnable(const GameSystemAdapter& adapter) const noexcept;
    void ProcessStarts();
    void StopComponent(GameComponentAdapter& adapter, std::string_view callback, const GameFault& fault) noexcept;
    void StopSystem(GameSystemAdapter& adapter, std::string_view callback, const GameFault& fault) noexcept;
    void AddTiming(const void* type, const std::string& typeName, double seconds) noexcept;
    void ReleaseOwner(void* owner) noexcept;
    void CompactBuckets() noexcept;
    void CollectTimers() noexcept;
    void TickTimers(float dt);
    Bucket* FindBucket(const void* token) const noexcept;
    template <class Callback>
    void ForEachRunnable(uint32_t callbackBit, Callback&& callback);
    void ReportFailure(GameFaultRecord record) noexcept;

    // 協程の記録。枠は DLL の記憶。番号順に並び、決まった所で続ける。
    struct TaskRecord {
        uint64_t id = 0u;
        void* frame = nullptr;
        detail::OwnerKind ownerKind = detail::OwnerKind::None;
        void* owner = nullptr; // 器（GameComponentAdapter / GameSystemAdapter）
        detail::WaitKind wait = detail::WaitKind::None;
        double wakeTime = 0.0;
        uint64_t wakeFrame = 0u;
        uint64_t fixedRemaining = 0u;
        double deadline = -1.0;
        void* context = nullptr;
        bool (*predicate)(void* context) = nullptr;
        bool* result = nullptr;
        uint64_t subscription = 0u;
        bool eventReceived = false;
        uint64_t animEntity = 0u;
        std::string markerName{};
        AnimCursor cursor{};
        uint64_t suspendFrame = 0u;
        uint64_t child = 0u;
        bool childEnded = false;
        uint64_t parent = 0u; // この Task を待っている親
        uint64_t resumedPass = 0u;
        bool running = false;
        bool finished = false;
        bool cancelled = false;
    };
    struct AnimListener {
        uint64_t id = 0u;
        detail::OwnerKind ownerKind = detail::OwnerKind::None;
        void* owner = nullptr;
        uint64_t entity = 0u;
        std::string name{};
        AnimCursor cursor{};
        bool active = true;
        detail::GameCallback callback{};
    };
    TaskRecord* FindTask(uint64_t task) const noexcept;
    bool IsOwnerRunnable(detail::OwnerKind kind, void* owner) const noexcept;
    // 持ち主（部品・システム）の場で呼ぶ。例外は持ち主を止める。持ち主が止まっている・居なければ呼ばずに false。
    bool InvokeOwnerRaw(detail::OwnerKind kind, void* owner, const char* callback, void (*thunk)(void* context),
                        void* context);
    template <class F>
    bool InvokeOwner(detail::OwnerKind kind, void* owner, const char* callback, F& function) {
        return InvokeOwnerRaw(kind, owner, callback, [](void* context) { (*static_cast<F*>(context))(); }, &function);
    }
    void ResumeTasks(bool fixedPoint);
    void ResumeTask(TaskRecord& record);
    bool IsTaskReady(TaskRecord& record);
    void CancelRecord(TaskRecord& record) noexcept;
    void DestroyTaskFrame(TaskRecord& record) noexcept;
    void CancelTasksOf(const void* owner) noexcept;
    void CollectTasks() noexcept;
    void ResetTasks(bool keepSessionSystems) noexcept;
    void StartSessionSystems();
    void DestroySessionSystems() noexcept;
    bool SampleAnimation(uint64_t entity, PROJECT::GameAnimationSample& out);
    AnimCursor CursorOf(uint64_t entity);
    void UpdateAnimListeners();
    void UpdateFeedback(const FrameContext& frame);
    void ResetFeedback() noexcept;
    void SyncParams();

    World* world_ = nullptr;
    const SystemTypeRegistry* systemTypes_ = nullptr;
    std::vector<std::unique_ptr<GameSystemAdapter>> sessionSystems_{};
    bool sessionSystemsStarted_ = false;
    int32_t hitStopPriority_ = kDefaultHitStopPriority;
    FrameContext frame_{};
    // 固定ステップの段（FixedUpdate の始めから DispatchTriggers の終わりまで）の FrameContext。
    FrameContext fixedFrame_{};
    bool inFixedPhase_ = false;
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
    std::vector<GameFaultRecord> faults_{};
    std::vector<DebugDrawItem> debugDraw_{};
    bool debugDrawFullReported_ = false;
    std::unordered_map<const void*, GameTypeTiming> timings_{};
    uint64_t timedFrames_ = 0u;

    // 協程
    std::vector<std::unique_ptr<TaskRecord>> tasks_{};
    std::unordered_map<uint64_t, TaskRecord*> taskById_{};
    std::vector<std::unique_ptr<AnimListener>> animListeners_{};
    AnimationSampler animationSampler_{};
    uint64_t nextTaskId_ = 1u;
    uint64_t nextAnimListenerId_ = 1u;
    uint64_t taskPass_ = 0u;
    uint32_t taskIterating_ = 0u;
    double realSeconds_ = 0.0;

    // 入力の溜め・UI
    std::unordered_map<std::string, InputLatch> inputLatches_{};
    const AssetDatabase* assetDatabase_ = nullptr;
    std::string uiFont_{};
    uint32_t uiOrder_ = 0u;
    uint64_t pointerFrame_ = ~0ull;
    bool pointerWasDown_ = false;
    bool pointerPressed_ = false;
    uint64_t paramsSyncedRevision_ = 0u;
    uint64_t paramsSyncedStore_ = 0u;

    // 手応え（HIKARI_GameFeedback.cpp の中だけで使う）
    struct FeedbackState;
    struct FeedbackStateDeleter {
        void operator()(FeedbackState* state) const noexcept;
    };
    std::unique_ptr<FeedbackState, FeedbackStateDeleter> feedback_{};
    FeedbackState& Feedback();
};

} // namespace HIKARI::GAME
