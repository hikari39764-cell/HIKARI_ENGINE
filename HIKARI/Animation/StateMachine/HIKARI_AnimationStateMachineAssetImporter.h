#pragma once

namespace HIKARI {
class AssetImporterRegistry;

// アニメーションステートマシン資産の取り込み器を登録口へ足す。
void RegisterAnimationAssetImporters(AssetImporterRegistry& registry);
} // namespace HIKARI
