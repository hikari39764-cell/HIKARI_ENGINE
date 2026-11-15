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

// 無頭の会話を起こし、本地桥が応えるまで待つ。もう動いていれば何もしない（data.alreadyRunning）。
// {ok, code, message, data: {session, processId, connectionFile, idleMinutes, module, log}}。
nlohmann::json StartHeadlessSession(const HeadlessSessionOptions& options);
// 会話に editor.exit を頼み、終わらなければその進程を止める。動いていなければ NOT_RUNNING（成功）。
nlohmann::json StopHeadlessSession(const std::filesystem::path& projectRoot, const std::string& session);
// {data: {sessions: [{session, processId, running}]}}。
nlohmann::json ListHeadlessSessions(const std::filesystem::path& projectRoot);

} // namespace HIKARI::AGENT_CLI
