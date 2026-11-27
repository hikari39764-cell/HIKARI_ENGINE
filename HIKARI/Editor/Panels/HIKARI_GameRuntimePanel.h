#pragma once

#include <array>

namespace HIKARI {

class World;
struct EditorSelection;

// 「ゲーム実行」の面板：ゲーム層（HIKARI/Game.h の部品・システム）の Play 中の様子を三つの表で見せる。
//   止まった部品（出錯：物体・部品・回呼・ファイル:行・理由。行を押すとその物体を選ぶ）／型ごとの耗時／イベント流水（型で絞れる）。
// データは GAME::DescribeGameRuntime（HIKARI_GameDiagnostics.h）の JSON だけを読む（GameHost の中身には触れない）。
class GameRuntimePanel {
public:
    // open が偽なら何も描かない。revealRequested は開いた直後や工作区の切替時に、隠れたドックから戻す。
    void Draw(bool& open, bool revealRequested, World& world, bool playing, EditorSelection& selection);

private:
    std::array<char, 64> eventFilter_{};
};

} // namespace HIKARI
