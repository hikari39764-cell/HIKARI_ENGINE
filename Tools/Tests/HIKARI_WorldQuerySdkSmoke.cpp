#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "HIKARI/Project/NavigationSource.h"
#include "Scene/Features/HIKARI_RuntimeFeatureCatalog.h"
#include "Scene/Features/HIKARI_RuntimeFeatureContextAccess.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_ComponentSystemPolicy.h"
#include "Scene/HIKARI_SystemTypeRegistry.h"
#include "Scene/HIKARI_WorldMassStore.h"
#include "HIKARI/Project/WorldView.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectAuthoringInternal.h"
#include "Physics/Backends/Jolt/HIKARI_JoltPhysicsBackend.h"
#include "Physics/HIKARI_PhysicsWorldService.h"
#include "Scene/Components/HIKARI_IComponent.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_ISystem.h"
#include "Scene/HIKARI_SystemScheduler.h"
#include "Scene/HIKARI_World.h"
#include "Scene/Navigation/HIKARI_NavigationWorldService.h"
#include "Tools/Tests/Internal/HIKARI_ContractAssert.h"
#include "Scene/Binding/HIKARI_RuntimeBindingStore.h"
// HIKARI/Game.h の Range・Group・Color は引擎の項目表（JSONFIELDS）の名前とぶつかるので、引擎のヘッダーの後に読む。
#include "Authoring/HIKARI_IInspectorBuilder.h"
#include "Input/Assets/HIKARI_InputActionMap.h"
#include "Input/Runtime/HIKARI_InputTypes.h"
#include "Runtime/Game/HIKARI_GameDiagnostics.h"
#include "Runtime/Game/HIKARI_GameHost.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Runtime/Project/HIKARI_GameProjectModuleLibrary.h"
#include "HIKARI/Extend/World.h"

namespace {

// SDK の静的高さ場：穴は空洞になり、穴の無い呼び出しと壊れた穴マスクは従来どおり扱われる。
void VerifyHeightFieldHoles() {
    using namespace HIKARI;
    using namespace PHYSICS;
    World world;
    PhysicsWorldService physics;
    assert(physics.InstallBackend(CreateJoltPhysicsBackend()) && physics.AttachWorld(world) &&
           world.Services().Register(physics));
    const WorldView view = GameProjectSdkAccess::MakeWorldView(world);
    std::vector<float> heights(17u * 17u, 0.0f);
    std::vector<uint8_t> holes(heights.size(), 0u);
    for (size_t z = 6u; z <= 10u; ++z)
        for (size_t x = 6u; x <= 10u; ++x)
            holes[z * 17u + x] = 1u;
    const auto owner = GameProjectSdkAccess::MakeObjectView(*world.CreateObject("heightfield")).GetHandle();
    const uint64_t solid = view.AddStaticHeightField(owner, 32.0f, 0.0f, 1.0f, 17u, heights);
    const uint64_t cut = view.AddStaticHeightField(owner, 0.0f, 0.0f, 1.0f, 17u, heights, holes);
    assert(solid != 0u && cut != 0u);
    assert(view.AddStaticHeightField({}, 64.0f, 0.0f, 1.0f, 17u, heights, std::span(holes).first(1u)) == 0u);
    PhysicsRaycastQuery ray;
    ray.direction = {0, -1, 0};
    ray.maxDistance = 20.0f;
    PhysicsHit hit;
    for (const float x : {2.0f, 40.0f}) {
        ray.origin = {x, 10.0f, 8.0f};
        assert(physics.Raycast(ray, hit) && std::fabs(hit.position.y) <= 0.02f);
    }
    ray.origin = {8.0f, 10.0f, 8.0f};
    assert(!physics.Raycast(ray, hit));
    PhysicsBodyCreateInfo box;
    box.body.object = world.CreateObject("falling box")->GetRuntimeHandle();
    box.body.motionType = PhysicsMotionType::Dynamic;
    box.initialPose.position = {8.0f, 3.0f, 8.0f};
    box.shapes.emplace_back().halfExtents = {0.25f, 0.25f, 0.25f};
    const auto falling = physics.CreateBody(box);
    box.initialPose.position.x = 2.0f;
    box.body.object = world.CreateObject("standing box")->GetRuntimeHandle();
    const auto standing = physics.CreateBody(box);
    assert(falling.Succeeded() && standing.Succeeded());
    for (int tick = 0; tick < 90; ++tick)
        assert(physics.Step(1.0f / 60.0f).Succeeded());
    PhysicsBodyState below, above;
    assert(physics.TryGetBodyState(falling.handle, below) && physics.TryGetBodyState(standing.handle, above));
    assert(below.pose.position.y <= -3.0f && std::fabs(above.pose.position.y - 0.25f) <= 0.05f);
    view.RemoveStaticHeightField(cut);
    view.RemoveStaticHeightField(solid);
    physics.DetachWorld();
}

// モジュールの道案内ソース：版が変われば差分で作り直し、古い作業は公開せず、ソースが消えれば結果も消える。
class FlatNavigationSource final : public HIKARI::INavigationGeometrySource {
public:
    float height = 0.0f;
    uint64_t revision = 1u;

    uint32_t GetNavigationChunkCount() const override { return 1u; }
    bool GetNavigationChunk(uint32_t index, int32_t& outX, int32_t& outZ, uint64_t& outRevision) const override {
        if (index != 0u)
            return false;
        outX = 0;
        outZ = 0;
        outRevision = revision;
        return true;
    }
    void AppendNavigationChunk(int32_t, int32_t, HIKARI::INavigationGeometrySink& sink) const override {
        const float xyz[] = {0.0f, height, 0.0f, 32.0f, height, 0.0f, 32.0f, height, 32.0f, 0.0f, height, 32.0f};
        const int32_t triangles[] = {0, 2, 1, 0, 3, 2};
        sink.Append(xyz, triangles);
    }
    void Raise(float value) {
        height = value;
        ++revision;
    }
};

void VerifyNavigationSourcePublication() {
    using namespace HIKARI;
    using namespace NAVIGATION;
    World world;
    FlatNavigationSource source;
    world.AddNavigationGeometrySource(source);
    NavigationWorldService nav;
    assert(nav.Synchronize(world) && nav.GetDiagnostics().fullBuildCount == 1);
    MATH::Vec3 projected, points[8];
    uint8_t flags[8]{};
    const MATH::Vec3 extents{1, 3, 1};
    assert(nav.ProjectPoint(world, {6, 1, 6}, extents, projected));
    const auto initial = nav.GetSourceRevision();
    assert(nav.Synchronize(world) && nav.GetDiagnostics().unchangedStampFastPaths == 1);
    const auto path = nav.FindPath(world, {6, 1, 6}, {24, 1, 24}, extents, points, flags, 8);
    assert(path.status == QueryStatus::Success && path.pointCount >= 2 && path.pathLength >= 20);
    assert(nav.FindPath(world, {6, 1, 6}, {24, 1, 24}, extents, points, flags, 1).status ==
           QueryStatus::BufferTooSmall);
    float distance = 0;
    assert(nav.Raycast(world, {6, 1, 6}, {24, 1, 24}, extents, projected, distance) && distance >= 0.99f);
    source.Raise(0.25f);
    assert(nav.Synchronize(world) && nav.GetSourceRevision() != initial &&
           nav.GetDiagnostics().incrementalBuildCount == 1);
    assert(nav.ProjectPoint(world, {6, 1, 6}, extents, projected) && projected.y >= 0.2f);
    source.Raise(0.5f);
    const auto liveRevision = nav.GetSourceRevision();
    nav.Synchronize(world, SynchronizationMode::Background);
    assert(nav.GetDiagnostics().buildPending && nav.GetSourceRevision() == liveRevision);
    source.Raise(0.75f);
    assert(nav.Synchronize(world) && nav.GetDiagnostics().discardedBuildCount == 1 &&
           !nav.GetDiagnostics().buildPending);
    assert(nav.ProjectPoint(world, {6, 1, 6}, extents, projected) && projected.y >= 0.7f);
    source.Raise(1.0f);
    nav.Synchronize(world, SynchronizationMode::Background);
    nav.Clear();
    assert(!nav.GetDiagnostics().buildPending && !nav.ProjectPoint(world, {6, 1, 6}, extents, projected) &&
           nav.Synchronize(world));
    world.RemoveNavigationGeometrySource(source);
    assert(!nav.Synchronize(world) && nav.GetSourceRevision() == 0u &&
           !nav.ProjectPoint(world, {6, 1, 6}, extents, projected));
    nav.Clear();
}

} // namespace

// ------------------------------------------------------------------------------------------------
// ゲーム層（HIKARI/Game.h）：イベントの送達規則と巡の上限、型 ID、FIELD の往復と旧 ID、Get<T>、フレーム末の生成・消去。
// ------------------------------------------------------------------------------------------------
namespace GameLayerTest {

struct Damage {
    float amount = 0.0f;
};
struct Ping {
    int hops = 0;
};

int gDestroyed = 0;

struct Probe : HIKARI::Component {
    HIKARI_COMPONENT(Probe)
    HIKARI_FIELD(float, hp, 30.0f, "体力", HIKARI::Range(0, 100))
    HIKARI_FIELD(int, count, 3)
    HIKARI_FIELD_AS("oldSpeed", float, speed, 2.0f, "速さ", HIKARI::Tip("一秒の距離"))
    HIKARI_FIELD(HIKARI::Vec3, offset, (HIKARI::Vec3{1.0f, 2.0f, 3.0f}), "ずれ", HIKARI::Group("配置"))
    HIKARI_FIELD(std::string, label, std::string("probe"), "名前")
    HIKARI_STATE(float, timer, 0.0f)

    void OnStart() override {
        ++started;
        On<Damage>([this](const Damage& damage, const HIKARI::EventInfo& info) {
            received += damage.amount;
            lastFrom = info.from;
        });
        On<Ping>([this](const Ping& ping) {
            ++pings;
            if (loop) {
                Emit(Ping{ping.hops + 1});
            }
        });
    }
    void Update(float dt) override { timer += dt; }
    void OnDestroy() override { ++gDestroyed; }

