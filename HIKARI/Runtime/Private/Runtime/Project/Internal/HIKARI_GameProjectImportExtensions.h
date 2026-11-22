#pragma once

#include <string_view>

#include "HIKARI/Project/GameProjectModuleApi.h"

namespace HIKARI::PROJECT::INTERNAL {

// 読んだモジュールに模型の取り込みの拡張処理器を登録させ、工程の登録表（Assets の取り込み器が引く）へ入れる。
// SDK の入口（ImportExtensionCatalog）と同じ翻訳単位に置く（HIKARI_GameProjectRegistration.cpp）。
bool RegisterGameProjectImportExtensions(const RUNTIME::GameProjectModuleApi& api, void* instance,
                                         std::string_view moduleId) noexcept;

} // namespace HIKARI::PROJECT::INTERNAL
