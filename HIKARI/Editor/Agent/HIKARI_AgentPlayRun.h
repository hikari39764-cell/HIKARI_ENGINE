#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <json.hpp>

#include "Editor/Preview/HIKARI_ContactSheet.h"
#include "Input/Assets/HIKARI_InputTrack.h"
#include "Scene/Camera/HIKARI_ViewpointCamera.h"

namespace HIKARI::EDITOR::AGENT {

// play.run の一回分：Play が動くのを待ち、入力轨道を回し、ticks だけ锁步で進め、指定の tick で截图する。
// 場面控制器が毎フレーム進め、play.run.status が結果を返す。
struct AgentPlayRun {
    enum class Phase : uint8_t {
        WaitingForPlay,
        Running,
        Finishing,
        Done,
        Failed,
    };

    uint64_t id = 0;
    Phase phase = Phase::WaitingForPlay;
    uint32_t ticks = 0;
    std::optional<INPUT::InputTrack> input{};
    // 截图一枚：撮る tick と機位（nullopt はゲームの相机。整次の既定機位は読む時に各枚へ入れる）。
    // tick N の截图は N − 1 の時に頼む（次のフレームの呈現が記録する）ので、tick 0 は tick 1 と同じフレームになる。
    struct Capture {
        uint32_t tick = 0;
        std::optional<CAMERA::ViewCameraOverride> camera{};
        // この截图を記録するフレームの tick（0 は 1 と同じ）。
        uint32_t FrameTick() const { return tick > 1u ? tick : 1u; }
    };
    // tick の昇順（同じ tick は機位が同じものを一枚にまとめる）。
    std::vector<Capture> captureSchedule{};
    size_t nextCapture = 0;
    // 頼んだがまだ撮れていない截图（主画面は同じフレームに頼んだ分をまとめて撮る）。
    struct PendingCapture {
        uint64_t captureId = 0;
        uint32_t tick = 0;
        bool customCamera = false;
    };
    std::vector<PendingCapture> pendingCaptures{};
    // 主ビューへ最後に渡した指定機位（nullopt はゲームの相机）、その発行番号、機位が変わった次のフレームの番号
    // （結果の framesSinceCut）。実行を始めたフレームの番号は framesSinceCut の起点。
    std::optional<CAMERA::ViewCameraOverride> appliedCamera{};
    uint64_t viewOverrideRevision = 0;
    std::vector<uint64_t> cameraCutFrames{};
    uint64_t startFrame = 0;
    // contactSheet を頼まれた時の並べ方と、書いた結果（{path, width, ...} か {error}）。
    std::optional<ContactSheetLayout> contactSheet{};
    nlohmann::json contactSheetResult = nullptr;
    // 終わった時のゲーム層の診断（止まった部品・システム、型ごとの時間）。GameHost が無ければ null。
    nlohmann::json gameRuntime = nullptr;
    // actions：到 tick（開始からの tick）で実行する编辑器操作。tick の昇順（同じ tick は依頼の順）。
    struct Action {
        size_t index = 0; // 依頼の actions の何番目か（結果と problems で示す）
        uint32_t tick = 0;
        std::string operation{};
        nlohmann::json parameters = nlohmann::json::object();
    };
    std::vector<Action> actions{};
    size_t nextAction = 0;
    nlohmann::json actionResults = nlohmann::json::array();
    bool pauseAfter = true;
    // 開始時の固定歩長の完了数。
    uint64_t startTick = 0;
    // 開始時のログの通し番号。結果には以降の警告とエラーを付ける。
    uint64_t logSequenceAtStart = 0;
    // --agent-play-run の時だけ：起動してからこの回を始めるまでの警告とエラー（项目設定や运行时功能の解決、
    // 場面の読み込み）。結果ではこの回の分より前に並べる。
    nlohmann::json startupProblems = nlohmann::json::array();
    // startupProblems に入りきらず省いた件数（結果の problemsTruncated.startup）。
    size_t startupProblemsOmitted = 0;
    nlohmann::json captures = nlohmann::json::array();
    // 位置を記録する物体（trackObjects）。30 tick ごとと終点の世界位置を samples に残す。
    std::vector<uint64_t> trackObjects{};
    uint64_t nextSampleTick = 0;
    nlohmann::json samples = nlohmann::json::array();
    // perf：perfFrom から perfTo までの tick（锁步なので 1 tick が 1 フレーム）を性能捕獲で測る。perfTo が 0 なら測らない。
    // perfReport は捕獲を始めた時に作り、終わると摘要（始められなければ error）が入る。null の間は測っている途中。
    uint32_t perfFrom = 0;
    uint32_t perfTo = 0;
    std::shared_ptr<nlohmann::json> perfReport{};
    std::string error{};
};

} // namespace HIKARI::EDITOR::AGENT
