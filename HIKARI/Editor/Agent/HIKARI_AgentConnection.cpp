#include "Editor/Agent/HIKARI_AgentConnection.h"

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>

#include <json.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#pragma comment(lib, "advapi32.lib")
#endif

namespace HIKARI::EDITOR::AGENT {
namespace {

std::string ToUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

std::filesystem::path FromUtf8(std::string_view text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

bool ReadText(const std::filesystem::path& path, std::string& outText) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    outText.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    return true;
}

} // namespace

bool IsValidHeadlessSessionName(std::string_view name) noexcept {
    return !name.empty() && name.size() <= 32u && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

std::filesystem::path HeadlessSessionsRoot(const std::filesystem::path& libraryRoot) {
    return libraryRoot / "EditorAI" / "Sessions";
}

std::filesystem::path HeadlessSessionFolder(const std::filesystem::path& libraryRoot, std::string_view session) {
    return HeadlessSessionsRoot(libraryRoot) / std::filesystem::path(session);
}

std::filesystem::path AgentConnectionPath(const std::filesystem::path& libraryRoot, std::string_view session) {
    return (session.empty() ? libraryRoot / "EditorAI" : HeadlessSessionFolder(libraryRoot, session)) / "bridge.json";
}

void RemoveHeadlessSessionFolder(const std::filesystem::path& libraryRoot, std::string_view session) {
    if (!IsValidHeadlessSessionName(session))
        return;
    std::error_code ignored;
    std::filesystem::remove_all(HeadlessSessionFolder(libraryRoot, session), ignored);
}

std::filesystem::path HeadlessSessionProcessPath(const std::filesystem::path& sessionFolder) {
    return sessionFolder / "process.json";
}

bool WriteHeadlessSessionProcess(const std::filesystem::path& sessionFolder, const HeadlessSessionProcess& process) {
    std::ofstream output(HeadlessSessionProcessPath(sessionFolder), std::ios::binary | std::ios::trunc);
    output << nlohmann::json{{"processId", process.processId},
                             {"creationTime", process.creationTime},
                             {"idleMinutes", process.idleMinutes},
                             {"projectQuality", process.projectQuality}}
                  .dump(2);
    return static_cast<bool>(output);
}

std::optional<HeadlessSessionProcess> ReadHeadlessSessionProcess(const std::filesystem::path& sessionFolder) {
    std::string text;
    if (!ReadText(HeadlessSessionProcessPath(sessionFolder), text))
        return std::nullopt;
    const nlohmann::json value = nlohmann::json::parse(text, nullptr, false);
    if (!value.is_object() || !value.value("processId", uint32_t{0}))
        return std::nullopt;
    HeadlessSessionProcess process{};
    process.processId = value.value("processId", uint32_t{0});
    process.creationTime = value.value("creationTime", uint64_t{0});
    process.idleMinutes = value.value("idleMinutes", uint32_t{0});
    process.projectQuality = value.value("projectQuality", false);
    return process;
}

std::wstring HeadlessSessionMutexName(const std::filesystem::path& libraryRoot, std::string_view session,
                                      std::wstring_view purpose) {
    std::error_code error;
    std::filesystem::path normalized =
        std::filesystem::weakly_canonical(std::filesystem::absolute(libraryRoot, error), error);
    std::wstring key = normalized.generic_wstring();
    for (wchar_t& character : key)
        character = static_cast<wchar_t>(std::towlower(character));
    // 名前に使えない \ を含むパスの代わりに、FNV-1a 64 bit のハッシュを使う。
    uint64_t hash = 14695981039346656037ull;
    for (const wchar_t character : key)
        hash = (hash ^ static_cast<uint64_t>(character)) * 1099511628211ull;
    wchar_t digits[17]{};
    swprintf_s(digits, L"%016llx", hash);
    return L"Local\\HIKARI.Session" + std::wstring(purpose) + L"." + digits + L"." +
           std::wstring(session.begin(), session.end());
}

std::filesystem::path FindProjectLibraryRoot(const std::filesystem::path& projectRoot) {
    std::string libraryRoot = "Library";
    std::string text;
    if (ReadText(projectRoot / "ProjectSettings" / "asset_pipeline.json", text)) {
        const nlohmann::json settings = nlohmann::json::parse(text, nullptr, false);
        if (settings.is_object() && settings.contains("libraryRoot") && settings["libraryRoot"].is_string()) {
            libraryRoot = settings["libraryRoot"].get<std::string>();
        }
    }
    const std::filesystem::path library = FromUtf8(libraryRoot);
    return library.is_absolute() ? library : projectRoot / library;
}

std::filesystem::path FindAgentConnectionPath(const std::filesystem::path& projectRoot, std::string_view session) {
    return AgentConnectionPath(FindProjectLibraryRoot(projectRoot), session);
}

bool WriteAgentConnection(const std::filesystem::path& path, const AgentConnection& connection, std::string& outError) {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        outError = "无法创建连接文件目录：" + ToUtf8(path.parent_path());
        return false;
    }
    const std::string text =
        nlohmann::json{
            {"protocol", connection.protocol},
            {"port", connection.port},
            {"token", connection.token},
            {"processId", connection.processId},
            {"projectRoot", connection.projectRoot},
        }
            .dump(2);
    std::filesystem::path temporary = path;
    temporary += ".tmp";
#ifdef _WIN32
    // 保護された DACL で所有者（OWNER RIGHTS）だけに全権を与える。置き換えても DACL は一時ファイルのものが残る。
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;OW)", SDDL_REVISION_1, &descriptor,
                                                              nullptr)) {
        outError = "无法创建连接文件的访问控制";
        return false;
    }
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
    const HANDLE file =
        CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    LocalFree(descriptor);
    if (file == INVALID_HANDLE_VALUE) {
        outError = "无法写入连接文件：" + ToUtf8(temporary);
        return false;
    }
    DWORD written = 0;
    const bool wrote = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
                       written == text.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!wrote || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        outError = "无法写入连接文件：" + ToUtf8(path);
        return false;
    }
    return true;
