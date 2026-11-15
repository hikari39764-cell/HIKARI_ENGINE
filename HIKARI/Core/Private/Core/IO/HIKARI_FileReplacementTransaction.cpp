#include "Core/IO/HIKARI_FileReplacementTransaction.h"
#include "Core/IO/HIKARI_NativeFilePath.h"

#include <Windows.h>

#include <chrono>
#include <unordered_set>
#include <vector>
#include "Core/Text/HIKARI_UtfPath.h"

namespace HIKARI::IO {
namespace {

struct PreparedOperation {
    FileReplacementOperation operation{};
    std::filesystem::path backupPath{};
    bool hadOriginal = false;
    // deleteFinal は元ファイルの移動先、置換は元ファイルのハードリンク（なければコピー）。
    bool backupCreated = false;
    bool installed = false;
};

std::filesystem::path MakeBackupPath(const std::filesystem::path& finalPath, size_t index) {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    auto backup = finalPath;
    backup += ".hikari-backup-" + std::to_string(nonce) + "-" + std::to_string(index);
    return backup;
}

void RemoveIfPresent(const std::filesystem::path& path) noexcept {
    if (path.empty()) {
        return;
    }
    std::error_code ignored{};
    std::filesystem::remove(NativeFilePath(path), ignored);
}

std::error_code LastWin32Error() { return {static_cast<int>(GetLastError()), std::system_category()}; }

// 既存ファイルを上書きして置き換える。正式名のファイルが一瞬も無くならないので、
// 同時に走査する別プロセスが「メタデータの無い資産」を見ることがない。
// std::filesystem::rename は POSIX の意味の置換を先に試す。MoveFileExW の置換は、別プロセスが同時に属性を
// 調べているだけで ERROR_ACCESS_DENIED になることがある（実測 3000 回に 21〜381 回）。
bool OverwriteFile(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec) {
    std::filesystem::rename(NativeFilePath(from), NativeFilePath(to), ec);
    return !ec;
}

// 元ファイルを動かさずにバックアップを作る。ハードリンクが使えない（NTFS 以外など）時はコピーに退く。
bool PreserveOriginal(const std::filesystem::path& original, const std::filesystem::path& backup, std::error_code& ec) {
    ec.clear();
    const std::filesystem::path nativeOriginal = NativeFilePath(original);
    const std::filesystem::path nativeBackup = NativeFilePath(backup);
    if (CreateHardLinkW(nativeBackup.c_str(), nativeOriginal.c_str(), nullptr) != 0 ||
        CopyFileW(nativeOriginal.c_str(), nativeBackup.c_str(), TRUE) != 0) {
        return true;
    }
    ec = LastWin32Error();
    RemoveIfPresent(backup);
    return false;
}

void RollBack(std::vector<PreparedOperation>& prepared) noexcept {
    for (auto it = prepared.rbegin(); it != prepared.rend(); ++it) {
        std::error_code ignored{};
        if (it->operation.deleteFinal || it->installed) {
            if (it->backupCreated) {
                // 退避した元ファイル、または元の内容のバックアップを正式名へ戻す。
                OverwriteFile(it->backupPath, it->operation.finalPath, ignored);
            } else if (it->installed) {
                RemoveIfPresent(it->operation.finalPath);
            }
        } else if (it->backupCreated) {
            RemoveIfPresent(it->backupPath);
        }
    }
}

} // namespace

bool CommitFileReplacementTransaction(std::span<const FileReplacementOperation> operations, std::string& outMessage) {
    if (operations.empty()) {
        outMessage.clear();
        return true;
    }

    std::vector<PreparedOperation> prepared{};
    prepared.reserve(operations.size());
    std::unordered_set<std::string> destinations{};
    for (size_t index = 0u; index < operations.size(); ++index) {
        const FileReplacementOperation& operation = operations[index];
        if (operation.finalPath.empty() || (!operation.deleteFinal && operation.stagedPath.empty())) {
            outMessage = "file transaction contains an invalid operation";
            return false;
        }
        const std::string destination = TEXT::PathToUtf8(operation.finalPath.lexically_normal());
        if (!destinations.insert(destination).second) {
            outMessage = "file transaction contains a duplicate destination";
            return false;
        }
        std::error_code ec{};
        if (!operation.deleteFinal && !std::filesystem::is_regular_file(NativeFilePath(operation.stagedPath), ec)) {
            outMessage = "staged file is missing: " + TEXT::PathToUtf8(operation.stagedPath);
            return false;
        }
        PreparedOperation item{};
        item.operation = operation;
        item.backupPath = MakeBackupPath(operation.finalPath, index);
        item.hadOriginal = std::filesystem::exists(NativeFilePath(operation.finalPath), ec);
        prepared.push_back(std::move(item));
    }

    // 置換は元ファイルを動かさない（バックアップはリンクかコピー）。削除だけが元ファイルを退避先へ移す。
    for (PreparedOperation& item : prepared) {
        if (!item.hadOriginal) {
            continue;
        }
        std::error_code ec{};
        if (item.operation.deleteFinal) {
            std::filesystem::rename(NativeFilePath(item.operation.finalPath), NativeFilePath(item.backupPath), ec);
        } else {
            PreserveOriginal(item.operation.finalPath, item.backupPath, ec);
        }
        if (ec) {
            RollBack(prepared);
            outMessage = "failed to preserve existing file: " + ec.message();
            return false;
        }
        item.backupCreated = true;
    }

    for (PreparedOperation& item : prepared) {
        if (item.operation.deleteFinal) {
            continue;
        }
        std::error_code ec{};
        if (!OverwriteFile(item.operation.stagedPath, item.operation.finalPath, ec)) {
            RollBack(prepared);
            outMessage = "failed to install staged file: " + ec.message();
            return false;
        }
        item.installed = true;
    }

    for (PreparedOperation& item : prepared) {
        RemoveIfPresent(item.backupPath);
    }
    outMessage.clear();
    return true;
}

bool CommitStagedFile(const std::filesystem::path& stagedPath, const std::filesystem::path& finalPath,
                      std::string& outMessage) {
    const FileReplacementOperation operation{
        .finalPath = finalPath,
        .stagedPath = stagedPath,
    };
    return CommitFileReplacementTransaction(std::span<const FileReplacementOperation>(&operation, 1u), outMessage);
}

bool CommitStagedFileIfAbsent(const std::filesystem::path& stagedPath, const std::filesystem::path& finalPath,
                              bool& outAlreadyExisted, std::string& outMessage) {
    outAlreadyExisted = false;
    // 上書きの指定が無い改名は、行き先があれば失敗する。中身が揃ってから見える名前になるので、
    // 別プロセスが書きかけのファイルを読むこともない。
    if (MoveFileExW(NativeFilePath(stagedPath).c_str(), NativeFilePath(finalPath).c_str(), MOVEFILE_WRITE_THROUGH) !=
        0) {
        outMessage.clear();
        return true;
    }
    const std::error_code ec = LastWin32Error();
    if (ec.value() == ERROR_ALREADY_EXISTS || ec.value() == ERROR_FILE_EXISTS) {
        outAlreadyExisted = true;
        outMessage.clear();
        return true;
    }
    outMessage = "failed to create file: " + ec.message();
    return false;
}

} // namespace HIKARI::IO
