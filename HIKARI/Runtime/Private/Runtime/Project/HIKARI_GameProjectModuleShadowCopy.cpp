#include "Runtime/Project/HIKARI_GameProjectModuleShadowCopy.h"

#include <Windows.h>

#include <atomic>
#include <charconv>
#include <mutex>
#include <set>
#include <system_error>

#include "Core/HIKARI_Logger.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Project/HIKARI_ProjectContext.h"
#include "Runtime/Services/HIKARI_RuntimeServices.h"

namespace HIKARI::RUNTIME {
namespace {

// この編集器が今読んでいる写しの置き場所。片付けの時に消さない。
std::mutex gShadowMutex;
std::set<std::filesystem::path> gActiveShadowFolders;
std::atomic_uint32_t gNextShadowNumber{1u};

std::filesystem::path ShadowRoot() {
    const ProjectContext& project = GetProjectContext();
    return project.IsOpen() ? project.GetLibraryRoot() / "HotReload" : std::filesystem::path{};
}

// 置き場所の名前 <PID>-<番号> の PID。読めなければ 0。
DWORD ReadFolderProcessId(const std::filesystem::path& folder) {
    const std::string name = TEXT::PathToUtf8(folder.filename());
    DWORD processId = 0u;
    const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), processId);
    return error == std::errc{} && end != name.data() && end < name.data() + name.size() && *end == '-' ? processId
                                                                                                        : 0u;
}

bool IsProcessAlive(DWORD processId) {
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, processId);
    if (process == nullptr) {
        // 権限で開けない時は生きているものとして残す。
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    const bool alive = WaitForSingleObject(process, 0u) == WAIT_TIMEOUT;
    CloseHandle(process);
    return alive;
}

// 自分が外した写しと、終わった編集器の写しを消す。動いている別の編集器の写しには触らない。
void SweepStaleShadowFolders(const std::filesystem::path& root) {
    std::error_code error{};
    const DWORD self = GetCurrentProcessId();
    for (const auto& entry : std::filesystem::directory_iterator(root, error)) {
        if (!entry.is_directory(error)) {
            continue;
        }
        const DWORD owner = ReadFolderProcessId(entry.path());
        if (owner == 0u) {
            continue;
        }
        if (owner == self) {
            if (gActiveShadowFolders.contains(entry.path().lexically_normal())) {
                continue;
            }
        } else if (IsProcessAlive(owner)) {
            continue;
        }
        std::error_code removeError{};
        std::filesystem::remove_all(entry.path(), removeError);
    }
}

} // namespace

GameProjectModuleFileSignature ReadGameProjectModuleFileSignature(const std::filesystem::path& path) noexcept {
    GameProjectModuleFileSignature signature{};
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes) ||
        (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
        return signature;
    }
    signature.exists = true;
    signature.size = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32u) | attributes.nFileSizeLow;
    signature.writeTime =
        static_cast<int64_t>((static_cast<uint64_t>(attributes.ftLastWriteTime.dwHighDateTime) << 32u) |
                             attributes.ftLastWriteTime.dwLowDateTime);
    // 書く側（リンカーや発行の写し）が開いている間は共有読み取りだけでは開けない。
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        signature.ready = signature.size != 0u;
        CloseHandle(file);
    }
    return signature;
}

bool IsGameProjectModuleShadowCopyAvailable() noexcept {
    try {
        return SERVICES::IsEditorHost() && !ShadowRoot().empty();
    } catch (...) {
        return false;
    }
}

bool CreateGameProjectModuleShadowCopy(const std::filesystem::path& source, std::filesystem::path& outCopy,
                                       std::string& outMessage) {
    outCopy.clear();
    try {
        const std::filesystem::path root = ShadowRoot();
        if (root.empty()) {
            outMessage = "the project Library folder is unavailable for the module copy";
            return false;
        }
        std::lock_guard lock(gShadowMutex);
        std::error_code error{};
        std::filesystem::create_directories(root, error);
        if (error) {
            outMessage = "could not create " + TEXT::PathToUtf8(root) + ": " + error.message();
            return false;
        }
        SweepStaleShadowFolders(root);

        const std::filesystem::path folder =
            (root / (std::to_string(GetCurrentProcessId()) + "-" + std::to_string(gNextShadowNumber.fetch_add(1u))))
                .lexically_normal();
        std::filesystem::remove_all(folder, error);
        error.clear();
        std::filesystem::create_directories(folder, error);
        if (error) {
            outMessage = "could not create " + TEXT::PathToUtf8(folder) + ": " + error.message();
            return false;
        }
        // 名前は原本のまま（PDB の検索と、同じ名前で引く依存が変わらないように）。置き場所で版を分ける。
        const std::filesystem::path copy = folder / source.filename();
        if (!CopyFileW(source.c_str(), copy.c_str(), FALSE)) {
            const DWORD copyError = GetLastError();
            std::filesystem::remove_all(folder, error);
            outMessage =
                "could not copy " + TEXT::PathToUtf8(source) + " (Win32 error " + std::to_string(copyError) + ")";
            return false;
        }
        std::filesystem::path pdb = source;
        pdb.replace_extension(".pdb");
        if (std::filesystem::is_regular_file(pdb, error)) {
            std::filesystem::path pdbCopy = copy;
            pdbCopy.replace_extension(".pdb");
            if (!CopyFileW(pdb.c_str(), pdbCopy.c_str(), FALSE)) {
                HIKARI_LOG_WARN("[GameProjectReload] the debug symbols were not copied: " + TEXT::PathToUtf8(pdb));
            }
        }
        gActiveShadowFolders.insert(folder);
        outCopy = copy;
        outMessage.clear();
        return true;
    } catch (const std::exception& exception) {
        outMessage = std::string("module copy failed: ") + exception.what();
        return false;
    }
}

void ReleaseGameProjectModuleShadowCopy(const std::filesystem::path& copy) noexcept {
    if (copy.empty()) {
        return;
    }
    try {
        const std::filesystem::path folder = copy.parent_path().lexically_normal();
        std::lock_guard lock(gShadowMutex);
        gActiveShadowFolders.erase(folder);
        std::error_code error{};
        std::filesystem::remove_all(folder, error);
    } catch (...) {
    }
}

bool IsGameProjectModuleStillMapped(const std::filesystem::path& copy) noexcept {
    return !copy.empty() && GetModuleHandleW(copy.c_str()) != nullptr;
}

} // namespace HIKARI::RUNTIME
