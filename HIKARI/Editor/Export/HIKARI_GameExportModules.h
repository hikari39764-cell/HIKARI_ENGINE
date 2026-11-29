#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace HIKARI::EDITOR {

// 書き出しの最初に確かめる：項目のモジュールが全部見つかり、配られた挿件包には Shipping の DLL が揃っているか。
// Shipping の構築や資産の焼きを待たせる前に、足りない物を理由つきで知らせる。モジュールは編集器と同じ場所
// （項目の Plugins、編集器の隣の Modules）から探す。ソースの形のモジュールの Shipping の DLL は、この後の
// Shipping の構築が作る。
bool ValidateProjectModulesForExport(const std::filesystem::path& projectRoot, std::string& outMessage);

// 項目に入れたモジュールを書き出しの作業フォルダへ配る。Shipping の構築の後に呼ぶ：どのモジュールも Shipping の
// DLL が揃い、その DLL が shippingRuntimeRoot の host と同じ界面で編訳されている（Sdk の表と比べる）ことを確かめる。
// モジュールごとに：
//   Modules/<id>/ へ Shipping の DLL とその界面の記録・清単・清単の runtimeDirectories を置き、
//   編集器側の DLL があれば CollectGameExportFiles を呼んで、申し出たファイルを足す。
// 最後に、焼いた Project.hikari の参照を id だけにする（ゲームは実行ファイルの隣の Modules から読む）。
// scenePaths は書き出す場面（項目の根からの相対）。焼いた内容（stagingDirectory/Content）ができた後に呼ぶ。
bool PackageProjectModules(const std::filesystem::path& projectRoot, const std::filesystem::path& shippingRuntimeRoot,
                           const std::filesystem::path& stagingDirectory,
                           const std::vector<std::filesystem::path>& scenePaths, std::string& outMessage);

// 登記された着色の類の PS の変体（類が使うもの全部）を、包の Content/PrecompiledShaders へ <鍵>.dxil として編んでおく。
// 遊戯は起動時にこのフォルダを読むだけのフォルダとして設定し、同じ中身の鍵で先に引く（初回の起動でも類の段を編まない）。
// 鍵は包に入れた文件（模块の写しと包の EngineContent）で作る。PackageProjectModules の後に呼ぶ。編めない変体は警告して
// 飛ばす（遊戯はその時だけ実行時に編む）。progress（0〜1）が false を返すと止める。戻り値は書いた数。類が無ければ 0。
size_t PrecompileProjectShadingClasses(const std::filesystem::path& projectRoot,
                                      const std::filesystem::path& stagingDirectory,
                                      const std::function<bool(float)>& progress);

} // namespace HIKARI::EDITOR
