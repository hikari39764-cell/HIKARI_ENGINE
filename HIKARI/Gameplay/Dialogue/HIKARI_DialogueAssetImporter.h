#pragma once

namespace HIKARI {
class AssetImporterRegistry;

// 会話資産の取り込み器を登録口へ足す。
void RegisterDialogueAssetImporters(AssetImporterRegistry& registry);
} // namespace HIKARI
