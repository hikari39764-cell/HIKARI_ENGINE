#pragma once

#include <chrono>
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
// 物体轨はその時刻の姿勢を世界へ一時的に書くが、その姿勢が存在するのは「編集器の画面と操作が済んだ後（EndUiFrame）→
// 次のフレームの画面と操作が始まる前（BeginUiFrame）」の間だけ。次のフレームの更新と描画（この視点を描くフレーム）はそれを見て、
// 画面（変換ハンドル）と智能体の操作は見ない。場面文書・人の相機・人の時間轴には触れない。
// 提示の特效・文字・音は描かない（回執の coverage に書く）。
class SequenceFramePreview final : public EditorDocumentPreview {
public:
    // lightingBakeRunning：照明の焼き込みが走っているか（編集器の本体が焼き込みの持ち主なので、そこから渡す）。
    SequenceFramePreview(const CinematicsWorkspaceController& controller, std::function<DocumentSceneBase*()> scene,
                         std::function<bool()> lightingBakeRunning);
    ~SequenceFramePreview() override;

    bool SupportsOption(std::string_view option) const override {
        return option == "times" || option == "contactSheet";
    }
    // 時刻を登録するだけ（姿勢は書かない）。
    EditorOperationResult Start(DocumentSceneBase& scene, const nlohmann::json& parameters) override;
    // 描画が済んだか（出力の版が進んだか）の判定と、画像の読み戻し・次の時刻への進行。
    void Tick(DocumentSceneBase& scene) override;
    void BeginUiFrame() override;
    void EndUiFrame(DocumentSceneBase& scene) override;
    EditorOperationResult Poll() override;
    void Cancel() override;
    bool IsPending() const noexcept override { return state_ != State::Idle; }

private:
    enum class State : uint8_t { Idle, Capturing, Finished };
    enum class PoseWrite : uint8_t { Written, Occupied, Rejected };

    PoseWrite WritePose(float time);
    EditorOperationResult SubmitTime(DocumentSceneBase& scene, float time, std::string_view skipped);
    // 出した要求を取り下げる（姿勢を持てない間は、姿勢なしの絵を撮らないように）。waiting は回執に載せる待ちの理由。
    void Retract(std::string_view waiting);
    EditorOperationResult Pending() const;
    EditorOperationResult BuildResult() const;
    nlohmann::json DescribeObjectTracks(const World& world, std::string_view skipped) const;
    nlohmann::json DescribeAudioCues(float seconds) const;
    bool SameScene() const;
    void ReleasePose();
    void Finish(EditorOperationResult result);

    const CinematicsWorkspaceController& controller_;
    std::function<DocumentSceneBase*()> currentScene_;
    std::function<bool()> lightingBakeRunning_;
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

    // 物体轨を世界へ書く再生器（物体轨の駆動器だけを載せる）。書く物体轨が無い、または受け付けられない時は空。
    std::unique_ptr<SEQUENCER::SequencePlaybackService> objectPlayback_{};
    SEQUENCER::SequencePlaybackHandle objectHandle_{};
    bool keyed_ = false;
    std::string objectRejection_{};
    bool objectSkippedAny_ = false;
    DocumentSceneBase* scene_ = nullptr;

    // いまの時刻の進み。提出（姿勢を書いて要求を出した）→ 描画（出力の版が進んだ）→ 画像の読み戻し。
    bool submitted_ = false;
    bool submittedWithPose_ = false;
    bool drawn_ = false;
    uint64_t submittedRevision_ = 0;
    std::chrono::steady_clock::time_point submittedAt_{};
    std::string_view waiting_{};
};
} // namespace HIKARI::EDITOR
