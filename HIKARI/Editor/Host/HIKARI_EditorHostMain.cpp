#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <Windows.h>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/Post/HIKARI_PostCapabilities.h"
#include "Assets/Vfx/HIKARI_VfxCapabilities.h"
#include "Core/Content/HIKARI_EngineContentContext.h"
#include "Core/HIKARI_Logger.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Editor/App/HIKARI_EditorEngineApp.h"
#include "Editor/App/HIKARI_ProjectLauncherApp.h"
#include "Editor/Assets/HIKARI_AssetFileValidation.h"
#include "Editor/Export/HIKARI_GameExportJob.h"
#include "Editor/Host/HIKARI_EditorUiServices.h"
#include "Editor/Projects/HIKARI_ProjectCreationService.h"
#include "Editor/ShaderPlayground/HIKARI_ShaderPlaygroundRunner.h"
#include "Project/HIKARI_ProjectContext.h"
#include "Project/HIKARI_ProjectLaunch.h"
#include "Project/HIKARI_ProjectModules.h"
#include "Core/Paths/HIKARI_ExecutablePath.h"
#include "Project/HIKARI_ProjectSettings.h"
#include "Runtime/Assets/HIKARI_BuiltInAssetProviders.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"
#include "Runtime/Host/HIKARI_EngineHostRunner.h"
#include "Runtime/Project/HIKARI_GameProjectModuleLibrary.h"
#include "Scene/Sequencer/Serialization/HIKARI_CinematicSequenceJson.h"

namespace {

bool IsSafeAuthoredAssetScope(const std::filesystem::path& scope) {
    if (scope.empty() || scope.is_absolute()) {
        return false;
    }
    const std::string normalized = scope.lexically_normal().generic_string();
    return normalized == "Assets" || normalized.rfind("Assets/", 0u) == 0u;
}

// --create-project <フォルダ>：Launcher の「新建项目」と同じ手続きで項目を作って終わる。フォルダの名前が項目の名前に
// なる。成功は終了コード 0 で、標準出力に Project.hikari の場所。失敗は 2 で、標準エラー出力に理由。
std::optional<int> RunCreateProjectIfRequested() {
    const std::optional<std::filesystem::path> target = HIKARI::ReadRuntimeCommandLinePath(L"--create-project");
    if (!target) {
        return std::nullopt;
    }
    std::error_code ec{};
    const std::filesystem::path absolute = std::filesystem::absolute(*target, ec).lexically_normal();
    HIKARI::EDITOR::ProjectCreationResult created{};
    std::string message{};
    if (ec || !HIKARI::EDITOR::CreateProject({absolute.parent_path(), HIKARI::TEXT::PathToUtf8(absolute.filename())},
                                             created, message)) {
        std::fputs((ec ? ec.message() : message).c_str(), stderr);
        std::fputc('\n', stderr);
        return 2;
    }
    std::fputs(HIKARI::TEXT::PathToUtf8(created.descriptorPath).c_str(), stdout);
    std::fputc('\n', stdout);
    return 0;
}

// 模型の取り込みの拡張処理器を登録させるため、項目に入れたモジュールと --project-module の項目モジュールを読む
// （編集器の中での取り込みと同じ処理器で取り込む）。読めないモジュールは警告だけで、その拡張は原文のまま残る。
std::vector<std::unique_ptr<HIKARI::RUNTIME::GameProjectModuleLibrary>> LoadImportExtensionModules() {
    std::vector<std::unique_ptr<HIKARI::RUNTIME::GameProjectModuleLibrary>> libraries{};
    const HIKARI::ProjectContext& project = HIKARI::GetProjectContext();
    std::vector<HIKARI::ModuleManifest> manifests{};
    std::string message{};
    if (project.IsDescriptorBacked() && !project.GetDescriptor().modules.empty() &&
        !HIKARI::ResolveProjectModules(project.GetDescriptor().modules, project.GetRoot(),
                                       HIKARI::GetEngineModulesDirectory(), manifests, &message)) {
        HIKARI_LOG_WARN("[AssetImporter] project modules: " + message);
    }
    for (const HIKARI::ModuleManifest& manifest : manifests) {
        auto library = std::make_unique<HIKARI::RUNTIME::GameProjectModuleLibrary>();
        if (library->LoadInstalledModule(manifest, message)) {
            libraries.push_back(std::move(library));
        } else {
            HIKARI_LOG_WARN("[AssetImporter] " + manifest.id + ": " + message);
        }
    }
    if (HIKARI::ReadRuntimeCommandLinePath(L"--project-module")) {
        auto library = std::make_unique<HIKARI::RUNTIME::GameProjectModuleLibrary>();
        if (library->LoadForLaunch(false, message)) {
            libraries.push_back(std::move(library));
        } else {
            HIKARI_LOG_WARN("[AssetImporter] " + message);
        }
    }
    return libraries;
}

std::optional<int> RunHeadlessAssetImportIfRequested() {
    const std::optional<std::filesystem::path> assetScope = HIKARI::ReadRuntimeCommandLinePath(L"--import-assets");
    if (!assetScope) {
        return std::nullopt;
    }
    if (!IsSafeAuthoredAssetScope(*assetScope)) {
        HIKARI_LOG_ERROR("[AssetImporter] --import-assets must be a project-relative Assets directory.");
        return 2;
    }

    const std::optional<std::filesystem::path> projectPath = HIKARI::ReadRuntimeCommandLinePath(L"--project");
    if (!projectPath) {
        HIKARI_LOG_ERROR("[AssetImporter] --project is required with --import-assets.");
        return 2;
    }

    HIKARI::ProjectLaunchOptions launchOptions{};
    launchOptions.explicitProjectPath = projectPath;
    std::string message{};
    if (!HIKARI::OpenProjectForLaunch(launchOptions, &message) || !HIKARI::ApplyProjectWorkingDirectory(&message)) {
        HIKARI_LOG_ERROR("[AssetImporter] " + message);
        HIKARI::GetProjectContext().Close();
        return 3;
    }
    HIKARI::CORE::InitializeLogger(HIKARI::GetProjectContext().GetLibraryRoot() / "Logs");

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(comResult)) {
        HIKARI_LOG_ERROR("[AssetImporter] Could not initialize COM for texture import.");
        HIKARI::GetProjectContext().Close();
        return 4;
    }

