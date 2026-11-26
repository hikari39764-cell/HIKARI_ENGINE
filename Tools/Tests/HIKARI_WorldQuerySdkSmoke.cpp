#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "HIKARI/Project/GameComponent.h"
#include "HIKARI/Project/NavigationSource.h"
#include "Scene/Features/HIKARI_RuntimeFeatureCatalog.h"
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
#include "Scene/Binding/HIKARI_RuntimeBindingStore.h"
// HIKARI/Game.h の Range・Group・Color は引擎の項目表（JSONFIELDS）の名前とぶつかるので、引擎のヘッダーの後に読む。
#include "Runtime/Game/HIKARI_GameDiagnostics.h"
#include "Runtime/Game/HIKARI_GameHost.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "HIKARI/Extend/World.h"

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
    // HIKARI_USES の有る Watcher は Probe のある場面だけ、無い Ticker はどの場面にも入る（"*" の規則）。
    assert(policy.GetRules().size() == 2u);
    for (const ComponentSystemRule& rule : policy.GetRules()) {
        assert((rule.systemId == "Test.Watcher" && rule.componentType == "Test.Probe") ||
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
        assert(detail::RegisterGameModuleRaw(context, detail::GameModuleDesc{"Test", types.components, types.systems}));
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
        assert(fixture.host.GetSessionSystems().size() == 1u && gSessionStarted == 1);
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
        assert(fixture.host.GetSessionSystems().size() == 1u &&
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
        assert(fixture.host.GetSessionSystems().size() == 1u && gSessionStarted == 2 && gTrackedAlive == 1);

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

} // namespace GameLayerTest

int main() {
    TestPublicWorldQueries();
    TestExpiredWorldQuery();
    VerifyHeightFieldHoles();
    VerifyNavigationSourcePublication();
    GameLayerTest::VerifyGameLayer();
    GameLayerTest::VerifyGameTasks();
    GameLayerTest::VerifyGameFaults();
    GameLayerTest::VerifyGameSessionSystems();
    GameLayerTest::VerifyExtendWorld();
    GameLayerTest::VerifyComponentStateLines();
    return 0;
}