    int started = 0;
    int pings = 0;
    float received = 0.0f;
    bool loop = false;
    HIKARI::Entity lastFrom{};
};

struct Other : HIKARI::Component {
    HIKARI_COMPONENT(Other)
    void Update(float) override { HIKARI_CHECK(!fail, "失敗の確かめ"); }
    bool fail = false;
};

struct Watcher : HIKARI::System {
    HIKARI_SYSTEM(Watcher)
    HIKARI_USES(Probe)
    void OnStart() override {
        On<Damage>([this](const Damage&) { ++seen; });
    }
    int seen = 0;
};

static_assert(HIKARI::EventName<Damage>() == "GameLayerTest::Damage");
// 型 ID は名前の FNV-1a 64：コンパイルし直しても、熱い再読込の後も同じ値（この数字を変えてはいけない）。
static_assert(HIKARI::EventType<Damage>() == 0xc373cdb72d128de9ull);
static_assert(HIKARI::EventType<Damage>() != HIKARI::EventType<Ping>());

template <class T>
T* ComponentOf(HIKARI::GameObject& object, HIKARI::GAME::GameComponentAdapter** outAdapter = nullptr) {
    for (const auto& component : object.GetComponents()) {
        auto* adapter = dynamic_cast<HIKARI::GAME::GameComponentAdapter*>(component.get());
        if (adapter != nullptr && adapter->GetType().token == HIKARI::detail::TokenOf<T>()) {
            if (outAdapter != nullptr) {
                *outAdapter = adapter;
            }
            return static_cast<T*>(adapter->GetComponent());
        }
    }
    return nullptr;
}

void AddGameComponent(HIKARI::GameObject& object, const HIKARI::ComponentRegistry& registry, std::string_view type) {
    const HIKARI::ComponentTypeInfo* info = registry.Find(type);
    assert(info != nullptr && info->factory);
    assert(object.AddComponentInstance(info->factory(), info->typeId) != nullptr);
}

void VerifyGameLayer() {
    using namespace HIKARI;
    ComponentRegistry components{};
    WorldMassSchemaRegistry massSchemas{};
    SystemTypeRegistry systems{};
    ComponentSystemPolicy policy{};
    RuntimeFeatureContext context = RuntimeFeatureContextAccess::Create(components, massSchemas, systems, policy);
    const detail::ModuleTypes& types = detail::Types();
    assert(detail::RegisterGameModuleRaw(context, detail::GameModuleDesc{"Test", types.components, types.systems},
                                         detail::kGameLayerLayoutVersion));
    assert(components.Find("Test.Probe") != nullptr && components.Find("Test.Other") != nullptr);
    assert(systems.Find("Test.Watcher") != nullptr);
    // HIKARI_USES の有る Watcher と Phase* は Probe のある場面だけ、無い Ticker はどの場面にも入る（"*" の規則）。
    // 場面をまたぐシステム（SessionKeeper・PhaseSession）は規則に入らない。
    assert(policy.GetRules().size() == 6u);
    for (const ComponentSystemRule& rule : policy.GetRules()) {
        assert(((rule.systemId == "Test.Watcher" || rule.systemId == "Test.PhaseOrder" ||
                 rule.systemId == "Test.PhaseEarly" || rule.systemId == "Test.PhaseLate" ||
                 rule.systemId == "Test.PhaseLateSecond") &&
                rule.componentType == "Test.Probe") ||
               (rule.systemId == "Test.Ticker" && rule.componentType == ComponentSystemRule::kAnyScene));
    }

    // 項目の表は宣言の順（静的初期化の順に頼る作りを、ここで固定する）。
    std::vector<std::string_view> fieldIds{};
    for (const detail::FieldInfo* field = Probe::HikariFieldList().head; field != nullptr; field = field->next) {
        fieldIds.push_back(field->id);
    }
    assert((fieldIds == std::vector<std::string_view>{"hp", "count", "speed", "offset", "label", "timer"}));

    // FIELD：保存 → 読込 → 保存が同じ。STATE は保存しない。範囲は読む時に収める。旧 ID から読める。
    {
        std::unique_ptr<IComponent> first = components.Find("Test.Probe")->factory();
        nlohmann::json saved{};
        first->Serialize(saved);
        assert(saved.at("hp") == 30.0f && saved.at("count") == 3 && saved.at("speed") == 2.0f &&
               saved.at("label") == "probe" && saved.at("offset") == nlohmann::json::array({1.0f, 2.0f, 3.0f}));
        assert(!saved.contains("timer"));
        std::unique_ptr<IComponent> second = components.Find("Test.Probe")->factory();
        std::string diagnostic{};
        assert(second->TryDeserialize(saved, diagnostic));
        nlohmann::json resaved{};
        second->Serialize(resaved);
        assert(resaved == saved);
        nlohmann::json renamed = {{"hp", 500.0f}, {"oldSpeed", 7.5f}};
        assert(second->TryDeserialize(renamed, diagnostic));
        second->Serialize(resaved);
        assert(resaved.at("hp") == 100.0f && resaved.at("speed") == 7.5f && !resaved.contains("oldSpeed"));
        nlohmann::json both = {{"speed", 4.0f}, {"oldSpeed", 9.0f}};
        assert(second->TryDeserialize(both, diagnostic));
        second->Serialize(resaved);
        assert(resaved.at("speed") == 4.0f);
    }

    GAME::GameHost host{};
    World world{};
    assert(world.BindComponentRegistry(&components));
    host.BindWorld(&world);
    assert(world.Services().Register(host));
    GameObject* a = world.CreateObject("A");
    GameObject* b = world.CreateObject("B");
    assert(a != nullptr && b != nullptr);
    AddGameComponent(*a, components, "Test.Probe");
    AddGameComponent(*b, components, "Test.Probe");
    AddGameComponent(*b, components, "Test.Other");
    const std::array<std::string, 1> playerTag{"Player"};
    assert(world.SetObjectTags(a->GetRuntimeHandle(), playerTag));
    std::unique_ptr<ISystem> watcherSystem = systems.Create("Test.Watcher", nlohmann::json::object());
    assert(watcherSystem != nullptr);
    watcherSystem->OnWorldAttached(world);
    auto* watcher = static_cast<Watcher*>(static_cast<GAME::GameSystemAdapter*>(watcherSystem.get())->GetSystem());

    GAME::GameComponentAdapter* adapterA = nullptr;
    Probe* probeA = ComponentOf<Probe>(*a, &adapterA);
    Probe* probeB = ComponentOf<Probe>(*b);
    Other* otherB = ComponentOf<Other>(*b);
    assert(probeA != nullptr && probeB != nullptr && otherB != nullptr && adapterA != nullptr);

    FrameContext frame{};
    frame.gameDt = 0.02f;
    frame.unscaledDt = 0.02f;
    frame.frameIndex = 1u;
    // 編集中（Play でない）は OnStart しない。Play の最初のフレームで、システム → 部品の順に OnStart。
    host.BeginFrame(frame, false);
    assert(probeA->started == 0);
    host.BeginFrame(frame, true);
    assert(probeA->started == 1 && probeB->started == 1);

    const Entity entityA = probeA->Self();
    const Entity entityB = probeB->Self();
    {
        GAME::GameCallScopeGuard scope(GAME::GameCallScope{&host, adapterA, nullptr, "test"});
        // 探す・Get<T>。
        assert(FindByTag("Player") == entityA && Find("B") == entityB);
        assert(entityA.Get<Probe>() == probeA && entityA.Get<Other>() == nullptr && entityB.Has<Other>());
        // 定向（B だけ）と全体（全部の部品）。システムはどちらも受ける。
        probeA->Send(entityB, Damage{5.0f});
        probeA->Emit(Damage{1.0f});
        host.DeliverEvents();
        assert(probeB->received == 6.0f && probeA->received == 1.0f && watcher->seen == 2);
        assert(probeB->lastFrom == entityA);

        // 消すと IsAlive はすぐ false。物体はフレーム末まで残り、その間の定向イベントは捨てる。
        probeA->Send(entityB, Damage{100.0f});
        entityB.Destroy();
        assert(!entityB.IsAlive() && world.FindObject(b->GetRuntimeHandle()) != nullptr);
        assert(entityB.Get<Probe>() == nullptr && entityB.Name() == "B");
        host.DeliverEvents();
        assert(probeB->received == 6.0f && host.Events().GetStats().droppedDeadTarget == 1u);
        assert(watcher->seen == 2);

        // 巡の上限：届くたびに出し直すと 8 巡で打ち切り、型の鎖を記録する。
        probeA->loop = true;
        probeA->Emit(Ping{0});
        host.DeliverEvents();
        assert(probeA->pings == 8 && host.Events().GetStats().droppedDepth == 1u);
        const std::string& error = host.Events().GetStats().lastError;
        assert(error.find("8 delivery rounds") != std::string::npos);
        assert(error.find("GameLayerTest::Ping") != std::string::npos && error.find("round 7") != std::string::npos);
        probeA->loop = false;
    }

    // フレーム末：消去（OnDestroy）→ 新しい部品の OnStart。
    const RuntimeObjectHandle handleB = b->GetRuntimeHandle();
    GameObject* c = world.CreateObject("C");
    AddGameComponent(*c, components, "Test.Probe");
    Probe* probeC = ComponentOf<Probe>(*c);
    host.Update(frame);
    assert(probeC->started == 0 && probeC->timer == 0.0f && probeA->timer > 0.0f);
    host.EndFrame();
    assert(world.FindObject(handleB) == nullptr && gDestroyed == 1);
    assert(probeC->started == 1);

    // 時間の予約と CHECK：止まった部品だけが止まる。
    int ticks = 0;
    {
        GAME::GameCallScopeGuard scope(GAME::GameCallScope{&host, adapterA, nullptr, "test"});
        (void)probeA->Every(0.05f, [&ticks]() { ++ticks; });
    }
    AddGameComponent(*c, components, "Test.Other");
    host.EndFrame();
    Other* otherC = ComponentOf<Other>(*c);
    otherC->fail = true;
    for (int index = 0; index < 6; ++index) {
        host.Update(frame);
    }
    assert(ticks == 2);
    assert(otherC->IsStopped() && host.GetStats().stoppedComponents == 1u && !probeC->IsStopped());

    watcherSystem->OnWorldDetached(world);
    watcherSystem.reset();
    world.Clear();
    host.Reset();
    assert(gDestroyed == 3);
}

// ------------------------------------------------------------------------------------------------
// 卡 3+4：協程（持ち主が消える・世界を空にする・ResetGame で待っている所から壊れ、局所変数が片付く）、WaitUntil の
// 時間切れ、WaitEvent が送達の途中で続かない、AnimEvent が 60/30/144 fps で一度だけ、顿帧の重なり、
// Params が結び付けの値（UI の型紙が読む）に出る、固定ステップの入力の溜め、States。
// ------------------------------------------------------------------------------------------------
int gTrackedAlive = 0;
struct Tracked {
    Tracked() { ++gTrackedAlive; }
    Tracked(const Tracked&) { ++gTrackedAlive; }
    Tracked& operator=(const Tracked&) = default;
    ~Tracked() { --gTrackedAlive; }
};

struct Hit {
    int amount = 0;
};

struct Runner : HIKARI::Component {
    HIKARI_COMPONENT(Runner)

    HIKARI::Task Steps() {
        Tracked local{};
        ++steps;
        co_await HIKARI::Wait{0.05f};
        ++steps;
        co_await HIKARI::WaitFrames{2};
        ++steps;
    }
    HIKARI::Task Forever() {
        Tracked local{};
        for (;;) {
            co_await HIKARI::WaitFrames{1};
            ++ticks;
        }
    }
    HIKARI::Task Until(float timeout) {
        Tracked local{};
        untilResult = co_await HIKARI::WaitUntil{[this] { return flag; }, timeout} ? 1 : 0;
    }
    HIKARI::Task WaitForHit() {
        Tracked local{};
        const Hit hit = co_await HIKARI::WaitEvent<Hit>{};
        received = hit.amount;
        receivedFrame = HIKARI::Time::Frame();
    }
    HIKARI::Task Fixed() {
        co_await HIKARI::WaitFixed{2};
        ++fixedDone;
    }
    HIKARI::Task Marker() {
        co_await HIKARI::AnimEvent{"Impact"};
        ++markerTasks;
    }
    HIKARI::Task Child() {
        Tracked local{};
        co_await HIKARI::WaitFrames{1};
        ++childDone;
    }
    HIKARI::Task Parent() {
        co_await Child();
        ++parentDone;
    }
    HIKARI::Task Throws() {
        Tracked local{};
        co_await HIKARI::WaitFrames{1};
        HIKARI_CHECK(!fail, "協程の確かめ");
        ++steps;
    }

    int steps = 0;
    int ticks = 0;
    int untilResult = -1;
    bool flag = false;
    int received = 0;
    uint64_t receivedFrame = 0u;
    int fixedDone = 0;
    int markerTasks = 0;
    int childDone = 0;
    int parentDone = 0;
    bool fail = true;
};

struct Ticker : HIKARI::System {
    HIKARI_SYSTEM(Ticker)
    HIKARI::Task Loop() {
        Tracked local{};
        for (;;) {
            co_await HIKARI::Wait{0.01f};
        }
    }
};

// HIKARI_PERSIST：Play の間、場面をまたいで一つ。STATE は uint64_t・double も置ける。
// 場面をまたぐシステムの型は二つ：SessionKeeper と、段の位置の試験用の PhaseSession（どちらも Play の最初のフレームで作られる）。
constexpr size_t kSessionSystemTypes = 2u;
int gSessionStarted = 0;
int gSessionDestroyed = 0;
int gSessionEvents = 0;
int gSessionTimers = 0;
int gSessionLoops = 0;

struct SessionPing {
    int value = 0;
};

struct SessionKeeper : HIKARI::System {
    HIKARI_SYSTEM(SessionKeeper)
    HIKARI_PERSIST
    HIKARI_USES(Probe)
    HIKARI_STATE(uint64_t, frames, 0u)
    HIKARI_STATE(double, total, 0.0)

    void OnStart() override {
        ++gSessionStarted;
        On<SessionPing>([](const SessionPing& ping) { gSessionEvents += ping.value; });
        Every(0.1f, []() { ++gSessionTimers; });
        (void)Loop();
    }
    void PostUpdate(float dt) override {
        ++frames;
        total += static_cast<double>(dt);
    }
    void OnDestroy() override { ++gSessionDestroyed; }
    HIKARI::Task Loop() {
        Tracked local{};
        for (;;) {
            co_await HIKARI::WaitFrames{1};
            ++gSessionLoops;
        }
    }
};

// Extend の入口（HIKARI/Extend/World.h）を回呼の中から使う部品。
struct Reacher : HIKARI::Component {
    HIKARI_COMPONENT(Reacher)

    void OnStart() override { (void)AfterPhysics(); }
    void FixedUpdate(float) override {
        const HIKARI::FrameContext& frame = HIKARI::Extend::CurrentFrame();
        fixedSeen = frame.isFixedStep ? frame.fixedTickIndex : 0u;
        const HIKARI::GameProjectObjectHandle handle = HIKARI::Extend::HandleOf(Self());
        handleValid = handle.IsValid() && HIKARI::Extend::CurrentWorld().IsValid() &&
                      HIKARI::Extend::ObjectOf(Self()).IsValid() && HIKARI::Extend::EntityOf(handle) == Self();
    }
    void Update(float) override {
        const HIKARI::FrameContext& frame = HIKARI::Extend::CurrentFrame();
        updateSawFixed = frame.isFixedStep;
        updateFrame = frame.frameIndex;
    }
    HIKARI::Task AfterPhysics() {
        for (;;) {
            co_await HIKARI::WaitFixed{};
            const HIKARI::FrameContext& frame = HIKARI::Extend::CurrentFrame();
            taskFixedSeen = frame.isFixedStep ? frame.fixedTickIndex : 0u;
        }
    }

    uint64_t fixedSeen = 0u;
    uint64_t taskFixedSeen = 0u;
    uint64_t updateFrame = 0u;
    bool handleValid = false;
    bool updateSawFixed = true;
};

struct GameFixture {
    HIKARI::ComponentRegistry components{};
    HIKARI::WorldMassSchemaRegistry massSchemas{};
    HIKARI::SystemTypeRegistry systems{};
    HIKARI::ComponentSystemPolicy policy{};
    HIKARI::GAME::GameHost host{};
    HIKARI::World world{};
    HIKARI::BINDING::RuntimeBindingStore bindings{};
    HIKARI::FrameContext frame{};

