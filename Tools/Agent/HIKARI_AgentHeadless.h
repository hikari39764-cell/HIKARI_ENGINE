#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include <json.hpp>

// hikari headless：编辑器を起動していなくても、保存済みの開始場面で play.run を無頭で一回走らせる
// （play.background と同じ仕組み・同じ結果）。回帰の確認や、编辑器の外での自動テストに使う。
// hikari session：同じ「hikari.exe が無頭の引擎を起こす」仕組みで、本地桥を開いたまま常駐する無頭の编辑器（会話）を
// 起こし・止め・一覧する。
namespace HIKARI::AGENT_CLI {

struct HeadlessRunOptions {
    std::filesystem::path projectRoot{};
    // play.run の引数（ticks、track、captureAt、trackObjects、actions、perf）。
    nlohmann::json run = nlohmann::json::object();
    bool projectQuality = false;
    bool allowMissingModule = false;
};

// play.run.status と同じ {ok, code, message, data: {captures, tracked, problems, ...}} を返す。
nlohmann::json RunHeadless(const HeadlessRunOptions& options);

inline constexpr const char* kDefaultHeadlessSession = "agent";

struct HeadlessSessionOptions {
    std::filesystem::path projectRoot{};
    std::string session = kDefaultHeadlessSession;
    // 要求が来ない時間がこれだけ続いたら会話が自分で終わる（1〜1440 分）。
    uint32_t idleMinutes = 15u;
    bool projectQuality = false;
    bool allowMissingModule = false;
};

// 引擎の一括命令（窓もグラフィックスも使わず、結果を出して終わる）の結果。
struct EngineBatchOutcome {
    // 引擎の終了コード。引擎を起こせなかった・時間切れは 4。
    int exitCode = 4;
    // 引擎が標準出力へ出した文字（validate の診断 JSON）。
    std::string output{};
    // 標準エラー出力の文字、または引擎を起こせなかった理由。
    std::string message{};
};

// hikari validate：引擎の --validate-asset を起こして、target（ファイルまたはフォルダ）の診断 JSON を受ける。
// projectRoot が空でなければ --project も渡し、資産データベースを開いて貼図の色空間も検査させる。
// compile なら特効の材質の組み立てまで行う（--compile）。
// 終了コードは 0（エラー無し）、1（エラーあり）、2（読めない）、3（項目が開けない）。
EngineBatchOutcome RunVfxValidate(const std::filesystem::path& target, const std::filesystem::path& projectRoot,
                                  bool compile);
// hikari describe-vfx：引擎の --vfx-capabilities で能力一覧を outputFile に書かせる（成功は 0）。
EngineBatchOutcome RunVfxDescribe(const std::filesystem::path& outputFile);
// hikari describe-sequence：引擎の --sequence-format で演出の書式（cinematics.schema と同じ内容）を outputFile に書かせる。
EngineBatchOutcome RunSequenceDescribe(const std::filesystem::path& outputFile);
// hikari describe-postprocess：引擎の --post-capabilities で後処理の能力一覧を outputFile に書かせる。
EngineBatchOutcome RunPostDescribe(const std::filesystem::path& outputFile);
// hikari create-project：引擎の --create-project で項目を作る（Launcher の「新建项目」と同じ手続き。フォルダ名が項目名）。
// 成功は 0 で output に Project.hikari の場所、失敗は 2 で message に理由。
EngineBatchOutcome RunCreateProject(const std::filesystem::path& projectFolder);

// 無頭の会話を起こし、本地桥が応えるまで待つ（引擎の起動の猶予まで）。もう動いていれば二つ目は起こさず、起動中なら
// その就绪を待つ（data.alreadyRunning。別の --idle・画質で呼ばれたら data.note で無視したと知らせる）。
// {ok, code, message, data: {session, processId, connectionFile, idleMinutes, module, log}}。
nlohmann::json StartHeadlessSession(const HeadlessSessionOptions& options);
// 会話に editor.exit を頼み、終わらなければその進程を止める（桥がまだ無い起動中の会話は直ちに進程を止める）。
// 動いていなければ NOT_RUNNING（成功）。
nlohmann::json StopHeadlessSession(const std::filesystem::path& projectRoot, const std::string& session);
// {data: {sessions: [{session, processId, running, ready}]}}。running は進程が動いている、ready は桥が答える。
nlohmann::json ListHeadlessSessions(const std::filesystem::path& projectRoot);

} // namespace HIKARI::AGENT_CLI
