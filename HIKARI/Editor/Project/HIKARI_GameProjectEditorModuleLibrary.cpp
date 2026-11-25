#include "Editor/Project/HIKARI_GameProjectEditorModuleLibrary.h"

#include <Windows.h>

#include <system_error>
#include <utility>

#include "Core/HIKARI_Logger.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Editor/Projects/HIKARI_ProjectProcess.h"
#include "Editor/Commands/HIKARI_EditorOperationRegistry.h"
#include "Editor/Project/HIKARI_GameProjectEditorOperationRegistration.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"

namespace HIKARI::EDITOR {
namespace {

constexpr size_t kMaximumWorkspaceCount = 64u;

} // namespace

GameProjectEditorModuleLibrary::~GameProjectEditorModuleLibrary() { Reset(); }

bool GameProjectEditorModuleLibrary::LoadForLaunch(std::string& outMessage) {
    const auto explicitPath = ReadRuntimeCommandLinePath(L"--project-editor-module");
    if (!explicitPath) {
        Reset();
        outMessage.clear();
        return true;
    }
    // 項目自身の編集器 DLL は影の写しを読み、原本を構築し直せるようにしておく。挿件包の編集器 DLL（Load を直接呼ぶ）は原本のまま。
    shadowCopyRequested_ = RUNTIME::IsGameProjectModuleShadowCopyAvailable();
    return Load(*explicitPath, outMessage);
}

bool GameProjectEditorModuleLibrary::Load(const std::filesystem::path& modulePath, std::string& outMessage) {
    Reset();
    std::error_code ec{};
    std::filesystem::path resolved = std::filesystem::weakly_canonical(modulePath, ec);
    if (ec || resolved.empty()) {
        ec.clear();
        resolved = std::filesystem::absolute(modulePath, ec);
    }
    if (ec || resolved.empty()) {
        resolved = modulePath.lexically_normal();
    }
    if (!std::filesystem::is_regular_file(resolved, ec) || ec) {
        outMessage = "GameProject Editor companion was not found: " + TEXT::PathToUtf8(resolved);
        return false;
    }
    return LoadResolved(resolved, true, outMessage);
}

bool GameProjectEditorModuleLibrary::LoadResolved(const std::filesystem::path& source, bool allowInPlace,
                                                  std::string& outMessage) {
    const RUNTIME::GameProjectModuleFileSignature signature = RUNTIME::ReadGameProjectModuleFileSignature(source);
    std::filesystem::path copy{};
    if (shadowCopyRequested_) {
        std::string copyMessage{};
        if (!RUNTIME::CreateGameProjectModuleShadowCopy(source, copy, copyMessage)) {
            if (!allowInPlace) {
                outMessage = "GameProject Editor companion copy failed: " + copyMessage;
                return false;
            }
            HIKARI_LOG_WARN("[GameProjectReload] " + copyMessage +
                            "; the Editor companion is loaded in place and cannot be hot-reloaded.");
            copy.clear();
        }
    }
    // 写しから読む時も、原本の隣の依存 DLL を探せるようにする。
    DLL_DIRECTORY_COOKIE sourceDirectory = nullptr;
    if (!copy.empty()) {
        sourceDirectory = AddDllDirectory(source.parent_path().c_str());
    }
    const bool loaded = LoadBinary(copy.empty() ? source : copy, outMessage);
    if (sourceDirectory != nullptr) {
        RemoveDllDirectory(sourceDirectory);
    }
    if (!loaded) {
        RUNTIME::ReleaseGameProjectModuleShadowCopy(copy);
        return false;
    }
    modulePath_ = source;
    shadowCopy_ = std::move(copy);
    loadedSignature_ = signature;
    return true;
}

bool GameProjectEditorModuleLibrary::LoadBinary(const std::filesystem::path& binary, std::string& outMessage) {
    HMODULE library =
        LoadLibraryExW(binary.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (library == nullptr) {
        outMessage = PROJECT_PROCESS::MakeWindowsError("Loading GameProject Editor companion", GetLastError());
        return false;
    }

    const FARPROC entryPoint = GetProcAddress(library, EDITOR_PROJECT::kGameProjectEditorModuleApiEntryPoint);
    if (entryPoint == nullptr) {
        outMessage = "GameProject Editor companion is missing " +
                     std::string(EDITOR_PROJECT::kGameProjectEditorModuleApiEntryPoint) + ": " +
                     TEXT::PathToUtf8(binary);
        FreeLibrary(library);
        return false;
    }

    const auto queryApi = reinterpret_cast<EDITOR_PROJECT::QueryGameProjectEditorModuleApi>(entryPoint);
    const EDITOR_PROJECT::GameProjectEditorModuleApi* api =
        queryApi(EDITOR_PROJECT::kGameProjectEditorModuleAbiVersion);
    if (api == nullptr || api->structSize < sizeof(EDITOR_PROJECT::GameProjectEditorModuleApi) ||
        api->abiVersion != EDITOR_PROJECT::kGameProjectEditorModuleAbiVersion || api->createInstance == nullptr ||
        api->destroyInstance == nullptr || api->getModuleId == nullptr || api->getWorkspaceCount == nullptr ||
        api->getWorkspace == nullptr || api->registerEditorOperations == nullptr ||
        api->getViewportToolCount == nullptr || api->getViewportTool == nullptr || api->getPanelCount == nullptr ||
        api->getPanel == nullptr || api->collectGameExportFiles == nullptr) {
        outMessage = "GameProject Editor companion ABI is incompatible. "
                     "Rebuild the project with this HIKARI Editor SDK.";
        FreeLibrary(library);
        return false;
    }

    void* instance = api->createInstance();
    if (instance == nullptr) {
        outMessage = "GameProject Editor companion instance creation failed: " + TEXT::PathToUtf8(binary);
        FreeLibrary(library);
        return false;
    }

    const char* moduleId = api->getModuleId(instance);
    const size_t workspaceCount = api->getWorkspaceCount(instance);
    bool valid = moduleId != nullptr && moduleId[0] != '\0' && workspaceCount <= kMaximumWorkspaceCount;
    for (size_t index = 0u; valid && index < workspaceCount; ++index) {
        valid = api->getWorkspace(instance, index) != nullptr;
    }
    if (!valid) {
        api->destroyInstance(instance);
        FreeLibrary(library);
        outMessage = "GameProject Editor companion returned invalid module "
                     "metadata or workspace ownership.";
        return false;
    }

    libraryHandle_ = library;
    api_ = api;
    instance_ = instance;
    moduleId_ = moduleId;
    outMessage.clear();
    return true;
}

bool GameProjectEditorModuleLibrary::ReloadFromSource(std::string& outMessage) {
    if (!IsHotReloadable()) {
        outMessage = "the Editor companion was not loaded from a hot-reload copy";
        return false;
    }
    const std::filesystem::path source = modulePath_;
    const std::filesystem::path previousCopy = shadowCopy_;
    const RUNTIME::GameProjectModuleFileSignature previousSignature = loadedSignature_;
    const std::string previousModuleId = moduleId_;
    Unload(true);

    std::string loadMessage{};
    bool loaded = LoadResolved(source, false, loadMessage);
    if (loaded && moduleId_ != previousModuleId) {
        loadMessage = "the rebuilt Editor companion reports a different module id (" + moduleId_ + ")";
        Unload(false);
        loaded = false;
    }
    if (loaded) {
        RUNTIME::ReleaseGameProjectModuleShadowCopy(previousCopy);
        outMessage.clear();
        return true;
    }
    std::string rollbackMessage{};
    if (LoadBinary(previousCopy, rollbackMessage)) {
        modulePath_ = source;
        shadowCopy_ = previousCopy;
        loadedSignature_ = previousSignature;
        outMessage = loadMessage + " (the previous Editor companion was loaded again)";
    } else {
        RUNTIME::ReleaseGameProjectModuleShadowCopy(previousCopy);
        outMessage = loadMessage + "; loading the previous Editor companion again also failed: " + rollbackMessage;
    }
    return false;
}

void GameProjectEditorModuleLibrary::Unload(bool keepShadowCopy) noexcept {
    if (api_ != nullptr && instance_ != nullptr && api_->destroyInstance != nullptr) {
        api_->destroyInstance(instance_);
    }
    instance_ = nullptr;
    api_ = nullptr;
    moduleId_.clear();
    if (libraryHandle_ != nullptr) {
        FreeLibrary(static_cast<HMODULE>(libraryHandle_));
        libraryHandle_ = nullptr;
    }
    if (!shadowCopy_.empty()) {
        if (RUNTIME::IsGameProjectModuleStillMapped(shadowCopy_)) {
            HIKARI_LOG_WARN(
                "[GameProjectReload] the previous Editor companion copy is still mapped after FreeLibrary: " +
                TEXT::PathToUtf8(shadowCopy_));
        }
        if (!keepShadowCopy) {
            RUNTIME::ReleaseGameProjectModuleShadowCopy(shadowCopy_);
        }
        shadowCopy_.clear();
    }
}

void GameProjectEditorModuleLibrary::Reset() noexcept {
    Unload(false);
    modulePath_.clear();
    loadedSignature_ = {};
}

RUNTIME::GameProjectModuleFileSignature GameProjectEditorModuleLibrary::ReadSourceSignature() const noexcept {
    return RUNTIME::ReadGameProjectModuleFileSignature(modulePath_);
}

bool GameProjectEditorModuleLibrary::IsLoaded() const noexcept {
    return libraryHandle_ != nullptr && api_ != nullptr && instance_ != nullptr;
}

std::string_view GameProjectEditorModuleLibrary::GetModuleId() const noexcept { return moduleId_; }

size_t GameProjectEditorModuleLibrary::GetViewportToolCount() const noexcept {
    return IsLoaded() ? api_->getViewportToolCount(instance_) : 0u;
}

EDITOR_PROJECT::IEditorViewportTool* GameProjectEditorModuleLibrary::GetViewportTool(size_t index) const noexcept {
    return IsLoaded() ? api_->getViewportTool(instance_, index) : nullptr;
}

size_t GameProjectEditorModuleLibrary::GetPanelCount() const noexcept {
    return IsLoaded() ? api_->getPanelCount(instance_) : 0u;
}

EDITOR_PROJECT::IEditorPanel* GameProjectEditorModuleLibrary::GetPanel(size_t index) const noexcept {
    return IsLoaded() ? api_->getPanel(instance_, index) : nullptr;
}

size_t GameProjectEditorModuleLibrary::GetWorkspaceCount() const noexcept {
    return IsLoaded() ? api_->getWorkspaceCount(instance_) : 0u;
}

EDITOR_PROJECT::IEditorWorkspace* GameProjectEditorModuleLibrary::GetWorkspace(size_t index) const noexcept {
    return IsLoaded() ? api_->getWorkspace(instance_, index) : nullptr;
}

bool GameProjectEditorModuleLibrary::RegisterEditorOperations(EditorOperationRegistry& registry, uint64_t ownerToken,
                                                              EDITOR_PROJECT::IEditorDocumentService* documents,
                                                              EDITOR_PROJECT::IEditorSceneServices* sceneServices,
                                                              std::string& outMessage,
                                                              GameProjectEditorWorkspaceRegistry* commands) const {
    outMessage.clear();
    if (!IsLoaded() || ownerToken == 0u) {
        outMessage = "GameProject Editor operation registration requires a loaded module and owner token.";
        return false;
    }
    GameProjectEditorOperationRegistration registrar{registry, ownerToken, documents, commands, sceneServices};
    if (!api_->registerEditorOperations(instance_, &registrar)) {
        outMessage = "GameProject Editor operation registration callback failed.";
        return false;
    }
    if (registrar.Failed()) {
        outMessage = registrar.FailureMessage();
        return false;
    }
    return true;
}

bool GameProjectEditorModuleLibrary::CollectGameExportFiles(EDITOR_PROJECT::IGameExportFiles& files) const noexcept {
    return IsLoaded() && api_->collectGameExportFiles(instance_, &files);
}

const std::filesystem::path& GameProjectEditorModuleLibrary::GetModulePath() const noexcept { return modulePath_; }

} // namespace HIKARI::EDITOR
