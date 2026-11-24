#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"

namespace HIKARI::VFX::SERIALIZATION {

bool ParseVfxSourceJson(std::string_view jsonText, VfxAssetData& outAsset, std::string& outError);
bool SerializeVfxSourceJson(const VfxAssetData& asset, std::string& outJsonText, std::string& outError);
bool LoadVfxSourceJson(const std::filesystem::path& path, VfxAssetData& outAsset, std::string& outError);
// 構造と型だけを検査して読み、ValidateVfxAsset は掛けない（校验コマンドが全部の診断を自分で集めるため）。失敗時の
// outError は読めなかった欄のパス（emitters[1].modules.renderCommon.blendMode など）を含む。
bool ParseVfxSourceJsonUnvalidated(std::string_view jsonText, VfxAssetData& outAsset, std::string& outError);
bool LoadVfxSourceJsonUnvalidated(const std::filesystem::path& path, VfxAssetData& outAsset, std::string& outError);
bool SaveVfxSourceJson(const std::filesystem::path& path, const VfxAssetData& asset, std::string& outError);

} // namespace HIKARI::VFX::SERIALIZATION
