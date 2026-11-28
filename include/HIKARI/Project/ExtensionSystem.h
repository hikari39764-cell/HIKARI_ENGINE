#pragma once

#include "HIKARI/Project/FrameContext.h"
#include "HIKARI/Project/WorldView.h"

namespace HIKARI {

// 引擎を広げる系统（扩展系统）の基底。RuntimeFeatureContext の RegisterRenderPassSystem /
// RegisterRenderObserverSystem / RegisterParallelMassSystem で登録する物だけが継ぐ。
// ゲームを書く時は HIKARI/Game.h の System を使う（ここは描画の入口・Mass の並列処理のための管道）。
// 予定表へは場面の系统の項目で入る。IRuntimeFeature::GetDefaultSystems() は、場面の系统の一覧が空の時（新しく作った、
// まだ系统の項目が一つも無い場面）にだけその一覧を作るのに使われる。既に保存した場面では、その場面の系统の一覧に項目を
// 足さない限り扩展系统は動かない。各段は世界の持ち主のスレッドで順に呼ばれる。
class IExtensionSystem {
public:
    virtual ~IExtensionSystem() = default;

    virtual void OnWorldAttached(WorldView&) {}
    virtual void OnWorldDetached(WorldView&) {}
    virtual void PreUpdate(WorldView&, const FrameContext&) {}
    virtual void PreFixedUpdate(WorldView&, const FrameContext&) {}
    virtual void FixedUpdate(WorldView&, const FrameContext&) {}
    virtual void PostFixedUpdate(WorldView&, const FrameContext&) {}
    virtual void Update(WorldView&, const FrameContext&) {}
    virtual void LateUpdate(WorldView&, const FrameContext&) {}
    virtual void PreRender(WorldView&, const FrameContext&) {}
    virtual void Render(WorldView&, const FrameContext&) {}
    virtual void PostRender(WorldView&, const FrameContext&) {}
};

} // namespace HIKARI
