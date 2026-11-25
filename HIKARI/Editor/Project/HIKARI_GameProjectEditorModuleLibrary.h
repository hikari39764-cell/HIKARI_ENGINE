#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "HIKARI/Project/GameProjectEditorModuleApi.h"
#include "Runtime/Project/HIKARI_GameProjectModuleShadowCopy.h"

namespace HIKARI::EDITOR_PROJECT {

class IEditorDocumentService;
class IGameExportFiles;
class IEditorSceneServices;
class IEditorWorkspace;

} // namespace HIKARI::EDITOR_PROJECT

namespace HIKARI::EDITOR {

class EditorOperationRegistry;
class GameProjectEditorWorkspaceRegistry;

class GameProjectEditorModuleLibrary {
public:
    GameProjectEditorModuleLibrary() = default;
    ~GameProjectEditorModuleLibrary();

    GameProjectEditorModuleLibrary(const GameProjectEditorModuleLibrary&) = delete;
    GameProjectEditorModuleLibrary& operator=(const GameProjectEditorModuleLibrary&) = delete;

    // The Editor companion is optional. Absence of the explicit launch
    // argument succeeds without loading or probing a default DLL.
    bool LoadForLaunch(std::string& outMessage);
    // 項目に入れた追加モジュールの編集器 DLL を読む。
    bool Load(const std::filesystem::path& modulePath, std::string& outMessage);
    void Reset() noexcept;

    bool IsLoaded() const noexcept;
    std::string_view GetModuleId() const noexcept;
    size_t GetWorkspaceCount() const noexcept;
    EDITOR_PROJECT::IEditorWorkspace* GetWorkspace(size_t index) const noexcept;
    size_t GetViewportToolCount() const noexcept;
    EDITOR_PROJECT::IEditorViewportTool* GetViewportTool(size_t index) const noexcept;
    size_t GetPanelCount() const noexcept;
    EDITOR_PROJECT::IEditorPanel* GetPanel(size_t index) const noexcept;
    bool RegisterEditorOperations(EditorOperationRegistry& registry, uint64_t ownerToken,
                                  EDITOR_PROJECT::IEditorDocumentService* documents,
                                  EDITOR_PROJECT::IEditorSceneServices* sceneServices, std::string& outMessage,
                                  GameProjectEditorWorkspaceRegistry* commands = nullptr) const;
    // ゲームの書き出し：モジュールが包へ足すファイルを files へ申し出させる。モジュールの中で例外が出たら false。
    bool CollectGameExportFiles(EDITOR_PROJECT::IGameExportFiles& files) const noexcept;
    // 原本の DLL の場所（影の写しを読んでいても原本）。
    const std::filesystem::path& GetModulePath() const noexcept;

    // 項目自身の編集器 DLL（LoadForLaunch で読んだ物）は影の写しを読み、熱い再読込ができる。
    bool IsHotReloadable() const noexcept { return IsLoaded() && !shadowCopy_.empty(); }
    const RUNTIME::GameProjectModuleFileSignature& GetLoadedSourceSignature() const noexcept {
        return loadedSignature_;
    }
    RUNTIME::GameProjectModuleFileSignature ReadSourceSignature() const noexcept;
    // 原本を写し直して読み直す。呼ぶ側が作業区・窓・工具・操作の登録を先に外しておく。読めなければ前の写しを読み直す。
    bool ReloadFromSource(std::string& outMessage);

private:
    bool LoadResolved(const std::filesystem::path& source, bool allowInPlace, std::string& outMessage);
    bool LoadBinary(const std::filesystem::path& binary, std::string& outMessage);
    void Unload(bool keepShadowCopy) noexcept;

    void* libraryHandle_ = nullptr;
    const EDITOR_PROJECT::GameProjectEditorModuleApi* api_ = nullptr;
    void* instance_ = nullptr;
    std::filesystem::path modulePath_{};
    std::filesystem::path shadowCopy_{};
    RUNTIME::GameProjectModuleFileSignature loadedSignature_{};
    std::string moduleId_{};
    bool shadowCopyRequested_ = false;
};

} // namespace HIKARI::EDITOR
