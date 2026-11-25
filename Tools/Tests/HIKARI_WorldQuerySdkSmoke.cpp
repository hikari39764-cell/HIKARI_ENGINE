#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "HIKARI/Project/GameComponent.h"
#include "HIKARI/Project/NavigationSource.h"
#include "Scene/Features/HIKARI_RuntimeFeatureContextAccess.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_ComponentSystemPolicy.h"
#include "Scene/HIKARI_SystemTypeRegistry.h"
#include "Scene/HIKARI_WorldMassStore.h"
#include "HIKARI/Project/WorldQuery.h"
#include "HIKARI/Project/WorldView.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectAuthoringInternal.h"
#include "Physics/Backends/Jolt/HIKARI_JoltPhysicsBackend.h"
#include "Physics/HIKARI_PhysicsWorldService.h"
#include "Scene/Components/HIKARI_IComponent.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"
#include "Scene/Navigation/HIKARI_NavigationWorldService.h"
#include "Tools/Tests/Internal/HIKARI_ContractAssert.h"
// HIKARI/Game.h の Range・Group・Color は引擎の項目表（JSONFIELDS）の名前とぶつかるので、引擎のヘッダーの後に読む。
#include "Runtime/Game/HIKARI_GameHost.h"

namespace {

constexpr std::string_view kProjectAName = "Test.Query.ProjectA";
constexpr std::string_view kProjectBName = "Test.Query.ProjectB";
constexpr HIKARI::ComponentTypeId kProjectAId = HIKARI::MakeComponentTypeId(kProjectAName);
constexpr HIKARI::ComponentTypeId kProjectBId = HIKARI::MakeComponentTypeId(kProjectBName);

class ProjectA final : public HIKARI::IGameComponent {};
class ProjectB final : public HIKARI::IGameComponent {};

class NativeOnly final : public HIKARI::IComponent {
public:
    std::string_view GetTypeName() const override { return "Test.Query.NativeOnly"; }
};

template <class Component>
void DestroyProjectComponent(HIKARI::IGameComponent* component) noexcept {
    delete static_cast<Component*>(component);
}

template <class Component>
void AddProjectComponent(HIKARI::GameObject& object, std::string_view typeName) {
    auto adapter = std::make_unique<HIKARI::GameProjectComponentAdapter>(std::string(typeName), new Component(),
                                                                         &DestroyProjectComponent<Component>);
    assert(object.AddComponentInstance(std::move(adapter)) != nullptr);
}

HIKARI::GameProjectWorldQueryDesc MakeQueryDesc(const HIKARI::GameProjectWorldQueryTerm* terms, uint32_t termCount,
                                                HIKARI::GameProjectWorldQueryCardinality cardinality,
                                                HIKARI::GameProjectWorldQueryAnchor anchor) noexcept {
    HIKARI::GameProjectWorldQueryDesc desc{};
    desc.terms = terms;
    desc.termCount = termCount;
    desc.cardinality = cardinality;
    desc.anchor = anchor;
    return desc;
}

struct CollectContext {
    HIKARI::WorldView world{};
    std::vector<HIKARI::GameProjectObjectHandle> objects{};
    HIKARI::GameProjectWorldResult queuedSpawn{};
    bool queueOneSpawn = false;
};

HIKARI::GameProjectWorldQueryVisitResult CollectRows(void* opaque,
                                                     const HIKARI::GameProjectWorldQueryRow* row) noexcept {
    auto& context = *static_cast<CollectContext*>(opaque);
    if (row == nullptr || row->components == nullptr || row->componentCount == 0u || !row->object.IsValid()) {
        return HIKARI::GameProjectWorldQueryVisitResult::Error;
    }
    context.objects.push_back(row->object);
    if (!context.queueOneSpawn || context.queuedSpawn.Accepted()) {
        return HIKARI::GameProjectWorldQueryVisitResult::Continue;
    }
    HIKARI::GameProjectSpawnObjectDesc spawn{};
    std::snprintf(spawn.name, HIKARI::kGameProjectObjectNameCapacity, "%s", "SpawnedAtQueryEnd");
    context.queuedSpawn = context.world.SpawnObject(spawn);
    return HIKARI::GameProjectWorldQueryVisitResult::Stop;
}

void TestPublicWorldQueries() {
    HIKARI::World world{};
    const HIKARI::WorldView view = HIKARI::GameProjectSdkAccess::MakeWorldView(world);
    HIKARI::GameObject* first = world.CreateObject("QueryFirst");
    HIKARI::GameObject* second = world.CreateObject("QuerySecond");
    HIKARI::GameObject* third = world.CreateObject("QueryThird");
    assert(first != nullptr && second != nullptr && third != nullptr);
    AddProjectComponent<ProjectA>(*first, kProjectAName);
    AddProjectComponent<ProjectA>(*second, kProjectAName);
    AddProjectComponent<ProjectA>(*third, kProjectAName);
    AddProjectComponent<ProjectA>(*first, kProjectAName);
    AddProjectComponent<ProjectB>(*third, kProjectBName);
    AddProjectComponent<ProjectB>(*first, kProjectBName);

    const HIKARI::GameProjectWorldQueryTerm termA{
        HIKARI::kGameProjectWorldQueryTermV1Size, HIKARI::kGameProjectWorldQueryVersion, kProjectAId, {0u, 0u}};
    const auto allA = MakeQueryDesc(&termA, 1u, HIKARI::GameProjectWorldQueryCardinality::AllEntries,
                                    HIKARI::GameProjectWorldQueryAnchor::FirstRequiredTerm);
    CollectContext allContext{view};
    const auto allResult = view.QueryComponents(allA, &allContext, &CollectRows);
    assert(allResult.Succeeded() && allResult.rowsVisited == 4u);
    assert((allContext.objects == std::vector<HIKARI::GameProjectObjectHandle>{
                                      HIKARI::GameProjectSdkAccess::MakeObjectView(*first).GetHandle(),
                                      HIKARI::GameProjectSdkAccess::MakeObjectView(*second).GetHandle(),
                                      HIKARI::GameProjectSdkAccess::MakeObjectView(*third).GetHandle(),
                                      HIKARI::GameProjectSdkAccess::MakeObjectView(*first).GetHandle()}));

    const HIKARI::ComponentTypeId typeIds[]{kProjectAId, kProjectBId};
    std::vector<HIKARI::GameProjectObjectHandle> joined{};
    const auto joinedResult =
        view.ForEachComponents<ProjectA, ProjectB>(typeIds, HIKARI::GameProjectWorldQueryAnchor::SmallestUniqueBucket,
                                                   [&](HIKARI::ObjectView object, ProjectA&, ProjectB&) {
                                                       joined.push_back(object.GetHandle());
                                                       return true;
                                                   });
    assert(joinedResult.Succeeded() && joinedResult.rowsVisited == 2u);
    assert((joined == std::vector<HIKARI::GameProjectObjectHandle>{
                          HIKARI::GameProjectSdkAccess::MakeObjectView(*third).GetHandle(),
                          HIKARI::GameProjectSdkAccess::MakeObjectView(*first).GetHandle()}));

    CollectContext queueContext{view};
    queueContext.queueOneSpawn = true;
    const auto stopped = view.QueryComponents(allA, &queueContext, &CollectRows);
    assert(stopped.code == HIKARI::GameProjectWorldQueryResultCode::Stopped);
    assert(stopped.rowsVisited == 1u);
    assert(queueContext.queuedSpawn.IsQueued());
    assert(view.FindObject(queueContext.queuedSpawn.object).IsValid());

    const auto callbackError = view.ForEachComponents<ProjectA, ProjectB>(
        typeIds, HIKARI::GameProjectWorldQueryAnchor::FirstRequiredTerm,
        [](HIKARI::ObjectView, ProjectA&, ProjectB&) -> HIKARI::GameProjectWorldQueryVisitResult { throw 1; });
    assert(callbackError.code == HIKARI::GameProjectWorldQueryResultCode::CallbackError);

    const HIKARI::GameProjectWorldQueryTerm duplicates[]{termA, termA};
    const auto duplicateDesc = MakeQueryDesc(duplicates, 2u, HIKARI::GameProjectWorldQueryCardinality::FirstPerObject,
                                             HIKARI::GameProjectWorldQueryAnchor::SmallestUniqueBucket);
    CollectContext invalidContext{view};
    const auto duplicateResult = view.QueryComponents(duplicateDesc, &invalidContext, &CollectRows);
    assert(duplicateResult.code == HIKARI::GameProjectWorldQueryResultCode::InvalidTerm);
    assert(duplicateResult.diagnosticTermIndex == 1u);
    assert(invalidContext.objects.empty());

    auto unsupportedDesc = allA;
    unsupportedDesc.version = HIKARI::kGameProjectWorldQueryVersion + 1u;
    assert(view.QueryComponents(unsupportedDesc, &invalidContext, &CollectRows).code ==
           HIKARI::GameProjectWorldQueryResultCode::Unsupported);
    auto reservedDesc = allA;
    reservedDesc.reserved[0] = 1u;
    assert(view.QueryComponents(reservedDesc, &invalidContext, &CollectRows).code ==
           HIKARI::GameProjectWorldQueryResultCode::InvalidRequest);
    auto invalidTerm = termA;
    invalidTerm.reserved[0] = 1u;
    const auto invalidTermDesc = MakeQueryDesc(&invalidTerm, 1u, HIKARI::GameProjectWorldQueryCardinality::AllEntries,
                                               HIKARI::GameProjectWorldQueryAnchor::FirstRequiredTerm);
    assert(view.QueryComponents(invalidTermDesc, &invalidContext, &CollectRows).code ==
           HIKARI::GameProjectWorldQueryResultCode::InvalidTerm);

    std::array<HIKARI::GameProjectWorldQueryTerm, 9u> tooMany{};
    for (auto& term : tooMany) {
        term.typeId = kProjectAId;
    }
    const auto tooManyDesc = MakeQueryDesc(tooMany.data(), static_cast<uint32_t>(tooMany.size()),
                                           HIKARI::GameProjectWorldQueryCardinality::FirstPerObject,
                                           HIKARI::GameProjectWorldQueryAnchor::SmallestUniqueBucket);
    const auto tooManyResult = view.QueryComponents(tooManyDesc, &invalidContext, &CollectRows);
    assert(tooManyResult.code == HIKARI::GameProjectWorldQueryResultCode::TooManyTerms);

    HIKARI::GameObject* wide = world.CreateObject("EightTermObject");
    assert(wide != nullptr);
    const std::array<std::string_view, 8u> wideNames{"Test.Query.Wide0", "Test.Query.Wide1", "Test.Query.Wide2",
                                                     "Test.Query.Wide3", "Test.Query.Wide4", "Test.Query.Wide5",
                                                     "Test.Query.Wide6", "Test.Query.Wide7"};
    std::array<HIKARI::GameProjectWorldQueryTerm, 8u> wideTerms{};
    for (size_t index = 0u; index < wideNames.size(); ++index) {
        AddProjectComponent<ProjectA>(*wide, wideNames[index]);
        wideTerms[index].typeId = HIKARI::MakeComponentTypeId(wideNames[index]);
    }
    const auto wideDesc = MakeQueryDesc(wideTerms.data(), static_cast<uint32_t>(wideTerms.size()),
                                        HIKARI::GameProjectWorldQueryCardinality::FirstPerObject,
                                        HIKARI::GameProjectWorldQueryAnchor::SmallestUniqueBucket);
    CollectContext wideContext{view};
    const auto wideResult = view.QueryComponents(wideDesc, &wideContext, &CollectRows);
    assert(wideResult.Succeeded() && wideResult.rowsVisited == 1u);

    HIKARI::GameObject* nativeObject = world.CreateObject("NativeOnly");
    assert(nativeObject != nullptr);
    assert(nativeObject->AddComponent<NativeOnly>() != nullptr);
    HIKARI::GameProjectWorldQueryTerm nativeTerm{};
    nativeTerm.typeId = HIKARI::MakeComponentTypeId("Test.Query.NativeOnly");
    const auto nativeDesc = MakeQueryDesc(&nativeTerm, 1u, HIKARI::GameProjectWorldQueryCardinality::AllEntries,
                                          HIKARI::GameProjectWorldQueryAnchor::FirstRequiredTerm);
    const auto unsupported = view.QueryComponents(nativeDesc, &invalidContext, &CollectRows);
    assert(unsupported.code == HIKARI::GameProjectWorldQueryResultCode::Unsupported);
    assert(unsupported.diagnosticTermIndex == 0u);
    assert(unsupported.rowsVisited == 0u);
    assert(invalidContext.objects.empty());

    HIKARI::GameProjectWorldQueryResult wrongThread{};
    std::thread worker([&]() { wrongThread = view.QueryComponents(allA, &invalidContext, &CollectRows); });
    worker.join();
    assert(wrongThread.code == HIKARI::GameProjectWorldQueryResultCode::WrongThread);
}

void TestExpiredWorldQuery() {
    HIKARI::WorldView expired{};
    HIKARI::GameProjectWorldQueryTerm term{};
    term.typeId = kProjectAId;
    const auto desc = MakeQueryDesc(&term, 1u, HIKARI::GameProjectWorldQueryCardinality::AllEntries,
                                    HIKARI::GameProjectWorldQueryAnchor::FirstRequiredTerm);
    {
        HIKARI::World world{};
        expired = HIKARI::GameProjectSdkAccess::MakeWorldView(world);
    }
    CollectContext context{expired};
    const auto result = expired.QueryComponents(desc, &context, &CollectRows);
    assert(result.code == HIKARI::GameProjectWorldQueryResultCode::InvalidWorld);
}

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
    assert(detail::RegisterGameModuleRaw(context, detail::GameModuleDesc{"Test", types.components, types.systems}));
    assert(components.Find("Test.Probe") != nullptr && components.Find("Test.Other") != nullptr);
    assert(systems.Find("Test.Watcher") != nullptr);
    assert(policy.GetRules().size() == 1u && policy.GetRules()[0].componentType == "Test.Probe" &&
           policy.GetRules()[0].systemId == "Test.Watcher");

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

} // namespace GameLayerTest

int main() {
    TestPublicWorldQueries();
    TestExpiredWorldQuery();
    VerifyHeightFieldHoles();
    VerifyNavigationSourcePublication();
    GameLayerTest::VerifyGameLayer();
    return 0;
}
