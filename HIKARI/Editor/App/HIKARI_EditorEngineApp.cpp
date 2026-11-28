#include "Editor/App/HIKARI_EditorEngineApp.h"

#include <string>
#include <utility>

#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_TimeService.h"
#include "Core/Text/HIKARI_OwnedText.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Project/HIKARI_ProjectContext.h"
#include "Runtime/Presentation/HIKARI_GamePresentationService.h"
#include "Runtime/Services/HIKARI_RuntimeServices.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"

namespace HIKARI::EDITOR {
namespace {

void LoadOwnedTexts(std::string_view owner, const std::filesystem::path& directory) {
    std::string error{};
    if (!TEXT::LoadOwnedTexts(owner, directory, error)) {
        HIKARI_LOG_ERROR("[Text] " + std::string(owner) + ": " + error);
    }
}

} // namespace

bool EditorEngineApp::Initialize() {
    documentSceneEditorController_.SetProjectWorkspaceHost(&gameProjectWorkspaceHost_);
    if (!runtimeApp_.Initialize()) {
        return false;
    }
    if (HasRuntimeCommandLineFlag(L"--play-on-start")) {
        if (HasRuntimeCommandLineFlag(L"--headless-render"))
            editorPlaySession_.RequestEmbeddedStart();
        else
            editorPlaySession_.RequestWindowedStart();
    }

    std::string moduleMessage{};
    if (!gameProjectEditorModule_.LoadForLaunch(moduleMessage)) {
        HIKARI_LOG_ERROR("[GameProjectEditor] " + moduleMessage);
        gameProjectWorkspaceHost_.ReportModuleFailure(std::move(moduleMessage));
        gameProjectEditorModule_.Reset();
    } else if (gameProjectEditorModule_.IsLoaded() &&
               !RegisterEditorModule(gameProjectEditorModule_, {}, moduleMessage)) {
        HIKARI_LOG_ERROR("[GameProjectEditor] " + moduleMessage);
        gameProjectWorkspaceHost_.ReportModuleFailure(std::move(moduleMessage));
        gameProjectEditorModule_.Reset();
    }
    // 界面の文字表：項目の ProjectSettings/Text と、各モジュールの包の Text（清単の editorDirectories）。
    TEXT::ClearOwnedTexts();
    LoadOwnedTexts(TEXT::kProjectTextOwner, GetProjectContext().GetRoot() / "ProjectSettings" / "Text");
    for (InstalledModuleStatus& status : runtimeApp_.GetInstalledModules()) {
        if (status.runtimeLoaded) {
            LoadOwnedTexts(status.manifest.id, status.manifest.directory / "Text");
        }
        if (!status.runtimeLoaded || status.manifest.editorLibrary.empty()) {
            continue;
        }
        auto library = std::make_unique<GameProjectEditorModuleLibrary>();
        std::string message{};
        if (!library->Load(status.manifest.directory / status.manifest.editorLibrary, message) ||
            !RegisterEditorModule(*library, status.manifest.name, message)) {
            status.error = message;
            HIKARI_LOG_ERROR("[ProjectModules] " + status.manifest.id + " editor: " + message);
            gameProjectWorkspaceHost_.ReportModuleFailure(std::move(message));
            continue;
        }
        status.editorLoaded = true;
        installedEditorModules_.push_back(std::move(library));
        installedEditorModuleNames_.push_back(status.manifest.name);
    }
    if (const auto workspace = ReadRuntimeCommandLinePath(L"--open-workspace"))
        gameProjectWorkspaceHost_.RequestWorkspace(TEXT::PathToUtf8(*workspace));
    hotReload_.RegisterOperations(documentSceneEditorController_.Operations());
    return true;
}

bool EditorEngineApp::ReloadProjectEditorModule(std::string& outMessage) {
    if (!gameProjectEditorModule_.IsHotReloadable()) {
        outMessage = "the project Editor companion is not loaded from a hot-reload copy";
        return false;
    }
    if (gameProjectWorkspaceHost_.HasUnsavedChanges()) {
        outMessage = "save the project workspace documents before the Editor companion is reloaded";
        return false;
    }
    // 作業区・窓・工具・操作・場面の聞き手は DLL の物を指し、撤销の記録は DLL の物を持つ。全部外してから DLL を替える。
    documentSceneEditorController_.DiscardModuleUndoEntries();
    gameProjectWorkspaceHost_.Shutdown();
    std::string reloadMessage{};
    const bool reloaded = gameProjectEditorModule_.ReloadFromSource(reloadMessage);

    // 新しい DLL（読めなければ読み直した前の DLL）と挿件包の DLL を、起動の時と同じ順で登録し直す。
    std::string registerMessage{};
    if (gameProjectEditorModule_.IsLoaded() && !RegisterEditorModule(gameProjectEditorModule_, {}, registerMessage)) {
        gameProjectWorkspaceHost_.ReportModuleFailure(registerMessage);
    }
    for (size_t index = 0u; index < installedEditorModules_.size(); ++index) {
        std::string message{};
        if (!RegisterEditorModule(*installedEditorModules_[index], installedEditorModuleNames_[index], message)) {
            HIKARI_LOG_ERROR("[ProjectModules] " + std::string(installedEditorModules_[index]->GetModuleId()) +
                             " editor: " + message);
            gameProjectWorkspaceHost_.ReportModuleFailure(message);
            registerMessage = registerMessage.empty() ? message : registerMessage;
        }
    }
    if (!reloaded) {
        outMessage = std::move(reloadMessage);
        return false;
    }
    if (!registerMessage.empty()) {
        outMessage = "the Editor companion was reloaded but could not be registered again: " + registerMessage;
        return false;
    }
    return true;
}

bool EditorEngineApp::RegisterEditorModule(GameProjectEditorModuleLibrary& module, std::string_view displayName,
                                           std::string& outMessage) {
    const std::string projectRootUtf8 = TEXT::PathToUtf8(GetProjectContext().GetRoot());
    if (projectRootUtf8.empty()) {
        outMessage = "Project root is unavailable for the requested Editor companion.";
        return false;
    }
    if (!gameProjectWorkspaceHost_.RegisterModule(module, displayName, projectRootUtf8,
                                                  documentSceneEditorController_.Operations(), outMessage)) {
        return false;
    }
    HIKARI_LOG_INFO("[GameProjectEditor] composed module=" + std::string(module.GetModuleId()) +
                    " workspaces=" + std::to_string(module.GetWorkspaceCount()));
    return true;
}

void EditorEngineApp::Update(float deltaTime) { runtimeApp_.Update(deltaTime); }

void EditorEngineApp::Render() { runtimeApp_.Render(); }

void EditorEngineApp::RenderHostUi() {
    if (!SERVICES::IsEditorHost() || !SERVICES::IsEditorUIEnabled()) {
        return;
    }

    if (auto* documentScene = dynamic_cast<DocumentSceneBase*>(runtimeApp_.GetCurrentScene())) {
        // 新窗口 Play の間は編集器の窓が隠れていて、ゲームの窓に重ねる開発用の画面だけを描く。
        if (SERVICES::IsInProcessGamePresentationActive())
            documentSceneEditorController_.DrawPlayWindowOverlay(*documentScene);
        else
            documentSceneEditorController_.Draw(*documentScene, editorPlaySession_, projectSession_);
    }
}

void EditorEngineApp::UpdateHostSessions() {
    // 項目モジュールの差し替えはフレームの外（ここ）で行う。Play を止める要求は直後の Play の更新で処理される。
    hotReload_.Update();
    if (auto* documentScene = dynamic_cast<DocumentSceneBase*>(runtimeApp_.GetCurrentScene())) {
        if (SERVICES::ConsumeRuntimeSessionEndRequest()) {
            editorPlaySession_.RequestStop(PlayStopReason::WindowClose);
        }
        editorPlaySession_.Update(*documentScene);
    }
    documentSceneEditorController_.UpdatePlayWindowOverlay(editorPlaySession_);
    documentSceneEditorController_.TickHeadlessSession();
}

void EditorEngineApp::RequestHostStop() { editorPlaySession_.RequestStop(PlayStopReason::Escape); }

bool EditorEngineApp::IsWindowedHostSessionRunning() const { return editorPlaySession_.IsWindowedRunning(); }

bool EditorEngineApp::IsHostTransitioning() const { return editorPlaySession_.IsTransitioning(); }

bool EditorEngineApp::ShouldExitHost() const {
    return projectSession_.ShouldExitHost() || runtimeApp_.ShouldExitHost() ||
           documentSceneEditorController_.HeadlessSessionExitRequested();
}

void EditorEngineApp::Shutdown() {
    hotReload_.Shutdown();
    documentSceneEditorController_.DiscardModuleUndoEntries();
    gameProjectWorkspaceHost_.Shutdown();
    while (!installedEditorModules_.empty()) {
        installedEditorModules_.pop_back();
    }
    gameProjectEditorModule_.Reset();
    editorPlaySession_.Shutdown(dynamic_cast<DocumentSceneBase*>(runtimeApp_.GetCurrentScene()));
    // 场景は runtimeApp_ が壊すので、その前に编辑器の文書の会話を閉じる（镜头演出の预览が场景を使う）。
    documentSceneEditorController_.Shutdown();
    runtimeApp_.Shutdown();
}

} // namespace HIKARI::EDITOR
