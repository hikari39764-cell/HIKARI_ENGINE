#pragma once

#include <process.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "Core/IO/HIKARI_NativeFilePath.h"

namespace HIKARI::IO {

// finalPath の隣に置く暫存ファイルの名前（.hikari-<tag>-<pid>-<時刻>-<連番>）。
// pid と時刻を入れるので、エディターと別のプロセスが同じ行き先へ同時に書いても暫存名が重ならない。
inline std::filesystem::path MakeStagedPath(const std::filesystem::path& finalPath, std::string_view tag) {
    static std::atomic_uint64_t sequence{0u};
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path staged = finalPath;
    staged += ".hikari-" + std::string(tag) + "-" + std::to_string(static_cast<unsigned>(_getpid())) + "-" +
              std::to_string(ticks) + "-" + std::to_string(sequence.fetch_add(1u, std::memory_order_relaxed));
    return staged;
}

// 暫存ファイルを消す。無い・消せない時は何もしない。
inline void RemoveStagedFile(const std::filesystem::path& path) noexcept {
    std::error_code ignored{};
    std::filesystem::remove(NativeFilePath(path), ignored);
}

} // namespace HIKARI::IO
