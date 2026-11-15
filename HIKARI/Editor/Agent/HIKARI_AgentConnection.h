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

// 無頭の会話の作業フォルダーを消す（hikari session stop と、空闲で自分から終わった引擎が共用する）。名前が不正なら何もしない。
void RemoveHeadlessSessionFolder(const std::filesystem::path& libraryRoot, std::string_view session);

// 無頭の会話の進程の記録（<会話フォルダー>/process.json）。hikari session start が引擎を起こした直後に書く。桥が開く前
// （首回の取り込みは数分かかる）でも会話が動いていると分かり、同じ名前の二つ目を起こさず、止められる。
struct HeadlessSessionProcess {
    uint32_t processId = 0;
    // 進程の作成時刻（GetProcessTimes の FILETIME を 64 bit にしたもの）。進程番号の使い回しと見分ける。
    uint64_t creationTime = 0;
    // 起動した時の設定。動いている会話へ別の設定で start された時に、無視したと知らせるために残す。
    uint32_t idleMinutes = 0;
    bool projectQuality = false;
};
std::filesystem::path HeadlessSessionProcessPath(const std::filesystem::path& sessionFolder);
// 進程のハンドル（PROCESS_QUERY_LIMITED_INFORMATION 以上）から processId と creationTime を埋めた記録を作る。
std::optional<HeadlessSessionProcess> DescribeProcess(void* processHandle);
bool WriteHeadlessSessionProcess(const std::filesystem::path& sessionFolder, const HeadlessSessionProcess& process);
std::optional<HeadlessSessionProcess> ReadHeadlessSessionProcess(const std::filesystem::path& sessionFolder);
// 記録の進程が今も動いていれば、そのハンドル（access に SYNCHRONIZE と照会の権限を足して開く）。終わっている・番号が
// 別の進程に使い回されている時は nullptr。呼んだ側が CloseHandle する。
void* OpenHeadlessSessionProcess(const HeadlessSessionProcess& process, unsigned long access = 0);
// 名前付き排他の名前：Local\HIKARI.Session<用途>.<Library の正規形のハッシュ>.<会話の名前>。
std::wstring HeadlessSessionMutexName(const std::filesystem::path& libraryRoot, std::string_view session,
                                      std::wstring_view purpose);

// 同じ Library・同じ名前の無頭の会話の引擎を一つだけにする。引擎が起動の最初に取り、終わるまで握る（進程が消えれば解ける）。
class HeadlessSessionLock {
public:
    HeadlessSessionLock() = default;
    ~HeadlessSessionLock();
    HeadlessSessionLock(const HeadlessSessionLock&) = delete;
    HeadlessSessionLock& operator=(const HeadlessSessionLock&) = delete;
    // 他の引擎がもう握っていれば false。
    bool TryAcquire(const std::filesystem::path& libraryRoot, std::string_view session);
    bool Owns() const noexcept { return handle_ != nullptr; }

private:
    void* handle_ = nullptr;
};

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