    GameFixture() {
        using namespace HIKARI;
        RuntimeFeatureContext context = RuntimeFeatureContextAccess::Create(components, massSchemas, systems, policy);
        const detail::ModuleTypes& types = detail::Types();
        assert(detail::RegisterGameModuleRaw(context, detail::GameModuleDesc{"Test", types.components, types.systems},
                                             detail::kGameLayerLayoutVersion));
        assert(world.BindComponentRegistry(&components));
        host.BindWorld(&world);
        assert(world.Services().Register(host));
        assert(world.Services().Register(bindings));
        frame.gameDt = 0.02f;
        frame.unscaledDt = 0.02f;
        frame.fixedDt = 1.0f / 60.0f;
        frame.frameIndex = 1u;
    }
    ~GameFixture() {
        world.Clear();
        host.Reset();
    }
    GameFixture(const GameFixture&) = delete;
    GameFixture& operator=(const GameFixture&) = delete;

    Runner* AddRunner(std::string_view name, HIKARI::GAME::GameComponentAdapter*& adapter) {
        HIKARI::GameObject* object = world.CreateObject(std::string(name));
        assert(object != nullptr);
        AddGameComponent(*object, components, "Test.Runner");
        Runner* runner = ComponentOf<Runner>(*object, &adapter);
        assert(runner != nullptr && adapter != nullptr);
        return runner;
    }
    // 一フレーム：OnStart → Update（協程を続ける）→ 送達 → PostUpdate → フレーム末。
    void Step(bool play = true) {
        ++frame.frameIndex;
        host.BeginFrame(frame, play);
        host.Update(frame);
        host.DeliverEvents();
        host.PostUpdate(frame);
        host.EndFrame();
    }
    void FixedStep(uint64_t tick) {
        HIKARI::FrameContext fixedFrame = frame;
        fixedFrame.isFixedStep = true;
        fixedFrame.fixedTickIndex = tick;
        host.FixedUpdate(fixedFrame);
        host.DispatchTriggers(fixedFrame);
    }
};

template <class F>
void InScope(HIKARI::GAME::GameHost& host, HIKARI::GAME::GameComponentAdapter* adapter, F&& body) {
    HIKARI::GAME::GameCallScopeGuard scope(HIKARI::GAME::GameCallScope{&host, adapter, nullptr, "test"});
    body();
}

void VerifyGameTasks() {
    using namespace HIKARI;
    // 動画の印：前回 → 今回の間（(前回, 今回]）を一度だけ。輪の片の折り返し、片が替わった時。
    {
        const GAME::AnimCursor start{true, 7u, 0.40f, 1.0f, false};
        const GAME::AnimCursor next{true, 7u, 0.45f, 1.0f, false};
        assert(GAME::CrossedAnimMarker(start, next, 0.42f) && !GAME::CrossedAnimMarker(next, next, 0.42f));
        assert(!GAME::CrossedAnimMarker(next, GAME::AnimCursor{true, 7u, 0.50f, 1.0f, false}, 0.42f));
        const GAME::AnimCursor late{true, 7u, 0.95f, 1.0f, true};
        assert(GAME::CrossedAnimMarker(late, GAME::AnimCursor{true, 7u, 0.05f, 1.0f, true}, 0.02f));
        assert(GAME::CrossedAnimMarker(late, GAME::AnimCursor{true, 9u, 0.50f, 1.0f, false}, 0.42f));
        assert(!GAME::CrossedAnimMarker(GAME::AnimCursor{}, GAME::AnimCursor{}, 0.0f));
    }
    // 顿帧：重なると一番遅い物、切れると次に遅い物、全部切れると無し。
    {
        GAME::HitStopStack stack{};
        stack.Add(0.10f, 0.2f);
        stack.Add(0.30f, 0.5f);
        stack.Add(0.05f, 0.0f);
        float scale = 1.0f;
        float remaining = 0.0f;
        assert(stack.Current(scale, remaining) && scale == 0.0f);
        stack.Advance(0.06f);
        assert(stack.Current(scale, remaining) && scale == 0.2f && std::abs(remaining - 0.04f) < 1.0e-4f);
        stack.Advance(0.05f);
        assert(stack.Current(scale, remaining) && scale == 0.5f);
        stack.Advance(0.25f);
        assert(!stack.Current(scale, remaining) && stack.Empty());
    }
    // States：Go は次の Tick で入る。入った・出た瞬間とその状態の時間。
    {
        enum class Phase { Idle, Attack };
        States<Phase> phase{Phase::Idle};
        phase.Tick(0.1f);
        assert(phase.Is(Phase::Idle) && !phase.Entered(Phase::Idle) && std::abs(phase.Time() - 0.1f) < 1.0e-6f);
        phase.Go(Phase::Attack);
        assert(phase.Is(Phase::Idle));
        phase.Tick(0.1f);
        assert(phase.Entered(Phase::Attack) && phase.Left(Phase::Idle) && phase.Time() == 0.0f);
        phase.Tick(0.1f);
        assert(!phase.Entered(Phase::Attack) && std::abs(phase.Time() - 0.1f) < 1.0e-6f);
    }

    GameFixture fixture{};
    GAME::GameComponentAdapter* adapterA = nullptr;
    GAME::GameComponentAdapter* adapterB = nullptr;
    Runner* runnerA = fixture.AddRunner("A", adapterA);
    Runner* runnerB = fixture.AddRunner("B", adapterB);
    fixture.host.BeginFrame(fixture.frame, true);

    // Wait（ゲーム時間）→ WaitFrames。局所変数は終わりで片付く。
    InScope(fixture.host, adapterA, [&] { (void)runnerA->Steps(); });
    assert(runnerA->steps == 1 && gTrackedAlive == 1 && fixture.host.GetLiveTaskCount() == 1u);
    fixture.Step();
    fixture.Step();
    assert(runnerA->steps == 1);
    fixture.Step();
    assert(runnerA->steps == 2);
    fixture.Step();
    assert(runnerA->steps == 2);
    fixture.Step();
    assert(runnerA->steps == 3 && gTrackedAlive == 0 && fixture.host.GetLiveTaskCount() == 0u);

    // 子の Task を co_await：子が終わると親がそのまま続く。
    InScope(fixture.host, adapterA, [&] { (void)runnerA->Parent(); });
    assert(runnerA->childDone == 0 && runnerA->parentDone == 0 && gTrackedAlive == 1);
    fixture.Step();
    assert(runnerA->childDone == 1 && runnerA->parentDone == 1 && gTrackedAlive == 0);

    // WaitUntil：時間切れは false、満ちれば true。
    InScope(fixture.host, adapterA, [&] { (void)runnerA->Until(0.05f); });
    fixture.Step();
    fixture.Step();
    assert(runnerA->untilResult == -1);
    fixture.Step();
    assert(runnerA->untilResult == 0 && gTrackedAlive == 0);
    runnerA->untilResult = -1;
    InScope(fixture.host, adapterA, [&] { (void)runnerA->Until(-1.0f); });
    fixture.Step();
    assert(runnerA->untilResult == -1);
    runnerA->flag = true;
    fixture.Step();
    assert(runnerA->untilResult == 1 && gTrackedAlive == 0);

    // WaitEvent：送達では中身を写すだけ。続くのは次のフレームの Update の後。
    InScope(fixture.host, adapterA, [&] { (void)runnerA->WaitForHit(); });
    InScope(fixture.host, adapterB, [&] { runnerB->Emit(Hit{7}); });
    fixture.host.DeliverEvents();
    assert(runnerA->received == 0 && gTrackedAlive == 1);
    const uint64_t deliveredFrame = fixture.frame.frameIndex;
    fixture.Step();
    assert(runnerA->received == 7 && runnerA->receivedFrame == deliveredFrame + 1u && gTrackedAlive == 0);

    // WaitFixed：固定ステップで物理を進めた後に数える。
    InScope(fixture.host, adapterA, [&] { (void)runnerA->Fixed(); });
    fixture.FixedStep(100u);
    assert(runnerA->fixedDone == 0);
    fixture.FixedStep(101u);
    assert(runnerA->fixedDone == 1);

    // 固定ステップの入力の溜め：初めて聞かれた時は今の状態、固定ステップの終わりで空、間のフレームの押しは溜まる。
    assert(fixture.host.ReadInputLatch("Attack", false, true));
    fixture.FixedStep(102u);
    assert(!fixture.host.ReadInputLatch("Attack", false, true));
    fixture.host.InputLatches().at("Attack").pressed = true;
    assert(fixture.host.ReadInputLatch("Attack", false, false));
    fixture.FixedStep(103u);

    // AnimEvent / Anim::OnEvent：60・30・144 fps のどれでも、一回きりの片は一度、輪の片（2.5 秒）は三度。
    float animTime = 0.0f;
    bool animLoop = false;
    fixture.host.SetAnimationSamplerForTest([&animTime, &animLoop](uint64_t, PROJECT::GameAnimationSample& out) {
        out.clipId = 7u;
        out.clipName = "Slam";
        out.timeSeconds = animTime;
        out.durationSeconds = 1.0f;
        out.loop = animLoop;
        out.playing = true;
        out.markers = {{"Impact", 0.42f}};
        return true;
    });
    for (const int fps : {60, 30, 144}) {
        for (const bool loop : {false, true}) {
            animLoop = loop;
            animTime = 0.0f;
            runnerA->markerTasks = 0;
            int heard = 0;
            Subscription listener{};
            InScope(fixture.host, adapterA, [&] {
                listener = Anim::OnEvent(runnerA->Self(), "Impact", [&heard] { ++heard; });
                (void)runnerA->Marker();
            });
            const float dt = 1.0f / static_cast<float>(fps);
            fixture.frame.gameDt = dt;
            fixture.frame.unscaledDt = dt;
            const int frames = static_cast<int>(std::ceil((loop ? 2.5f : 1.2f) * static_cast<float>(fps)));
            for (int index = 0; index < frames; ++index) {
                animTime = loop ? std::fmod(animTime + dt, 1.0f) : (std::min)(animTime + dt, 1.0f);
                fixture.Step();
            }
            assert(runnerA->markerTasks == 1);
            assert(heard == (loop ? 3 : 1));
            InScope(fixture.host, adapterA, [&] { listener.Cancel(); });
        }
    }
    fixture.frame.gameDt = 0.02f;
    fixture.frame.unscaledDt = 0.02f;
    fixture.host.SetAnimationSamplerForTest({});

    // 顿帧（サービスから）：効いている間は遅く、切れると戻る。
    InScope(fixture.host, adapterA, [&] {
        Time::HitStop(0.05f, 0.3f);
        Time::HitStop(0.03f, 0.1f);
    });
    fixture.Step(); // 足した（0.05 s / 0.3、0.03 s / 0.1）：一番遅い 0.1
    assert(std::abs(fixture.host.CurrentHitStopScale() - 0.1f) < 1.0e-6f);
    fixture.Step(); // 残り 0.03 / 0.01
    assert(std::abs(fixture.host.CurrentHitStopScale() - 0.1f) < 1.0e-6f);
    fixture.Step(); // 0.1 が切れた：次の 0.3
    assert(std::abs(fixture.host.CurrentHitStopScale() - 0.3f) < 1.0e-6f);
    fixture.Step(); // 全部切れた：戻る
    assert(fixture.host.CurrentHitStopScale() == 1.0f && !fixture.host.HasActiveFeedback());

    // 持ち主が消える（フレーム末の OnDestroy の後）：その持ち主の協程だけが待っている所で壊れる。
    InScope(fixture.host, adapterA, [&] { (void)runnerA->Forever(); });
    InScope(fixture.host, adapterB, [&] { (void)runnerB->Forever(); });
    assert(gTrackedAlive == 2);
    fixture.Step();
    assert(runnerA->ticks == 1 && runnerB->ticks == 1);
    InScope(fixture.host, adapterB, [&] { runnerB->Self().Destroy(); });
    fixture.Step();
    assert(gTrackedAlive == 1 && fixture.host.GetLiveTaskCount() == 1u && runnerA->ticks == 2);

    // 協程の中の CHECK 失敗：持ち主が止まり、持ち主の他の協程も片付く。
    InScope(fixture.host, adapterA, [&] { (void)runnerA->Throws(); });
    assert(gTrackedAlive == 2);
    fixture.Step();
    assert(runnerA->IsStopped() && gTrackedAlive == 0 && fixture.host.GetLiveTaskCount() == 0u);

    // 停 Play・場面を変える・DLL の差し替えは、どれも世界を空にして（部品・システムが外れる）から ResetGame する。
    {
        GameFixture second{};
        GAME::GameComponentAdapter* adapterC = nullptr;
        Runner* runnerC = second.AddRunner("C", adapterC);
        std::unique_ptr<ISystem> tickerSystem = second.systems.Create("Test.Ticker", nlohmann::json::object());
        assert(tickerSystem != nullptr);
        tickerSystem->OnWorldAttached(second.world);
        auto* tickerAdapter = static_cast<GAME::GameSystemAdapter*>(tickerSystem.get());
        second.host.BeginFrame(second.frame, true);
        InScope(second.host, adapterC, [&] {
            (void)runnerC->Forever();
            (void)runnerC->Until(-1.0f);
        });
        {
            GAME::GameCallScopeGuard scope(GAME::GameCallScope{&second.host, nullptr, tickerAdapter, "test"});
            (void)static_cast<Ticker*>(tickerAdapter->GetSystem())->Loop();
        }
        assert(gTrackedAlive == 3);
        second.Step();
        tickerSystem->OnWorldDetached(second.world);
        assert(gTrackedAlive == 2);
        second.world.Clear();
        assert(gTrackedAlive == 0);
        second.host.Reset();
        assert(second.host.GetLiveTaskCount() == 0u);
        tickerSystem.reset();
    }
    // ResetGame だけでも（外れ損ねた持ち主の物も）全部壊す。
    {
        GameFixture third{};
        GAME::GameComponentAdapter* adapterD = nullptr;
        Runner* runnerD = third.AddRunner("D", adapterD);
        third.host.BeginFrame(third.frame, true);
        InScope(third.host, adapterD, [&] { (void)runnerD->Forever(); });
        assert(gTrackedAlive == 1);
        third.host.Reset();
        assert(gTrackedAlive == 0 && third.host.GetLiveTaskCount() == 0u);
    }

    // Params：前もって宣言しなくても結び付けの値に出る（UI の型紙が読む）。目録と型が違えば Params の型。
    {
        GameFixture params{};
        BINDING::Catalog catalog{};
        BINDING::VariableDefinition state{};
        state.id = "Player.State";
        state.name = "State";
        state.defaultValue.type = BINDING::ValueType::Float;
        catalog.variables.push_back(state);
        assert(params.bindings.Initialize(catalog));
        GAME::GameComponentAdapter* adapterE = nullptr;
        (void)params.AddRunner("E", adapterE);
        params.host.BeginFrame(params.frame, true);
        InScope(params.host, adapterE, [&] {
            Params::Set("Player.Health", 42.5f);
            Params::Set("Player.State", 3);
            Params::Set("Player.Name", "Hikari");
            assert(Params::GetFloat("Player.Health") == 42.5f && Params::GetInt("Player.State") == 3);
            assert(Params::GetText("Player.Name") == "Hikari" && Params::GetFloat("Missing", -1.0f) == -1.0f);
        });
        const std::shared_ptr<const BINDING::Snapshot> snapshot = params.bindings.PublishSnapshot();
        const BINDING::Value* health = snapshot->Find("Player.Health");
        const BINDING::Value* stateValue = snapshot->Find("Player.State");
        assert(health != nullptr && health->type == BINDING::ValueType::Float && health->numeric.x == 42.5f);
        assert(stateValue != nullptr && stateValue->type == BINDING::ValueType::Int && stateValue->integer == 3);
        assert(snapshot->Find("Player.Name") == nullptr);
        // Play が終わる：Params は消え、目録にある名前は既定値へ戻る。
        params.host.BeginFrame(params.frame, false);
        const std::shared_ptr<const BINDING::Snapshot> cleared = params.bindings.PublishSnapshot();
        assert(cleared->Find("Player.Health") == nullptr);
        assert(cleared->Find("Player.State") != nullptr &&
               cleared->Find("Player.State")->type == BINDING::ValueType::Float);
        InScope(params.host, adapterE, [&] { assert(Params::GetFloat("Player.Health", -1.0f) == -1.0f); });
    }
}

// ------------------------------------------------------------------------------------------------
// 卡 5：出錯の隔離。空ポインタ・零除算・throw・CHECK(false)・スタック溢れ・協程の中の例外の六つ。どれも落ちずに
// その部品だけが止まり、物体名・型・回呼・場所が記録される。他の部品は動き続け、Play を始め直すと記録は空になる。
// ------------------------------------------------------------------------------------------------
volatile bool gKeepRecursing = true;

__declspec(noinline) int RecurseForever(int depth) {
    volatile char pad[1024];
    pad[0] = static_cast<char>(depth);
    if (gKeepRecursing) {
        return RecurseForever(depth + 1) + pad[0];
    }
    return pad[0];
}

struct Faulty : HIKARI::Component {
    HIKARI_COMPONENT(Faulty)
    void OnStart() override {
        if (mode == 6) {
            (void)ThrowLater();
        }
    }
    void Update(float) override {
        switch (mode) {
        case 1: {
            int* volatile pointer = nullptr;
            *pointer = 1;
            break;
        }
        case 2: {
            volatile int zero = 0;
            volatile int one = 1;
            result = one / zero;
            break;
        }
        case 3: throw std::runtime_error("わざと投げた");
        case 4: HIKARI_CHECK(mode != 4, "わざと失敗"); break;
        case 5: result = RecurseForever(0); break;
        default: break;
        }
    }
    HIKARI::Task ThrowLater() {
        co_await HIKARI::WaitFrames{1};
        throw std::runtime_error("協程の中で投げた");
    }
    int mode = 0;
    volatile int result = 0;
};

void VerifyGameFaults() {
    using namespace HIKARI;
    GameFixture fixture{};
    constexpr const char* kNames[] = {"NullPointer", "DivideByZero", "Throw", "Check", "StackOverflow", "TaskThrow"};
    std::vector<Faulty*> faulty{};
    for (int mode = 1; mode <= 6; ++mode) {
        GameObject* object = fixture.world.CreateObject(kNames[mode - 1]);
        assert(object != nullptr);
        AddGameComponent(*object, fixture.components, "Test.Faulty");
        Faulty* component = ComponentOf<Faulty>(*object);
        assert(component != nullptr);
        component->mode = mode;
        faulty.push_back(component);
    }
    GAME::GameComponentAdapter* healthyAdapter = nullptr;
    Runner* healthy = fixture.AddRunner("Healthy", healthyAdapter);
    InScope(fixture.host, healthyAdapter, [&] { (void)healthy->Forever(); });

    for (int frame = 0; frame < 4; ++frame) {
        fixture.Step();
    }
    for (Faulty* component : faulty) {
        assert(component->IsStopped());
    }
    assert(!healthy->IsStopped() && healthy->ticks >= 2);
    const std::vector<GAME::GameFaultRecord>& faults = fixture.host.GetFaults();
    assert(faults.size() == 6u);
    for (const GAME::GameFaultRecord& fault : faults) {
        std::printf("[GameFault] %s/%s %s at %s (%s): %s\n", fault.object.c_str(), fault.owner.c_str(),
                    fault.callback.c_str(), fault.location.c_str(), fault.function.c_str(), fault.reason.c_str());
        assert(fault.owner == "Test.Faulty" && !fault.object.empty() && !fault.reason.empty());
    }
    const auto find = [&faults](std::string_view object) -> const GAME::GameFaultRecord& {
        const auto found = std::find_if(faults.begin(), faults.end(), [object](const GAME::GameFaultRecord& fault) {
            return fault.object == object;
        });
        assert(found != faults.end());
        return *found;
    };
    assert(find("NullPointer").reason.find("access violation") != std::string::npos);
    assert(find("NullPointer").callback == "Update" && !find("NullPointer").location.empty());
    assert(find("DivideByZero").reason.find("divide by zero") != std::string::npos);
    assert(find("Throw").reason.find("わざと投げた") != std::string::npos);
    assert(find("Check").reason.find("わざと失敗") != std::string::npos &&
           find("Check").location.find("HIKARI_WorldQuerySdkSmoke.cpp:") != std::string::npos);
    assert(find("StackOverflow").reason.find("stack overflow") != std::string::npos);
    assert(find("TaskThrow").callback == "Task" &&
           find("TaskThrow").reason.find("協程の中で投げた") != std::string::npos);
    // 場所が DbgHelp で引ければ源のファイル:行（PDB が無ければモジュール+ずれ）。
    assert(find("NullPointer").location.find("HIKARI_WorldQuerySdkSmoke.cpp:") != std::string::npos ||
           find("NullPointer").location.find("+0x") != std::string::npos);

    // 診断の JSON（編集器の結果・面板が読む）。
    const nlohmann::json diagnostics = GAME::DescribeGameRuntime(fixture.world);
    assert(diagnostics.at("stopped").size() == 6u && diagnostics.at("frames").get<uint64_t>() >= 4u);
    assert(!diagnostics.at("timings").empty());

    // Play を止めて始め直すと記録は空になる。
    fixture.Step(false);
    fixture.Step(true);
    assert(fixture.host.GetFaults().empty());
}

// ------------------------------------------------------------------------------------------------
// HIKARI_PERSIST（場面をまたぐシステム）、STATE の uint64_t・double、顿帧の優先度、RegisterGameLayer。
// ------------------------------------------------------------------------------------------------
void VerifyGameSessionSystems() {
    using namespace HIKARI;
    gSessionStarted = gSessionDestroyed = gSessionEvents = gSessionTimers = gSessionLoops = 0;
    {
        GameFixture fixture{};
        fixture.host.BindSystemTypes(&fixture.systems);
        // 登録：型は登録表にあるが、場面の予定表にも「部品があれば」の規則にも入らない（HIKARI_USES も無視）。
        const SystemTypeInfo* info = fixture.systems.Find("Test.SessionKeeper");
        assert(info != nullptr && info->sessionPersistent);
        for (const ComponentSystemRule& rule : fixture.policy.GetRules()) {
            assert(rule.systemId != "Test.SessionKeeper");
        }
        assert(SessionKeeper::HikariFieldList().count == 2u);

        // 編集中（Play でない）は作らない。Play の最初のフレームで一つだけ作って OnStart。
        fixture.Step(false);
        assert(fixture.host.GetSessionSystems().empty() && gSessionStarted == 0);
        fixture.Step(true);
        assert(fixture.host.GetSessionSystems().size() == kSessionSystemTypes && gSessionStarted == 1);
        GAME::GameSystemAdapter* adapter = fixture.host.GetSessionSystems().front().get();
        auto* keeper = static_cast<SessionKeeper*>(adapter->GetSystem());
        for (int index = 0; index < 8; ++index) {
            fixture.Step();
        }
        assert(keeper->frames == 9u && std::abs(keeper->total - 9.0 * 0.02) < 1.0e-6);
        assert(gTrackedAlive == 1 && gSessionLoops >= 1 && gSessionTimers >= 1);
        {
            GAME::GameCallScopeGuard scope(GAME::GameCallScope{&fixture.host, nullptr, adapter, "test"});
            keeper->Emit(SessionPing{2});
        }
        fixture.host.DeliverEvents();
        assert(gSessionEvents == 2);

        // 場面の入れ替え（世界を空にして Reset(true)）：システムは壊れず、購読・時間の予約・協程も続く。
        // 届く前のイベントは捨てられる。
        {
            GAME::GameCallScopeGuard scope(GAME::GameCallScope{&fixture.host, nullptr, adapter, "test"});
            keeper->Emit(SessionPing{100});
        }
        GameObject* oldObject = fixture.world.CreateObject("OldScene");
        assert(oldObject != nullptr);
        fixture.world.Clear();
        fixture.host.Reset(true);
        assert(fixture.host.GetSessionSystems().size() == kSessionSystemTypes &&
               fixture.host.GetSessionSystems().front().get() == adapter);
        assert(gSessionDestroyed == 0 && gTrackedAlive == 1 && fixture.host.GetLiveTaskCount() == 1u);
        const int loopsBefore = gSessionLoops;
        const int timersBefore = gSessionTimers;
        GameObject* newObject = fixture.world.CreateObject("NewScene");
        assert(newObject != nullptr);
        AddGameComponent(*newObject, fixture.components, "Test.Probe");
        for (int index = 0; index < 8; ++index) {
            fixture.Step();
        }
        assert(gSessionEvents == 2 && gSessionStarted == 1 && keeper->frames == 17u);
        assert(gSessionLoops > loopsBefore && gSessionTimers > timersBefore);
        {
            GAME::GameCallScopeGuard scope(GAME::GameCallScope{&fixture.host, nullptr, adapter, "test"});
            keeper->Emit(SessionPing{3});
        }
        fixture.host.DeliverEvents();
        assert(gSessionEvents == 5);

        // 顿帧の優先度：既定 200、サービスで替えられ、Play が終わると既定へ戻る。
        assert(fixture.host.GetHitStopPriority() == GAME::GameHost::kDefaultHitStopPriority);
        {
            GAME::GameCallScopeGuard scope(GAME::GameCallScope{&fixture.host, nullptr, adapter, "test"});
            Time::SetHitStopPriority(500);
        }
        assert(fixture.host.GetHitStopPriority() == 500);

        // Play を止めると OnDestroy して壊れる（協程も）。始め直すと新しく作る。
        fixture.Step(false);
        assert(fixture.host.GetSessionSystems().empty() && gSessionDestroyed == 1 && gTrackedAlive == 0);
        assert(fixture.host.GetHitStopPriority() == GAME::GameHost::kDefaultHitStopPriority);
        fixture.Step(true);
        assert(fixture.host.GetSessionSystems().size() == kSessionSystemTypes && gSessionStarted == 2 &&
               gTrackedAlive == 1);

        // DLL の差し替え・終了（Reset）でも壊す。
        fixture.world.Clear();
        fixture.host.Reset();
        assert(fixture.host.GetSessionSystems().empty() && gSessionDestroyed == 2 && gTrackedAlive == 0);
    }

    // 移行用の入口：旧い登録が残るモジュールから、同じ DLL の新しい部品・システムを機能として登録できる。
    {
        RuntimeFeatureCatalog catalog{};
        assert(RegisterGameLayer(catalog, "Test"));
        const std::vector<std::string> ids = catalog.GetFeatureIds();
        assert(std::find(ids.begin(), ids.end(), "Test.Game") != ids.end());
        // 場面の予定表の既定には、場面をまたぐシステムも「部品があれば」のシステムも入らない。
        for (const SceneSystemData& entry : catalog.CreateDefaultSceneSystems()) {
            assert(entry.systemId != "Test.SessionKeeper" && entry.systemId != "Test.Watcher");
        }
        catalog.Clear();
    }
}

// ------------------------------------------------------------------------------------------------
// Extend の入口：回呼の中の世界のビュー・時刻（固定ステップの段はその歩の物）・Entity と手綱の取り替え。
// ------------------------------------------------------------------------------------------------
void VerifyExtendWorld() {
    using namespace HIKARI;
    GameFixture fixture{};
    GameObject* object = fixture.world.CreateObject("Reacher");
    assert(object != nullptr);
    AddGameComponent(*object, fixture.components, "Test.Reacher");
    Reacher* reacher = ComponentOf<Reacher>(*object);
    assert(reacher != nullptr);
    fixture.Step();
    fixture.FixedStep(41u);
    assert(reacher->fixedSeen == 41u && reacher->handleValid && reacher->taskFixedSeen == 41u);
    fixture.Step();
    assert(!reacher->updateSawFixed && reacher->updateFrame == fixture.frame.frameIndex);

    // 回呼の外では空の値。
    const Entity self = reacher->Self();
    assert(!Extend::CurrentWorld().IsValid() && !Extend::CurrentFrame().isFixedStep);
    assert(!Extend::HandleOf(self).IsValid());
    GameProjectObjectHandle handle{};
    InScope(fixture.host, nullptr, [&] {
        handle = Extend::HandleOf(self);
        assert(handle.IsValid() && handle.value == self.Raw());
        // 空・別の世界の手綱は空の Entity。
        const GameProjectObjectHandle otherWorld{GameProjectWorldHandle{handle.world.value + 1u}, handle.value};
        assert(!Extend::EntityOf(GameProjectObjectHandle{}) && !Extend::EntityOf(otherWorld));
    });
    // 消えた物体の手綱・Entity も空。
    assert(fixture.world.DestroyObject(object->GetRuntimeHandle()) == WorldMutationResult::Success);
    InScope(fixture.host, nullptr, [&] { assert(!Extend::HandleOf(self).IsValid() && !Extend::EntityOf(handle)); });
}

// ------------------------------------------------------------------------------------------------
// 編集器の検査器の「実行中の値」：Play 中の部品の STATE だけを行で返す（FIELD・組の見出しは出さない）。
// ------------------------------------------------------------------------------------------------
void VerifyComponentStateLines() {
    using namespace HIKARI;
    GameFixture fixture{};
    GameObject* object = fixture.world.CreateObject("Watched");
    assert(object != nullptr);
    AddGameComponent(*object, fixture.components, "Test.Probe");
    const uint64_t handle = object->GetRuntimeHandle().ToValue();
    fixture.Step(false);
    assert(GAME::DescribeGameComponentState(fixture.world, handle, "Test.Probe").empty());
    fixture.Step();
    fixture.Step();
    const std::vector<std::string> lines = GAME::DescribeGameComponentState(fixture.world, handle, "Test.Probe");
    assert(lines.size() == 1u && lines.front().rfind("timer: ", 0) == 0);
    assert(GAME::DescribeGameComponentState(fixture.world, handle, "Test.Other").empty());
    assert(GAME::DescribeGameComponentState(fixture.world, 0u, "Test.Probe").empty());
}

// ------------------------------------------------------------------------------------------------
// 表示名・NOTE・資産の FIELD（PostProfile / Sequence）、イベント流水、Debug の線・球・箱・文字の持続。
// ------------------------------------------------------------------------------------------------
struct Named : HIKARI::Component {
    HIKARI_COMPONENT(Named, "表示名")
    HIKARI_NOTE("説明の一行")
    HIKARI_FIELD(HIKARI::Sequence, intro, {}, "演出")
    HIKARI_FIELD(HIKARI::PostProfile, grade, {}, "後処理")
    HIKARI_STATE(int, ticks, 0)
    void Update(float) override { ++ticks; }
};

void VerifyGameDiagnosticsExtras() {
    using namespace HIKARI;
    static_assert(Probe::kHikariDisplayName.empty() && Named::kHikariDisplayName == "表示名");

    GameFixture fixture{};
    // 表示名：書けば検査器の見出しに、書かなければ型名。型 ID は変わらない。
    assert(fixture.components.Find("Test.Named")->presentation.displayName == "表示名");
    assert(fixture.components.Find("Test.Probe")->presentation.displayName == "Probe");
    assert(fixture.components.Find("Test.Named")->typeName == "Test.Named");

    // NOTE と資産の FIELD：NOTE は保存せず、資産は同じ $hikari.assetGuid の形で往復する。STATE の行にも NOTE は出ない。
    assert(Named::HikariFieldList().count == 4u);
    GameObject* object = fixture.world.CreateObject("Describer");
    assert(object != nullptr);
    AddGameComponent(*object, fixture.components, "Test.Named");
    GAME::GameComponentAdapter* namedAdapter = nullptr;
    Named* named = ComponentOf<Named>(*object, &namedAdapter);
    assert(named != nullptr && namedAdapter != nullptr);
    nlohmann::json saved{};
    namedAdapter->Serialize(saved);
    assert(saved.size() == 2u && saved.at("intro").contains("$hikari.assetGuid") &&
           saved.at("grade").contains("$hikari.assetGuid"));
    const nlohmann::json stored = {{"intro", {{"$hikari.assetGuid", "0123456789abcdef0123456789abcdef"}}},
                                   {"grade", {{"$hikari.assetGuid", "fedcba9876543210fedcba9876543210"}}}};
    std::string diagnostic{};
    assert(namedAdapter->TryDeserialize(stored, diagnostic));
    assert(named->intro.IsSet() && std::string(named->intro.guid) == "0123456789abcdef0123456789abcdef" &&
           std::string(named->grade.guid) == "fedcba9876543210fedcba9876543210");
    nlohmann::json resaved{};
    namedAdapter->Serialize(resaved);
    assert(resaved == stored);
    fixture.Step();
    fixture.Step();
    const std::vector<std::string> lines =
        GAME::DescribeGameComponentState(fixture.world, object->GetRuntimeHandle().ToValue(), "Test.Named");
    assert(lines.size() == 1u && lines.front().rfind("ticks: ", 0) == 0);

    // イベント流水：定向・全体・宛先が消えた時・巡の上限・輪の長さ。
    GameObject* attacker = fixture.world.CreateObject("Attacker");
    GameObject* victim = fixture.world.CreateObject("Victim");
    assert(attacker != nullptr && victim != nullptr);
    AddGameComponent(*attacker, fixture.components, "Test.Probe");
    AddGameComponent(*victim, fixture.components, "Test.Probe");
    GAME::GameComponentAdapter* attackerAdapter = nullptr;
    Probe* attackerProbe = ComponentOf<Probe>(*attacker, &attackerAdapter);
    Probe* victimProbe = ComponentOf<Probe>(*victim);
    assert(attackerProbe != nullptr && victimProbe != nullptr);
    fixture.Step(false);
    fixture.Step(true); // Play を始め直す：流水は空から
    assert(fixture.host.Events().GetLoggedTotal() == 0u);
    const Entity victimEntity = victimProbe->Self();
    InScope(fixture.host, attackerAdapter, [&] {
        attackerProbe->Send(victimEntity, Damage{5.0f});
        attackerProbe->Emit(Damage{1.0f});
    });
    fixture.host.DeliverEvents();
    std::vector<GAME::EventLogEntry> log{};
    fixture.host.Events().CopyLog(log);
    assert(log.size() == 2u);
    assert(log[0].type == "GameLayerTest::Damage" && log[0].directed &&
           log[0].outcome == GAME::EventOutcome::Delivered);
    assert(std::string(log[0].fromName) == "Attacker" && std::string(log[0].toName) == "Victim" &&
           log[0].components == 1u && log[0].depth == 0u);
    assert(!log[1].directed && log[1].outcome == GAME::EventOutcome::Delivered && log[1].components == 2u &&
           log[1].to == 0u);
    // 診断の JSON にも同じ流水が出る。
    const nlohmann::json runtime = GAME::DescribeGameRuntime(fixture.world);
    assert(runtime.at("events").size() == 2u);
    assert(runtime.at("events")[0].at("from") == "Attacker" && runtime.at("events")[0].at("to") == "Victim" &&
           runtime.at("events")[0].at("toKind") == "object" && runtime.at("events")[0].at("outcome") == "delivered");
    assert(runtime.at("events")[1].at("toKind") == "broadcast" && runtime.at("events")[1].contains("fromEntity"));
    assert(runtime.at("eventTotals").at("logged") == 2u);

    // 宛先が消えている Send は捨てて、理由と物体名（消えた後でも）を残す。
    InScope(fixture.host, attackerAdapter, [&] {
        attackerProbe->Send(victimEntity, Damage{9.0f});
        victimEntity.Destroy();
    });
    fixture.host.DeliverEvents();
    fixture.host.Events().CopyLog(log);
    assert(log.size() == 3u && log.back().outcome == GAME::EventOutcome::DroppedDeadTarget &&
           std::string(log.back().toName) == "Victim");
    assert(fixture.host.Events().GetStats().droppedDeadTarget == 1u);

    // 巡の上限で捨てた一件が流水に出る（八巡の送達の後ろ）。
    attackerProbe->loop = true;
    InScope(fixture.host, attackerAdapter, [&] { attackerProbe->Emit(Ping{0}); });
    fixture.host.DeliverEvents();
    fixture.host.Events().CopyLog(log);
    const size_t logged = log.size();
    assert(std::count_if(log.begin(), log.end(), [](const GAME::EventLogEntry& entry) {
               return entry.type == "GameLayerTest::Ping" && entry.outcome == GAME::EventOutcome::DroppedDepth;
           }) == 1);
    assert(log[logged - 1].outcome == GAME::EventOutcome::DroppedDepth);
    assert(log[logged - 2].depth == 7u && log[logged - 2].outcome == GAME::EventOutcome::Delivered);
    attackerProbe->loop = false;

    // 輪は最近 256 件だけ（古い物から落ちる）。
    InScope(fixture.host, attackerAdapter, [&] {
        for (int index = 0; index < 300; ++index) {
            attackerProbe->Emit(Damage{static_cast<float>(index)});
        }
    });
    fixture.host.DeliverEvents();
    fixture.host.Events().CopyLog(log);
    assert(log.size() == GAME::GameEventBus::kLogCapacity && fixture.host.Events().GetLoggedTotal() > 300u);
    assert(log.back().type == "GameLayerTest::Damage" && log.front().type == "GameLayerTest::Damage");
    // Play を始め直すと流水は空になる。
    fixture.Step(false);
    fixture.Step(true);
    fixture.host.Events().CopyLog(log);
    assert(log.empty() && fixture.host.Events().GetLoggedTotal() == 0u);

    // 記述子の並びの版が違う DLL は登録を断られ、何も登録されない。
    {
        ComponentRegistry strangerComponents{};
        WorldMassSchemaRegistry strangerMass{};
        SystemTypeRegistry strangerSystems{};
        ComponentSystemPolicy strangerPolicy{};
        RuntimeFeatureContext strangerContext =
            RuntimeFeatureContextAccess::Create(strangerComponents, strangerMass, strangerSystems, strangerPolicy);
        const detail::ModuleTypes& moduleTypes = detail::Types();
        assert(!detail::RegisterGameModuleRaw(
            strangerContext, detail::GameModuleDesc{"Stranger", moduleTypes.components, moduleTypes.systems},
            detail::kGameLayerLayoutVersion + 1u));
        assert(strangerComponents.Find("Stranger.Probe") == nullptr &&
               strangerSystems.Find("Stranger.Watcher") == nullptr);
    }

#if !defined(HIKARI_SHIPPING)
    // Debug の持続：0 秒は一度描いたら消え、正の秒は実時間（unscaledDt）で減って消える。描くまでは残る。
    GameObject* drawer = fixture.world.CreateObject("Drawer");
    assert(drawer != nullptr);
    AddGameComponent(*drawer, fixture.components, "Test.Probe");
    GAME::GameComponentAdapter* drawerAdapter = nullptr;
    (void)ComponentOf<Probe>(*drawer, &drawerAdapter);
    InScope(fixture.host, drawerAdapter, [] {
        HIKARI::Debug::Line({0, 0, 0}, {1, 0, 0}, HIKARI::Color{});
        HIKARI::Debug::Sphere({0, 0, 0}, 1.0f, HIKARI::Color{}, 0.05f);
        HIKARI::Debug::Box({0, 0, 0}, {1, 1, 1}, HIKARI::Color{}, 0.0f);
        HIKARI::Debug::Text({0, 0, 0}, "label", HIKARI::Color{}, 0.0f);
        HIKARI::Debug::Line({0, 0, 0}, {std::nanf(""), 0, 0}, HIKARI::Color{}); // 数でない座標は覚えない
    });
    assert(fixture.host.GetDebugDrawCount() == 4u);
    // 文字はフレーム末（EndFrame）に提出される（Ui の無いこの試験でも「描いた」印は付く）。線・球・箱は描画の始め。
    fixture.Step(); // 描く前の線・球・箱は消えない
    assert(fixture.host.GetDebugDrawCount() == 4u);
    fixture.host.SubmitDebugStrokes();
    fixture.Step(); // 0 秒の線・箱と文字は一度描いたので消え、球（0.05 - 0.02）だけ残る
    assert(fixture.host.GetDebugDrawCount() == 1u);
    fixture.host.SubmitDebugStrokes();
    fixture.Step(); // 0.03 - 0.02
    assert(fixture.host.GetDebugDrawCount() == 1u);
    fixture.host.SubmitDebugStrokes();
    fixture.Step(); // 0.01 - 0.02 → 尽きた
    assert(fixture.host.GetDebugDrawCount() == 0u);
#endif
}

// ------------------------------------------------------------------------------------------------
// FIELD の選択肢：Group の延続（書いた項目から次の Group まで）・Group("") で組なしへ・Group(名, false) で閉じて始める・Step・
// int の上限（Range は double で持つ）・SceneAsset と Color3 の往復。FieldInfo は DLL の中だけの構造体で、検査器への呼び出しの
// 並びを記録する受け手で確かめる。
// ------------------------------------------------------------------------------------------------
struct Grouped : HIKARI::Component {
    HIKARI_COMPONENT(Grouped)
    HIKARI_FIELD(int, a, 0, "a")                                 // 組なし
    HIKARI_FIELD(int, b, 0, "b", HIKARI::Group("移動"))          // 組の始め
    HIKARI_FIELD(int, c, 0, "c")                                 // 続く
    HIKARI_NOTE("c の説明")                                      // 組の中に出る
    HIKARI_FIELD(int, d, 0, "d", HIKARI::Group("見た目", false)) // 閉じて始まる
    HIKARI_FIELD(int, e, 0, "e")                                 // 続く（閉じたまま）
    HIKARI_FIELD(int, f, 0, "f", HIKARI::Group(""))              // 組なしに戻る
    HIKARI_FIELD(int, g, 0, "g")
    HIKARI_FIELD(float, h, 1.0f, "h", HIKARI::Step(0.5f)) // 範囲なしの Step
    HIKARI_FIELD(float, i, 1.0f, "i", HIKARI::Range(0, 10), HIKARI::Step(0.25f))
    HIKARI_FIELD(float, j, 1.0f, "j", HIKARI::Range(0, 10)) // Step なしは 0.1
    HIKARI_FIELD(int, big, 0, "big", HIKARI::Range(0, 2147483647))
    HIKARI_FIELD(int, small, 5, "small", HIKARI::Range(1, 9))
    HIKARI_FIELD(HIKARI::SceneAsset, next, {}, "next")
    HIKARI_FIELD(HIKARI::Color3, tint, (HIKARI::Color3{0.2f, 0.4f, 0.6f}), "tint")
    HIKARI_STATE(int, running, 0)
};

// 検査器への呼び出しを文字の列に記録する受け手。Section は defaultOpen のとおり開く・閉じる。
class RecordingInspector final : public HIKARI::IInspectorBuilder {
public:
    void SetContext(const HIKARI::InspectorContext& context) override { context_ = context; }
    const HIKARI::InspectorContext& GetContext() const noexcept override { return context_; }
    void Text(std::string_view text) override { calls.push_back("Text:" + std::string(text)); }
    bool Section(std::string_view label, bool defaultOpen) override {
        calls.push_back("Section:" + std::string(label) + (defaultOpen ? ":open" : ":closed"));
        return defaultOpen;
    }
    bool Button(std::string_view) override { return false; }
    bool Bool(const HIKARI::AuthoringFieldDescriptor& field, bool&) override { return Note("Bool", field); }
    bool Int(const HIKARI::AuthoringFieldDescriptor& field, int&) override { return Note("Int", field); }
    bool Float(const HIKARI::AuthoringFieldDescriptor& field, float&) override { return Note("Float", field); }
    bool FloatRange(const HIKARI::AuthoringFieldDescriptor& field, float&, float minimum, float maximum,
                    float speed) override {
        calls.push_back("FloatRange:" + std::string(field.id));
        ranges.push_back({std::string(field.id), minimum, maximum, speed});
        return false;
    }
    bool TypedValue(const HIKARI::AuthoringFieldDescriptor&, HIKARI::BINDING::Value&, bool, float, float,
                    float) override {
        return false;
    }
    bool Color3(const HIKARI::AuthoringFieldDescriptor& field, float&, float&, float&) override {
        return Note("Color3", field);
    }
    bool Vec2(const HIKARI::AuthoringFieldDescriptor&, float&, float&) override { return false; }
    bool Vec3(const HIKARI::AuthoringFieldDescriptor&, float&, float&, float&) override { return false; }
    bool String(const HIKARI::AuthoringFieldDescriptor& field, std::string&) override { return Note("String", field); }
    // 編集器の component.type.describe はこの呼び出しを型 inputActionId として出す。
    bool InputActionIdPicker(const HIKARI::AuthoringFieldDescriptor& field,
                             std::span<const HIKARI::INPUT::InputActionValueType> types, std::string&) override {
        std::string call = "InputAction:" + std::string(field.id);
        for (const HIKARI::INPUT::InputActionValueType type : types) {
            call += ":" + std::string(HIKARI::INPUT::ToString(type));
        }
        calls.push_back(std::move(call));
        return false;
    }
    bool RuntimeVariableIdPicker(const HIKARI::AuthoringFieldDescriptor&, std::span<const HIKARI::BINDING::ValueType>,
                                 std::string&) override {
        return false;
    }
    bool RuntimeEventIdPicker(const HIKARI::AuthoringFieldDescriptor&, HIKARI::AuthoringEventPayloadPolicy,
                              HIKARI::BINDING::ValueType, std::string&) override {
        return false;
    }
    bool Choice(const HIKARI::AuthoringFieldDescriptor&, int&, std::span<const HIKARI::AuthoringChoice>) override {
        return false;
    }
    bool AssetIdPicker(const HIKARI::AuthoringFieldDescriptor& field, HIKARI::AssetType, std::string&) override {
        return Note("Asset", field);
    }
    bool SceneIdPicker(const HIKARI::AuthoringFieldDescriptor& field, std::string&) override {
        return Note("Scene", field);
    }
    bool SceneObjectIdPicker(const HIKARI::AuthoringFieldDescriptor&, HIKARI::SceneObjectId&) override { return false; }
    bool ModuleAssetIdPicker(const HIKARI::AuthoringFieldDescriptor& field, std::string_view moduleAssetTypeId,
                             std::string&) override {
        calls.push_back("ModuleAsset:" + std::string(field.id) + ":" + std::string(moduleAssetTypeId));
        return false;
    }