    const auto importExtensionModules = LoadImportExtensionModules();
    HIKARI::AssetDatabase assetDatabase{};
    if (!assetDatabase.Initialize(HIKARI::GetProjectContext().GetRoot()) || !assetDatabase.ScanAssets(false)) {
        HIKARI_LOG_ERROR("[AssetImporter] Could not scan authored assets.");
        CoUninitialize();
        HIKARI::GetProjectContext().Close();
        return 4;
    }
    const std::vector<const HIKARI::AssetRecord*> records =
        assetDatabase.CollectInDirectory(assetScope->lexically_normal(), true);
    std::vector<HIKARI::AssetGuid> assetGuids{};
    assetGuids.reserve(records.size());
    for (const HIKARI::AssetRecord* record : records) {
        if (record != nullptr) {
            if (!record->guid.IsValid() && !record->metaExists && !assetDatabase.RegenerateMeta(record->sourcePath)) {
                CoUninitialize();
                HIKARI::GetProjectContext().Close();
                return 5;
            }
            assetGuids.push_back(record->guid);
        }
    }
    const HIKARI::AssetImportBatchResult result = assetDatabase.ImportAssets(assetGuids);
    const std::string resultMessage = "[AssetImporter] scope=" + assetScope->lexically_normal().generic_string() +
                                      ", attempted=" + std::to_string(result.attempted) +
                                      ", succeeded=" + std::to_string(result.succeeded) +
                                      ", failed=" + std::to_string(result.failed);
    HIKARI::CORE::Log(result.failed == 0 ? HIKARI::CORE::LogLevel::Info : HIKARI::CORE::LogLevel::Error, resultMessage);
    CoUninitialize();
    HIKARI::GetProjectContext().Close();
    return result.failed == 0 ? 0 : 5;
}

