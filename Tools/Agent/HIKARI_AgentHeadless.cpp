#include "HIKARI_AgentHeadless.h"

#include "HIKARI_AgentClient.h"

#include "Editor/Agent/HIKARI_AgentConnection.h"
#include "Editor/Agent/HIKARI_HeadlessEngineRun.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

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

constexpr DWORD kSessionExitWaitMs = 20000;
// start が他の start の終わりを待つ上限（その start は就绪を最長でこの猶予だけ待つ）。
constexpr auto kSessionStartLockWait = EDITOR::AGENT::kHeadlessSessionStartupGrace + std::chrono::seconds(60);

// 同じ会話の start を一つずつにする。確かめてから進程の記録を書くまでの間に、別の start が割り込んで
// 同じ名前の引擎を二つ起こしたり、作業フォルダーを消したりしないように。
class SessionStartLock {
public:
    SessionStartLock(const std::filesystem::path& library, const std::string& session) {
        handle_ =
            CreateMutexW(nullptr, FALSE, EDITOR::AGENT::HeadlessSessionMutexName(library, session, L"Start").c_str());
        if (handle_ == nullptr)
            return;
        const DWORD waited =
            WaitForSingleObject(handle_, static_cast<DWORD>(std::chrono::milliseconds(kSessionStartLockWait).count()));
        held_ = waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED;
        timedOut_ = waited == WAIT_TIMEOUT;
    }
    ~SessionStartLock() {
        if (handle_ == nullptr)
            return;
        if (held_)
            ReleaseMutex(handle_);
        CloseHandle(handle_);
    }
    SessionStartLock(const SessionStartLock&) = delete;
    SessionStartLock& operator=(const SessionStartLock&) = delete;
    // 排他が作れない時は直列にせず進む。待ち切れなかった時だけ false。
    bool Acquired() const noexcept { return !timedOut_; }

private:
    HANDLE handle_ = nullptr;
    bool held_ = false;
    bool timedOut_ = false;
};

// 会話の今の姿。進程は process.json の記録（無ければ桥が答える進程）で見つけ、就绪は連接文件の桥が同じ進程番号で
// 答えるかで決める。桥が開くまでの間（首回の取り込みは数分）も「動いている」と分かる。
struct SessionState {
    // 0 なら動いていない。
    uint32_t processId = 0;
    // 桥が答える。processId があって false なら起動中。
    bool ready = false;
    // 進程が記録どおり生きている時の process.json の中身。
    std::optional<EDITOR::AGENT::HeadlessSessionProcess> record{};
    // 連接文件（読めた時）。
    std::optional<EDITOR::AGENT::AgentConnection> connection{};
};

SessionState QuerySession(const std::filesystem::path& folder, const std::filesystem::path& connectionPath) {
    SessionState state;
    if (const auto record = EDITOR::AGENT::ReadHeadlessSessionProcess(folder)) {
        if (void* alive = EDITOR::AGENT::OpenHeadlessSessionProcess(*record)) {
            CloseHandle(alive);
            state.record = record;
        }
    }
    std::string error;
    state.connection = EDITOR::AGENT::ReadAgentConnection(connectionPath, error);
    const bool bridge = state.connection && QueryBridgeProcessId(state.connection->port) == state.connection->processId;
    if (state.record) {
        state.processId = state.record->processId;
        state.ready = bridge && state.connection->processId == state.record->processId;
    } else if (bridge) {
        // 記録が無い（別の手で起こした）：桥が答える進程をそのまま会話とする。
        state.processId = state.connection->processId;
        state.ready = true;
    }
    return state;
}

// 動いている会話の進程のハンドル（待つ・止める用）。記録があればその作成時刻を確かめて開き、無ければ桥が直前に答えた
// 進程番号で開く。開けなければ nullptr。
HANDLE OpenSessionProcess(const SessionState& state) {
    if (state.record)
        return EDITOR::AGENT::OpenHeadlessSessionProcess(*state.record, PROCESS_TERMINATE);
    return OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, state.processId);
}

