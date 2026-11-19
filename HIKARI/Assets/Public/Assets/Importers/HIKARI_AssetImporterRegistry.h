#pragma once

#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

#include "Assets/Importers/HIKARI_AssetImporter.h"

namespace HIKARI {

class AssetImporterRegistry {
public:
    void Register(std::unique_ptr<IAssetImporter> importer);

    const IAssetImporter* FindById(std::string_view importerId) const;
    IAssetImporter* FindById(std::string_view importerId);

    const IAssetImporter* FindForSource(const std::filesystem::path& sourcePath) const;
    IAssetImporter* FindForSource(const std::filesystem::path& sourcePath);

private:
    std::vector<std::unique_ptr<IAssetImporter>> importers_{};
};

// 上の層の機能が自分の資産の取り込み器を足す入口。プロセスの起動時に登録する（同じ関数の重複は無視）。
using AssetImporterProvider = void (*)(AssetImporterRegistry& registry);
void AddAssetImporterProvider(AssetImporterProvider provider);
// 登録済みの提供者を順に呼ぶ。一つも登録されていなければ false。
bool RegisterProvidedAssetImporters(AssetImporterRegistry& registry);

} // namespace HIKARI
