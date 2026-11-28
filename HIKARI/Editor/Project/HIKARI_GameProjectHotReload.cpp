#include "Editor/Project/HIKARI_GameProjectHotReload.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <utility>
#include <vector>

#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_TimeService.h"
#include "Core/Paths/HIKARI_ExecutablePath.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Editor/Commands/HIKARI_EditorOperationContext.h"
#include "Editor/Play/HIKARI_EditorPlaySession.h"
#include "Editor/Project/HIKARI_GameProjectEditorModuleLibrary.h"
#include "Editor/Projects/HIKARI_EditorChildProcess.h"
#include "Project/HIKARI_ProjectContext.h"
#include "Runtime/App/HIKARI_RuntimeEngineApp.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"
#include "Runtime/Project/HIKARI_GameProjectModuleLibrary.h"
#include "Runtime/Services/HIKARI_RuntimeServices.h"

namespace HIKARI::EDITOR {
namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kWatchInterval = std::chrono::milliseconds(500);
constexpr auto kPlayStopTimeout = std::chrono::seconds(30);
constexpr size_t kMaximumBuildErrors = 20u;

double Milliseconds(Clock::time_point started) {
    return std::chrono::duration<double, std::milli>(Clock::now() - started).count();
}

const char* PresetName() noexcept {
#if defined(_DEBUG)
    return "debug";
#else
    return "editor-release";
#endif
}

// 構築の記録から誤りの行を拾う（編訳・リンク・MSBuild・構築の脚本の失敗）。
std::vector<std::string> ReadBuildErrors(const std::filesystem::path& log) {
    std::vector<std::string> errors{};
    std::ifstream input(log, std::ios::binary);
    std::string line{};
    while (errors.size() < kMaximumBuildErrors && std::getline(input, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        std::string lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        const bool error = lower.find(": error ") != std::string::npos || lower.find(" error c") != std::string::npos ||
                           lower.find("error msb") != std::string::npos ||
                           lower.find("error lnk") != std::string::npos ||
                           lower.find("fatal error") != std::string::npos ||
                           lower.find("project module is in use") != std::string::npos;
        if (error && std::find(errors.begin(), errors.end(), line) == errors.end()) {
            errors.push_back(line.size() > 600u ? line.substr(0u, 600u) : line);
        }
    }
    return errors;
}

nlohmann::json SignatureJson(const RUNTIME::GameProjectModuleFileSignature& signature) {
    return {{"exists", signature.exists},
            {"ready", signature.ready},
            {"size", signature.size},
            {"writeTime", signature.writeTime}};
}

} // namespace

GameProjectHotReload::GameProjectHotReload(RUNTIME::RuntimeEngineApp& runtime, EditorPlaySession& play,
                                           GameProjectEditorModuleLibrary& editorModule,
                                           EditorModuleReloader reloadEditorModule)
    : runtime_(runtime), play_(play), editorModule_(editorModule), reloadEditorModule_(std::move(reloadEditorModule)) {
    // 一回きりの無頭の運行（--agent-play-run）は途中で code を替えない。
    autoReload_ = !ReadRuntimeCommandLinePath(L"--agent-play-run").has_value();
}

GameProjectHotReload::~GameProjectHotReload() { Shutdown(); }

void GameProjectHotReload::Shutdown() noexcept {
    if (registry_ != nullptr && operationOwner_ != 0u) {
        (void)registry_->UnregisterOwner(operationOwner_);
    }
    registry_ = nullptr;
    operationOwner_ = 0u;
    if (build_) {
        build_->Cancel();
        build_->Wait(2000u);
        build_.reset();
    }
}

bool GameProjectHotReload::IsAvailable() const noexcept {
    return runtime_.GetGameProjectModule().IsHotReloadable() || editorModule_.IsHotReloadable();
}

void GameProjectHotReload::SetStatus(std::string text) { statusText_ = std::move(text); }

void GameProjectHotReload::RegisterOperations(EditorOperationRegistry& registry) {
    registry_ = &registry;
    operationOwner_ = registry.CreateOwnerToken();
    const auto add = [&](std::string id, std::string summary, std::vector<EditorOperationParameter> parameters,
                         std::function<EditorOperationResult(const nlohmann::json&)> execute, EditorOperationKind kind,
                         EditorOperationPermission permission, std::vector<std::string> terms) {
        EditorOperationDefinition definition{std::move(id), std::move(summary), "project_code", std::move(parameters),
                                             std::move(execute)};
        definition.kind = kind;
        definition.permission = permission;
        definition.requiresDocumentSession = false;
        definition.searchTerms = std::move(terms);
        (void)registry.RegisterOwned(std::move(definition), operationOwner_);
    };
    add("project.module.build",
        "Build the project's own module code in place (Source, the shared HIKARI SDK, Library/Build) without closing "
        "the Editor. The Editor loads copies of the module DLLs, so the build can replace them. When reload is true "
        "(default) a successful build that changed a DLL is hot-reloaded: Play stops, the module is replaced, the scene "
        "is rebuilt from its document (component fields are kept) and Play restarts. Poll project.module.status; build "
        "errors also go to the problem list.",
        {{"reload", EditorOperationParameterType::Bool, false,
          "Hot-reload after a successful build; defaults to true."}},
        [this](const nlohmann::json& parameters) {
            std::string message{};
            const bool started = StartBuild(parameters.value("reload", true), message);
            nlohmann::json data = Status();
            data["pending"] = started;
            data["poll"] = {{"operation", "project.module.status"}, {"parameters", nlohmann::json::object()}};
            return started ? OperationOk(message, std::move(data))
                           : EditorOperationResult{false, "REJECTED", message, std::move(data)};
        },
        EditorOperationKind::Session, EditorOperationPermission::ExecuteExternalProcess,
        {"build", "compile", "hot reload", "编译", "热重载"});
    add("project.module.reload",
        "Hot-reload the project's module DLLs without restarting the Editor: stop Play if needed, release everything the "
        "module registered (components, systems, Mass data, render proxies, bindings, features, import extensions, "
        "Editor workspaces), load a fresh copy, register again, rebuild the scene from its document and restart Play. "
        "Reloads even when the DLL did not change. Poll project.module.status.",
        {},
        [this](const nlohmann::json&) {
            std::string message{};
            const bool requested = RequestReload("operation", true, message);
            nlohmann::json data = Status();
            data["pending"] = requested;
            data["poll"] = {{"operation", "project.module.status"}, {"parameters", nlohmann::json::object()}};
            return requested ? OperationOk(message, std::move(data))
                             : EditorOperationResult{false, "REJECTED", message, std::move(data)};
        },
        EditorOperationKind::Session, EditorOperationPermission::ModifyEditorState,
        {"reload", "hot reload", "module", "热重载", "重载"});
    add("project.module.status",
        "Report the project module hot reload: state (idle, building, stopping-play, reloading), the last build "
        "(success, errors, log) and the last reload (success, milliseconds, missing component types, kept fields).",
        {},
        [this](const nlohmann::json&) {
            nlohmann::json data = Status();
            if (data.value("pending", false)) {
                data["poll"] = {{"operation", "project.module.status"}, {"parameters", nlohmann::json::object()}};
            }
            return OperationOk(statusText_.empty() ? "Project module hot reload status." : statusText_,
                               std::move(data));
        },
        EditorOperationKind::Query, EditorOperationPermission::ReadEditorState, {"reload", "status", "module"});
}

bool GameProjectHotReload::RequestReload(std::string reason, bool force, std::string& outMessage) {
    if (!IsAvailable()) {
        outMessage = "The project module was not loaded from a hot-reload copy (open the project with its module).";
        return false;
    }
    reloadPending_ = true;
    forceReload_ = forceReload_ || force;
    reloadReason_ = std::move(reason);
    outMessage = "Project module reload requested.";
    return true;
}

bool GameProjectHotReload::StartBuild(bool reloadAfterBuild, std::string& outMessage) {
    if (build_ && build_->Running()) {
        outMessage = "A project module build is already running.";
        return false;
    }
    const ProjectContext& project = GetProjectContext();
    if (!project.IsDescriptorBacked()) {
        outMessage = "Open a game project first.";
        return false;
    }
    const std::filesystem::path runtimeRoot = PLATFORM::GetExecutableDirectory();
    const std::filesystem::path sdk = runtimeRoot / "Sdk";
    const std::filesystem::path script = sdk / "Tools" / "Build-HikariProject.ps1";
    std::error_code error{};
    if (!std::filesystem::is_regular_file(script, error)) {
        outMessage = "The HIKARI build entry point is missing: " + TEXT::PathToUtf8(script);
        return false;
    }
    buildLog_ = project.GetRoot() / "Library" / "Build" / "HIKARI_ModuleHotBuild.log";
    std::filesystem::create_directories(buildLog_.parent_path(), error);
    auto process = std::make_unique<EditorChildProcess>();
    if (!process->Start(EditorChildProcess::PowerShell(),
                        {L"-NoProfile", L"-ExecutionPolicy", L"Bypass", L"-File", script.wstring(), L"-Preset",
                         TEXT::PathFromUtf8(PresetName()).wstring(), L"-Project", project.GetRoot().wstring(),
                         L"-SdkRoot", sdk.wstring()},
                        runtimeRoot, buildLog_, outMessage)) {
        lastBuild_ = {{"success", false}, {"message", outMessage}};
        return false;
    }
    build_ = std::move(process);
    reloadAfterBuild_ = reloadAfterBuild;
    buildStarted_ = Clock::now();
    lastBuild_ = {{"running", true}, {"log", TEXT::PathToUtf8(buildLog_)}};
    SetStatus("Building the project module...");
    HIKARI_LOG_INFO("[ProjectModuleBuild] building " + project.GetDescriptor().name + " (" + PresetName() + ")");
    outMessage = "Building the project module. Loaded modules keep running until the build succeeds.";
    return true;
}

void GameProjectHotReload::PollBuild() {
    if (!build_ || build_->Running()) {
        return;
    }
    const uint32_t exitCode = build_->ExitCode();
    build_.reset();
    const double seconds = Milliseconds(buildStarted_) / 1000.0;
    const bool success = exitCode == 0u;
    std::vector<std::string> errors = ReadBuildErrors(buildLog_);
    lastBuild_ = {{"running", false},
                  {"success", success},
                  {"exitCode", exitCode},
                  {"seconds", seconds},
                  {"log", TEXT::PathToUtf8(buildLog_)},
                  {"errors", errors}};
    if (!success) {
        for (const std::string& line : errors) {
            HIKARI_LOG_ERROR("[ProjectModuleBuild] " + line);
        }
        HIKARI_LOG_ERROR("[ProjectModuleBuild] build failed (exit " + std::to_string(exitCode) +
                         "); the loaded module keeps running. Log: " + TEXT::PathToUtf8(buildLog_));
        SetStatus("Project module build failed; see the problem list.");
        return;
    }
    HIKARI_LOG_INFO("[ProjectModuleBuild] build succeeded in " + std::to_string(static_cast<int>(seconds + 0.5)) +
                    " s");
    const auto& runtimeModule = runtime_.GetGameProjectModule();
    const bool runtimeChanged = runtimeModule.IsHotReloadable() &&
                                !runtimeModule.ReadSourceSignature().SameFile(runtimeModule.GetLoadedSourceSignature());
    const bool editorChanged = editorModule_.IsHotReloadable() &&
                               !editorModule_.ReadSourceSignature().SameFile(editorModule_.GetLoadedSourceSignature());
    if (!reloadAfterBuild_) {
        SetStatus("Project module built.");
        return;
    }
    if (!runtimeChanged && !editorChanged) {
        SetStatus("Project module built; the DLLs did not change, nothing to reload.");
        lastBuild_["changed"] = false;
        return;
    }
    lastBuild_["changed"] = true;
    std::string message{};
    (void)RequestReload("build", false, message);
}

void GameProjectHotReload::WatchSources() {
    if (!autoReload_ || reloadPending_ || build_ || Clock::now() - lastWatch_ < kWatchInterval) {
        return;
    }
    lastWatch_ = Clock::now();
    // 原本が変わり、二回続けて同じ見分けで、書く側も居なければ落ち着いたとみなす（リンカーの書きかけを読まない）。
    const auto settled = [](const RUNTIME::GameProjectModuleFileSignature& current,
                            RUNTIME::GameProjectModuleFileSignature& observed,
                            const RUNTIME::GameProjectModuleFileSignature& loaded,
                            const RUNTIME::GameProjectModuleFileSignature& attempted) {
        const bool changed = current.exists && current.ready && !current.SameFile(loaded) &&
                             !(attempted.exists && current.SameFile(attempted));
        const bool stable = changed && current.SameFile(observed);
        observed = current;
        return stable;
    };
    bool changed = false;
    const auto& runtimeModule = runtime_.GetGameProjectModule();
    if (runtimeModule.IsHotReloadable()) {
        changed = settled(runtimeModule.ReadSourceSignature(), observedRuntime_,
                          runtimeModule.GetLoadedSourceSignature(), attemptedRuntime_) ||
                  changed;
    }
    if (editorModule_.IsHotReloadable()) {
        changed = settled(editorModule_.ReadSourceSignature(), observedEditor_,
                          editorModule_.GetLoadedSourceSignature(), attemptedEditor_) ||
                  changed;
    }
    if (changed) {
        std::string message{};
        (void)RequestReload("source changed", false, message);
    }
}

void GameProjectHotReload::BeginReload() {
    reloadPending_ = false;
    if (play_.IsRunning() || play_.IsTransitioning() || play_.HasPendingStart()) {
        restartPlay_ = play_.IsRunning() || play_.HasPendingStart();
        restartWindowed_ = play_.GetMode() == EditorPlayMode::Windowed;
        if (SERVICES::GetInputService().GetPlaybackStatus().active) {
            SERVICES::GetInputService().StopPlayback();
        }
        TIME::SetLockstepFrames(0u);
        if (play_.IsRunning()) {
            play_.RequestStop();
        }
        stopRequested_ = Clock::now();
        state_ = State::StoppingPlay;
        SetStatus("Stopping Play to reload the project module...");
        HIKARI_LOG_INFO("[GameProjectReload] stopping Play before the reload (" + reloadReason_ + ")");
        return;
    }
    restartPlay_ = false;
    state_ = State::Reloading;
}

void GameProjectHotReload::PerformReload() {
    const auto started = Clock::now();
    SetStatus("Reloading the project module...");
    HIKARI_LOG_INFO("[GameProjectReload] reloading (" + reloadReason_ + ")");
    const bool force = forceReload_;
    forceReload_ = false;

    nlohmann::json result = {{"reason", reloadReason_}, {"success", true}};
    std::vector<std::string> failures{};

    const auto& runtimeModule = runtime_.GetGameProjectModule();
    const RUNTIME::GameProjectModuleFileSignature runtimeSource = runtimeModule.ReadSourceSignature();
    const bool runtimeChanged =
        runtimeModule.IsHotReloadable() && (force || !runtimeSource.SameFile(runtimeModule.GetLoadedSourceSignature()));
    if (runtimeChanged) {
        attemptedRuntime_ = runtimeSource;
        const RUNTIME::GameProjectModuleReloadResult reloaded = runtime_.ReloadGameProjectModule();
        result["runtime"] = {{"success", reloaded.success},
                             {"message", reloaded.message},
                             {"missingComponentTypes", reloaded.missingComponentTypes},
                             {"projectComponentsBefore", reloaded.projectComponentsBefore},
                             {"projectComponentsAfter", reloaded.projectComponentsAfter},
                             {"projectComponentsWithSameFields", reloaded.projectComponentsWithSameFields},
                             {"source", SignatureJson(runtimeSource)}};
        if (!reloaded.success) {
            failures.push_back("runtime module: " + reloaded.message);
        }
    }

    const RUNTIME::GameProjectModuleFileSignature editorSource = editorModule_.ReadSourceSignature();
    const bool editorChanged =
        editorModule_.IsHotReloadable() && (force || !editorSource.SameFile(editorModule_.GetLoadedSourceSignature()));
    if (editorChanged) {
        attemptedEditor_ = editorSource;
        std::string message{};
        const bool reloaded = reloadEditorModule_ && reloadEditorModule_(message);
        result["editor"] = {{"success", reloaded}, {"message", message}};
        if (!reloaded) {
            failures.push_back("Editor companion: " + message);
        }
    }

    const double milliseconds = Milliseconds(started);
    result["milliseconds"] = milliseconds;
    result["reloadedRuntime"] = runtimeChanged;
    result["reloadedEditor"] = editorChanged;
    ++reloadCount_;
    result["count"] = reloadCount_;
    if (!runtimeChanged && !editorChanged) {
        SetStatus("Project module unchanged; nothing was reloaded.");
    } else if (failures.empty()) {
        const std::string text =
            "Project module reloaded in " + std::to_string(static_cast<int>(milliseconds + 0.5)) + " ms";
        SetStatus(text);
        HIKARI_LOG_INFO("[GameProjectReload] " + text);
    } else {
        result["success"] = false;
        std::string text = "Project module reload failed";
        for (const std::string& failure : failures) {
            text += "; " + failure;
        }
        SetStatus(text);
        HIKARI_LOG_ERROR("[GameProjectReload] " + text);
    }
    result["message"] = statusText_;

    if (restartPlay_) {
        restartPlay_ = false;
        if (restartWindowed_) {
            play_.RequestWindowedStart();
        } else {
            play_.RequestEmbeddedStart();
        }
        result["playRestarted"] = true;
        HIKARI_LOG_INFO("[GameProjectReload] restarting Play after the reload");
    }
    lastReload_ = std::move(result);
    // 見張りは今読んだ原本から数え直す。
    observedRuntime_ = {};
    observedEditor_ = {};
    state_ = State::Idle;
}

void GameProjectHotReload::Update() {
    PollBuild();
    if (state_ == State::Idle) {
        WatchSources();
        if (reloadPending_) {
            BeginReload();
        }
    }
    if (state_ == State::StoppingPlay) {
        const bool stopped = !play_.IsRunning() && !play_.IsTransitioning() && !play_.HasPendingStart();
        if (stopped) {
            state_ = State::Reloading;
        } else if (Clock::now() - stopRequested_ > kPlayStopTimeout) {
            state_ = State::Idle;
            restartPlay_ = false;
            SetStatus("Project module reload canceled: Play did not stop.");
            HIKARI_LOG_ERROR("[GameProjectReload] " + statusText_);
            lastReload_ = {{"success", false}, {"message", statusText_}, {"reason", reloadReason_}};
            return;
        }
    }
    if (state_ == State::Reloading) {
        PerformReload();
    }
}

nlohmann::json GameProjectHotReload::Status() const {
    const char* state = state_ == State::StoppingPlay ? "stopping-play"
                        : state_ == State::Reloading  ? "reloading"
                        : build_                      ? "building"
                        : reloadPending_              ? "reload-pending"
                                                      : "idle";
    const auto& runtimeModule = runtime_.GetGameProjectModule();
    nlohmann::json modules = nlohmann::json::object();
    modules["runtime"] = {{"hotReloadable", runtimeModule.IsHotReloadable()},
                          {"path", TEXT::PathToUtf8(runtimeModule.GetModulePath())},
                          {"loaded", SignatureJson(runtimeModule.GetLoadedSourceSignature())},
                          {"source", SignatureJson(runtimeModule.ReadSourceSignature())}};
    modules["editor"] = {{"hotReloadable", editorModule_.IsHotReloadable()},
                         {"path", TEXT::PathToUtf8(editorModule_.GetModulePath())}};
    return {{"state", state},
            {"pending", state_ != State::Idle || build_ != nullptr || reloadPending_},
            {"message", statusText_},
            {"autoReload", autoReload_},
            {"reloadCount", reloadCount_},
            {"modules", std::move(modules)},
            {"lastBuild", lastBuild_},
            {"lastReload", lastReload_}};
}

} // namespace HIKARI::EDITOR
