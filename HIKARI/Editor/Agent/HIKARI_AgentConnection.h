#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// 編集器の本地桥へ外部の智能体（Claude Code、Codex、hikari.exe）がつなぐための接続情報。
// 編集器が <Library>/EditorAI/bridge.json に所有者だけが読める形で書き、hikari.exe が読む。
// 無頭の会話（hikari session start）の接続情報は <Library>/EditorAI/Sessions/<名前>/bridge.json に分けて置く。
// このファイルは編集器と hikari.exe の両方に入るので、エンジンの他の部分に依存しない。
namespace HIKARI::EDITOR::AGENT {

inline constexpr uint32_t kAgentProtocolVersion = 2u;

struct AgentConnection {
    uint32_t protocol = kAgentProtocolVersion;
    // 127.0.0.1 の待ち受けポート。
    uint16_t port = 0;
    std::string token{};
    uint32_t processId = 0;
    // UTF-8 のプロジェクトのルート。
    std::string projectRoot{};
};

// 無頭の会話（hikari session start が起こす、界面の無い編集器）の名前。フォルダー名になるので英数字と _ - だけ、1〜32 文字。
bool IsValidHeadlessSessionName(std::string_view name) noexcept;
// 無頭の会話の作業フォルダーの置き場：<Library>/EditorAI/Sessions。
std::filesystem::path HeadlessSessionsRoot(const std::filesystem::path& libraryRoot);
// 一つの会話の作業フォルダー（接続情報・起動設定・後台試玩の写し）。人の編集器のファイル（EditorAI 直下）と分ける。
std::filesystem::path HeadlessSessionFolder(const std::filesystem::path& libraryRoot, std::string_view session);

// session が空なら人の編集器の接続情報、名前ならその無頭の会話のもの。
std::filesystem::path AgentConnectionPath(const std::filesystem::path& libraryRoot, std::string_view session = {});
// プロジェクトの Library。場所は ProjectSettings/asset_pipeline.json の libraryRoot（無ければ Library）。
std::filesystem::path FindProjectLibraryRoot(const std::filesystem::path& projectRoot);
std::filesystem::path FindAgentConnectionPath(const std::filesystem::path& projectRoot, std::string_view session = {});

// 一時ファイルに書いてから置き換える。Windows では所有者だけが読み書きできる DACL を付ける。
bool WriteAgentConnection(const std::filesystem::path& path, const AgentConnection& connection, std::string& outError);
std::optional<AgentConnection> ReadAgentConnection(const std::filesystem::path& path, std::string& outError);
// processId が書いた接続情報だけを消す。別の編集器が上書きしていれば残す。
void RemoveAgentConnection(const std::filesystem::path& path, uint32_t processId);

} // namespace HIKARI::EDITOR::AGENT
