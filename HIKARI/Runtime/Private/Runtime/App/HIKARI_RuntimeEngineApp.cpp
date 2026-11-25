#include "Runtime/App/HIKARI_RuntimeEngineApp.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include <json.hpp>

#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_TimeService.h"
#include "Project/HIKARI_ProjectContext.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"
#include "Runtime/Services/HIKARI_RuntimeServices.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"
#include "Vfx/Post/HIKARI_PostSystem.h"

namespace HIKARI::RUNTIME {
namespace {

// Standalone startup is the sole owner and consumer of this Scene
// specialization. Keep it private instead of carrying a one-client
// Scene module and public header.
class GameDocumentScene final : public DocumentSceneBase {
public:
    explicit GameDocumentScene(std::string sceneId) : DocumentSceneBase(std::move(sceneId)) {}

    void OnEnter() override {
        DocumentSceneBase::OnEnter();
        if (SERVICES::IsStandaloneGameHost() && !BeginRuntimePlay()) {
            HIKARI_LOG_ERROR("[RuntimeLifecycle] standalone game scene failed "
                             "to enter Runtime Play state.");
        }
    }

    const char* GetSceneName() const override { return GetSceneDocument().sceneName.c_str(); }
};

} // namespace

RuntimeEngineApp::RuntimeEngineApp()
    : gameProjectSessionExtension_(gameProjectModule_), sceneTransitionBus_(sceneManager_) {}

bool RuntimeEngineApp::Initialize() {
    HIKARI_LOG_INFO("RuntimeEngineApp initialization started.");
    standaloneRuntimeEntryFailed_ = false;

    // 起動 Scene は Scene Asset GUID から DocumentSceneBase が解決する。
    auto initialScene = std::make_unique<GameDocumentScene>("StartupSceneAsset");
    std::string moduleMessage{};
    const bool allowMissingProjectModule =
        SERVICES::IsEditorHost() && HasRuntimeCommandLineFlag(L"--allow-missing-project-module");
    if (!gameProjectModule_.LoadForLaunch(allowMissingProjectModule, moduleMessage)) {
        HIKARI_LOG_ERROR("[GameProject] " + moduleMessage);
        return false;
    }

    if (!initialScene->AddBorrowedRuntimeExtension(gameProjectSessionExtension_)) {
        HIKARI_LOG_ERROR("[GameProjectSession] failed to add the runtime session owner extension.");
        return false;
    }

    if (gameProjectModule_.IsLoaded()) {
        const std::string moduleId(gameProjectModule_.GetModuleId());
        IRuntimeExtension* extension = gameProjectModule_.GetRuntimeExtension();
        if (extension == nullptr || !initialScene->AddBorrowedRuntimeExtension(*extension)) {
            HIKARI_LOG_ERROR("[GameProject] invalid or duplicate runtime extension: " + moduleId);
            return false;
        }
        HIKARI_LOG_INFO("[GameProject] composed module=" + moduleId);
    } else {
        HIKARI_LOG_WARN("[GameProject] " + moduleMessage);
    }
    if (!ComposeInstalledModules(*initialScene)) {
        return false;
    }

    RuntimeSceneContext::SetTransitionBus(&sceneTransitionBus_);
    sceneManager_.ChangeScene(std::move(initialScene));
    HIKARI_LOG_INFO("Initial document scene created.");
    HIKARI_LOG_INFO("RuntimeEngineApp initialization completed.");
    return true;
}

bool RuntimeEngineApp::ComposeInstalledModules(DocumentSceneBase& scene) {
    scene.SetInstalledModules(&installedModuleStatus_);
    const ProjectContext& project = GetProjectContext();
    if (!project.IsDescriptorBacked() || project.GetDescriptor().modules.empty()) {
        return true;
    }
    // 編集器は項目を直せるように開き続ける。ゲームは足りないモジュールのまま動かさない。
    const bool failureIsFatal = !SERVICES::IsEditorHost();
    std::vector<ModuleManifest> manifests{};
    std::string message{};
    if (!ResolveProjectModules(project.GetDescriptor().modules, project.GetRoot(), GetEngineModulesDirectory(),
                               manifests, &message)) {
        HIKARI_LOG_ERROR("[ProjectModules] " + message);
        return !failureIsFatal;
    }
    for (ModuleManifest& manifest : manifests) {
        InstalledModuleStatus status{};
        status.manifest = std::move(manifest);
        const ModuleManifest& loaded = status.manifest;
        auto library = std::make_unique<GameProjectModuleLibrary>();
        if (!library->LoadInstalledModule(loaded, status.error)) {
            HIKARI_LOG_ERROR("[ProjectModules] " + loaded.id + ": " + status.error);
        } else if (IRuntimeExtension* extension = library->GetRuntimeExtension();
                   extension == nullptr || !scene.AddBorrowedRuntimeExtension(*extension)) {
            status.error = "the runtime extension could not be added";
            HIKARI_LOG_ERROR("[ProjectModules] " + loaded.id + ": " + status.error);
        } else {
            status.runtimeLoaded = true;
            HIKARI_LOG_INFO("[ProjectModules] composed module=" + loaded.id + " version=" + loaded.version);
            installedModules_.push_back(std::move(library));
        }
        const bool failed = !status.runtimeLoaded;
        installedModuleStatus_.push_back(std::move(status));
        if (failed && failureIsFatal) {
            return false;
        }
    }
    return true;
}

namespace {

// 項目の部品の保存される値（DescribeProperties）を、文書の物体 ID・型・同じ型の何番目かで引けるように集める。
std::map<std::string, nlohmann::json> CollectProjectComponentFields(DocumentSceneBase& scene) {
    std::map<std::string, nlohmann::json> fields{};
    const ComponentRegistry& registry = scene.GetComponentRegistry();
    for (const auto& object : scene.GetWorld().GetObjects()) {
        if (object == nullptr) {
            continue;
        }
        std::map<std::string, size_t> ordinals{};
        for (const auto& component : object->GetComponents()) {
            if (component == nullptr) {
                continue;
            }
            const std::string type(component->GetTypeName());
            const ComponentTypeInfo* info = registry.Find(type);
            if (info == nullptr || info->registrationSource != ComponentRegistrationSource::GameProject) {
                continue;
            }
            nlohmann::json saved = nlohmann::json::object();
            try {
                component->Serialize(saved);
            } catch (...) {
                saved = nullptr;
            }
            fields[std::to_string(object->GetDocumentId().value) + "/" + type + "/" +
                   std::to_string(ordinals[type]++)] = std::move(saved);
        }
    }
    return fields;
}

} // namespace

GameProjectModuleReloadResult RuntimeEngineApp::ReloadGameProjectModule() {
    GameProjectModuleReloadResult result{};
    auto* scene = dynamic_cast<DocumentSceneBase*>(sceneManager_.GetCurrentScene());
    if (scene == nullptr) {
        result.message = "no document scene is open";
        return result;
    }
    if (!gameProjectModule_.IsHotReloadable()) {
        result.message = "the project module is not loaded from a hot-reload copy (open the project from the editor)";
        return result;
    }
    if (scene->IsRuntimePlayActive()) {
        result.message = "stop Play before reloading the project module";
        return result;
    }

    // 文書が使う項目の部品の型（新しい DLL に無くなった物を後で問題として出す）。
    std::set<std::string> projectComponentTypes{};
    for (const ComponentTypeInfo* info : scene->GetComponentRegistry().GetTypeInfos()) {
        if (info != nullptr && info->registrationSource == ComponentRegistrationSource::GameProject) {
            projectComponentTypes.insert(info->typeName);
        }
    }
    const std::map<std::string, nlohmann::json> fieldsBefore = CollectProjectComponentFields(*scene);
    result.projectComponentsBefore = fieldsBefore.size();

    if (!scene->ReleaseRuntimeForModuleReload()) {
        result.message = "the scene could not release the project module";
        return result;
    }
    std::string loadMessage{};
    const bool loaded = gameProjectModule_.ReloadFromSource(loadMessage);
    // 新しい DLL でも、前の DLL へ戻した時でも、登記と World は文書から作り直す（戻せなかった時は項目の部品なしで開く）。
    const bool rebuilt = scene->ReloadRuntimeFeaturesFromProjectSettings();

    const ComponentRegistry& registry = scene->GetComponentRegistry();
    std::set<std::string> missing{};
    for (const SceneObjectData& object : scene->GetSceneDocument().objects) {
        for (const SceneComponentData& component : object.components) {
            if (projectComponentTypes.contains(component.type) && registry.Find(component.type) == nullptr &&
                missing.insert(component.type).second) {
                HIKARI_LOG_WARN("[GameProjectReload] component type " + component.type +
                                " is no longer registered by the project module; the scene keeps its data "
                                "(first object id " +
                                std::to_string(object.id.value) + ") and does not create it until it returns");
            }
        }
    }
    result.missingComponentTypes.assign(missing.begin(), missing.end());

    const std::map<std::string, nlohmann::json> fieldsAfter = CollectProjectComponentFields(*scene);
    result.projectComponentsAfter = fieldsAfter.size();
    for (const auto& [key, value] : fieldsAfter) {
        if (const auto before = fieldsBefore.find(key); before != fieldsBefore.end() && before->second == value) {
            ++result.projectComponentsWithSameFields;
        }
    }

    result.success = loaded && rebuilt;
    if (!loaded) {
        result.message = loadMessage;
    } else if (!rebuilt) {
        result.message = "the module was reloaded but the scene could not be rebuilt; see the log";
    }
    return result;
}

void RuntimeEngineApp::Update(float deltaTime) {
    sceneManager_.Update(deltaTime);
    if (SERVICES::IsStandaloneGameHost()) {
        const auto* gameScene = dynamic_cast<const GameDocumentScene*>(sceneManager_.GetCurrentScene());
        if (gameScene != nullptr && !gameScene->IsRuntimePlayActive()) {
            if (!standaloneRuntimeEntryFailed_) {
                HIKARI_LOG_ERROR("[RuntimeLifecycle] standalone runtime entry "
                                 "failed; the host will stop.");
            }
            standaloneRuntimeEntryFailed_ = true;
            return;
        }
    }

    // Scene transitions are host/UI flow and must keep advancing while
    // gameplay is paused by a dialogue, guide, or pause menu. The scene
    // itself still receives the scaled game delta above.
    sceneTransitionBus_.Update(TIME::GetFrameContext().unscaledDt);
    const TransitionVisualState visualState = sceneTransitionBus_.GetVisualState();
    if (visualState.active) {
        POST::PostSystem::SetTransitionState(visualState);
    } else {
        POST::PostSystem::ClearTransitionState();
    }
}

void RuntimeEngineApp::Render() {
    if (standaloneRuntimeEntryFailed_) {
        return;
    }
    sceneManager_.Render();
}

void RuntimeEngineApp::Shutdown() {
    RuntimeSceneContext::SetTransitionBus(nullptr);
    sceneManager_.ChangeScene(nullptr);
    sceneManager_.Update(0.0f);
    while (!installedModules_.empty()) {
        installedModules_.pop_back();
    }
    standaloneRuntimeEntryFailed_ = false;
}

bool RuntimeEngineApp::ShouldExitHost() const {
    return standaloneRuntimeEntryFailed_ ||
           (SERVICES::IsStandaloneGameHost() && SERVICES::IsRuntimeSessionEndRequested());
}

int RuntimeEngineApp::GetExitCode() const { return standaloneRuntimeEntryFailed_ ? 2 : 0; }

IScene* RuntimeEngineApp::GetCurrentScene() { return sceneManager_.GetCurrentScene(); }

const IScene* RuntimeEngineApp::GetCurrentScene() const { return sceneManager_.GetCurrentScene(); }

} // namespace HIKARI::RUNTIME