// もう動いている会話への start の結果。起動した時と別の --idle・画質を求められたら、無視したと note で知らせる。
nlohmann::json AlreadyRunningResult(const HeadlessSessionOptions& options, uint32_t idleMinutes,
                                    const SessionState& state, const std::filesystem::path& connectionPath) {
    nlohmann::json data{{"session", options.session},
                        {"processId", state.processId},
                        {"connectionFile", ToUtf8(connectionPath)},
                        {"alreadyRunning", true}};
    if (state.record && state.record->idleMinutes != 0u) {
        data["idleMinutes"] = state.record->idleMinutes;
        if (state.record->idleMinutes != idleMinutes || state.record->projectQuality != options.projectQuality)
            data["note"] = "会话已在运行，这次的 --idle 和画质设置被忽略（运行中的会话：" +
                           std::to_string(state.record->idleMinutes) + " 分钟，" +
                           (state.record->projectQuality ? "project" : "light") + "）；要改请先 session stop。";
    }
    return {{"ok", true}, {"code", "OK"}, {"message", "无头会话已经在运行。"}, {"data", std::move(data)}};
}

// パイプの終わりまで読む。
void DrainPipe(HANDLE pipe, std::string& outText) {
    char buffer[4096];
    DWORD read = 0;
    while (ReadFile(pipe, buffer, sizeof(buffer), &read, nullptr) && read > 0)
        outText.append(buffer, read);
}

// 引擎を窓なしで起こして終わりを待ち、標準出力と標準エラー出力を集める。
EngineBatchOutcome RunEngineBatch(const std::vector<std::wstring>& arguments,
                                  const std::filesystem::path& workingDirectory, std::chrono::seconds timeout) {
    EngineBatchOutcome outcome{};
    const std::filesystem::path engine = ExecutableDirectory() / "Runtime" / "HIKARI_Engine.exe";
    std::error_code error;
    if (!std::filesystem::is_regular_file(engine, error)) {
        outcome.message = "找不到引擎：" + ToUtf8(engine);
        return outcome;
    }
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE outputRead = nullptr, outputWrite = nullptr, errorRead = nullptr, errorWrite = nullptr;
    if (!CreatePipe(&outputRead, &outputWrite, &inheritable, 0) ||
        !CreatePipe(&errorRead, &errorWrite, &inheritable, 0)) {
        outcome.message = "无法创建管道（Win32 error " + std::to_string(GetLastError()) + "）";
        return outcome;
    }
    SetHandleInformation(outputRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errorRead, HANDLE_FLAG_INHERIT, 0);
    HANDLE input =
        CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING, 0, nullptr);
    std::wstring commandLine = Quote(engine.wstring());
    for (const std::wstring& argument : arguments)
        commandLine += L" " + Quote(argument);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input;
    startup.hStdOutput = outputWrite;
    startup.hStdError = errorWrite;
    PROCESS_INFORMATION process{};
    const std::wstring directory = workingDirectory.wstring();
    const BOOL started = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr,
                                        directory.empty() ? nullptr : directory.c_str(), &startup, &process);
    const DWORD startError = started ? 0u : GetLastError();
    // 親が持つ書き込み側を閉じないと、引擎が終わってもパイプが終わらない。
    CloseHandle(outputWrite);
    CloseHandle(errorWrite);
    if (input != INVALID_HANDLE_VALUE)
        CloseHandle(input);
    if (!started) {
        CloseHandle(outputRead);
        CloseHandle(errorRead);
        outcome.message = "无法启动引擎（Win32 error " + std::to_string(startError) + "）";
        return outcome;
    }
    CloseHandle(process.hThread);
    std::string errorText{};
    std::thread errorReader([&] { DrainPipe(errorRead, errorText); });
    std::thread outputReader([&] { DrainPipe(outputRead, outcome.output); });
    DWORD exitCode = 0;
    const bool finished =
        WaitForSingleObject(process.hProcess, static_cast<DWORD>(timeout.count() * 1000)) == WAIT_OBJECT_0;
    if (!finished)
        TerminateProcess(process.hProcess, 0);
    WaitForSingleObject(process.hProcess, 5000);
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    outputReader.join();
    errorReader.join();
    CloseHandle(outputRead);
    CloseHandle(errorRead);
    outcome.message = std::move(errorText);
    outcome.exitCode = finished ? static_cast<int>(exitCode) : 4;
    if (!finished)
        outcome.message += "引擎没有按时结束，已终止。";
    return outcome;
}

} // namespace

