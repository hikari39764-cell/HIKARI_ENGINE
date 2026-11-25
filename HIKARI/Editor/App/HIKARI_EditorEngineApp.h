#pragma once

#include <memory>
#include <string>
#include <vector>

#include "Editor/Controllers/DocumentScene/HIKARI_DocumentSceneEditorController.h"
#include "Editor/Play/HIKARI_EditorPlaySession.h"
#include "Editor/Project/HIKARI_GameProjectEditorModuleLibrary.h"
#include "Editor/Project/HIKARI_GameProjectEditorWorkspaceHost.h"
#include "Editor/Project/HIKARI_GameProjectHotReload.h"
#include "Editor/Projects/HIKARI_EditorProjectSession.h"
#include "Runtime/App/HIKARI_IHostApplication.h"
#include "Runtime/App/HIKARI_RuntimeEngineApp.h"

namespace HIKARI::EDITOR {

class EditorEngineApp final : public RUNTIME::IHostApplication {
public:
    EditorEngineApp() = default;

    bool Initialize() override;
    void Update(float deltaTime) override;
    void Render() override;
    void RenderHostUi() override;
    const IScene* GetCurrentScene() const override { return runtimeApp_.GetCurrentScene(); }
    void UpdateHostSessions() override;
    void RequestHostStop() override;
    bool IsWindowedHostSessionRunning() const override;
    bool IsHostTransitioning() const override;
    bool ShouldExitHost() const override;
    void Shutdown() override;

private:
    // displayName は挿件包の清単の名前。項目自身のコードのモジュールは空。
    bool RegisterEditorModule(GameProjectEditorModuleLibrary& module, std::string_view displayName,
                              std::string& outMessage);
    // 項目自身の編集器 DLL の熱い再読込：作業区・窓・工具・操作の登録とモジュールの撤销の記録を全部外し、DLL を
    // 読み直して、起動の時と同じ順（項目、挿件包）で登録し直す。作業区の文書が未保存なら断る。
    bool ReloadProjectEditorModule(std::string& outMessage);

    RUNTIME::RuntimeEngineApp runtimeApp_;
    DocumentSceneEditorController documentSceneEditorController_{};
    EditorPlaySession editorPlaySession_{};
    EditorProjectSessionController projectSession_{};
    GameProjectEditorModuleLibrary gameProjectEditorModule_{};
    // 項目に入れた追加モジュールの編集器 DLL と、その清単の名前。依存が先の順。
    std::vector<std::unique_ptr<GameProjectEditorModuleLibrary>> installedEditorModules_{};
    std::vector<std::string> installedEditorModuleNames_{};
    GameProjectEditorWorkspaceHost gameProjectWorkspaceHost_{};
    GameProjectHotReload hotReload_{runtimeApp_, editorPlaySession_, gameProjectEditorModule_,
                                    [this](std::string& outMessage) { return ReloadProjectEditorModule(outMessage); }};
};

} // namespace HIKARI::EDITOR
