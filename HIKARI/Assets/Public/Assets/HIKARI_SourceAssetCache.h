#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>

namespace HIKARI::ASSETS::INTERNAL {
template <class Asset>
struct SourceAssetCacheEntry {
    std::shared_ptr<const Asset> asset;
    std::filesystem::file_time_type lastWriteTime{};
};
template <class Asset>
using SourceAssetCache = std::unordered_map<std::string, SourceAssetCacheEntry<Asset>>;
} // namespace HIKARI::ASSETS::INTERNAL
