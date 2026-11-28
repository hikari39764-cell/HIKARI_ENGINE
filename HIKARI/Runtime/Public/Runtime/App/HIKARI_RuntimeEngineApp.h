#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "Project/HIKARI_ProjectModules.h"
#include "Runtime/App/HIKARI_IHostApplication.h"
#include "Runtime/Project/HIKARI_GameProjectModuleLibrary.h"
#include "Runtime/Project/HIKARI_GameProjectSessionRuntimeExtension.h"
#include "Scene/HIKARI_RuntimeSceneContext.h"
#include "Runtime/SceneSession/HIKARI_SceneManager.h"
#include "Runtime/SceneSession/HIKARI_SceneTransitionBus.h"

namespace HIKARI {
class DocumentSceneBase;
}

namespace HIKARI::RUNTIME {

// 項目モジュールの熱い再読込の結果（編集器の状態表示と問題一覧へ出す）。
struct GameProjectModuleReloadResult {
    bool success = false;
    std::string message{};
    // 場面の文書が使っているのに、新しい DLL に無くなった部品の型。文書には残し（占位）、実行時には作らない。
    std::vector<std::string> missingComponentTypes{};
    // 項目の部品の数と、その中で再読込の前後で保存される値（DescribeProperties）が同じだった数。
    size_t projectComponentsBefore = 0u;
    size_t projectComponentsAfter = 0u;
    size_t projectComponentsWithSameFields = 0u;
};

class RuntimeEngineApp final : public IHostApplication {
public:
    RuntimeEngineApp();

    bool Initialize() override;
    void Update(float deltaTime) override;
    void Render() override;
    void Shutdown() override;
    bool ShouldExitHost() const override;
    int GetExitCode() const override;

    IScene* GetCurrentScene();
    const IScene* GetCurrentScene() const override;
    std::vector<InstalledModuleStatus>& GetInstalledModules() noexcept { return installedModuleStatus_; }
    const GameProjectModuleLibrary& GetGameProjectModule() const noexcept { return gameProjectModule_; }
    // 編集器の熱い再読込：場面から項目モジュールの物を全部外し、DLL を写し直して読み、登記と World を文書から作り直す。
    // Play を止めてから呼ぶ（Play 中は断る）。
    GameProjectModuleReloadResult ReloadGameProjectModule();

private:
    bool ComposeInstalledModules(DocumentSceneBase& scene);

    GameProjectModuleLibrary gameProjectModule_{};
    // 依存が先の順。Shutdown で場景を壊した後、逆順に解放する。
    std::vector<std::unique_ptr<GameProjectModuleLibrary>> installedModules_{};
    std::vector<InstalledModuleStatus> installedModuleStatus_{};
    GameProjectSessionRuntimeExtension gameProjectSessionExtension_;
    SceneManager sceneManager_{};
    SceneTransitionBus sceneTransitionBus_;
    bool standaloneRuntimeEntryFailed_ = false;
};

} // namespace HIKARI::RUNTIME
