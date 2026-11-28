#include "Runtime/Project/HIKARI_GameProjectModuleLibrary.h"

#include <Windows.h>

#include <array>
#include <system_error>
#include <utility>

#include "Assets/Importers/HIKARI_ModelImportExtensions.h"
#include "Core/HIKARI_Logger.h"
#include "Core/Paths/HIKARI_ExecutablePath.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Project/HIKARI_ProjectModules.h"
#include "RenderContracts/Material/HIKARI_ShadingClassRegistry.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectImportExtensions.h"
#include "Scene/Features/HIKARI_RuntimeExtension.h"

namespace HIKARI::RUNTIME {
namespace {

std::string MakeWindowsError(const char* operation, DWORD error) {
    std::array<char, 1024> buffer{};
    const DWORD length = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0u,
                                        buffer.data(), static_cast<DWORD>(buffer.size()), nullptr);
    std::string message = operation;
    message += " failed";
    if (length != 0u) {
        message += ": ";
        message.append(buffer.data(), length);
    } else {
        message += " with Win32 error " + std::to_string(error);
    }
    return message;
}

// モジュールの Feature 登録を、場面が持つ内部拡張の一つとして渡す。場面はこの拡張を借りたままなので、
// 熱い再読込で DLL が替わっても同じ拡張から今の DLL を呼ぶ（DLL の中の表や文字列は持たない）。
class GameProjectModuleExtension final : public IRuntimeExtension {
public:
    GameProjectModuleExtension(GameProjectModuleLibrary& library, bool enablesFeatures) noexcept
        : library_(library), enablesFeatures_(enablesFeatures) {}

    std::string_view GetExtensionId() const noexcept override { return library_.GetModuleId(); }
    bool RegisterRuntimeFeatures(RuntimeFeatureCatalog& catalog) override {
        return library_.RegisterModuleRuntimeFeatures(catalog);
    }
    bool EnablesRegisteredFeatures() const noexcept override { return enablesFeatures_; }
    // HIKARI_GAME のモジュールの "<モジュール名>.Game" は、項目設定に書かなくても有効（書いてあっても同じ）。
    bool EnablesFeature(std::string_view featureId) const noexcept override {
        constexpr std::string_view suffix = ".Game";
        const std::string_view moduleId = library_.GetModuleId();
        return !moduleId.empty() && featureId.size() == moduleId.size() + suffix.size() &&
               featureId.starts_with(moduleId) && featureId.ends_with(suffix);
    }

private:
    GameProjectModuleLibrary& library_;
    bool enablesFeatures_ = false;
};

} // namespace

GameProjectModuleLibrary::~GameProjectModuleLibrary() { Reset(); }

bool GameProjectModuleLibrary::LoadForLaunch(bool allowMissing, std::string& outMessage) {
    // 編集器は影の写しを読み、原本の DLL を構築し直せるようにしておく（書き出したゲームは原本のまま）。
    shadowCopyRequested_ = IsGameProjectModuleShadowCopyAvailable();
    if (const auto explicitPath = ReadRuntimeCommandLinePath(L"--project-module")) {
        return Load(*explicitPath, outMessage);
    }
    if (allowMissing) {
        Reset();
        outMessage = "GameProject module is unavailable; "
                     "authoring fallback is active.";
        return true;
    }
    return Load(PLATFORM::GetExecutableDirectory() / "HIKARI_GameProject.dll", outMessage);
}

bool GameProjectModuleLibrary::LoadInstalledModule(const ModuleManifest& manifest, std::string& outMessage) {
    installedModule_ = true;
    shadowCopyRequested_ = false;
    // 今の引擎と違う界面で編訳した DLL は読まない（仮想関数表や構造体の形が合わず、読むと落ちる）。
    if (!AreModuleLibrariesCurrent(manifest, &outMessage) ||
        !Load(manifest.directory / manifest.runtimeLibrary, outMessage)) {
        return false;
    }
    if (moduleId_ != manifest.id) {
        outMessage = "the library reports module id " + moduleId_;
        Reset();
        return false;
    }
    return true;
}

bool GameProjectModuleLibrary::Load(const std::filesystem::path& modulePath, std::string& outMessage) {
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
        outMessage = "GameProject module was not found: " + resolved.generic_string();
        return false;
    }
    return LoadResolved(resolved, true, outMessage);
}

