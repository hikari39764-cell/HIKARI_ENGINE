#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Editor/Authoring/HIKARI_EditorAuthoringPreview.h"
#include "Scene/HIKARI_CinematicSequence.h"
#include "Scene/Sequencer/Runtime/HIKARI_SequencePlaybackTypes.h"

namespace HIKARI {
class World;
namespace SEQUENCER {
class SequencePlaybackService;
}
} // namespace HIKARI

namespace HIKARI::EDITOR {
class CinematicsWorkspaceController;

// 演出の後台プレビュー。指定した時刻ごとに镜头・物体轨・画面効果を求め、離屏ビューへ一枚ずつ描いて撮る。
// 物体轨はその時刻の姿勢を世界へ一時的に書き、この視点の描画が済んだフレームで元へ戻す（場面文書・人の相機・
// 人の時間轴には触れない）。提示の特效・文字・音は描かない（回執の coverage に書く）。
class SequenceFramePreview final : public EditorDocumentPreview {
public:
    SequenceFramePreview(const CinematicsWorkspaceController& controller, std::function<DocumentSceneBase*()> scene);
    ~SequenceFramePreview() override;

    bool SupportsOption(std::string_view option) const override {
        return option == "times" || option == "contactSheet";
    }
    EditorOperationResult Start(DocumentSceneBase& scene, const nlohmann::json& parameters) override;
    void Tick(DocumentSceneBase& scene) override;
    EditorOperationResult Poll() override;
    void Cancel() override;
    bool IsPending() const noexcept override { return state_ != State::Idle; }

private:
    enum class State : uint8_t { Idle, Capturing, Finished };

    EditorOperationResult BeginTime(DocumentSceneBase& scene);
    EditorOperationResult Pending() const;
    EditorOperationResult BuildResult() const;
    nlohmann::json DescribeObjectTracks(const World& world) const;
    nlohmann::json DescribeAudioCues(float seconds) const;
    bool SceneUnchanged() const;
    void RestoreObjects();
    void Finish(EditorOperationResult result);

    const CinematicsWorkspaceController& controller_;
    std::function<DocumentSceneBase*()> currentScene_;
    EditorAuthoringPreview capture_;
    State state_ = State::Idle;
    EditorOperationResult result_{};

    // Start の時点の写し（撮影の途中で文書が編集されても同じ内容を撮り切る）。
    CinematicSequence sequence_{};
    CinematicSequence objectSequence_{};
    SEQUENCER::SequenceBindingContext bindings_{};
    AssetGuid assetGuid_{};
    uint64_t documentRevision_ = 0;
    uint64_t sceneRevision_ = 0;
    std::filesystem::path libraryRoot_{};
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    std::vector<float> times_{};
    std::optional<ContactSheetLayout> contactSheet_{};
    size_t index_ = 0;
    nlohmann::json frames_ = nlohmann::json::array();
    nlohmann::json images_ = nlohmann::json::array();

    // 物体轨を世界へ書く再生器（物体轨の駆動器だけを載せる）。書かない時は空で、理由を持つ。
    std::unique_ptr<SEQUENCER::SequencePlaybackService> objectPlayback_{};
    SEQUENCER::SequencePlaybackHandle objectHandle_{};
    std::string objectTrackSkipReason_{};
    DocumentSceneBase* scene_ = nullptr;
    uint64_t worldIdentity_ = 0;
    uint64_t appliedOutputRevision_ = 0;
    uint32_t appliedTicks_ = 0;
};
} // namespace HIKARI::EDITOR
