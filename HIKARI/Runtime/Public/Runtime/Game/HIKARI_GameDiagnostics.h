#pragma once

// ゲーム層の診断を引擎の外（編集器の「ゲーム実行」の面板、無頭実行の結果）へ出す入口。
// HIKARI/Game.h も GameHost も読まずに使える（JSON で渡す）。

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <json.hpp>

namespace HIKARI {
class World;
} // namespace HIKARI

namespace HIKARI::GAME {

// world の GameHost の診断：
//   stopped: [{object, owner, callback, location, function, reason, frame, entity, system}]  出錯で止まった物
//   timings: [{type, msPerFrame, calls}]  型ごとのゲームの代码の時間（Play の間の平均、重い順）
//   frames:  Play の間のフレーム数
//   events:  イベント流水（最近 256 件、古い順）。送達と破棄の両方：
//            [{frame 出したフレーム, round 何巡目, type 型名, from / fromKind(object|system|none) 出した物体名かシステムの型名,
//              to / toKind(object|broadcast) 宛先の物体名（Send の時だけ）, components / systems / tasks 受けた数,
//              outcome(delivered|dropped), reason(""|deadTarget|depthLimit|frameLimit|typeMismatch),
//              fromEntity / toEntity 今も居る物体の実行中の手綱（編集器で選ぶ用。消えていれば無い）}]
//            物体名は記録の時に写した物（消えた後でも読める。24 バイトで切る）。Play を始め直すと空になる。
//   eventTotals: {logged 流水に記録した総数, delivered 受け手が呼ばれた回数, droppedDeadTarget, droppedDepth, droppedOverflow}
// GameHost が無ければ null。
nlohmann::json DescribeGameRuntime(World& world);

// Play 中の物体（runtimeObject は World の実行中の手綱の値）に付いた、型 componentType の新しい層の部品の STATE を
// 「名前: 値」の行で返す（編集器の検査器が、文書の項目の下に読むだけで出す）。Play でない・見つからない・STATE が無い時は空。
std::vector<std::string> DescribeGameComponentState(World& world, uint64_t runtimeObject,
                                                    std::string_view componentType);

} // namespace HIKARI::GAME
