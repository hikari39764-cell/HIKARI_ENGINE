#pragma once

#include <filesystem>

#include <json.hpp>

namespace HIKARI {
class AssetDatabase;
}

namespace HIKARI::EDITOR {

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