#else
    (void)text;
    outError = "本地桥仅支持 Windows 编辑器宿主";
    return false;
#endif
}

std::optional<AgentConnection> ReadAgentConnection(const std::filesystem::path& path, std::string& outError) {
    std::string text;
    if (!ReadText(path, text)) {
        // 连接文件は当前用户だけが読める。沙箱の中の命令（Codex など）からは、在っても読めない。
        std::error_code error;
        outError = std::filesystem::exists(path, error)
                       ? "无法读取编辑器的连接文件：" + ToUtf8(path) +
                             "。这个文件只允许当前用户读取，在沙箱里运行的命令读不到；请改用 MCP 的 hikari 工具。"
                       : "找不到编辑器的连接文件：" + ToUtf8(path) + "。请打开项目，并在编辑器设置里启用本地桥。";
        return std::nullopt;
    }
    const nlohmann::json value = nlohmann::json::parse(text, nullptr, false);
    if (!value.is_object() || !value.contains("protocol") || !value["protocol"].is_number_unsigned()) {
        outError = "连接文件格式不正确：" + ToUtf8(path);
        return std::nullopt;
    }
    AgentConnection connection{};
    connection.protocol = value["protocol"].get<uint32_t>();
    if (connection.protocol != kAgentProtocolVersion) {
        outError = "连接文件的协议版本 " + std::to_string(connection.protocol) + " 与 hikari.exe 的版本 " +
                   std::to_string(kAgentProtocolVersion) + " 不一致，请使用同一版本的编辑器。";
        return std::nullopt;
    }
    connection.port = value.value("port", uint16_t{0});
    connection.token = value.value("token", std::string{});
    connection.processId = value.value("processId", uint32_t{0});
    connection.projectRoot = value.value("projectRoot", std::string{});
    if (connection.port == 0u || connection.token.empty()) {
        outError = "连接文件缺少端口或令牌：" + ToUtf8(path);
        return std::nullopt;
    }
    return connection;
}

#ifdef _WIN32
namespace {

uint64_t ProcessCreationTime(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0u;
    return (static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

} // namespace

std::optional<HeadlessSessionProcess> DescribeProcess(void* processHandle) {
    const uint64_t creationTime = ProcessCreationTime(processHandle);
    const DWORD processId = GetProcessId(processHandle);
    if (creationTime == 0u || processId == 0u)
        return std::nullopt;
    HeadlessSessionProcess process{};
    process.processId = processId;
    process.creationTime = creationTime;
    return process;
}

void* OpenHeadlessSessionProcess(const HeadlessSessionProcess& process, unsigned long access) {
    HANDLE handle = OpenProcess(access | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.processId);
    if (handle == nullptr)
        return nullptr;
    // 終わった進程のハンドルは開けても、待てば直ちに返る。作成時刻が違えば番号が使い回されている。
    if (WaitForSingleObject(handle, 0) != WAIT_TIMEOUT || ProcessCreationTime(handle) != process.creationTime) {
        CloseHandle(handle);
        return nullptr;
    }
    return handle;
}

bool HeadlessSessionLock::TryAcquire(const std::filesystem::path& libraryRoot, std::string_view session) {
    const std::wstring name = HeadlessSessionMutexName(libraryRoot, session, L"Engine");
    HANDLE handle = CreateMutexW(nullptr, FALSE, name.c_str());
    if (handle == nullptr)
        return false;
    // 排他は存在するだけで足りる（握り続ける）。同じ名前がもうあれば、先に起きた引擎の会話。
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(handle);
        return false;
    }
    handle_ = handle;
    return true;
}

HeadlessSessionLock::~HeadlessSessionLock() {
    if (handle_ != nullptr)
        CloseHandle(static_cast<HANDLE>(handle_));
}
#endif

void RemoveAgentConnection(const std::filesystem::path& path, uint32_t processId) {
    std::string error;
    const std::optional<AgentConnection> current = ReadAgentConnection(path, error);
    if (current && current->processId == processId) {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
}

} // namespace HIKARI::EDITOR::AGENT