EngineBatchOutcome RunVfxValidate(const std::filesystem::path& target, const std::filesystem::path& projectRoot,
                                  bool compile) {
    std::vector<std::wstring> arguments{L"--validate-asset", std::filesystem::absolute(target).wstring()};
    if (compile)
        arguments.push_back(L"--compile");
    std::filesystem::path workingDirectory{};
    if (!projectRoot.empty()) {
        const std::filesystem::path descriptor = EDITOR::AGENT::FindProjectDescriptor(projectRoot);
        if (descriptor.empty()) {
            EngineBatchOutcome outcome{};
            outcome.message = "项目目录里没有 .hikari 描述文件：" + ToUtf8(projectRoot);
            outcome.exitCode = 3;
            return outcome;
        }
        arguments.push_back(L"--project");
        arguments.push_back(descriptor.wstring());
        workingDirectory = projectRoot;
    }
    return RunEngineBatch(arguments, workingDirectory, std::chrono::seconds(600));
}

EngineBatchOutcome RunVfxDescribe(const std::filesystem::path& outputFile) {
    return RunEngineBatch({L"--vfx-capabilities", std::filesystem::absolute(outputFile).wstring()}, {},
                          std::chrono::seconds(120));
}

EngineBatchOutcome RunSequenceDescribe(const std::filesystem::path& outputFile) {
    return RunEngineBatch({L"--sequence-format", std::filesystem::absolute(outputFile).wstring()}, {},
                          std::chrono::seconds(120));
}

EngineBatchOutcome RunPostDescribe(const std::filesystem::path& outputFile) {
    return RunEngineBatch({L"--post-capabilities", std::filesystem::absolute(outputFile).wstring()}, {},
                          std::chrono::seconds(120));
}

