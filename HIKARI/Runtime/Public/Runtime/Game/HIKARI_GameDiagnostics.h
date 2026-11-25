#pragma once

// ゲーム層の診断を引擎の外（編集器の「ゲーム実行」の面板、無頭実行の結果）へ出す入口。
// HIKARI/Game.h も GameHost も読まずに使える（JSON で渡す）。

#include <json.hpp>

namespace HIKARI {
class World;
} // namespace HIKARI

namespace HIKARI::GAME {

// world の GameHost の診断：
//   stopped: [{object, owner, callback, location, function, reason, frame, entity, system}]  出錯で止まった物
//   timings: [{type, msPerFrame, calls}]  型ごとのゲームの代码の時間（Play の間の平均、重い順）
//   frames:  Play の間のフレーム数
// GameHost が無ければ null。
nlohmann::json DescribeGameRuntime(World& world);

} // namespace HIKARI::GAME
