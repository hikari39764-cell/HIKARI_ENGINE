#include "HIKARI_AgentHeadless.h"

#include "HIKARI_AgentClient.h"

#include "Editor/Agent/HIKARI_AgentConnection.h"
#include "Editor/Agent/HIKARI_HeadlessEngineRun.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <set>
#include <string>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace HIKARI::AGENT_CLI {
namespace {

std::string ToUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

nlohmann::json Failure(const std::string& code, const std::string& message) {
    return {{"ok", false}, {"code", code}, {"message", message}};
}

std::filesystem::path ExecutableDirectory() {
    std::wstring buffer(MAX_PATH, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path();
}

// CreateProcessW の命令行の一引数（空白と引用符を含む場合）。
std::wstring Quote(const std::wstring& argument) {
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (const wchar_t character : argument) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        quoted.append(character == L'"' ? backslashes * 2u + 1u : backslashes, L'\\');
        backslashes = 0;
        quoted.push_back(character);
    }
    quoted.append(backslashes * 2u, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

bool WriteJson(const std::filesystem::path& path, const nlohmann::json& value) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << value.dump(2);
    return static_cast<bool>(output);
}

// 引擎を起こす。extraFlags は CreateProcessW の旗。ハンドルは継承させない（呼んだ側の標準出力を握らせない）。
bool LaunchEngine(const std::filesystem::path& engine, const std::vector<std::wstring>& arguments,
                  const std::filesystem::path& workingDirectory, DWORD extraFlags, PROCESS_INFORMATION& outProcess) {
    std::wstring commandLine = Quote(engine.wstring());
    for (const std::wstring& argument : arguments)
        commandLine += L" " + Quote(argument);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    const std::wstring directory = workingDirectory.wstring();
    if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, FALSE, BELOW_NORMAL_PRIORITY_CLASS | extraFlags,
                        nullptr, directory.c_str(), &startup, &outProcess))
        return false;
    CloseHandle(outProcess.hThread);
    return true;
}

// 結果を出す前に引擎が終わった・止めた時：終了コードと、その回に増えた日志の警告と错误。
nlohmann::json EngineFailureData(const std::filesystem::path& logs, const std::set<std::filesystem::path>& logsBefore,
                                 DWORD exitCode) {
    nlohmann::json data{{"exitCode", exitCode}};
    if (const std::filesystem::path log = EDITOR::AGENT::FindNewLogFile(logs, logsBefore); !log.empty()) {
        data["log"] = ToUtf8(log);
        data["problems"] = EDITOR::AGENT::ReadLogProblems(log);
    }
    return data;
}

constexpr auto kSessionStartTimeout = std::chrono::seconds(300);
constexpr DWORD kSessionExitWaitMs = 20000;

// 連接文件があり、その端口の桥が同じ進程番号を答える時だけ「動いている」。
bool IsSessionRunning(const std::filesystem::path& connectionPath, EDITOR::AGENT::AgentConnection& outConnection) {
    std::string error;
    const auto connection = EDITOR::AGENT::ReadAgentConnection(connectionPath, error);
    if (!connection)
        return false;
    outConnection = *connection;
    return QueryBridgeProcessId(connection->port) == connection->processId;
}

} // namespace

