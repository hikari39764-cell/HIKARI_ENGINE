// HIKARI_GAME の機能の Register から：DLL の型の一覧を、引擎の部品・システムの登録表と「部品があればシステムを使う」
// 規則へ入れる。型名は「モジュール名.型名」。登録表は DLL の関数を持つので、モジュールを差し替える前に全部空にされる
// （DocumentSceneBase::ReleaseRuntimeForModuleReload）。
#include "Runtime/Game/HIKARI_GameHost.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "Core/HIKARI_Logger.h"
#include "HIKARI/Runtime/ComponentTypeId.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Runtime/Project/HIKARI_GameProjectModuleLibrary.h"
#include "Scene/Features/HIKARI_RuntimeFeatureContextAccess.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_ComponentSystemPolicy.h"
#include "Scene/HIKARI_SystemTypeRegistry.h"

namespace HIKARI {
namespace {

// "A, B" → {"A", "B"}（HIKARI_USES / HIKARI_AFTER の中身）。名前空間付きの型は最後の名前だけを使う。
std::vector<std::string> SplitTypeNames(std::string_view list) {
    std::vector<std::string> names{};
    while (!list.empty()) {
        const size_t comma = list.find(',');
        std::string_view item = list.substr(0, comma);
        while (!item.empty() && (item.front() == ' ' || item.front() == '\t' || item.front() == '\n')) {
            item.remove_prefix(1);
        }
        while (!item.empty() && (item.back() == ' ' || item.back() == '\t' || item.back() == '\n')) {
            item.remove_suffix(1);
        }
        if (const size_t scope = item.rfind("::"); scope != std::string_view::npos) {
            item.remove_prefix(scope + 2u);
        }
        if (!item.empty() && std::find(names.begin(), names.end(), item) == names.end()) {
            names.emplace_back(item);
        }
        if (comma == std::string_view::npos) {
            break;
        }
        list.remove_prefix(comma + 1u);
    }
    return names;
}

// 「部品を足す」の分類：項目のモジュール（ゲーム本体）の部品は "Game"、項目に入れた追加モジュールの部品はモジュール ID
// （頭の "HIKARI." を除く。"HIKARI.TerrainKit" → "TerrainKit"）。どちらかは引擎が読み込んだ時の区別で決める。
std::string ComponentCategory(const std::string& moduleId) {
    if (!RUNTIME::IsInstalledGameProjectModule(moduleId)) {
        return "Game";
    }
    constexpr std::string_view kEnginePrefix = "HIKARI.";
    const std::string_view id(moduleId);
    return std::string(id.starts_with(kEnginePrefix) && id.size() > kEnginePrefix.size() ? id.substr(kEnginePrefix.size())
                                                                                         : id);
}

bool RegisterComponentType(ComponentRegistry& components, const std::string& moduleId, std::string_view featureId,
                           const detail::ComponentTypeDesc& desc) {
    if (desc.name.empty() || desc.create == nullptr || desc.destroy == nullptr || desc.describe == nullptr ||
        desc.callbacks == nullptr) {
        return false;
    }
    auto type = std::make_shared<GAME::GameComponentType>();
    type->typeName = moduleId + "." + std::string(desc.name);
    type->token = desc.token;
    type->runIn = desc.runIn;
    type->callbacks = desc.callbacks();
    type->create = desc.create;
    type->destroy = desc.destroy;
    type->describe = desc.describe;

    ComponentTypeInfo info{};
    info.typeName = type->typeName;
    info.typeId = MakeComponentTypeId(info.typeName);
    if (!info.typeId.IsValid()) {
        return false;
    }
    info.factory = [type]() -> std::unique_ptr<IComponent> {
        Component* component = type->create();
        if (component == nullptr) {
            return {};
        }
        try {
            return IComponent::Create<GAME::GameComponentAdapter>(type, component);
        } catch (...) {
            type->destroy(component);
            return {};
        }
    };
    info.initializeDefaults = [type](const SceneObjectData&, nlohmann::json& properties) {
        properties = nlohmann::json::object();
        Component* component = type->create();
        if (component == nullptr) {
            return;
        }
        PropertyFields fields =
            PROJECT::MakeGamePropertyFields(PropertyFieldsMode::Save, nullptr, &properties, nullptr, false);
        try {
            type->describe(fields, component);
        } catch (...) {
            properties = nlohmann::json::object();
        }
        type->destroy(component);
    };
    info.registrationSource = ComponentRegistrationSource::GameProject;
    info.gameProjectTypeToken = type->token;
    // 表示名（HIKARI_COMPONENT の第二引数）は検査器の見出しと「部品を足す」の一覧が使う。無ければ型名。
    info.presentation.displayName = std::string(desc.displayName.empty() ? desc.name : desc.displayName);
    info.presentation.category = ComponentCategory(moduleId);
    info.presentation.featureId = std::string(featureId);
    return components.Register(std::move(info));
}

// HIKARI_AFTER を解く：登録の順を保ちつつ、後に回す指定を満たす並び。循環していれば登録の順に戻して記録する。
std::vector<const detail::SystemTypeDesc*> OrderSystems(std::string_view moduleId,
                                                        const detail::SystemTypeDesc* first) {
    std::vector<const detail::SystemTypeDesc*> pending{};
    for (const detail::SystemTypeDesc* system = first; system != nullptr; system = system->next) {
        pending.push_back(system);
    }
    std::vector<const detail::SystemTypeDesc*> ordered{};
    std::vector<std::string> placed{};
    while (!pending.empty()) {
        auto ready = std::find_if(pending.begin(), pending.end(), [&](const detail::SystemTypeDesc* system) {
            const std::vector<std::string> after =
                system->after != nullptr ? SplitTypeNames(system->after()) : std::vector<std::string>{};
            return std::all_of(after.begin(), after.end(), [&](const std::string& name) {
                const bool known =
                    std::any_of(pending.begin(), pending.end(),
                                [&](const detail::SystemTypeDesc* other) { return other->name == name; });
                return !known || std::find(placed.begin(), placed.end(), name) != placed.end();
            });
        });
        if (ready == pending.end()) {
            HIKARI_LOG_ERROR("[Game] " + std::string(moduleId) +
                             ": HIKARI_AFTER forms a cycle; the remaining systems run in registration order");
            ordered.insert(ordered.end(), pending.begin(), pending.end());
            break;
        }
        placed.emplace_back((*ready)->name);
        ordered.push_back(*ready);
        pending.erase(ready);
    }
    return ordered;
}

} // namespace

namespace detail {

bool RegisterGameModuleRaw(RuntimeFeatureContext& context, const GameModuleDesc& desc, uint32_t layoutVersion) {
    if (layoutVersion != kGameLayerLayoutVersion) {
        // 記述子の並びが違う DLL の中身は読まない（moduleId は先頭の項目で、どの版でも同じ位置）。
        HIKARI_LOG_ERROR("[Game] module " + std::string(desc.moduleId) + " was built with game layer layout " +
                         std::to_string(layoutVersion) + ", engine expects " + std::to_string(kGameLayerLayoutVersion) +
                         ": rebuild the game DLL");
        return false;
    }
    if (desc.moduleId.empty()) {
        return false;
    }
    try {
        ComponentRegistry& components = RuntimeFeatureContextAccess::Components(context);
        SystemTypeRegistry& systems = RuntimeFeatureContextAccess::Systems(context);
        ComponentSystemPolicy& policy = RuntimeFeatureContextAccess::Policy(context);
        const std::string moduleId(desc.moduleId);
        const std::string_view featureId = RuntimeFeatureContextAccess::FeatureId(context);
        bool registered = true;
        for (const ComponentTypeDesc* component = desc.components; component != nullptr; component = component->next) {
            if (!RegisterComponentType(components, moduleId, featureId, *component)) {
                HIKARI_LOG_ERROR("[Game] component type " + moduleId + "." + std::string(component->name) +
                                 " could not be registered (duplicate name or invalid declaration)");
                registered = false;
            }
        }

        const std::vector<const SystemTypeDesc*> ordered = OrderSystems(desc.moduleId, desc.systems);
        for (size_t index = 0u; index < ordered.size(); ++index) {
            const SystemTypeDesc& system = *ordered[index];
            if (system.name.empty() || system.create == nullptr || system.destroy == nullptr ||
                system.callbacks == nullptr) {
                registered = false;
                continue;
            }
            auto type = std::make_shared<GAME::GameSystemType>();
            type->systemId = moduleId + "." + std::string(system.name);
            type->token = system.token;
            type->runIn = system.runIn;
            type->callbacks = system.callbacks();
            type->order = static_cast<int>(index);
            type->lateOrder = system.lateOrder != nullptr ? system.lateOrder() : detail::kDefaultLateOrder;
            type->create = system.create;
            type->destroy = system.destroy;

            SystemTypeInfo info{};
            info.systemId = type->systemId;
            info.factory = [type](const nlohmann::json&) -> std::unique_ptr<ISystem> {
                System* created = type->create();
                if (created == nullptr) {
                    return {};
                }
                try {
                    return std::make_unique<GAME::GameSystemAdapter>(type, created);
                } catch (...) {
                    type->destroy(created);
                    return {};
                }
            };
            info.displayName = std::string(system.name);
            info.featureId = std::string(featureId);
            info.settings.defaultSettings = nlohmann::json::object();
            const bool persistent = system.persistent != nullptr && system.persistent();
            info.sessionPersistent = persistent;
            info.gameLateOrder = type->lateOrder;
            if (!systems.Register(std::move(info))) {
                HIKARI_LOG_ERROR("[Game] system type " + type->systemId + " could not be registered");
                registered = false;
                continue;
            }
            if (persistent) {
                // HIKARI_PERSIST は場面の予定表にも「部品があれば」の規則にも入れない（GameHost が Play の始まりに作る）。
                continue;
            }
            const std::vector<std::string> uses =
                system.uses != nullptr ? SplitTypeNames(system.uses()) : std::vector<std::string>{};
            if (uses.empty()) {
                // HIKARI_USES を書かないシステムは、どの場面にも入る（既にある場面を読んだ時も）。
                registered = policy.Register(ComponentSystemRule{std::string(ComponentSystemRule::kAnyScene),
                                                                 type->systemId, type->order}) &&
                             registered;
            }
            for (const std::string& componentName : uses) {
                registered =
                    policy.Register(ComponentSystemRule{moduleId + "." + componentName, type->systemId, type->order}) &&
                    registered;
            }
        }
        return registered;
    } catch (const std::exception& exception) {
        HIKARI_LOG_ERROR("[Game] module " + std::string(desc.moduleId) + " registration failed: " + exception.what());
    } catch (...) {
        HIKARI_LOG_ERROR("[Game] module " + std::string(desc.moduleId) + " registration failed");
    }
    return false;
}

} // namespace detail

} // namespace HIKARI
