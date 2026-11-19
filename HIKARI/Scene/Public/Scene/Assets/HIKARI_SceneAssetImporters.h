#pragma once

namespace HIKARI {
class AssetImporterRegistry;

// シーン・プレハブ・シーケンス・ゲームプレイカメラの取り込み器を登録口へ足す。
void RegisterSceneAssetImporters(AssetImporterRegistry& registry);
} // namespace HIKARI