nlohmann::json RunHeadless(const HeadlessRunOptions& options) {
    const std::filesystem::path engine = ExecutableDirectory() / "Runtime" / "HIKARI_Engine.exe";
    std::error_code error;
    if (!std::filesystem::is_regular_file(engine, error))
        return Failure("ENGINE_NOT_FOUND", "找不到引擎：" + ToUtf8(engine));
    EDITOR::AGENT::HeadlessEngineRun run;
    run.descriptor = EDITOR::AGENT::FindProjectDescriptor(options.projectRoot);
    if (run.descriptor.empty())
        return Failure("PROJECT_NOT_FOUND", "项目目录里没有 .hikari 描述文件：" + ToUtf8(options.projectRoot));
    run.ticks = options.run.value("ticks", 600u);
    if (run.ticks == 0u || run.ticks > EDITOR::AGENT::kMaximumHeadlessTicks)
        return Failure("INVALID_TICKS",
                       "tick 数必须在 1 到 " + std::to_string(EDITOR::AGENT::kMaximumHeadlessTicks) + " 之间");
    const std::filesystem::path library = EDITOR::AGENT::FindProjectLibraryRoot(options.projectRoot);
    const std::filesystem::path folder = library / "EditorAI" / "Headless";
    std::filesystem::remove_all(folder, error);
    std::filesystem::create_directories(folder, error);
    nlohmann::json request = options.run;
    request["ticks"] = run.ticks;
    request["pauseAfter"] = false;
    run.request = folder / "request.json";
    run.runtimeConfig = folder / "runtime.json";
    if (!WriteJson(run.request, request) ||
        !WriteJson(run.runtimeConfig, {{"runtime", EDITOR::AGENT::HeadlessRuntimeSettings(!options.projectQuality)}}))
        return Failure("CONFIG_FAILED", "无法写入运行文件：" + ToUtf8(folder));
    // Launcher と同じく、項目が構築済みの模块を使う。無ければ模块なしで動かす。
    const std::filesystem::path module = library / "Build" / "editor-release" / "bin" / "HIKARI_GameProject.dll";
    if (!options.allowMissingModule && std::filesystem::is_regular_file(module, error))
        run.projectModule = module;

    const std::filesystem::path logs = library / "Logs";
    const std::set<std::filesystem::path> logsBefore = EDITOR::AGENT::ListLogFiles(logs);
    PROCESS_INFORMATION process{};
    if (!LaunchEngine(engine, EDITOR::AGENT::BuildHeadlessEngineArguments(run), options.projectRoot, 0u, process))
        return Failure("LAUNCH_FAILED", "无法启动引擎（Win32 error " + std::to_string(GetLastError()) + "）");
    // 後ろの编辑器は結果を書いたら用済み。終了を待たずに止める。
    const auto deadline =
        std::chrono::steady_clock::now() +
        std::chrono::seconds(EDITOR::AGENT::HeadlessRunTimeoutSeconds(run.ticks, !options.projectQuality));
    nlohmann::json result = nullptr;
    bool exited = false;
    while (!(result = EDITOR::AGENT::ReadHeadlessPlayResult(run)).is_object()) {
        if (WaitForSingleObject(process.hProcess, 500) == WAIT_OBJECT_0) {
            // 終わる直前に書いた結果を拾う。
            result = EDITOR::AGENT::ReadHeadlessPlayResult(run);
            exited = true;
            break;
        }
        if (std::chrono::steady_clock::now() > deadline)
            break;
    }
    DWORD exitCode = 0;
    if (!exited)
        TerminateProcess(process.hProcess, 0);
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    if (result.is_object())
        return result;

    nlohmann::json failure = exited ? Failure("ENGINE_FAILED", "引擎没有给出结果就结束了，查看 log 与 problems。")
                                    : Failure("TIMEOUT", "引擎没有按时给出结果，已终止；请减少 tick 数。");
    failure["data"] = EngineFailureData(logs, logsBefore, exitCode);
    return failure;
}

