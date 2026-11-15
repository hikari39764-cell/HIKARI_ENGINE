#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include "Core/Text/HIKARI_Localization.h"
#include <json.hpp>

namespace HIKARI::EDITOR {
// エディタ個人設定。プロジェクトとドキュメントの履歴には含めない。
struct EditorPreferences {
    TEXT::Language language = TEXT::Language::English;
    float uiScale = 1.0f;
    float sidebarWidth = 340.0f;
    std::string sidebarPage;
    std::string projectParentDirectory;
    bool compact = false;
    bool tooltips = true;
    bool navigationLabels = false;
    bool highContrast = false;
    int logCapacity = 4000;
    // 自動（無需批准）を覚えている项目の根目录（AutoApproveProjectKey の形）。人が设置の画面でだけ変える。
    // プロジェクトの中に置くと智能体が自分で免審批を入れられるので、利用者設定（项目の外）に持つ。
    std::vector<std::string> autoApproveProjects;
};
class EditorPreferencesStore {
public:
    explicit EditorPreferencesStore(std::filesystem::path directory);
    const EditorPreferences& Get() const noexcept { return value_; }
    const std::string& Error() const noexcept { return error_; }
    bool Save(const EditorPreferences& preferences);

private:
    std::filesystem::path directory_;
    EditorPreferences value_;
    nlohmann::json source_ = nlohmann::json::object();
    std::string error_;
};
std::filesystem::path EditorUserSettingsDirectory();
const EditorPreferences& GetEditorPreferences();
bool SaveEditorPreferences(const EditorPreferences& preferences);
const std::string& EditorPreferencesError();
// 项目根目录を設定に覚える時の形：絶対・正規化したパスの UTF-8（/ 区切り、ASCII を小文字、末尾の / なし）。
std::string AutoApproveProjectKey(const std::filesystem::path& projectRoot);
bool IsAutoApproveRemembered(const EditorPreferences& preferences, const std::filesystem::path& projectRoot);
// 記憶を入れ・外した設定の写しを返す（呼び出し側が SaveEditorPreferences する）。
EditorPreferences WithAutoApproveRemembered(EditorPreferences preferences, const std::filesystem::path& projectRoot,
                                            bool remembered);
} // namespace HIKARI::EDITOR
