#pragma once

#include <memory>
#include <string>
#include <vector>

#include "Project/HIKARI_ProjectModules.h"

namespace HIKARI {
class DocumentSceneBase;
}
namespace HIKARI::RUNTIME {
class GameProjectModuleLibrary;
}

namespace HIKARI::EDITOR {

// 項目設定の画面と操作（project.modules）が共有する一覧の一行：選べるモジュールと、今のセッションでの読み込み状態。
struct ProjectModuleRow {
    ProjectModuleOption option{};
    // 今のセッションで読み込みを試みた時の状態（試みていなければ nullptr）。
    const InstalledModuleStatus* installed = nullptr;
    // Project.hikari の指定と今の読み込みが食い違う（項目を開き直すと反映される）。
    bool reopenPending = false;
};

struct ProjectModuleList {
    std::vector<ProjectModuleRow> rows{};
    // Project.hikari が読めない時の理由。
    std::string error{};
};

ProjectModuleList BuildProjectModuleList(const DocumentSceneBase& scene);

// 編集器の外で資産を取り込む作業（無頭の取り込み、書き出しの前の取り込み直し）が、取り込みと古さの判定の前に、項目に
// 入れたモジュールと --project-module の項目モジュールを読む。模型の取り込みの拡張処理器と模块の着色の類が登記され、
// 編集器の中と同じ判定・同じ処理器で取り込める。読めないモジュールは警告だけ（その拡張は原文のまま残る）。
// 返したものを持っている間だけ登記が残る。
std::vector<std::unique_ptr<RUNTIME::GameProjectModuleLibrary>> LoadProjectImportExtensionModules();

} // namespace HIKARI::EDITOR
