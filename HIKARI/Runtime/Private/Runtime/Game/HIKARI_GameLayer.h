#pragma once

#include <memory>

// ゲーム層の GameHost を、HIKARI/Game.h を読まずに場面から動かすための入口。
// Game.h の名前（Range・Group・Color など）は引擎の項目表（JSONFIELDS）とぶつかるので、場面の TU には持ち込まない。

namespace HIKARI {

class AssetDatabase;
struct FrameContext;
class World;
class WorldServiceRegistry;

} // namespace HIKARI

namespace HIKARI::GAME {

class GameHost;

struct GameHostDeleter {
    void operator()(GameHost* host) const noexcept;
};
using GameHostPtr = std::unique_ptr<GameHost, GameHostDeleter>;

GameHostPtr CreateGameHost();
// 世界を結び、世界のサービスに登録する（部品・システムは世界に付く時にここから GameHost を引く）。
bool RegisterGameHostService(GameHost& host, World& world, WorldServiceRegistry& services);
// 音・字体・場面・データ資産を GUID や名前から引くための資産庫（場面が持ち、GameHost より長く生きる）。
void BindGameAssetDatabase(GameHost& host, const AssetDatabase* database) noexcept;

// 一フレームの段（DocumentSceneBase::Update の順に呼ぶ）。
void BeginGameFrame(GameHost& host, const FrameContext& frame, bool playActive);
void PreUpdateGame(GameHost& host, const FrameContext& frame);
void FixedUpdateGame(GameHost& host, const FrameContext& fixedFrame);
void DispatchGameTriggers(GameHost& host, const FrameContext& fixedFrame);
void UpdateGame(GameHost& host, const FrameContext& frame);
void DeliverGameEvents(GameHost& host);
void PostUpdateGame(GameHost& host, const FrameContext& frame);
void EndGameFrame(GameHost& host);
// 世界が空になった後：購読・時間の予約・届く前のイベント・イベントの型（どれも DLL の関数を持つ）を捨てる。
void ResetGame(GameHost& host) noexcept;

} // namespace HIKARI::GAME