EngineBatchOutcome RunCreateProject(const std::filesystem::path& projectFolder) {
    return RunEngineBatch({L"--create-project", std::filesystem::absolute(projectFolder).wstring()}, {},
                          std::chrono::seconds(120));
}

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
    const uint32_t idleMinutes = std::clamp(options.idleMinutes, 1u, 1440u);
    launch.idleSeconds = idleMinutes * 60u;

    const SessionStartLock startLock(library, options.session);
    if (!startLock.Acquired())
        return Failure("TIMEOUT", "同名会话的另一个 start 没有按时结束。");
    // 動いている会話は二つ目を起こさない。就绪していればそのまま返し、起動中なら就绪を待つ。
    SessionState state = QuerySession(folder, connectionPath);
    HANDLE process = nullptr;
    uint32_t processId = 0u;
    if (state.processId != 0u) {
        if (state.ready)
            return AlreadyRunningResult(options, idleMinutes, state, connectionPath);
        process = OpenSessionProcess(state);
        if (process != nullptr)
            processId = state.processId;
    }
    const std::filesystem::path logs = library / "Logs";
    const std::set<std::filesystem::path> logsBefore = EDITOR::AGENT::ListLogFiles(logs);
    const bool launched = processId == 0u;
    if (launched) {
        // 動いていない：前の会話の残り（崩れて残った連接文件など）を片付けてから始める。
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
        PROCESS_INFORMATION started{};
        // hikari.exe（とそれを呼んだ智能体の命令）が終わっても会話は残す。
        const std::vector<std::wstring> arguments = EDITOR::AGENT::BuildHeadlessSessionArguments(launch);
        if (!LaunchEngine(engine, arguments, options.projectRoot, CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB,
                          started) &&
            !LaunchEngine(engine, arguments, options.projectRoot, CREATE_NEW_PROCESS_GROUP, started))
            return Failure("LAUNCH_FAILED", "无法启动引擎（Win32 error " + std::to_string(GetLastError()) + "）");
        process = started.hProcess;
        processId = started.dwProcessId;
        // 桥が開く前でも「動いている」と分かるよう、起こした直後に進程の記録を残す。
        std::optional<EDITOR::AGENT::HeadlessSessionProcess> record = EDITOR::AGENT::DescribeProcess(process);
        if (record) {
            record->idleMinutes = idleMinutes;
            record->projectQuality = options.projectQuality;
        }
        if (!record || !EDITOR::AGENT::WriteHeadlessSessionProcess(folder, *record)) {
            TerminateProcess(process, 0);
            CloseHandle(process);
            return Failure("CONFIG_FAILED", "无法写入进程记录：" + ToUtf8(folder));
        }
    }

    // 就绪まで待つ。引擎の起動の猶予（桥が開かなくても引擎が自分で終わる時間）と同じだけ。
    const auto deadline = std::chrono::steady_clock::now() + EDITOR::AGENT::kHeadlessSessionStartupGrace;
    bool ready = false;
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (WaitForSingleObject(process, 250) == WAIT_OBJECT_0) {
            exited = true;
            break;
        }
        state = QuerySession(folder, connectionPath);
        if (state.ready && state.processId == processId) {
            ready = true;
            break;
        }
    }
    if (ready) {
        CloseHandle(process);
        if (!launched)
            return AlreadyRunningResult(options, idleMinutes, state, connectionPath);
        nlohmann::json data{{"session", options.session},
                            {"processId", processId},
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
    if (!launched) {
        // 別の start が起こした引擎：止めずに状況だけ知らせる（就绪しないままなら引擎が猶予の後で自分で終わる）。
        CloseHandle(process);
        return Failure(exited ? "ENGINE_FAILED" : "TIMEOUT",
                       exited ? "起动中的无头会话在就绪前结束了；再 start 一次。"
                              : "起动中的无头会话还没有就绪；引擎会在启动猶予后自己结束。");
    }
    // 自分で起こした進程なので、手元のハンドルで止めてよい。
    if (!exited)
        TerminateProcess(process, 0);
    DWORD exitCode = 0;
    GetExitCodeProcess(process, &exitCode);
    CloseHandle(process);
    EDITOR::AGENT::RemoveAgentConnection(connectionPath, processId);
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
    const SessionState state = QuerySession(folder, connectionPath);
    if (state.processId == 0u) {
        // 崩れて残った連接文件と作業フォルダーを片付ける。
        EDITOR::AGENT::RemoveHeadlessSessionFolder(library, session);
        return {{"ok", true},
                {"code", "NOT_RUNNING"},
                {"message", "无头会话没有在运行。"},
                {"data", {{"session", session}}}};
    }
    HANDLE process = OpenSessionProcess(state);
    bool forced = false;
    if (state.ready) {
        AgentClientOptions clientOptions{projectRoot, std::chrono::seconds(10), std::chrono::seconds(0)};
        clientOptions.session = session;
        // 結果は見ない：主スレッドが固まっている会話では時間切れになるだけで、その時は下で進程を止める。
        std::string callError;
        (void)AgentClient(clientOptions).Call("editor.exit", nlohmann::json::object(), callError);
    }
    bool stopped = false;
    if (process != nullptr) {
        // 起動中（桥がまだ無い）の会話は、頼む相手がいないのでそのまま進程を止める。
        if (!state.ready || WaitForSingleObject(process, kSessionExitWaitMs) != WAIT_OBJECT_0) {
            // この進程は記録の作成時刻（無ければ直前の /health）で確かめてある。
            forced = true;
            TerminateProcess(process, 0);
            WaitForSingleObject(process, 5000);
        }
        stopped = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
        CloseHandle(process);
    } else {
        for (int attempt = 0; attempt < 80 && QuerySession(folder, connectionPath).processId != 0u; ++attempt)
            Sleep(250);
        stopped = QuerySession(folder, connectionPath).processId == 0u;
    }
    if (!stopped)
        return Failure("STOP_FAILED", "无头会话没有停下来（进程号 " + std::to_string(state.processId) + "）。");
    EDITOR::AGENT::RemoveHeadlessSessionFolder(library, session);
    return {{"ok", true},
            {"code", "STOPPED"},
            {"message", "无头会话已停止。"},
            {"data", {{"session", session}, {"processId", state.processId}, {"forced", forced}}}};
}

nlohmann::json ListHeadlessSessions(const std::filesystem::path& projectRoot) {
    const std::filesystem::path library = EDITOR::AGENT::FindProjectLibraryRoot(projectRoot);
    nlohmann::json sessions = nlohmann::json::array();
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(EDITOR::AGENT::HeadlessSessionsRoot(library), error)) {
        const std::string name = ToUtf8(entry.path().filename());
        if (!EDITOR::AGENT::IsValidHeadlessSessionName(name))
            continue;
        const SessionState state = QuerySession(entry.path(), EDITOR::AGENT::AgentConnectionPath(library, name));
        // running は進程が動いているか、ready は桥が答えるか（起動中は running だけ）。連接文件だけ残った会話は両方とも偽。
        if (state.processId != 0u)
            sessions.push_back(
                {{"session", name}, {"processId", state.processId}, {"running", true}, {"ready", state.ready}});
        else if (state.connection)
            sessions.push_back(
                {{"session", name}, {"processId", state.connection->processId}, {"running", false}, {"ready", false}});
    }
    return {{"ok", true}, {"code", "OK"}, {"message", "无头会话列表。"}, {"data", {{"sessions", std::move(sessions)}}}};
}

} // namespace HIKARI::AGENT_CLI
