#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <json.hpp>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"

namespace HIKARI::VFX::SERIALIZATION {

bool ParseVfxSourceJson(std::string_view jsonText, VfxAssetData& outAsset, std::string& outError);
bool SerializeVfxSourceJson(const VfxAssetData& asset, std::string& outJsonText, std::string& outError);
bool LoadVfxSourceJson(const std::filesystem::path& path, VfxAssetData& outAsset, std::string& outError);
// 構造と型だけを検査して読み、ValidateVfxAsset は掛けない（校验コマンドと vfx.apply が全部の診断を自分で集めるため）。
// 失敗時の outError は読めなかった欄のパス（emitters[1].modules.renderCommon.blendMode など）を含む。
bool ParseVfxSourceJsonUnvalidated(std::string_view jsonText, VfxAssetData& outAsset, std::string& outError);
bool ParseVfxSourceJsonUnvalidated(const nlohmann::json& root, VfxAssetData& outAsset, std::string& outError);
bool SaveVfxSourceJson(const std::filesystem::path& path, const VfxAssetData& asset, std::string& outError);

// 書き出しと同じ JSON オブジェクト（検証は掛けない）。パッチの土台と、未知の欄の比較に使う。
nlohmann::json MakeVfxSourceJson(const VfxAssetData& asset);
// 読み手の失敗文（"invalid VFX emitter document: emitters[1].modules.x.y has ..."）から欄のパスを取り出す。無ければ空。
std::string ExtractVfxSourceFieldPath(std::string_view readerError);

// 読み手が黙って捨てた欄。入力にあって、読んでから書き直した JSON に無い欄（綴り違い・この種類の層に無い欄）。
struct VfxUnknownSourceField {
    // 入力の中のパス（emitters[2].modules.fluidDomain.localSpace）。配列は入力の添字。
    std::string path{};
    // その欄を含む一番内側の id 付きオブジェクト（層・モジュール・効果など）の ID。無ければ空。
    std::string subjectId{};
    std::string message{};
};
std::vector<VfxUnknownSourceField> FindUnknownVfxSourceFields(const nlohmann::json& source, const VfxAssetData& parsed);

// 源 JSON へのパッチ（RFC 7386 の JSON merge-patch）。唯一の拡張は emitters：パッチの emitters は層オブジェクトの配列で、
// id が同じ既存の層へ merge-patch し、無い id は新しい層として末尾に足し、層に "__remove": true があればその層を削除する。
// emitters 以外の配列（effects・keys など）は標準どおり丸ごと置き換わる。失敗時は document を変えない。
bool ApplyVfxSourcePatch(nlohmann::json& document, const nlohmann::json& patch, std::string& outError);

} // namespace HIKARI::VFX::SERIALIZATION
