#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/HIKARI_SourceAssetCache.h"

namespace HIKARI::ASSETS::INTERNAL {
// 演出プレビューは更新時刻を監視し、実行時の会話・アニメーションは
// 明示的な無効化を使って毎フレームのファイル参照を避ける。
template <bool WatchSource, class Asset, class Loader>
std::shared_ptr<const Asset> LoadSourceAsset(const AssetDatabase* database, const AssetGuid& guid,
                                             SourceAssetCache<Asset>& cache, AssetType type, Loader load,
                                             std::string* error) {
    const auto fail = [&](const char* message) -> std::shared_ptr<const Asset> {
        if (error)
            *error = message;
        return {};
    };
    if (!database || !guid.IsValid())
        return fail("Asset store is not configured or identity is invalid");
    const auto cached = cache.find(guid.value);
    if constexpr (!WatchSource) {
        if (cached != cache.end()) {
            if (error)
                error->clear();
            return cached->second.asset;
        }
    }
    const auto* record = database->FindByGuid(guid);
    if (!record || record->type != type)
        return fail("Asset record was not found or has the wrong type");
    const auto path = database->ResolveSourcePath(*record);
    std::filesystem::file_time_type lastWrite{};
    if constexpr (WatchSource) {
        std::error_code ec;
        lastWrite = std::filesystem::last_write_time(path, ec);
        if (!ec && cached != cache.end() && cached->second.asset && cached->second.lastWriteTime == lastWrite) {
            if (error)
                error->clear();
            return cached->second.asset;
        }
    }
    auto asset = std::make_shared<Asset>();
    if (!load(path, record->guid, *asset, error))
        return {};
    cache[guid.value] = {asset, lastWrite};
    if (error)
        error->clear();
    return asset;
}
} // namespace HIKARI::ASSETS::INTERNAL