bool GameProjectModuleLibrary::LoadResolved(const std::filesystem::path& source, bool allowInPlace,
                                            std::string& outMessage) {
    const GameProjectModuleFileSignature signature = ReadGameProjectModuleFileSignature(source);
    std::filesystem::path copy{};
    if (shadowCopyRequested_ && !installedModule_) {
        std::string copyMessage{};
        if (!CreateGameProjectModuleShadowCopy(source, copy, copyMessage)) {
            if (!allowInPlace) {
                outMessage = "GameProject module copy failed: " + copyMessage;
                return false;
            }
            // 最初の読み込みは原本を直接読んで続ける（熱い再読込はできない）。
            HIKARI_LOG_WARN("[GameProjectReload] " + copyMessage +
                            "; the module is loaded in place and cannot be "
                            "hot-reloaded.");
            copy.clear();
        }
    }
    if (!LoadBinary(copy.empty() ? source : copy, outMessage)) {
        ReleaseGameProjectModuleShadowCopy(copy);
        return false;
    }
    modulePath_ = source;
    shadowCopy_ = std::move(copy);
    loadedSignature_ = signature;
    return true;
}

bool GameProjectModuleLibrary::LoadBinary(const std::filesystem::path& binary, std::string& outMessage) {
    HMODULE library = LoadLibraryW(binary.c_str());
    if (library == nullptr) {
        outMessage = MakeWindowsError("Loading GameProject module", GetLastError());
        return false;
    }

    const FARPROC entryPoint = GetProcAddress(library, kGameProjectModuleApiEntryPoint);
    if (entryPoint == nullptr) {
        outMessage = "GameProject module is missing " + std::string(kGameProjectModuleApiEntryPoint) + ": " +
                     binary.generic_string();
        FreeLibrary(library);
        return false;
    }

    const auto queryApi = reinterpret_cast<QueryGameProjectModuleApi>(entryPoint);
    const GameProjectModuleApi* api = queryApi(kGameProjectModuleAbiVersion);
    if (api == nullptr || api->structSize < sizeof(GameProjectModuleApi) ||
        api->abiVersion != kGameProjectModuleAbiVersion || api->createInstance == nullptr ||
        api->destroyInstance == nullptr || api->getModuleId == nullptr || api->registerRuntimeFeatures == nullptr ||
        api->createGameSession == nullptr || api->destroyGameSession == nullptr ||
        api->registerImportExtensions == nullptr) {
        outMessage = "GameProject module ABI is incompatible. "
                     "Rebuild the project with this HIKARI engine.";
        FreeLibrary(library);
        return false;
    }

    void* instance = api->createInstance();
    if (instance == nullptr) {
        outMessage = "GameProject module instance creation failed: " + binary.generic_string();
        FreeLibrary(library);
        return false;
    }
    const char* moduleId = api->getModuleId(instance);
    if (moduleId == nullptr || moduleId[0] == '\0') {
        api->destroyInstance(instance);
        FreeLibrary(library);
        outMessage = "GameProject module ID is empty: " + binary.generic_string();
        return false;
    }

    libraryHandle_ = library;
    api_ = api;
    instance_ = instance;
    moduleId_ = moduleId;
    if (!extension_) {
        extension_ = std::make_unique<GameProjectModuleExtension>(*this, installedModule_);
    }
    // 模型の取り込みの拡張処理器は工程の登録表へ（編集器の取り込みと無頭の取り込みの両方で使う）。
    if (!PROJECT::INTERNAL::RegisterGameProjectImportExtensions(*api_, instance_, moduleId_)) {
        HIKARI_LOG_WARN("[GameProject] " + moduleId_ + ": some import extension handlers were not registered");
    }
    outMessage.clear();
    return true;
}

