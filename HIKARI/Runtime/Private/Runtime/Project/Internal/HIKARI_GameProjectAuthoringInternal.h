#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include <json.hpp>

#include "HIKARI/Project/PrefabTypes.h"
#include "HIKARI/Project/PropertyFields.h"
#include "HIKARI/Project/RuntimeRegistration.h"
#include "Scene/Components/HIKARI_IComponent.h"
#include "Scene/HIKARI_ISystem.h"
#include "Scene/HIKARI_RuntimeObjectHandle.h"

namespace HIKARI {

class AnimationView;
class AudioView;
class CameraView;
class DialogueView;
class GameObject;
class InputView;
class IInspectorBuilder;
class MotionView;
class NavigationView;
class PhysicsQueryView;
class PrefabView;
class PresentationModelView;
class PresentationVfxView;
class RuntimeSessionView;
class SaveGameView;
class SceneCaptureView;
class SequenceView;
class SceneFlowView;
class TimeDilationView;
class UiView;
class VfxView;
class World;
struct WorldMassMutableRow;
enum class RuntimeWorldAccessResult : uint8_t;
enum class WorldComponentQueryAnchor : uint8_t;
enum class WorldComponentQueryCardinality : uint8_t;

struct GameProjectSdkAccess {
    using IndexedComponentVisitorFn = bool (*)(void* context, RuntimeObjectHandle object, IComponent* const* components,
                                               uint32_t componentCount) noexcept;
    using MassObjectVisitorFn = bool (*)(void* context, WorldMassMutableRow& row) noexcept;

    static PropertyFields MakePropertyFields(PropertyFieldsMode mode, const nlohmann::json* loadArchive,
                                             nlohmann::json* saveArchive, IInspectorBuilder* inspector,
                                             bool watch = false) noexcept;
    static ObjectView MakeObjectView(GameObject& object) noexcept;
    // ゲーム層の Scene::Spawn：予制体の要求を出し、根の予約した手綱をすぐ返す。
    static RuntimeObjectHandle RequestPrefabSpawnRoot(World& world, std::string_view prefabAssetGuid,
                                                      const GameProjectPrefabInstantiateOptions& options,
                                                      uint64_t& outRequest) noexcept;
    static bool ReleaseFinishedPrefabRequest(World& world, uint64_t request) noexcept;
    static WorldView MakeWorldView(World& world) noexcept;
    static InputView MakeInputView(World& world) noexcept;
    static AudioView MakeAudioView(World& world) noexcept;
    static AnimationView MakeAnimationView(World& world) noexcept;
    static MotionView MakeMotionView(World& world) noexcept;
    static PhysicsQueryView MakePhysicsQueryView(World& world) noexcept;
    static NavigationView MakeNavigationView(World& world) noexcept;
    static CameraView MakeCameraView(World& world) noexcept;
    static TimeDilationView MakeTimeDilationView(World& world) noexcept;
    static PresentationModelView MakePresentationModelView(World& world) noexcept;
    static PresentationVfxView MakePresentationVfxView(World& world) noexcept;
    static VfxView MakeVfxView(World& world) noexcept;
    static UiView MakeUiView(World& world) noexcept;
    static DebugView MakeDebugView(World& world) noexcept;
    static SceneFlowView MakeSceneFlowView(World& world) noexcept;
    static DialogueView MakeDialogueView(World& world) noexcept;
    static SaveGameView MakeSaveGameView(World& world) noexcept;
    static RuntimeSessionView MakeRuntimeSessionView(World& world) noexcept;
    static SceneCaptureView MakeSceneCaptureView(World& world) noexcept;
    static SequenceView MakeSequenceView(World& world) noexcept;
    static PrefabView MakePrefabView(World& world) noexcept;
    static GameObject* GetObject(const ObjectView& view, RuntimeWorldAccessResult* outAccess = nullptr) noexcept;
    static World* GetWorld(const WorldView& view, RuntimeWorldAccessResult* outAccess = nullptr) noexcept;
    static World* GetWorld(const PresentationModelView& view) noexcept;
    static bool IsWorldClosing(const World& world) noexcept;
    static bool VisitIndexedComponents(World& world, std::span<const ComponentTypeId> typeIds,
                                       WorldComponentQueryCardinality cardinality, WorldComponentQueryAnchor anchor,
                                       void* context, IndexedComponentVisitorFn visitor) noexcept;
    static bool VisitMassObjects(World& world, ComponentTypeId typeId, void* context,
                                 MassObjectVisitorFn visitor) noexcept;
};

// 扩展系统が登録した描画の入口・Mass の並列処理（どれか一つ。他は空）。
struct ExtensionSystemHooks {
    GameProjectMassSystemScheduleDesc massSchedule{};
    ExecuteGameProjectMassPartitionFn executeMass = nullptr;
    GameProjectRenderObserverDesc renderObserver{};
    ObserveGameProjectRenderFrameFn observeRender = nullptr;
    GameProjectRenderPassDesc renderPass{};
    ExecuteGameProjectRenderPassFn executeRenderPass = nullptr;

    ExtensionSystemHooks() noexcept {
        renderObserver.structSize = 0u;
        renderObserver.version = 0u;
        renderObserver.stage = GameProjectRenderObserverStage::Count;
        renderPass.structSize = 0u;
        renderPass.version = 0u;
        renderPass.anchor = GameProjectRenderPassAnchor::Count;
        renderPass.target = GameProjectRenderPassTarget::Count;
    }
};

// IExtensionSystem を引擎の予定表の系统（ISystem）と、描画・Mass の入口（IMassWorkerSystem など）として包む。
class ExtensionSystemAdapter final : public ISystem,
                                     public IMassWorkerSystem,
                                     public IRenderFrameObserverSystem,
                                     public IRenderFramePassSystem {
public:
    ExtensionSystemAdapter(std::string systemId, IExtensionSystem* system, DestroyExtensionSystemFn destroy,
                           ExtensionSystemHooks hooks) noexcept;
    ~ExtensionSystemAdapter() override;

    std::string_view GetName() const override;
    void OnWorldAttached(World& world) override;
    void OnWorldDetached(World& world) override;
    void PreUpdate(World& world, const FrameContext& frame) override;
    void PreFixedUpdate(World& world, const FrameContext& frame) override;
    void FixedUpdate(World& world, const FrameContext& frame) override;
    void PostFixedUpdate(World& world, const FrameContext& frame) override;
    void Update(World& world, const FrameContext& frame) override;
    void LateUpdate(World& world, const FrameContext& frame) override;
    void PreRender(World& world, const FrameContext& frame) override;
    void Render(World& world, const FrameContext& frame) override;
    void PostRender(World& world, const FrameContext& frame) override;
    const GameProjectMassSystemScheduleDesc& GetMassSystemSchedule() const noexcept override;
    bool ExecuteMassPartition(const GameProjectMassPartitionInput& input, GameProjectMassPartitionOutput& output,
                              const GameProjectMassCommandWriter& commands,
                              const FrameContext& frame) const noexcept override;
    const GameProjectRenderObserverDesc& GetRenderObserverDesc() const noexcept override;
    bool ObserveRenderFrame(const GameProjectRenderFrameView& frame) const noexcept override;
    const GameProjectRenderPassDesc& GetRenderPassDesc() const noexcept override;
    bool ExecuteRenderPass(const GameProjectRenderPassContext& context) const noexcept override;

private:
    std::string systemId_{};
    IExtensionSystem* system_ = nullptr;
    DestroyExtensionSystemFn destroy_ = nullptr;
    ExtensionSystemHooks hooks_{};
};

} // namespace HIKARI