// --vfx-capabilities / --sequence-format / --post-capabilities <出力.json>：説明の JSON を書いて終わる（特効の能力一覧、
// 演出の書式、後処理の能力一覧）。編集器・D3D・窓は使わない。成功は 0、書けなければ標準エラー出力に理由を出して 2。
std::optional<int> WriteDescriptionIfRequested(const wchar_t* flag, const char* what, nlohmann::json (*describe)()) {
    const std::optional<std::filesystem::path> output = HIKARI::ReadRuntimeCommandLinePath(flag);
    if (!output) {
        return std::nullopt;
    }
    std::error_code ec{};
    const std::filesystem::path absolute = std::filesystem::absolute(*output, ec).lexically_normal();
    if (!ec && absolute.has_parent_path()) {
        std::filesystem::create_directories(absolute.parent_path(), ec);
    }
    std::string text{};
    try {
        text = describe().dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + '\n';
    } catch (const std::exception& error) {
        std::fputs((std::string("cannot build the ") + what + ": " + error.what() + "\n").c_str(), stderr);
        return 2;
    }
    std::ofstream file(absolute, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (ec || !file) {
        std::fputs(
            ("cannot write " + HIKARI::TEXT::PathToUtf8(absolute) + (ec ? ": " + ec.message() : std::string{})).c_str(),
            stderr);
        std::fputc('\n', stderr);
        return 2;
    }
    return 0;
}

std::optional<int> RunVfxCapabilitiesIfRequested() {
    return WriteDescriptionIfRequested(L"--vfx-capabilities", "capability list", &HIKARI::VFX::DescribeVfxCapabilities);
}

// --sequence-format：cinematics.schema と同じ内容（演出の編集できる欄の見本、演出提示の軌の書式）。
std::optional<int> RunSequenceFormatIfRequested() {
    return WriteDescriptionIfRequested(L"--sequence-format", "sequence format",
                                       &HIKARI::DescribeCinematicSequenceFormat);
}

// --post-capabilities：後処理の効果ごとのパラメーター（キー・成分数・既定・範囲）と .hpostprofile の書式。
std::optional<int> RunPostCapabilitiesIfRequested() {
    return WriteDescriptionIfRequested(L"--post-capabilities", "post capability list",
                                       &HIKARI::POST::DescribePostCapabilities);
}

// --validate-asset <ファイルまたはフォルダ> [--project <Project.hikari>] [--compile]：.hvfx と .hsequence を取り込みと同じ読み手・検証で
// 調べ、診断を JSON にして標準出力へ出す。--project があれば資産データベースも開き、特効の貼図の色空間も検査する。
// エラーがあれば 1、警告だけなら 0、読めない・対応しない拡張子・見つからなければ 2、項目が開けなければ 3。
std::optional<int> RunHeadlessAssetValidationIfRequested() {
    const std::optional<std::filesystem::path> target = HIKARI::ReadRuntimeCommandLinePath(L"--validate-asset");
    if (!target) {
        return std::nullopt;
    }
    std::error_code ec{};
    // 項目の作業フォルダーへ移る前に絶対パスにする。
    const std::filesystem::path absolute = std::filesystem::absolute(*target, ec).lexically_normal();
    std::unique_ptr<HIKARI::AssetDatabase> database{};
    const std::optional<std::filesystem::path> projectPath = HIKARI::ReadRuntimeCommandLinePath(L"--project");
    if (projectPath) {
        HIKARI::ProjectLaunchOptions launchOptions{};
        launchOptions.explicitProjectPath = projectPath;
        std::string message{};
        if (!HIKARI::OpenProjectForLaunch(launchOptions, &message) || !HIKARI::ApplyProjectWorkingDirectory(&message)) {
            std::fputs(message.c_str(), stderr);
            std::fputc('\n', stderr);
            HIKARI::GetProjectContext().Close();
            return 3;
        }
        database = std::make_unique<HIKARI::AssetDatabase>();
        if (!database->Initialize(HIKARI::GetProjectContext().GetRoot()) || !database->ScanAssets(false)) {
            std::fputs("cannot scan the project's assets\n", stderr);
            HIKARI::GetProjectContext().Close();
            return 3;
        }
    }
    int exitCode = 2;
    try {
        const HIKARI::EDITOR::AssetFileValidation validation = HIKARI::EDITOR::ValidateAuthoredAssets(
            absolute, database.get(), HIKARI::HasRuntimeCommandLineFlag(L"--compile"));
        const std::string text = validation.report.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + '\n';
        std::fwrite(text.data(), 1u, text.size(), stdout);
        std::fflush(stdout);
        exitCode = validation.exitCode;
    } catch (const std::exception& error) {
        std::fputs((std::string("validation failed unexpectedly: ") + error.what() + "\n").c_str(), stderr);
    }
    database.reset();
    HIKARI::GetProjectContext().Close();
    return exitCode;
}

std::optional<int> RunHeadlessGamePackageIfRequested() {
    const auto requestPath = HIKARI::ReadRuntimeCommandLinePath(L"--export-request");
    const std::optional<std::filesystem::path> outputDirectory = HIKARI::ReadRuntimeCommandLinePath(L"--package-game");
    if (!outputDirectory && !requestPath) {
        return std::nullopt;
    }

    const std::optional<std::filesystem::path> projectPath = HIKARI::ReadRuntimeCommandLinePath(L"--project");
    if (!projectPath) {
        HIKARI_LOG_ERROR("[GamePackager] --project is required with --package-game.");
        return 2;
    }

    HIKARI::ProjectLaunchOptions launchOptions{};
    launchOptions.explicitProjectPath = projectPath;
    std::string message{};
    if (!HIKARI::OpenProjectForLaunch(launchOptions, &message) || !HIKARI::ApplyProjectWorkingDirectory(&message)) {
        HIKARI_LOG_ERROR("[GamePackager] " + message);
        HIKARI::GetProjectContext().Close();
        return 3;
    }
    HIKARI::CORE::InitializeLogger(HIKARI::GetProjectContext().GetLibraryRoot() / "Logs");

    // --package-game は編集器の書き出しと同じ要求を作り、同じ経路（Shipping 構築・識別情報の検証）で実行する。
    std::filesystem::path request = requestPath.value_or(std::filesystem::path{});
    if (!requestPath) {
        HIKARI::EDITOR::GameExportOptions exportOptions{};
        exportOptions.outputDirectory = *outputDirectory;
        HIKARI::ProjectSettingsService settings{};
        if (settings.Load(HIKARI::GetProjectContext().GetRoot())) {
            const HIKARI::AssetGuid startupSceneGuid = settings.GetSettings().startupSceneGuid;
            if (HIKARI::IsValidAssetGuid(startupSceneGuid.value)) {
                exportOptions.startupSceneGuid = startupSceneGuid.value;
                exportOptions.sceneGuids.push_back(startupSceneGuid.value);
            }
        }
        request = HIKARI::EDITOR::GameExportJob::WriteRequest(exportOptions, message);
        if (request.empty()) {
            HIKARI_LOG_ERROR("[GamePackager] " + message);
            HIKARI::GetProjectContext().Close();
            return 4;
        }
    }
    const int code = HIKARI::EDITOR::GameExportJob::RunRequest(request);
    HIKARI::GetProjectContext().Close();
    return code;
}

// --shader-playground <spec.json>：編集器の shader.play と同じ実行。--project があればその Library、
// 無ければ設定のフォルダの Library/ShaderPlayground へ書く。
std::optional<int> RunHeadlessShaderPlaygroundIfRequested() {
    const std::optional<std::filesystem::path> specPath = HIKARI::ReadRuntimeCommandLinePath(L"--shader-playground");
    if (!specPath) {
        return std::nullopt;
    }
    std::filesystem::path outputRoot = std::filesystem::absolute(*specPath).parent_path() / "Library";
    if (const auto projectPath = HIKARI::ReadRuntimeCommandLinePath(L"--project")) {
        HIKARI::ProjectLaunchOptions launchOptions{};
        launchOptions.explicitProjectPath = projectPath;
        std::string message{};
        if (!HIKARI::OpenProjectForLaunch(launchOptions, &message)) {
            HIKARI_LOG_ERROR("[ShaderPlayground] " + message);
            HIKARI::GetProjectContext().Close();
            return 3;
        }
        outputRoot = HIKARI::GetProjectContext().GetLibraryRoot();
    }
    HIKARI::CORE::InitializeLogger(outputRoot / "Logs");
    nlohmann::json summary{};
    std::string error{};
    const bool ok =
        HIKARI::EDITOR::PLAYGROUND::RunShaderPlayground(*specPath, outputRoot / "ShaderPlayground", summary, error);
    if (ok) {
        HIKARI_LOG_INFO("[ShaderPlayground] wrote " + summary.value("output", std::string{}));
    } else {
        HIKARI_LOG_ERROR("[ShaderPlayground] " + error);
    }
    HIKARI::GetProjectContext().Close();
    return ok ? 0 : 5;
}

// 配布ルートの Launcher から --project-hub で起動される項目中心。
int RunProjectHub() {
    HIKARI::EDITOR::ProjectLauncherStartupRequest startup{};
    startup.rebuildProject = HIKARI::ReadRuntimeCommandLinePath(L"--rebuild-project");
    startup.waitForProcessId = HIKARI::ReadRuntimeCommandLineUint32(L"--wait-for-process-id");
    for (const wchar_t* flag : {L"--agent-develop-project", L"--agent-auto-approve"}) {
        if (startup.rebuildProject && HIKARI::HasRuntimeCommandLineFlag(flag))
            startup.editorFlags.emplace_back(flag);
    }
    startup.waitForProcessIdMalformed = startup.rebuildProject.has_value() &&
                                        (!startup.waitForProcessId.has_value() || *startup.waitForProcessId == 0u);

    HIKARI::EDITOR::ProjectLauncherApp application{HIKARI::PLATFORM::GetExecutableDirectory(), std::move(startup)};
    HIKARI::RUNTIME::EngineHostRunOptions options{};
    options.product = HIKARI::RUNTIME::EngineHostProduct::Editor;
    options.projectPolicy = HIKARI::RUNTIME::EngineHostProjectPolicy::None;
    options.loadRuntimeConfig = false;
    options.windowTitle = "HIKARI Project Hub";
    options.enableStreamline = false;
    return HIKARI::RUNTIME::RunEngineHost(application, options);
}

int RunEditor() {
    HIKARI::EDITOR::EditorEngineApp application{};
    HIKARI::RUNTIME::EngineHostRunOptions options{};
    const auto readyName = HIKARI::ReadRuntimeCommandLinePath(L"--launcher-ready-event");
    if (readyName && readyName->wstring().starts_with(L"Local\\HIKARI.EditorReady.")) {
        options.onFirstApplicationPresented = [name = readyName->wstring()] {
            if (HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, name.c_str())) {
                SetEvent(event);
                CloseHandle(event);
            }
        };
    }
    options.product = HIKARI::RUNTIME::EngineHostProduct::Editor;
    options.allowUnboundedHeadless = HIKARI::ReadRuntimeCommandLinePath(L"--headless-session").has_value();
    return HIKARI::RUNTIME::RunEngineHost(application, options);
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    if (const std::optional<int> created = RunCreateProjectIfRequested()) {
        return *created;
    }
    if (HIKARI::ReadRuntimeCommandLinePath(L"--import-assets") ||
        HIKARI::ReadRuntimeCommandLinePath(L"--vfx-capabilities") ||
        HIKARI::ReadRuntimeCommandLinePath(L"--sequence-format") ||
        HIKARI::ReadRuntimeCommandLinePath(L"--post-capabilities") ||
        HIKARI::ReadRuntimeCommandLinePath(L"--validate-asset") ||
        HIKARI::ReadRuntimeCommandLinePath(L"--package-game") ||
        HIKARI::ReadRuntimeCommandLinePath(L"--export-request") ||
        HIKARI::ReadRuntimeCommandLinePath(L"--shader-playground")) {
        // この枝は RunEngineHost を通らずに AssetDatabase を開くので、ここでも取り込み器を足す。
        HIKARI::RUNTIME::InstallBuiltInAssetProviders();
        std::string message;
        if (!HIKARI::CONTENT::OpenEngineContentForLaunch(&message)) {
            HIKARI_LOG_ERROR(message);
            return 3;
        }
        std::optional<int> exitCode = RunVfxCapabilitiesIfRequested();
        if (!exitCode)
            exitCode = RunSequenceFormatIfRequested();
        if (!exitCode)
            exitCode = RunPostCapabilitiesIfRequested();
        if (!exitCode)
            exitCode = RunHeadlessAssetValidationIfRequested();
        if (!exitCode)
            exitCode = RunHeadlessShaderPlaygroundIfRequested();
        if (!exitCode)
            exitCode = RunHeadlessAssetImportIfRequested();
        if (!exitCode)
            exitCode = RunHeadlessGamePackageIfRequested();
        HIKARI::CONTENT::GetEngineContentContext().Close();
        return exitCode.value_or(2);
    }

    if (!HIKARI::EDITOR::InstallEditorUiServices()) {
        return -1;
    }
    const int exitCode = HIKARI::HasRuntimeCommandLineFlag(L"--project-hub") ? RunProjectHub() : RunEditor();
    HIKARI::EDITOR::UninstallEditorUiServices();
    return exitCode;
}
