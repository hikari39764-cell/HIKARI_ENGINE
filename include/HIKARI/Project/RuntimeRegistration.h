#pragma once

#include <string_view>
#include <type_traits>
#include <utility>

#include "HIKARI/Project/ExtensionSystem.h"
#include "HIKARI/Project/GameProjectSdk.h"
#include "HIKARI/Project/MassSystem.h"
#include "HIKARI/Project/RenderFrame.h"
#include "HIKARI/Project/RenderPass.h"
#include "HIKARI/Project/WorldTypes.h"
#include "HIKARI/Project/WorldMassTypes.h"
#include "HIKARI/Runtime/ComponentTypeId.h"

namespace HIKARI {

struct RuntimeFeatureContextAccess;

using CreateExtensionSystemFn = IExtensionSystem* (*)() noexcept;
using DestroyExtensionSystemFn = void (*)(IExtensionSystem*) noexcept;

// featureId は登録中の Feature から引擎が決める。
struct ExtensionSystemDescriptor {
    std::string_view systemId{};
    std::string_view displayName{};

    CreateExtensionSystemFn create = nullptr;
    DestroyExtensionSystemFn destroy = nullptr;
};

// Feature の Register に渡る登録の窓口。ゲームの部品・システムは HIKARI/Game.h（HIKARI_COMPONENT / HIKARI_SYSTEM）が
// 登録するので、ここに残るのは引擎を広げる扩展系统（描画の入口・Mass の並列処理）と Mass のデータの型だけ。
// 扩展系统は登録しただけでは走らない：場面の系统の一覧に項目が要る。IRuntimeFeature::GetDefaultSystems() に入れた物は、
// 場面の系统の一覧が空の時（新しい場面）にだけ一覧へ入る。既に保存した場面では、その場面の一覧に項目を足す。
class RuntimeFeatureContext {
public:
    // Opt-in Mass partition system. The schedule phase's ordinary
    // IExtensionSystem callback is replaced by this const partition kernel;
    // every other callback remains owner-thread serial.
    template <class System>
    bool RegisterParallelMassSystem(ExtensionSystemDescriptor descriptor,
                                    const GameProjectMassSystemScheduleDesc& schedule) {
        ConfigureSystemDescriptor<System>(descriptor);
        using CallbackResult =
            std::invoke_result_t<decltype(&System::ExecuteMassPartition), const System*,
                                 const GameProjectMassPartitionInput&, GameProjectMassPartitionOutput&,
                                 const GameProjectMassCommandWriter&, const FrameContext&>;
        static_assert(std::is_void_v<CallbackResult> || std::is_same_v<CallbackResult, bool>);
        const ExecuteGameProjectMassPartitionFn execute = [](const IExtensionSystem* system,
                                                             const GameProjectMassPartitionInput* input,
                                                             GameProjectMassPartitionOutput* output,
                                                             const GameProjectMassCommandWriter* commands,
                                                             const FrameContext* frame) noexcept {
            if (system == nullptr || input == nullptr || output == nullptr || commands == nullptr || frame == nullptr) {
                return false;
            }
            try {
                const auto& typed = *static_cast<const System*>(system);
                if constexpr (std::is_void_v<CallbackResult>) {
                    typed.ExecuteMassPartition(*input, *output, *commands, *frame);
                    return true;
                } else {
                    return typed.ExecuteMassPartition(*input, *output, *commands, *frame);
                }
            } catch (...) {
                return false;
            }
        };
        return RegisterParallelMassSystemRaw(descriptor, schedule, execute);
    }

    // Additive read-only render observer. The callback runs on the render
    // owner thread at a stable RenderGraph anchor and may not retain the
    // frame, camera, surface array or handles beyond that callback.
    template <class System>
    bool RegisterRenderObserverSystem(ExtensionSystemDescriptor descriptor,
                                      const GameProjectRenderObserverDesc& observer) {
        ConfigureSystemDescriptor<System>(descriptor);
        using CallbackResult = std::invoke_result_t<decltype(&System::ObserveRenderFrame), const System*,
                                                    const GameProjectRenderFrameView&>;
        static_assert(std::is_void_v<CallbackResult> || std::is_same_v<CallbackResult, bool>);
        const ObserveGameProjectRenderFrameFn observe = [](const IExtensionSystem* system,
                                                           const GameProjectRenderFrameView* frame) noexcept {
            if (system == nullptr || frame == nullptr) {
                return false;
            }
            try {
                const auto& typed = *static_cast<const System*>(system);
                if constexpr (std::is_void_v<CallbackResult>) {
                    typed.ObserveRenderFrame(*frame);
                    return true;
                } else {
                    return typed.ObserveRenderFrame(*frame);
                }
            } catch (...) {
                return false;
            }
        };
        return RegisterRenderObserverSystemRaw(descriptor, observer, observe);
    }

