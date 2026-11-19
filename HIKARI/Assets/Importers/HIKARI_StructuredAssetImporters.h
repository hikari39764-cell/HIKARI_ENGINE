#pragma once

#include <filesystem>

#include "Assets/Importers/HIKARI_AssetImporter.h"

namespace HIKARI {
class AssetImporterRegistry;

// バイナリ生成を持たない構造化アセットの登録。各形式の意味は専用ローダーが所有する。
void RegisterStructuredAssetImporters(AssetImporterRegistry& registry);

// 読み込みと検証だけの取り込み関数。上の層の機能が自分の資産の取り込みをこの包みで登録する。
using StructuredAssetImportFunction = AssetImportResult (*)(const std::filesystem::path& sourcePath,
                                                            const AssetGuid& guid);
void RegisterStructuredAssetImporter(AssetImporterRegistry& registry, ASSETS::SEMANTICS::AssetImporterKind kind,
                                     const char* runtimeLoader, StructuredAssetImportFunction import);
} // namespace HIKARI
