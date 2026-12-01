#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace HIKARI::EDITOR {
// 游戏提示登记：項目の ProjectSettings/SequenceEventCatalog.json。事件段の名前ごとに、時間轴での表示名・色・説明と、
// 編集器のプレビューで画が出るか（preview）を書く。文件が無ければ空の目録。編集器だけが読む（実行時は使わない）。
// {"events":[{"name":"Shift.Wall" か "prefix":"Anim.", "label":"火墙", "color":"#E06030", "description":"…",
//             "preview":"none"|"game"}]}
struct SequenceEventCatalogEntry {
    std::string name;   // 名前と完全に一致（prefix と排他）
    std::string prefix; // この接頭辞で始まる名前
    std::string label;
    std::string description;
    uint32_t color = 0; // ImGui の色（0 なら既定の色）
    // true: ゲームのコードが編集器のプレビューでも画を出す（"game"）。false: 実行時だけ（"none"）。
    bool previewInEditor = false;
};

class SequenceEventCatalog {
public:
    // 項目の根の文件を見て、変わっていれば読み直す（毎フレーム呼んでよい。文件の時刻は 1 秒ごとに見る）。
    void Refresh(const std::filesystem::path& projectRoot);
    bool Empty() const noexcept { return entries_.empty(); }
    const std::vector<SequenceEventCatalogEntry>& Entries() const noexcept { return entries_; }
    // 完全一致を先に、無ければ最も長い接頭辞。登記されていなければ null。
    const SequenceEventCatalogEntry* Find(std::string_view name) const noexcept;
    // 読めなかった時の理由（空なら問題なし）。
    const std::string& Error() const noexcept { return error_; }
    // name が実行時にしか画を出さない（目録で preview が none か、目録に無い）。
    bool IsRuntimeOnly(std::string_view name) const noexcept;
    std::string DisplayLabel(std::string_view name) const;

private:
    std::filesystem::path path_;
    std::filesystem::file_time_type stamp_{};
    bool exists_ = false;
    double nextCheck_ = 0.0;
    std::vector<SequenceEventCatalogEntry> entries_;
    std::string error_;
};
} // namespace HIKARI::EDITOR
