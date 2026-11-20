#pragma once

namespace HIKARI::RUNTIME {
// エンジン組み込みの各機能の資産取り込み器と項目全体の資産参照の提供者を登録口へ足す。
// AssetDatabase を開く前に一度呼ぶ（何度呼んでも同じ）。
void InstallBuiltInAssetProviders();
} // namespace HIKARI::RUNTIME
