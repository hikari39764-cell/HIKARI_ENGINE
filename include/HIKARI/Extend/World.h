// HIKARI/Extend/World.h —— 引擎を広げる・新しい層にまだ無い引擎の機能を使う時だけ読む（ゲームを書く時は Game.h だけ）。
//
// 新しいゲーム層（HIKARI/Game.h）の部品・システムの回呼の中から、下の層の世界のビュー（WorldView：流体の働きかけ、
// 運動学の体の細かい移動、自作のカメラの姿勢、UI の絵など）を使うための入口。旧い IGameComponent / IGameSystem から
// 新しい部品を引く時の、物体の手綱の取り替えもここ。
//
// 決まり：
//   * 回呼の中（新しい部品・システム・協程・時間の予約、旧い部品・システムの回呼）だけで有効。外では空の値を返す。
//   * 返す WorldView / ObjectView はその回呼の間だけ使う（フレームをまたいで持たない。持つなら Entity）。
#pragma once

#include "HIKARI/Game.h"
#include "HIKARI/Project/FrameContext.h"
#include "HIKARI/Project/WorldView.h"

namespace HIKARI::Extend {

// 今の回呼の世界。回呼の外では IsValid() が偽の WorldView。
HIKARI_GAME_API WorldView CurrentWorld();

// 今の回呼の時刻。新しい層の FixedUpdate・OnTrigger・WaitFixed の協程の中ではその固定ステップの物
// （isFixedStep・fixedTickIndex・fixedDt）、それ以外はこのフレームの物（fixedInterpolationAlpha・unscaledDt など）。
// 回呼の外では既定値。
HIKARI_GAME_API const FrameContext& CurrentFrame();

// Entity と下の層の物体の手綱の取り替え。消えた・別の世界の物は空。
HIKARI_GAME_API GameProjectObjectHandle HandleOf(Entity entity);
HIKARI_GAME_API Entity EntityOf(GameProjectObjectHandle handle);

inline ObjectView ObjectOf(Entity entity) { return CurrentWorld().FindObject(HandleOf(entity)); }

} // namespace HIKARI::Extend