nlohmann::json StartHeadlessSession(const HeadlessSessionOptions& options) {
    if (!EDITOR::AGENT::IsValidHeadlessSessionName(options.session))
        return Failure("INVALID_SESSION", "会话名只能用英文字母、数字、_ 和 -，最多 32 个字符。");
    const std::filesystem::path engine = ExecutableDirectory() / "Runtime" / "HIKARI_Engine.exe";
    std::error_code error;
    if (!std::filesystem::is_regular_file(engine, error))
        return Failure("ENGINE_NOT_FOUND", "找不到引擎：" + ToUtf8(engine));
    EDITOR::AGENT::HeadlessSessionLaunch launch;
    launch.descriptor = EDITOR::AGENT::FindProjectDescriptor(options.projectRoot);
    if (launch.descriptor.empty())
        return Failure("PROJECT_NOT_FOUND", "项目目录里没有 .hikari 描述文件：" + ToUtf8(options.projectRoot));
    launch.session = options.session;
    const std::filesystem::path library = EDITOR::AGENT::FindProjectLibraryRoot(options.projectRoot);
    const std::filesystem::path folder = EDITOR::AGENT::HeadlessSessionFolder(library, options.session);
    const std::filesystem::path connectionPath = EDITOR::AGENT::AgentConnectionPath(library, options.session);
    EDITOR::AGENT::AgentConnection connection{};
    if (IsSessionRunning(connectionPath, connection))
        return {{"ok", true},
                {"code", "OK"},
                {"message", "无头会话已经在运行。"},
                {"data",
                 {{"session", options.session},
                  {"processId", connection.processId},
                  {"connectionFile", ToUtf8(connectionPath)},
                  {"alreadyRunning", true}}}};

    // 前の会話の残り（崩れて残った連接文件など）を片付けてから始める。
    std::filesystem::remove_all(folder, error);
    std::filesystem::create_directories(folder, error);
    nlohmann::json runtime = EDITOR::AGENT::HeadlessRuntimeSettings(!options.projectQuality);
    // 本地桥は编辑器の界面の帧で動く。项目や環境変数の運行設定が界面を切っていても必ず出す。
    runtime["enableImGui"] = true;
    runtime["enableEditorUI"] = true;
    launch.runtimeConfig = folder / "runtime.json";
    if (!WriteJson(launch.runtimeConfig, {{"runtime", std::move(runtime)}}))
        return Failure("CONFIG_FAILED", "无法写入运行文件：" + ToUtf8(folder));
    // Launcher と同じく、項目が構築済みの模块（と编辑器伴侣）を使う。無ければ模块なしで動かす。
    const std::filesystem::path bin = library / "Build" / "editor-release" / "bin";
    if (!options.allowMissingModule && std::filesystem::is_regular_file(bin / "HIKARI_GameProject.dll", error)) {
        launch.projectModule = bin / "HIKARI_GameProject.dll";
        if (std::filesystem::is_regular_file(bin / "HIKARI_GameProjectEditor.dll", error))
            launch.projectEditorModule = bin / "HIKARI_GameProjectEditor.dll";
    }
    const uint32_t idleMinutes = std::clamp(options.idleMinutes, 1u, 1440u);
    launch.idleSeconds = idleMinutes * 60u;

    const std::filesystem::path logs = library / "Logs";
    const std::set<std::filesystem::path> logsBefore = EDITOR::AGENT::ListLogFiles(logs);
    PROCESS_INFORMATION process{};
    // hikari.exe（とそれを呼んだ智能体の命令）が終わっても会話は残す。
    const std::vector<std::wstring> arguments = EDITOR::AGENT::BuildHeadlessSessionArguments(launch);
    if (!LaunchEngine(engine, arguments, options.projectRoot, CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB,
                      process) &&
        !LaunchEngine(engine, arguments, options.projectRoot, CREATE_NEW_PROCESS_GROUP, process))
        return Failure("LAUNCH_FAILED", "无法启动引擎（Win32 error " + std::to_string(GetLastError()) + "）");

    const auto deadline = std::chrono::steady_clock::now() + kSessionStartTimeout;
    bool ready = false;
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (WaitForSingleObject(process.hProcess, 250) == WAIT_OBJECT_0) {
            exited = true;
            break;
        }
        if (IsSessionRunning(connectionPath, connection) && connection.processId == process.dwProcessId) {
            ready = true;
            break;
        }
    }
    if (ready) {
        CloseHandle(process.hProcess);
        nlohmann::json data{{"session", options.session},
                            {"processId", connection.processId},
                            {"connectionFile", ToUtf8(connectionPath)},
                            {"idleMinutes", idleMinutes},
                            {"module", launch.projectModule.empty() ? "none" : "built"}};
        if (const std::filesystem::path log = EDITOR::AGENT::FindNewLogFile(logs, logsBefore); !log.empty())
            data["log"] = ToUtf8(log);
        return {{"ok", true},
                {"code", "OK"},
                {"message", "无头会话已启动；之后的命令加 --session <名字>（MCP 工具带 session）。"},
                {"data", std::move(data)}};
    }
    // 自分で起こした進程なので、手元のハンドルで止めてよい。
    if (!exited)
        TerminateProcess(process.hProcess, 0);
    DWORD exitCode = 0;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    EDITOR::AGENT::RemoveAgentConnection(connectionPath, process.dwProcessId);
    nlohmann::json failure = exited ? Failure("ENGINE_FAILED", "无头会话没有起来就结束了，查看 log 与 problems。")
                                    : Failure("TIMEOUT", "无头会话没有按时就绪，已终止。");
    failure["data"] = EngineFailureData(logs, logsBefore, exitCode);
    return failure;
}