    struct RangeCall {
        std::string id{};
        float minimum = 0.0f;
        float maximum = 0.0f;
        float speed = 0.0f;
    };
    std::vector<std::string> calls{};
    std::vector<RangeCall> ranges{};

private:
    bool Note(const char* kind, const HIKARI::AuthoringFieldDescriptor& field) {
        calls.push_back(std::string(kind) + ":" + std::string(field.id));
        return false;
    }
    HIKARI::InspectorContext context_{};
};

void VerifyFieldOptions() {
    using namespace HIKARI;
    GameFixture fixture{};
    // FieldInfo の組：書いた所から次の Group まで続き、NOTE も直前の項目と同じ組。Group("") で組なしに戻る。
    struct Expected {
        const char* id;
        const char* group;
        bool open;
    };
    const Expected expected[] = {
        {"a", "", true},        {"b", "移動", true},    {"c", "移動", true}, {"", "移動", true},
        {"d", "見た目", false}, {"e", "見た目", false}, {"f", "", true},     {"g", "", true},
        {"h", "", true},        {"i", "", true},        {"j", "", true},     {"big", "", true},
        {"small", "", true},    {"next", "", true},     {"tint", "", true},  {"running", "", true}};
    size_t index = 0u;
    for (const detail::FieldInfo* field = Grouped::HikariFieldList().head; field != nullptr; field = field->next) {
        assert(index < std::size(expected));
        assert(field->id == expected[index].id);
        assert(field->options.group == expected[index].group && field->options.groupOpen == expected[index].open);
        ++index;
    }
    assert(index == std::size(expected));
    // Step は書いた float だけ。Range と一緒でも、Range だけでも（既定 0.1）。
    const detail::FieldInfo* stepField = nullptr;
    for (const detail::FieldInfo* field = Grouped::HikariFieldList().head; field != nullptr; field = field->next) {
        if (field->id == "h") {
            stepField = field;
            assert(field->options.hasStep && field->options.step == 0.5f && !field->options.hasRange);
        } else if (field->id == "i") {
            assert(field->options.hasStep && field->options.step == 0.25f && field->options.hasRange);
        } else if (field->id == "j") {
            assert(!field->options.hasStep && field->options.step == 0.1f);
        } else if (field->id == "big") {
            assert(field->options.hi == 2147483647.0 && field->options.lo == 0.0);
        }
    }
    assert(stepField != nullptr);

    // 検査器へ：閉じて始まる組の中（d・e）は呼ばれず、Group("") の後（f・g）は組の外。組の見出しは Section(名, 開くか)。
    GameObject* object = fixture.world.CreateObject("Grouped");
    assert(object != nullptr);
    AddGameComponent(*object, fixture.components, "Test.Grouped");
    GAME::GameComponentAdapter* adapter = nullptr;
    Grouped* grouped = ComponentOf<Grouped>(*object, &adapter);
    assert(grouped != nullptr && adapter != nullptr);
    RecordingInspector inspector{};
    adapter->BuildInspector(inspector);
    assert((inspector.calls == std::vector<std::string>{"Int:a", "Section:移動:open", "Int:b", "Int:c", "Text:c の説明",
                                                        "Section:見た目:closed", "Int:f", "Int:g", "FloatRange:h",
                                                        "FloatRange:i", "FloatRange:j", "Int:big", "Int:small",
                                                        "Scene:next", "Color3:tint"}));
    // h：Step だけ → 範囲は float の端、幅 0.5。i：範囲 0..10、幅 0.25。j：範囲 0..10、幅は既定の 0.1。
    assert(inspector.ranges.size() == 3u);
    assert(inspector.ranges[0].id == "h" && inspector.ranges[0].speed == 0.5f &&
           inspector.ranges[0].minimum < -3.0e38f && inspector.ranges[0].maximum > 3.0e38f);
    assert(inspector.ranges[1].id == "i" && inspector.ranges[1].speed == 0.25f && inspector.ranges[1].minimum == 0.0f &&
           inspector.ranges[1].maximum == 10.0f);
    assert(inspector.ranges[2].id == "j" && inspector.ranges[2].speed == 0.1f);

    // 保存と読込：int の上限・範囲への収め・SceneAsset・Color3 の往復。Color3 は [r, g, b]。
    nlohmann::json saved{};
    adapter->Serialize(saved);
    assert(!saved.contains("running") && saved.at("tint") == nlohmann::json::array({0.2f, 0.4f, 0.6f}));
    assert(saved.at("next").contains("$hikari.assetGuid") && saved.at("next").at("$hikari.assetGuid") == "");
    const nlohmann::json stored = {{"big", 2147483647},
                                   {"small", 99},
                                   {"next", {{"$hikari.assetGuid", "0123456789abcdef0123456789abcdef"}}},
                                   {"tint", {0.9f, 0.8f, 0.7f}}};
    std::string diagnostic{};
    assert(adapter->TryDeserialize(stored, diagnostic));
    assert(grouped->big == 2147483647 && grouped->small == 9);
    assert(grouped->next.IsSet() && std::string(grouped->next.guid) == "0123456789abcdef0123456789abcdef");
    assert(grouped->tint.r == 0.9f && grouped->tint.g == 0.8f && grouped->tint.b == 0.7f);
    nlohmann::json resaved{};
    adapter->Serialize(resaved);
    assert(resaved.at("big") == 2147483647 && resaved.at("small") == 9 && resaved.at("next") == stored.at("next") &&
           resaved.at("tint") == stored.at("tint"));
    // 範囲外の大きな値（int の上限を超える）も、型の範囲に収まる。
    assert(adapter->TryDeserialize(nlohmann::json{{"big", 4000000000ll}}, diagnostic));
    assert(grouped->big == 2147483647);
    assert(adapter->TryDeserialize(nlohmann::json{{"big", -5}}, diagnostic) && grouped->big == 0);
}

// ------------------------------------------------------------------------------------------------
// DataAsset の Kind：Kind を書いた項目は検査器でその種類のモジュール資産だけを選ばせ、保存は {"$hikari.assetGuid": GUID}
// （旧い PropertyFields::ModuleAsset と同じ形。行為木の tree はこの形で場面に残っている）。書かない項目は素の文字のまま。
// ------------------------------------------------------------------------------------------------
// Action は入力の動作の選択（旧い PropertyFields::InputAction と同じ。保存は動作の名前の素の文字）。AnimClip は文字の欄。
struct TreeUser : HIKARI::Component {
    HIKARI_COMPONENT(TreeUser)
    HIKARI_FIELD(HIKARI::DataAsset, tree, {}, "Tree", HIKARI::Kind("BehaviorKit.Tree"))
    HIKARI_FIELD(HIKARI::DataAsset, table, {}, "Table")
    HIKARI_FIELD(HIKARI::Action, advance, {"Gameplay.Jump"}, "Advance Action")
    HIKARI_FIELD(HIKARI::AnimClip, clip, {"Idle"}, "Clip")
};

void VerifyDataAssetKind() {
    using namespace HIKARI;
    GameFixture fixture{};
    for (const detail::FieldInfo* field = TreeUser::HikariFieldList().head; field != nullptr; field = field->next) {
        assert(field->options.assetKind == (field->id == "tree" ? "BehaviorKit.Tree" : ""));
    }
    GameObject* object = fixture.world.CreateObject("TreeUser");
    assert(object != nullptr);
    AddGameComponent(*object, fixture.components, "Test.TreeUser");
    GAME::GameComponentAdapter* adapter = nullptr;
    TreeUser* user = ComponentOf<TreeUser>(*object, &adapter);
    assert(user != nullptr && adapter != nullptr);
    RecordingInspector inspector{};
    adapter->BuildInspector(inspector);
    // Kind の無い DataAsset はモジュールの資産すべて（種類 ID が空）。Action は全部の値型の動作から選ぶ。
    assert((inspector.calls ==
            std::vector<std::string>{"ModuleAsset:tree:BehaviorKit.Tree", "ModuleAsset:table:",
                                     "InputAction:advance:Button:Axis1D:Axis2D", "String:clip"}));

    // 旧い場面の値（ModuleAsset・InputAction の保存の形）をそのまま読み、同じ形で書き戻す。Kind の有無に依らず DataAsset は
    // {"$hikari.assetGuid": GUID}。Action は "Gameplay." を省いた名前も書いたままの文字で残す。
    const nlohmann::json stored = {{"tree", {{"$hikari.assetGuid", "fedcba9876543210fedcba9876543210"}}},
                                   {"table", {{"$hikari.assetGuid", "0123456789abcdef0123456789abcdef"}}},
                                   {"advance", "Move"},
                                   {"clip", "Run"}};
    std::string diagnostic{};
    assert(adapter->TryDeserialize(stored, diagnostic));
    assert(std::string(user->tree.guid) == "fedcba9876543210fedcba9876543210" &&
           std::string(user->table.guid) == "0123456789abcdef0123456789abcdef");
    assert(user->advance.name == "Move" && user->clip.name == "Run");
    nlohmann::json resaved{};
    adapter->Serialize(resaved);
    assert(resaved == stored);
    // 読むのは印の形だけ：素の文字の GUID は読まない（今の値のまま）。
    assert(adapter->TryDeserialize(nlohmann::json{{"table", "00000000000000000000000000000001"}}, diagnostic));
    assert(std::string(user->table.guid) == "0123456789abcdef0123456789abcdef");
    // 既定値：DataAsset は空の印。Action・AnimClip は名前の素の文字。
    const ComponentTypeInfo* info = fixture.components.Find("Test.TreeUser");
    // 追加モジュールとして読み込んでいないモジュール（項目のゲーム本体と同じ扱い）の部品の分類は "Game"。
    assert(info != nullptr && info->presentation.category == "Game" &&
           !RUNTIME::IsInstalledGameProjectModule("Test"));
    nlohmann::json defaults{};
    info->initializeDefaults({}, defaults);
    assert(defaults == nlohmann::json({{"tree", {{"$hikari.assetGuid", ""}}},
                                       {"table", {{"$hikari.assetGuid", ""}}},
                                       {"advance", "Gameplay.Jump"},
                                       {"clip", "Idle"}}));
}

// ------------------------------------------------------------------------------------------------
// 事件の写しと後片付けは対：同じ型 ID でも、出した側（DLL か引擎）の記述子の copy で写した物は、同じ記述子の destroy で
// 壊す（型の記録に最後に登録された側の destroy ではない）。引擎が出した Signal を DLL が壊す、の逆も起きない。
// ------------------------------------------------------------------------------------------------
struct PairedEvent {
    int value = 0;
};
int gCopiedA = 0;
int gDestroyedA = 0;
int gCopiedB = 0;
int gDestroyedB = 0;
void CopyPairedA(void* destination, const void* source) {
    ::new (destination) PairedEvent(*static_cast<const PairedEvent*>(source));
    ++gCopiedA;
}
void DestroyPairedA(void* event) noexcept {
    static_cast<PairedEvent*>(event)->~PairedEvent();
    ++gDestroyedA;
}
void CopyPairedB(void* destination, const void* source) {
    ::new (destination) PairedEvent(*static_cast<const PairedEvent*>(source));
    ++gCopiedB;
}
void DestroyPairedB(void* event) noexcept {
    static_cast<PairedEvent*>(event)->~PairedEvent();
    ++gDestroyedB;
}

void VerifyEventCopyDestroyPairs() {
    using namespace HIKARI;
    constexpr std::string_view kName = "GameLayerTest::PairedEvent";
    const detail::EventTypeDesc first{detail::Fnv1a64(kName),
                                      kName,
                                      static_cast<uint32_t>(sizeof(PairedEvent)),
                                      static_cast<uint32_t>(alignof(PairedEvent)),
                                      &CopyPairedA,
                                      &DestroyPairedA};
    detail::EventTypeDesc second = first;
    second.copy = &CopyPairedB;
    second.destroy = &DestroyPairedB;
    GAME::GameEventBus bus{};
    const PairedEvent event{7};
    assert(bus.Emit(first, &event, 0u, 0u, false, 1u));
    assert(bus.Emit(second, &event, 0u, 0u, false, 1u)); // 型の記録はもう first で在る
    assert(bus.Emit(first, &event, 0u, 0u, false, 1u));
    bus.Clear();
    assert(gCopiedA == 2 && gDestroyedA == 2 && gCopiedB == 1 && gDestroyedB == 1);
}

// ------------------------------------------------------------------------------------------------
// Signal：部品の Emit(Signal{...}) と Extend::EmitSignal は、ゲーム層の On<Signal> と結び付けの事件の流れ（目録に宣言した
// 名前、来源は出した物体）の両方へ届く。Params の bool と Vec3：結び付けの値の Bool・Float3 へも出る。
// ------------------------------------------------------------------------------------------------
struct SignalListener : HIKARI::Component {
    HIKARI_COMPONENT(SignalListener)
    void OnStart() override {
        On<HIKARI::Signal>([this](const HIKARI::Signal& signal, const HIKARI::EventInfo& info) {
            names.push_back(signal.name);
            froms.push_back(info.from);
        });
    }
    std::vector<std::string> names{};
    std::vector<HIKARI::Entity> froms{};
};

void VerifySignalsAndParams() {
    using namespace HIKARI;
    static_assert(EventName<Signal>() == "HIKARI::Signal");
    // 引擎が手で持つ Signal の記述子は、DLL が型名から作る記述子と同じ型 ID・名前・大きさ。
    assert(GAME::SignalEventType().id == EventType<Signal>() && GAME::SignalEventType().name == EventName<Signal>() &&
           GAME::SignalEventType().size == sizeof(Signal) && GAME::SignalEventType().align == alignof(Signal));
    GameFixture fixture{};
    BINDING::Catalog catalog{};
    BINDING::EventDefinition open{};
    open.id = "door.open";
    open.name = "Door Open";
    catalog.events.push_back(open);
    BINDING::EventDefinition scored{};
    scored.id = "door.scored";
    scored.name = "Door Scored";
    scored.hasPayload = true;
    scored.payloadType = BINDING::ValueType::Int;
    catalog.events.push_back(scored);
    BINDING::VariableDefinition armed{};
    armed.id = "Trap.Armed";
    armed.name = "Armed";
    armed.defaultValue.type = BINDING::ValueType::Bool;
    catalog.variables.push_back(armed);
    assert(fixture.bindings.Initialize(catalog));

    GameObject* listenerObject = fixture.world.CreateObject("Listener");
    GameObject* doorObject = fixture.world.CreateObject("Door");
    assert(listenerObject != nullptr && doorObject != nullptr);
    AddGameComponent(*listenerObject, fixture.components, "Test.SignalListener");
    AddGameComponent(*doorObject, fixture.components, "Test.SignalListener");
    GAME::GameComponentAdapter* doorAdapter = nullptr;
    SignalListener* listener = ComponentOf<SignalListener>(*listenerObject);
    SignalListener* door = ComponentOf<SignalListener>(*doorObject, &doorAdapter);
    assert(listener != nullptr && door != nullptr && doorAdapter != nullptr);
    fixture.Step(); // OnStart（購読）

    const Entity doorEntity = SdkAccess::MakeEntity(doorObject->GetRuntimeHandle().ToValue());
    ++fixture.frame.frameIndex;
    fixture.bindings.BeginFrame(fixture.frame.frameIndex);
    fixture.host.BeginFrame(fixture.frame, true);
    InScope(fixture.host, doorAdapter, [&] {
        door->Emit(Signal{"door.open"});
        door->Emit(Signal{"door.unknown"}); // 目録に無い名前はゲーム層だけに届く
        door->Emit(Signal{"door.scored"});  // 載荷ありと宣言した名前も、結び付けの事件の流れには入らない
    });
    fixture.host.Update(fixture.frame);
    fixture.host.DeliverEvents();
    assert((listener->names == std::vector<std::string>{"door.open", "door.unknown", "door.scored"}));
    assert(listener->froms.size() == 3u && listener->froms[0] == doorEntity);
    const std::vector<const BINDING::EventRecord*> recorded = fixture.bindings.FindEvents("door.open");
    assert(recorded.size() == 1u && recorded[0]->sourceObject == doorObject->GetRuntimeHandle() &&
           !recorded[0]->hasPayload);
    assert(fixture.bindings.FindEvents("door.unknown").empty() && fixture.bindings.FindEvents("door.scored").empty());

    // 部品・システムの外（呼び出しの場だけがある所）から：Extend::EmitSignal。消えた物体・空の来源は来源なし。
    InScope(fixture.host, nullptr, [&] {
        assert(Extend::EmitSignal("door.open", doorEntity));
        assert(Extend::EmitSignal("door.open"));
        assert(!Extend::EmitSignal(""));
        assert(Extend::EmitSignal("door.unknown")); // 結び付けの事件の流れに入らなくても、ゲーム層へ入れば true
    });
    fixture.host.DeliverEvents();
    assert(listener->names.size() == 6u && listener->names[3] == "door.open" && listener->froms[3] == doorEntity &&
           listener->froms[4] == Entity{} && listener->names[5] == "door.unknown");
    const std::vector<const BINDING::EventRecord*> all = fixture.bindings.FindEvents("door.open");
    assert(all.size() == 3u && all[1]->sourceObject == doorObject->GetRuntimeHandle() &&
           !all[2]->sourceObject.IsValid());
    fixture.host.PostUpdate(fixture.frame);
    fixture.host.EndFrame();

    // Params の bool と Vec3。Set(key, true) は int の重載に昇格しない（結び付けの値でも Bool のまま）。
    ++fixture.frame.frameIndex;
    fixture.host.BeginFrame(fixture.frame, true);
    InScope(fixture.host, doorAdapter, [&] {
        Params::Set("Trap.Armed", true);
        Params::Set("Spawn.Point", Vec3{1.0f, 2.0f, 3.0f});
        Params::Set("Wave", 7);
        assert(Params::GetBool("Trap.Armed") && Params::GetBool("Wave") && !Params::GetBool("Missing"));
        assert(Params::GetBool("Missing", true));
        assert(Params::GetVec3("Spawn.Point") == (Vec3{1.0f, 2.0f, 3.0f}));
        assert(Params::GetVec3("Wave", Vec3{9.0f, 9.0f, 9.0f}) == (Vec3{9.0f, 9.0f, 9.0f}));
        assert(Params::GetInt("Wave") == 7 && Params::GetText("Trap.Armed") == "true");
        // GetInt / GetFloat は bool を 0 / 1 で読む（GetBool が int・float を読むのと対称）。文字・Vec3 は fallback。
        assert(Params::GetInt("Trap.Armed", -1) == 1 && Params::GetFloat("Trap.Armed", -1.0f) == 1.0f);
        Params::Set("Trap.Armed", false);
        assert(Params::GetInt("Trap.Armed", -1) == 0 && Params::GetFloat("Trap.Armed", -1.0f) == 0.0f);
        Params::Set("Trap.Armed", true);
        assert(Params::GetInt("Spawn.Point", -1) == -1 && Params::GetFloat("Spawn.Point", -1.0f) == -1.0f);
        // Has：型を問わず Set した鍵なら true。
        Params::Set("Player.Title", "Hikari");
        assert(Params::Has("Trap.Armed") && Params::Has("Spawn.Point") && Params::Has("Wave") &&
               Params::Has("Player.Title") && !Params::Has("Missing"));
    });
    const std::shared_ptr<const BINDING::Snapshot> snapshot = fixture.bindings.PublishSnapshot();
    const BINDING::Value* armedValue = snapshot->Find("Trap.Armed");
    const BINDING::Value* point = snapshot->Find("Spawn.Point");
    assert(armedValue != nullptr && armedValue->type == BINDING::ValueType::Bool && armedValue->boolean);
    assert(point != nullptr && point->type == BINDING::ValueType::Float3 && point->numeric.x == 1.0f &&
           point->numeric.y == 2.0f && point->numeric.z == 3.0f);
    const BINDING::Value* wave = snapshot->Find("Wave");
    assert(wave != nullptr && wave->type == BINDING::ValueType::Int && wave->integer == 7);
}

// ------------------------------------------------------------------------------------------------
// 部品を回る順：ForEach<T> は、世界の部品の索引（AnchorAttachment）の走査と同じ
// 付いた順。場面の物体の順 → 物体の中の部品の順で、後から足した部品・湧いた物体は最後。Entity::Get は物体の部品の並びの先頭。
// 違うのは、Destroy() を呼んだ物体の部品はこのフレームの残りの ForEach から外れる（索引はフレーム末まで残す）ことだけ。
// ------------------------------------------------------------------------------------------------
void VerifyForEachOrder() {
    using namespace HIKARI;
    GameFixture fixture{};
    GameObject* first = fixture.world.CreateObject("First");
    GameObject* second = fixture.world.CreateObject("Second");
    GameObject* third = fixture.world.CreateObject("Third");
    assert(first != nullptr && second != nullptr && third != nullptr);
    // 付ける順は第三 → 第一 → 第二（物体を作った順とは違う）。第二には先に別の部品を付ける。
    GAME::GameComponentAdapter* anyAdapter = nullptr;
    AddGameComponent(*third, fixture.components, "Test.Probe");
    AddGameComponent(*first, fixture.components, "Test.Probe");
    AddGameComponent(*second, fixture.components, "Test.Other");
    AddGameComponent(*second, fixture.components, "Test.Probe");
    (void)ComponentOf<Probe>(*first, &anyAdapter);
    assert(anyAdapter != nullptr);
    fixture.Step();
    // 実行中に足す：湧いた物体と、部品を足した物体は最後に付く。
    GameObject* fourth = fixture.world.CreateObject("Fourth");
    GameObject* fifth = fixture.world.CreateObject("Fifth");
    assert(fourth != nullptr && fifth != nullptr);
    AddGameComponent(*fourth, fixture.components, "Test.Probe");
    AddGameComponent(*fifth, fixture.components, "Test.Other");
    InScope(fixture.host, anyAdapter,
            [&] { assert(SdkAccess::MakeEntity(fifth->GetRuntimeHandle().ToValue()).Add<Probe>() != nullptr); });
    fixture.Step();

    const auto byForEach = [&fixture, anyAdapter] {
        std::vector<uint64_t> handles{};
        InScope(fixture.host, anyAdapter,
                [&handles] { ForEach<Probe>([&handles](Entity entity, Probe&) { handles.push_back(entity.Raw()); }); });
        return handles;
    };
    const std::vector<uint64_t> expected{third->GetRuntimeHandle().ToValue(), first->GetRuntimeHandle().ToValue(),
                                         second->GetRuntimeHandle().ToValue(), fourth->GetRuntimeHandle().ToValue(),
                                         fifth->GetRuntimeHandle().ToValue()};
    // 付けた順（世界の部品の索引の順）：第三 → 第一 → 第二 → 実行中に足した第四・第五。
    assert(byForEach() == expected);
    // Entity::Get は物体の部品の並びの先頭（第二は Other が先でも、Probe を型で探す）。
    InScope(fixture.host, anyAdapter, [&] {
        const Entity secondEntity = SdkAccess::MakeEntity(second->GetRuntimeHandle().ToValue());
        assert(secondEntity.Get<Probe>() == ComponentOf<Probe>(*second) && secondEntity.Get<Other>() != nullptr);
    });

    // 違い：Destroy() を呼んだ物体の部品は、このフレームの残りの ForEach から外れる。索引はフレーム末まで残す。
    const RuntimeObjectHandle firstHandle = first->GetRuntimeHandle();
    InScope(fixture.host, anyAdapter, [&] { SdkAccess::MakeEntity(firstHandle.ToValue()).Destroy(); });
    assert(byForEach().size() == 4u && fixture.world.FindObject(firstHandle) != nullptr);
    fixture.Step(); // フレーム末で消える：残りの四つは同じ並び
    const std::vector<uint64_t> after{expected[0], expected[2], expected[3], expected[4]};
    assert(byForEach() == after && fixture.world.FindObject(firstHandle) == nullptr);
}

// ------------------------------------------------------------------------------------------------
// System の LateUpdate・PreRender：PostUpdate → LateUpdate → PreRender の順に呼ばれる。後の二つは HIKARI_LATE_ORDER（既定 100）の
// 実行順ごとの入口（予定表のシステム）から呼ばれ、引擎のシステムと実行順の順に交ざる。同じ実行順なら引擎が先、同じ実行順の
// 新しい層のシステムどうしは HIKARI_AFTER の順（場面をまたぐシステムも）。出錯の隔離と耗時も PostUpdate と同じ。
// ------------------------------------------------------------------------------------------------
std::vector<std::string> gPhaseLog{};

void PrintPhaseLog(const char* label) {
    std::printf("[GamePhases] %s:", label);
    for (const std::string& entry : gPhaseLog) {
        std::printf(" %s", entry.c_str());
    }
    std::printf("\n");
    std::fflush(stdout); // 次の assert で止まっても、ここまでの行が残るように
}

struct PhaseOrder : HIKARI::System { // 実行順は既定の 100
    HIKARI_SYSTEM(PhaseOrder)
    HIKARI_USES(Probe)
    void PostUpdate(float) override { gPhaseLog.push_back("PostUpdate"); }
    void LateUpdate(float dt) override {
        gPhaseLog.push_back("LateUpdate");
        lastDt = dt;
        HIKARI_CHECK(!failLate, "LateUpdate が失敗した");
    }
    void PreRender(float) override { gPhaseLog.push_back("PreRender"); }
    bool failLate = false;
    float lastDt = 0.0f;
};

struct PhaseEarly : HIKARI::System { // 台詞（85）より前
    HIKARI_SYSTEM(PhaseEarly)
    HIKARI_USES(Probe)
    HIKARI_LATE_ORDER(80)
    void LateUpdate(float) override { gPhaseLog.push_back("Early.LateUpdate"); }
    void PreRender(float) override { gPhaseLog.push_back("Early.PreRender"); }
};

// 物理（120）より後。PhaseLateSecond は PhaseLate より先に宣言するが、HIKARI_AFTER で後ろへ回る。
struct PhaseLateSecond : HIKARI::System {
    HIKARI_SYSTEM(PhaseLateSecond)
    HIKARI_USES(Probe)
    HIKARI_AFTER(PhaseLate)
    HIKARI_LATE_ORDER(125)
    void LateUpdate(float) override { gPhaseLog.push_back("Late2.LateUpdate"); }
    void PreRender(float) override { gPhaseLog.push_back("Late2.PreRender"); }
};
struct PhaseLate : HIKARI::System {
    HIKARI_SYSTEM(PhaseLate)
    HIKARI_USES(Probe)
    HIKARI_LATE_ORDER(125)
    void LateUpdate(float) override { gPhaseLog.push_back("Late.LateUpdate"); }
    void PreRender(float) override { gPhaseLog.push_back("Late.PreRender"); }
};

// 場面をまたぐシステムも、自分の実行順（125）の入口に入る（同じ実行順の中では宣言の順で後ろ）。
struct PhaseSession : HIKARI::System {
    HIKARI_SYSTEM(PhaseSession)
    HIKARI_PERSIST
    HIKARI_LATE_ORDER(125)
    void LateUpdate(float) override { gPhaseLog.push_back("Session.LateUpdate"); }
    void PreRender(float) override { gPhaseLog.push_back("Session.PreRender"); }
};

// 引擎のシステムの替え玉：本物と同じく、自分が持つ段（late：LateUpdate、pre：PreRender）だけで名前を記録に残す。
class EngineStandIn final : public HIKARI::ISystem {
public:
    EngineStandIn(std::string name, bool late, bool pre) : name_(std::move(name)), late_(late), pre_(pre) {}
    std::string_view GetName() const override { return name_; }
    void LateUpdate(HIKARI::World&, const HIKARI::FrameContext&) override {
        if (late_) {
            gPhaseLog.push_back(name_ + ".LateUpdate");
        }
    }
    void PreRender(HIKARI::World&, const HIKARI::FrameContext&) override {
        if (pre_) {
            gPhaseLog.push_back(name_ + ".PreRender");
        }
    }

private:
    std::string name_;
    bool late_ = false;
    bool pre_ = false;
};

void VerifyGameSystemPhases() {
    using namespace HIKARI;
    gPhaseLog.clear();
    GameFixture fixture{};
    fixture.host.BindSystemTypes(
        &fixture.systems); // 場面をまたぐシステム（PhaseSession）も Play の最初のフレームで作られる
    assert((PhaseOrder::HikariFieldList().count == 0u));
    // 実行順：HIKARI_LATE_ORDER を書かなければ既定の 100。型の登録表に載る。
    static_assert(detail::kDefaultLateOrder == 100);
    assert(fixture.systems.Find("Test.PhaseOrder")->gameLateOrder == 100 &&
           fixture.systems.Find("Test.PhaseEarly")->gameLateOrder == 80 &&
           fixture.systems.Find("Test.PhaseLate")->gameLateOrder == 125 &&
           fixture.systems.Find("Test.PhaseSession")->gameLateOrder == 125);

    // 引擎のシステムの替え玉：台詞 85・物理 120 の LateUpdate、水 95・モデルの提出 100・流体の障害物 185 の PreRender の位置。
    SystemScheduler scheduler{};
    assert(scheduler.AddSystem("Dialogue", 85, std::make_unique<EngineStandIn>("Dialogue", true, false)));
    assert(scheduler.AddSystem("Physics", 120, std::make_unique<EngineStandIn>("Physics", true, false)));
    assert(scheduler.AddSystem("Water", 95, std::make_unique<EngineStandIn>("Water", false, true)));
    assert(scheduler.AddSystem("ModelRender", 100, std::make_unique<EngineStandIn>("ModelRender", false, true)));
    assert(scheduler.AddSystem("FluidObstacle", 185, std::make_unique<EngineStandIn>("FluidObstacle", false, true)));
    // 予定表を組んだ後に足す：型が選んだ実行順（80・100・125）ごとに一つ。同じ実行順の替え玉（ModelRender）より後になる。
    assert(GAME::InstallGameLayerPhaseSystems(scheduler, fixture.host, fixture.systems));
    assert((scheduler.GetExecutionOrder() == std::vector<std::string>{"HIKARI.GameLayerPhases.80", "Dialogue", "Water",
                                                                      "ModelRender", "HIKARI.GameLayerPhases.100",
                                                                      "Physics", "HIKARI.GameLayerPhases.125",
                                                                      "FluidObstacle"}));

    std::vector<std::unique_ptr<ISystem>> attached{};
    for (const char* id : {"Test.PhaseOrder", "Test.PhaseEarly", "Test.PhaseLate", "Test.PhaseLateSecond"}) {
        std::unique_ptr<ISystem> created = fixture.systems.Create(id, nlohmann::json::object());
        assert(created != nullptr);
        created->OnWorldAttached(fixture.world);
        attached.push_back(std::move(created));
    }
    auto* phase = static_cast<PhaseOrder*>(static_cast<GAME::GameSystemAdapter*>(attached.front().get())->GetSystem());
    assert((static_cast<GAME::GameSystemAdapter*>(attached.front().get())->GetType().callbacks &
            (detail::kSystemLateUpdate | detail::kSystemPreRender)) ==
           (detail::kSystemLateUpdate | detail::kSystemPreRender));

    fixture.Step(); // OnStart（場面をまたぐシステムの作成も）→ PostUpdate
    scheduler.LateUpdate(fixture.world, fixture.frame);
    scheduler.PreRender(fixture.world, fixture.frame);
    PrintPhaseLog("normal");
    // 80 は台詞（85）の前、100 は台詞の後・物理（120）の前、125 は物理の後（同じ 125 は HIKARI_AFTER の順、場面をまたぐ物は最後）。
    // PreRender の 80 は水（95）の前、100 は水・モデルの提出（同じ 100 は引擎が先）の後、125 は流体の障害物（185）の前。
    assert((gPhaseLog == std::vector<std::string>{"PostUpdate", "Early.LateUpdate", "Dialogue.LateUpdate", "LateUpdate",
                                                  "Physics.LateUpdate", "Late.LateUpdate", "Late2.LateUpdate",
                                                  "Session.LateUpdate", "Early.PreRender", "Water.PreRender",
                                                  "ModelRender.PreRender", "PreRender", "Late.PreRender",
                                                  "Late2.PreRender", "Session.PreRender", "FluidObstacle.PreRender"}));
    assert(std::abs(phase->lastDt - fixture.frame.gameDt) < 1.0e-6f);

    // LateUpdate の出錯：そのシステムだけが止まり、PreRender は呼ばれない。他の入口・引擎の替え玉は動き続ける。耗時の表にも出る。
    phase->failLate = true;
    gPhaseLog.clear();
    scheduler.LateUpdate(fixture.world, fixture.frame);
    scheduler.PreRender(fixture.world, fixture.frame);
    PrintPhaseLog("after failure");
    assert((gPhaseLog == std::vector<std::string>{"Early.LateUpdate", "Dialogue.LateUpdate", "LateUpdate",
                                                  "Physics.LateUpdate", "Late.LateUpdate", "Late2.LateUpdate",
                                                  "Session.LateUpdate", "Early.PreRender", "Water.PreRender",
                                                  "ModelRender.PreRender", "Late.PreRender", "Late2.PreRender",
                                                  "Session.PreRender", "FluidObstacle.PreRender"}));
    assert(phase->IsStopped() && fixture.host.GetFaults().size() == 1u &&
           fixture.host.GetFaults().front().callback == "LateUpdate" &&
           fixture.host.GetFaults().front().owner == "Test.PhaseOrder");
    const std::vector<GAME::GameTypeTiming> timings = fixture.host.GetTypeTimings();
    assert(std::any_of(timings.begin(), timings.end(),
                       [](const GAME::GameTypeTiming& timing) { return timing.typeName == "Test.PhaseOrder"; }));

    for (const std::unique_ptr<ISystem>& system : attached) {
        system->OnWorldDetached(fixture.world);
    }
    attached.clear();
}

} // namespace GameLayerTest

int main() {
    VerifyHeightFieldHoles();
    VerifyNavigationSourcePublication();
    GameLayerTest::VerifyGameLayer();
    GameLayerTest::VerifyGameTasks();
    GameLayerTest::VerifyGameFaults();
    GameLayerTest::VerifyGameSessionSystems();
    GameLayerTest::VerifyExtendWorld();
    GameLayerTest::VerifyComponentStateLines();
    GameLayerTest::VerifyGameDiagnosticsExtras();
    GameLayerTest::VerifyFieldOptions();
    GameLayerTest::VerifyDataAssetKind();
    GameLayerTest::VerifySignalsAndParams();
    GameLayerTest::VerifyEventCopyDestroyPairs();
    GameLayerTest::VerifyForEachOrder();
    GameLayerTest::VerifyGameSystemPhases();
    return 0;
}