bool GameProjectModuleLibrary::ReloadFromSource(std::string& outMessage) {
    if (!IsHotReloadable()) {
        outMessage = "the project module was not loaded from a hot-reload copy";
        return false;
    }
    const std::filesystem::path source = modulePath_;
    const std::filesystem::path previousCopy = shadowCopy_;
    const GameProjectModuleFileSignature previousSignature = loadedSignature_;
    const std::string previousModuleId = moduleId_;
    Unload(true);

    std::string loadMessage{};
    bool loaded = LoadResolved(source, false, loadMessage);
    if (loaded && moduleId_ != previousModuleId) {
        // 場面の Feature と項目設定はモジュール ID で結ばれているので、ID が変わる差し替えは受け付けない。
        loadMessage = "the rebuilt module reports a different module id (" + moduleId_ + " instead of " +
                      previousModuleId + "); reopen the project to change it";
        Unload(false);
        loaded = false;
    }
    if (loaded) {
        ReleaseGameProjectModuleShadowCopy(previousCopy);
        outMessage.clear();
        return true;
    }

    // 新しい DLL を読めない時は、前の写しを読み直して編集を続けられるようにする。
    std::string rollbackMessage{};
    if (LoadBinary(previousCopy, rollbackMessage)) {
        modulePath_ = source;
        shadowCopy_ = previousCopy;
        loadedSignature_ = previousSignature;
        outMessage = loadMessage + " (the previous module was loaded again)";
    } else {
        ReleaseGameProjectModuleShadowCopy(previousCopy);
        outMessage = loadMessage + "; loading the previous module again also failed: " + rollbackMessage;
    }
    return false;
}

void GameProjectModuleLibrary::Unload(bool keepShadowCopy) noexcept {
    DestroyGameSession();
    if (!moduleId_.empty()) {
        ASSETS::MODELS::UnregisterModelImportExtensionHandlers(moduleId_);
        // 模块の着色の類（類の HLSL は模块の包の中にある）。描画は類が無ければ回退で描く。
        UnregisterShadingClass(moduleId_);
    }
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
        if (IsGameProjectModuleStillMapped(shadowCopy_)) {
            // 誰かが参照を持ったまま（同じ DLL を別に LoadLibrary したなど）。古い code が残るので知らせる。
            HIKARI_LOG_WARN("[GameProjectReload] the previous module copy is still mapped after FreeLibrary: " +
                            TEXT::PathToUtf8(shadowCopy_));
        }
        if (!keepShadowCopy) {
            ReleaseGameProjectModuleShadowCopy(shadowCopy_);
        }
        shadowCopy_.clear();
    }
}

void GameProjectModuleLibrary::Reset() noexcept {
    Unload(false);
    extension_.reset();
    modulePath_.clear();
    loadedSignature_ = {};
}

bool GameProjectModuleLibrary::IsLoaded() const noexcept {
    return libraryHandle_ != nullptr && api_ != nullptr && instance_ != nullptr;
}

std::string_view GameProjectModuleLibrary::GetModuleId() const noexcept { return moduleId_; }

IRuntimeExtension* GameProjectModuleLibrary::GetRuntimeExtension() const noexcept {
    return IsLoaded() ? extension_.get() : nullptr;
}

bool GameProjectModuleLibrary::RegisterModuleRuntimeFeatures(RuntimeFeatureCatalog& catalog) {
    // 再読込に失敗して何も読んでいない時は、項目の Feature が無いだけ（失敗はもう報告してある）。
    return !IsLoaded() || api_->registerRuntimeFeatures(instance_, &catalog);
}

GameProjectModuleFileSignature GameProjectModuleLibrary::ReadSourceSignature() const noexcept {
    return ReadGameProjectModuleFileSignature(modulePath_);
}

bool GameProjectModuleLibrary::CreateGameSession(std::string& outMessage) {
    DestroyGameSession();
    if (!IsLoaded()) {
        outMessage.clear();
        return true;
    }

    HIKARI::IGameProjectSession* session = nullptr;
    if (!api_->createGameSession(instance_, &session)) {
        outMessage = "GameProject module failed to create its game session.";
        return false;
    }

    gameSession_ = session;
    outMessage.clear();
    return true;
}

HIKARI::IGameProjectSession* GameProjectModuleLibrary::GetGameSession() const noexcept { return gameSession_; }

void GameProjectModuleLibrary::DestroyGameSession() noexcept {
    if (gameSession_ != nullptr && api_ != nullptr && instance_ != nullptr && api_->destroyGameSession != nullptr) {
        api_->destroyGameSession(instance_);
    }
    gameSession_ = nullptr;
}

const std::filesystem::path& GameProjectModuleLibrary::GetModulePath() const noexcept { return modulePath_; }

} // namespace HIKARI::RUNTIME
