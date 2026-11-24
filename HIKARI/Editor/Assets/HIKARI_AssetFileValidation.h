#pragma once

#include <filesystem>

#include <json.hpp>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"

namespace HIKARI {
class AssetDatabase;
}

namespace HIKARI::EDITOR {

// 特効の源 JSON を読んで全部の診断を集めた結果。ファイル検査（--validate-asset）と vfx.apply が同じ関数を使う。
struct VfxSourceCheck {
    // 構造と型が読めた（asset が使える）。読めない時は diagnostics に Vfx.InvalidDocument の誤りが一つ入る。
    bool parsed = false;
    VFX::VfxAssetData asset{};
    // [{"severity", "code", "message", "subjectId", "path"}]。ValidateVfxAsset（または compile の組み立て）の診断、
    // 貼図の色空間、読み手が捨てた未知の欄（Vfx.UnknownField、警告）の順。
    nlohmann::json diagnostics = nlohmann::json::array();
    size_t errors = 0;
    size_t warnings = 0;
};

// database があれば特効の貼図の色空間も検査する。compile は ValidateAuthoredAssets と同じ意味。
VfxSourceCheck CheckVfxSource(const nlohmann::json& source, const AssetDatabase* database, bool compile = false);

struct AssetFileValidation {
    // 0：エラーが無い（警告だけでも 0）、1：エラーがある、2：読めないファイルまたは対応しない拡張子がある。
    int exitCode = 0;
    // {"ok", "errors", "warnings", "checked", "files": [{"file", "kind", "ok", "errors", "warnings", "diagnostics": [
    //  {"severity", "code", "message", "subjectId", "path"}]}]}。path は源ファイル中の欄のパス（分かる時だけ）。
    nlohmann::json report = nlohmann::json::object();
};

// 特効（.hvfx）と演出（.hsequence）のファイルを、取り込みと同じ読み手・検証で調べる（編集器もプロジェクトも起動しない）。
// path がフォルダなら、その下の対応する資産を全部調べる。database があれば特効の貼図の色空間も検査する（取り込みと同じ警告）。
// compile が真なら特効は材質の組み立てまで行う（命令・レジスタの予算超過を知らせる。既定は ValidateVfxAsset まで）。
AssetFileValidation ValidateAuthoredAssets(const std::filesystem::path& path, const AssetDatabase* database,
                                           bool compile = false);

} // namespace HIKARI::EDITOR
