#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include <json.hpp>

#include "Runtime/Project/HIKARI_GameProjectModuleShadowCopy.h"

namespace HIKARI::RUNTIME {
class RuntimeEngineApp;
}

namespace HIKARI::EDITOR {

class EditorChildProcess;
class EditorOperationRegistry;
class EditorPlaySession;
class GameProjectEditorModuleLibrary;

// 編集器を開いたまま、項目のモジュール（ゲームの DLL と編集器の DLL）を構築し直して新しい code に差し替える。
// 差し替えの契機：原本の DLL の大きさ・時刻が変わって落ち着いた時（外の構築）、project.module.build が成功した時、
// project.module.reload。Play 中なら Play を止めて差し替え、終わったら Play を始め直す。
// 差し替えは毎フレームの Update（フレームの外）で行い、操作の中では予約するだけ。
class GameProjectHotReload final {
public:
    // 編集器の DLL を差し替える（作業区・窓・工具・操作の登録を外し、読み直して登録し直す）。持ち主が行う。
    using EditorModuleReloader = std::function<bool(std::string& outMessage)>;

    GameProjectHotReload(RUNTIME::RuntimeEngineApp& runtime, EditorPlaySession& play,
                         GameProjectEditorModuleLibrary& editorModule, EditorModuleReloader reloadEditorModule);
    ~GameProjectHotReload();

    GameProjectHotReload(const GameProjectHotReload&) = delete;
    GameProjectHotReload& operator=(const GameProjectHotReload&) = delete;

    // project.module.build・project.module.reload・project.module.status。
    void RegisterOperations(EditorOperationRegistry& registry);
    void Shutdown() noexcept;
    void Update();

    // force：原本が変わっていなくても読み直す（同じ DLL の読み直しで撤销と再登録を確かめる時など）。
    bool RequestReload(std::string reason, bool force, std::string& outMessage);
    bool StartBuild(bool reloadAfterBuild, std::string& outMessage);
    nlohmann::json Status() const;

private:
    enum class State : uint8_t {
        Idle,
        StoppingPlay,
        Reloading,
    };

    bool IsAvailable() const noexcept;
    void PollBuild();
    void WatchSources();
    void BeginReload();
    void PerformReload();
    void SetStatus(std::string text);

    RUNTIME::RuntimeEngineApp& runtime_;
    EditorPlaySession& play_;
    GameProjectEditorModuleLibrary& editorModule_;
    EditorModuleReloader reloadEditorModule_{};
    EditorOperationRegistry* registry_ = nullptr;
    uint64_t operationOwner_ = 0u;

    State state_ = State::Idle;
    bool reloadPending_ = false;
    bool forceReload_ = false;
    std::string reloadReason_{};
    // 差し替えのために止めた Play（終わったら同じ形で始め直す）。
    bool restartPlay_ = false;
    bool restartWindowed_ = false;
    std::chrono::steady_clock::time_point stopRequested_{};

    // 原本の見張り。変わった見分けが二回続けて同じなら落ち着いたとみなす。
    bool autoReload_ = true;
    std::chrono::steady_clock::time_point lastWatch_{};
    RUNTIME::GameProjectModuleFileSignature observedRuntime_{};
    RUNTIME::GameProjectModuleFileSignature observedEditor_{};
    // 最後に読もうとした原本（読めなかった同じ DLL を毎回読み直さない）。
    RUNTIME::GameProjectModuleFileSignature attemptedRuntime_{};
    RUNTIME::GameProjectModuleFileSignature attemptedEditor_{};

    std::unique_ptr<EditorChildProcess> build_{};
    std::filesystem::path buildLog_{};
    bool reloadAfterBuild_ = true;
    std::chrono::steady_clock::time_point buildStarted_{};

    std::string statusText_{};
    nlohmann::json lastBuild_ = nullptr;
    nlohmann::json lastReload_ = nullptr;
    uint32_t reloadCount_ = 0u;
};

} // namespace HIKARI::EDITOR
