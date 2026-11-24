#pragma once
#include <functional>
namespace HIKARI {
class DocumentSceneBase;
}
namespace HIKARI::EDITOR {
class EditorAuthoringSessionHost;
class EditorWorkspaceHost;
void RegisterVfxAuthoringSessions(EditorAuthoringSessionHost& host, EditorWorkspaceHost& workspaceHost,
                                  std::function<DocumentSceneBase*()> scene);
// lightingBakeRunning：照明の焼き込みが走っているか（演出の後台プレビューが、焼き込みの間は物体姿勢を書かずに待つ）。
void RegisterDocumentAuthoringSessions(EditorAuthoringSessionHost& host, EditorWorkspaceHost& workspaceHost,
                                       std::function<DocumentSceneBase*()> scene,
                                       std::function<bool()> lightingBakeRunning);
void RegisterMaterialAuthoringSessions(EditorAuthoringSessionHost& host, EditorWorkspaceHost& workspaceHost,
                                       std::function<DocumentSceneBase*()> scene);
} // namespace HIKARI::EDITOR
