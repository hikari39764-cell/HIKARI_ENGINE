#pragma once

#include <filesystem>
#include <span>
#include <string>

namespace HIKARI::IO {

struct FileReplacementOperation {
    std::filesystem::path finalPath{};
    std::filesystem::path stagedPath{};
    bool deleteFinal = false;
};

// Commits a group of same-volume file replacements as one transaction.
// A replaced file keeps its name throughout (its backup is a hard link, or a copy where links are unavailable) and is
// overwritten by the staged file; a deleted file is moved to a private backup. Everything is restored on any error.
bool CommitFileReplacementTransaction(std::span<const FileReplacementOperation> operations, std::string& outMessage);

// Commits one staged file through the same backup and rollback path.
bool CommitStagedFile(const std::filesystem::path& stagedPath, const std::filesystem::path& finalPath,
                      std::string& outMessage);

// Publishes one staged file only when finalPath does not exist. An existing file is left untouched: the call succeeds
// with outAlreadyExisted set, and the staged file stays for the caller to remove.
bool CommitStagedFileIfAbsent(const std::filesystem::path& stagedPath, const std::filesystem::path& finalPath,
                              bool& outAlreadyExisted, std::string& outMessage);

} // namespace HIKARI::IO
