#pragma once

namespace HIKARI {
class AssetDatabase;
class AssetImporterRegistry;
class AssetUsageSink;

// 会話資産の取り込み器を登録口へ足す。
void RegisterDialogueAssetImporters(AssetImporterRegistry& registry);
// 項目全体の対話 UI スタイルが参照する資産（文字スタイル・話者の立ち絵）を資産用量分析へ足す。
void CollectDialogueProjectAssetUsage(const AssetDatabase& assetDatabase, AssetUsageSink& sink);
} // namespace HIKARI