nlohmann::json StopHeadlessSession(const std::filesystem::path& projectRoot, const std::string& session) {
    if (!EDITOR::AGENT::IsValidHeadlessSessionName(session))
        return Failure("INVALID_SESSION", "会话名只能用英文字母、数字、_ 和 -，最多 32 个字符。");
    const std::filesystem::path library = EDITOR::AGENT::FindProjectLibraryRoot(projectRoot);
    const std::filesystem::path folder = EDITOR::AGENT::HeadlessSessionFolder(library, session);
    const std::filesystem::path connectionPath = EDITOR::AGENT::AgentConnectionPath(library, session);
    std::error_code error;
    EDITOR::AGENT::AgentConnection connection{};
    if (!IsSessionRunning(connectionPath, connection)) {
        // 崩れて残った連接文件と作業フォルダーを片付ける。
        std::filesystem::remove_all(folder, error);
        return {{"ok", true},
                {"code", "NOT_RUNNING"},
                {"message", "无头会话没有在运行。"},
                {"data", {{"session", session}}}};
    }
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, connection.processId);
    AgentClientOptions clientOptions{projectRoot, std::chrono::seconds(10), std::chrono::seconds(0)};
    clientOptions.session = session;
    // 結果は見ない：主スレッドが固まっている会話では時間切れになるだけで、その時は下で進程を止める。
    std::string callError;
    (void)AgentClient(clientOptions).Call("editor.exit", nlohmann::json::object(), callError);
    bool forced = false;
    if (process != nullptr) {
        if (WaitForSingleObject(process, kSessionExitWaitMs) != WAIT_OBJECT_0) {
            // この進程番号は直前に /health で確かめた。
            forced = true;
            TerminateProcess(process, 0);
            WaitForSingleObject(process, 5000);
        }
        CloseHandle(process);
    } else {
        for (int attempt = 0; attempt < 80 && IsSessionRunning(connectionPath, connection); ++attempt)
            Sleep(250);
    }
    if (IsSessionRunning(connectionPath, connection))
        return Failure("STOP_FAILED", "无头会话没有停下来（进程号 " + std::to_string(connection.processId) + "）。");
    std::filesystem::remove_all(folder, error);
    return {{"ok", true},
            {"code", "STOPPED"},
            {"message", "无头会话已停止。"},
            {"data", {{"session", session}, {"processId", connection.processId}, {"forced", forced}}}};
}

nlohmann::json ListHeadlessSessions(const std::filesystem::path& projectRoot) {
    const std::filesystem::path library = EDITOR::AGENT::FindProjectLibraryRoot(projectRoot);
    nlohmann::json sessions = nlohmann::json::array();
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(EDITOR::AGENT::HeadlessSessionsRoot(library), error)) {
        const std::string name = ToUtf8(entry.path().filename());
        EDITOR::AGENT::AgentConnection connection{};
        // 連接文件の無いフォルダー（起動に失敗して残ったもの）は会話ではない。
        const bool running = EDITOR::AGENT::IsValidHeadlessSessionName(name) &&
                             IsSessionRunning(EDITOR::AGENT::AgentConnectionPath(library, name), connection);
        if (connection.processId != 0u)
            sessions.push_back({{"session", name}, {"processId", connection.processId}, {"running", running}});
    }
    return {{"ok", true}, {"code", "OK"}, {"message", "无头会话列表。"}, {"data", {{"sessions", std::move(sessions)}}}};
}

} // namespace HIKARI::AGENT_CLI