    // Registers one graph-owned custom pass. The System must also be
    // activated in the World schedule through a scene system entry;
    // GetDefaultSystems only fills the system list of a scene that has no
    // system entries yet (a new scene), so a saved scene needs its own entry.
    // Its callback runs synchronously on the render owner thread and
    // may not retain context or encoder data. Once engine admission
    // succeeds, false/exception is reported and isolated to this pass;
    // already submitted target writes are not rolled back.
    template <class System>
    bool RegisterRenderPassSystem(ExtensionSystemDescriptor descriptor, const GameProjectRenderPassDesc& pass) {
        ConfigureSystemDescriptor<System>(descriptor);
        using CallbackResult = std::invoke_result_t<decltype(&System::ExecuteRenderPass), const System*,
                                                    const GameProjectRenderPassContext&>;
        static_assert(std::is_void_v<CallbackResult> || std::is_same_v<CallbackResult, bool>);
        const ExecuteGameProjectRenderPassFn execute = [](const IExtensionSystem* system,
                                                          const GameProjectRenderPassContext* context) noexcept {
            if (system == nullptr || context == nullptr) {
                return false;
            }
            try {
                const auto& typed = *static_cast<const System*>(system);
                if constexpr (std::is_void_v<CallbackResult>) {
                    typed.ExecuteRenderPass(*context);
                    return true;
                } else {
                    return typed.ExecuteRenderPass(*context);
                }
            } catch (...) {
                return false;
            }
        };
        return RegisterRenderPassSystemRaw(descriptor, pass, execute);
    }

    template <class Data>
    bool RegisterMassData(ComponentTypeId typeId, uint64_t layoutHash, uint32_t schemaVersion = 1u) {
        static_assert(std::is_standard_layout_v<Data>);
        static_assert(std::is_trivially_copyable_v<Data>);
        static_assert(std::is_default_constructible_v<Data>);
        static_assert(sizeof(Data) <= kGameProjectWorldMaximumMassPodBytes);
        static_assert(alignof(Data) <= alignof(std::max_align_t));
        GameProjectMassDataTypeDesc descriptor{};
        descriptor.typeId = typeId;
        descriptor.layoutHash = layoutHash;
        descriptor.schemaVersion = schemaVersion;
        descriptor.dataSize = sizeof(Data);
        descriptor.dataAlignment = alignof(Data);
        return RegisterMassDataRaw(descriptor);
    }

    // Registers one schema-level render binding. This is independent of
    // entity count and never creates per-entity model/component records.
    HIKARI_GAME_PROJECT_SDK_API bool RegisterMassRenderProxy(const GameProjectWorldMassRenderProxyDesc& descriptor);

private:
    friend struct RuntimeFeatureContextAccess;

    template <class System>
    static void ConfigureSystemDescriptor(ExtensionSystemDescriptor& descriptor) {
        static_assert(std::is_base_of_v<IExtensionSystem, System>);
        static_assert(std::is_default_constructible_v<System>);
        descriptor.create = []() noexcept -> IExtensionSystem* {
            try {
                return new System();
            } catch (...) {
                return nullptr;
            }
        };
        descriptor.destroy = [](IExtensionSystem* system) noexcept { delete static_cast<System*>(system); };
    }

    RuntimeFeatureContext(void* componentRegistry, void* massSchemaRegistry, void* systemTypeRegistry,
                          void* componentSystemPolicy) noexcept
        : componentRegistry_(componentRegistry), massSchemaRegistry_(massSchemaRegistry),
          systemTypeRegistry_(systemTypeRegistry), componentSystemPolicy_(componentSystemPolicy) {}

    HIKARI_GAME_PROJECT_SDK_API bool RegisterParallelMassSystemRaw(ExtensionSystemDescriptor descriptor,
                                                                   const GameProjectMassSystemScheduleDesc& schedule,
                                                                   ExecuteGameProjectMassPartitionFn execute);
    HIKARI_GAME_PROJECT_SDK_API bool RegisterRenderObserverSystemRaw(ExtensionSystemDescriptor descriptor,
                                                                     const GameProjectRenderObserverDesc& observer,
                                                                     ObserveGameProjectRenderFrameFn observe);
    HIKARI_GAME_PROJECT_SDK_API bool RegisterRenderPassSystemRaw(ExtensionSystemDescriptor descriptor,
                                                                 const GameProjectRenderPassDesc& pass,
                                                                 ExecuteGameProjectRenderPassFn execute);
    HIKARI_GAME_PROJECT_SDK_API bool RegisterMassDataRaw(const GameProjectMassDataTypeDesc& descriptor);

    // 部品の登録表と部品→系统の規則は、引擎の内蔵 Feature とゲーム層（HIKARI_GAME）の登録が
    // RuntimeFeatureContextAccess を通して書く。
    void* componentRegistry_ = nullptr;
    void* massSchemaRegistry_ = nullptr;
    void* systemTypeRegistry_ = nullptr;
    void* componentSystemPolicy_ = nullptr;
    // 登録中の Feature。引擎の登録取引が設定し、記述子の所属 Feature になる。
    std::string_view featureId_{};
};

} // namespace HIKARI
