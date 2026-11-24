#include "Editor/Agent/HIKARI_HeadlessEngineRun.h"

#include <fstream>
#include <system_error>

#include "Core/Serialization/Json/HIKARI_JsonFile.h"

namespace HIKARI::EDITOR::AGENT {
namespace {

std::filesystem::path Absolute(const std::filesystem::path& path) {
    std::error_code error;
    const std::filesystem::path absolute = std::filesystem::absolute(path, error);
    return error ? path : absolute;
}

// 起動・资产の読み込み・Play の開始に使うフレームの余裕。
constexpr uint32_t kStartupFrames = 2400u;

// 一回の運行と常駐の会話で同じ部分：项目、無頭、项目模块、運行設定。相対パスは引擎が見つけられず黙って既定に戻るので、
// 絶対パスで渡す。
std::vector<std::wstring> CommonArguments(const std::filesystem::path& descriptor,
                                          const std::filesystem::path& projectModule,
                                          const std::filesystem::path& runtimeConfig) {
    std::vector<std::wstring> arguments = {L"--project", descriptor.wstring(), L"--headless-render"};
    if (projectModule.empty())
        arguments.push_back(L"--allow-missing-project-module");
    else
        arguments.insert(arguments.end(), {L"--project-module", Absolute(projectModule).wstring()});
    if (!runtimeConfig.empty())
        arguments.insert(arguments.end(), {L"--runtime-config", Absolute(runtimeConfig).wstring()});
    return arguments;
}

} // namespace

std::vector<std::wstring> BuildHeadlessEngineArguments(const HeadlessEngineRun& run) {
    std::vector<std::wstring> arguments = CommonArguments(run.descriptor, run.projectModule, run.runtimeConfig);
    // 結果を書いたら起動した側が止める。--exit-after-frame は戻ってこない時の上限。
    arguments.insert(arguments.end(), {L"--exit-after-frame", std::to_wstring(run.ticks + kStartupFrames),
                                       L"--agent-bridge-off", L"--agent-play-run", Absolute(run.request).wstring()});
    return arguments;
}

std::vector<std::wstring> BuildHeadlessSessionArguments(const HeadlessSessionLaunch& launch) {
    std::vector<std::wstring> arguments =
        CommonArguments(launch.descriptor, launch.projectModule, launch.runtimeConfig);
    // 会話の名前は英数字と _ - だけ（IsValidHeadlessSessionName）なので、そのまま広げられる。
    arguments.insert(arguments.end(),
                     {L"--headless-session", std::wstring(launch.session.begin(), launch.session.end()),
                      L"--headless-session-idle", std::to_wstring(launch.idleSeconds), L"--agent-auto-approve"});
    if (!launch.projectEditorModule.empty())
        arguments.insert(arguments.end(), {L"--project-editor-module", Absolute(launch.projectEditorModule).wstring()});
    return arguments;
}

nlohmann::json HeadlessRuntimeSettings(bool light) {
    // play.run は编辑器の制御器が回すので、编辑器の界面は残す（重いのは窗口の大きさと画質）。
    nlohmann::json runtime{{"windowWidth", light ? 1280 : 1920}, {"windowHeight", light ? 720 : 1080}};
    if (light)
        runtime["renderQuality"] = {{"sceneResolution", "720p"},       {"dynamicGiQuality", "Low"},
                                    {"localShadowQuality", "Low"},     {"volumetricLightingQuality", "Low"},
                                    {"volumetricCloudQuality", "Low"}, {"depthOfFieldQuality", "Low"},
                                    {"motionBlurQuality", "Off"},      {"fluidSmokeQuality", "Low"}};
    return runtime;
}

nlohmann::json ReadHeadlessPlayResult(const HeadlessEngineRun& run) {
    // 読めない・書きかけは、この回の結果なしとして次の回に回す。
    nlohmann::json result;
    return SERIALIZATION::JSON::ReadJsonFile(run.request.parent_path() / "result.json", result)
               ? result
               : nlohmann::json(nullptr);
}

uint32_t HeadlessRunTimeoutSeconds(uint32_t ticks, bool light) { return ticks / (light ? 20u : 4u) + 180u; }

std::filesystem::path FindProjectDescriptor(const std::filesystem::path& projectRoot) {
    std::error_code error;
    if (std::filesystem::is_regular_file(projectRoot / "Project.hikari", error))
        return projectRoot / "Project.hikari";
    for (const auto& entry : std::filesystem::directory_iterator(projectRoot, error)) {
        if (entry.path().extension() == ".hikari")
            return entry.path();
    }
    return {};
}

std::set<std::filesystem::path> ListLogFiles(const std::filesystem::path& folder) {
    std::set<std::filesystem::path> logs;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        if (entry.path().extension() == ".log")
            logs.insert(entry.path());
    }
    return logs;
}

std::filesystem::path FindNewLogFile(const std::filesystem::path& folder,
                                     const std::set<std::filesystem::path>& before) {
    std::filesystem::path newest;
    std::filesystem::file_time_type newestTime{};
    std::error_code error;
    for (const std::filesystem::path& log : ListLogFiles(folder)) {
        if (before.contains(log))
            continue;
        const auto time = std::filesystem::last_write_time(log, error);
        if (!error && (newest.empty() || time > newestTime)) {
            newest = log;
            newestTime = time;
        }
    }
    return newest;
}

nlohmann::json ReadLogProblems(const std::filesystem::path& log, size_t maximum) {
    nlohmann::json problems = nlohmann::json::array();
    std::ifstream input(log, std::ios::binary);
    for (std::string line; std::getline(input, line) && problems.size() < maximum;) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.find("[WARN]") != std::string::npos || line.find("[ERROR]") != std::string::npos)
            problems.push_back(line);
    }
    return problems;
}

} // namespace HIKARI::EDITOR::AGENT
