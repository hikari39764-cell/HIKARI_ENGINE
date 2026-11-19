#pragma once

namespace HIKARI::RUNTIME {
// エンジン組み込みの各機能の資産取り込み器を登録口へ足す。AssetDatabase を開く前に一度呼ぶ（何度呼んでも同じ）。
void InstallBuiltInAssetImporterProviders();
} // namespace HIKARI::RUNTIME
