#pragma once

#include <memory>

// ゲーム層の GameHost を、HIKARI/Game.h を読まずに場面から動かすための入口。
// Game.h の名前（Range・Group・Color など）は引擎の項目表（JSONFIELDS）とぶつかるので、場面の TU には持ち込まない。

namespace HIKARI {

class AssetDatabase;
struct FrameContext;
class SystemTypeRegistry;
class World;
class WorldServiceRegistry;

} // namespace HIKARI

namespace HIKARI::GAME {

class GameHost;
class GameComponentAdapter;
class GameSystemAdapter;

// 今の呼び出しの場（スレッドごと）。サービスの自由関数はここから世界と持ち主を取る。
struct GameCallScope {
    GameHost* host = nullptr;
    GameComponentAdapter* component = nullptr;
    GameSystemAdapter* system = nullptr;
    const char* callback = "";
};

class GameCallScopeGuard {
public:
    explicit GameCallScopeGuard(const GameCallScope& scope) noexcept;
    ~GameCallScopeGuard();
    GameCallScopeGuard(const GameCallScopeGuard&) = delete;
    GameCallScopeGuard& operator=(const GameCallScopeGuard&) = delete;

private:
    GameCallScope scope_{};
    const GameCallScope* previous_ = nullptr;
};

// 世界に結んである GameHost（無ければ nullptr）。
GameHost* FindGameHost(World& world) noexcept;

// 旧い IGameComponent / IGameSystem の回呼の間だけ、新しいゲーム層の呼び出しの場（世界の GameHost）を立てる。
// 過渡期に旧い代码から新しい部品・サービス（Entity::Get<T>、Params、Time、Camera など）を呼べるようにする。
// 持ち主（部品・システム）の無い場なので、イベントの Emit / On や協程のような持ち主を要る物は新しい側で書く。
class LegacyCallScope {
public:
    LegacyCallScope(World& world, const char* callback) noexcept;

private:
    GameCallScopeGuard guard_;
};

struct GameHostDeleter {
    void operator()(GameHost* host) const noexcept;
};
using GameHostPtr = std::unique_ptr<GameHost, GameHostDeleter>;

GameHostPtr CreateGameHost();
// 世界を結び、世界のサービスに登録する（部品・システムは世界に付く時にここから GameHost を引く）。
bool RegisterGameHostService(GameHost& host, World& world, WorldServiceRegistry& services);
// 音・字体・場面・データ資産を GUID や名前から引くための資産庫（場面が持ち、GameHost より長く生きる）。
void BindGameAssetDatabase(GameHost& host, const AssetDatabase* database) noexcept;
// HIKARI_PERSIST のシステムの型を引く登録表（場面が持ち、GameHost より長く生きる）。
void BindGameSystemTypes(GameHost& host, const SystemTypeRegistry* registry) noexcept;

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
// keepSessionSystems：Play の途中で場面だけ替わる時は真（HIKARI_PERSIST のシステムとその持ち物は残す）。
// Play の終わり・DLL の差し替え・終了では偽（PERSIST のシステムも OnDestroy して壊す）。
void ResetGame(GameHost& host, bool keepSessionSystems = false) noexcept;

} // namespace HIKARI::GAME
