#include "Editor/Settings/HIKARI_EditorPreferences.h"
#include "Core/HIKARI_Logger.h"
#include "Core/Text/HIKARI_AsciiCase.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"
#include <Windows.h>
#include <ShlObj.h>
#include <algorithm>
#include <cmath>
#include <fstream>

namespace HIKARI::EDITOR {
namespace {
// 覚えられる项目の数。溢れたら古い方から捨てる。
constexpr size_t kMaximumAutoApproveProjects = 64u;

// 記憶リストの正規化：空と重複を捨て、溢れたら古い方から捨てる。
std::vector<std::string> NormalizeProjects(std::vector<std::string> source) {
    std::vector<std::string> projects;
    for (std::string& project : source)
        if (!project.empty() && std::find(projects.begin(), projects.end(), project) == projects.end())
            projects.push_back(std::move(project));
    if (projects.size() > kMaximumAutoApproveProjects)
        projects.erase(projects.begin(), projects.end() - static_cast<std::ptrdiff_t>(kMaximumAutoApproveProjects));
    return projects;
}
// 設定ファイルの autoApproveProjects（無い・配列でない・文字列でない項は空として扱う）。
std::vector<std::string> ReadProjects(const nlohmann::json& source) {
    std::vector<std::string> projects;
    if (!source.is_object())
        return projects;
    const auto found = source.find("autoApproveProjects");
    if (found != source.end() && found->is_array())
        for (const auto& project : *found)
            if (project.is_string())
                projects.push_back(project.get<std::string>());
    return projects;
}
bool Contains(const std::vector<std::string>& list, const std::string& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}

EditorPreferences Normalize(EditorPreferences value) {
    if (static_cast<unsigned>(value.language) >= 3)
        value.language = TEXT::Language::English;
    value.uiScale = std::isfinite(value.uiScale) ? std::clamp(value.uiScale, 0.8f, 1.75f) : 1.0f;
    value.sidebarWidth = std::isfinite(value.sidebarWidth) ? std::clamp(value.sidebarWidth, 260.0f, 680.0f) : 340.0f;
    value.logCapacity = std::clamp(value.logCapacity, 200, 20000);
    value.autoApproveProjects = NormalizeProjects(std::move(value.autoApproveProjects));
    return value;
}
void Apply(const EditorPreferences& value) {
    TEXT::SetLocalizationLanguage(value.language);
    CORE::SetLogHistoryCapacity(static_cast<size_t>(value.logCapacity));
}
EditorPreferencesStore& Store() {
    // 無頭の描画（自動の截图・計測）は利用者の設定を読まず書かない（imgui.ini と同じ）。読むと横栏の幅や頁が
    // 利用者の最後の操作で変わり、同じ指定でも画面がずれる。
    static EditorPreferencesStore store(
        HasRuntimeCommandLineFlag(L"--headless-render") ? std::filesystem::path{} : EditorUserSettingsDirectory());
    static const bool applied = [&] {
        Apply(store.Get());
        return true;
    }();
    (void)applied;
    return store;
}
} // namespace

EditorPreferencesStore::EditorPreferencesStore(std::filesystem::path directory) : directory_(std::move(directory)) {
    if (directory_.empty())
        return;
    try {
        std::ifstream input(directory_ / "preferences.json");
        if (input) {
            input >> source_;
            const auto language = source_.value("language", std::string("en"));
            value_.language = language == "zh"   ? TEXT::Language::Chinese
                              : language == "ja" ? TEXT::Language::Japanese
                                                 : TEXT::Language::English;
            value_.uiScale = source_.value("uiScale", 1.0f);
            value_.sidebarWidth = source_.value("sidebarWidth", 340.0f);
            value_.sidebarPage = source_.value("sidebarPage", std::string{});
            value_.projectParentDirectory = source_.value("projectParentDirectory", std::string{});
            value_.compact = source_.value("compact", false);
            value_.tooltips = source_.value("tooltips", true);
            value_.navigationLabels = source_.value("navigationLabels", false);
            value_.highContrast = source_.value("highContrast", false);
            value_.logCapacity = source_.value("logCapacity", 4000);
            value_.autoApproveProjects = ReadProjects(source_);
        }
    } catch (const std::exception& e) {
        error_ = e.what();
        value_ = {};
        source_ = nlohmann::json::object();
        HIKARI_LOG_WARN("[EditorPreferences] Cannot read preferences; using defaults.");
    }
    value_ = Normalize(value_);
}

std::filesystem::path EditorUserSettingsDirectory() {
    PWSTR directory = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &directory)))
        return {};
    const auto result = std::filesystem::path(directory) / "HIKARI" / "Editor";
    CoTaskMemFree(directory);
    return result;
}
const EditorPreferences& GetEditorPreferences() { return Store().Get(); }
const std::string& EditorPreferencesError() { return Store().Error(); }
std::string AutoApproveProjectKey(const std::filesystem::path& projectRoot) {
    if (projectRoot.empty())
        return {};
    std::error_code error;
    auto path = std::filesystem::weakly_canonical(projectRoot, error);
    if (error)
        path = std::filesystem::absolute(projectRoot, error);
    std::string key = TEXT::ToLowerAsciiCopy(TEXT::PathToUtf8(path.lexically_normal()));
    while (!key.empty() && key.back() == '/')
        key.pop_back();
    return key;
}
bool IsAutoApproveRemembered(const EditorPreferences& preferences, const std::filesystem::path& projectRoot) {
    const std::string key = AutoApproveProjectKey(projectRoot);
    return !key.empty() && std::find(preferences.autoApproveProjects.begin(), preferences.autoApproveProjects.end(),
                                     key) != preferences.autoApproveProjects.end();
}
EditorPreferences WithAutoApproveRemembered(EditorPreferences preferences, const std::filesystem::path& projectRoot,
                                            bool remembered) {
    const std::string key = AutoApproveProjectKey(projectRoot);
    if (key.empty())
        return preferences;
    auto& projects = preferences.autoApproveProjects;
    std::erase(projects, key);
    if (remembered)
        projects.push_back(key);
    return preferences;
}
bool SaveEditorPreferences(const EditorPreferences& preferences) {
    if (!Store().Save(preferences))
        return false;
    Apply(Store().Get());
    return true;
}

bool EditorPreferencesStore::Save(const EditorPreferences& preferences) {
    auto candidate = Normalize(preferences);
    if (directory_.empty()) {
        // 保存先が無い（無頭の描画）時はこの起動の間だけ持つ。
        value_ = candidate;
        error_.clear();
        return true;
    }
    std::filesystem::path temporary;
    try {
        std::filesystem::create_directories(directory_);
        const auto target = directory_ / "preferences.json";
        // 免審批の記憶は、別のエディタ（や Launcher）が先に書いた分を落とさないよう、この起動で読み書きした時点
        // （value_）との差だけを、保存の直前にディスクにある最新のリストへ当てる（取り消した記憶が書き戻されない）。
        // 読めない時は空として扱う。
        std::vector<std::string> remembered;
        if (std::ifstream input(target); input)
            remembered = ReadProjects(nlohmann::json::parse(input, nullptr, false));
        for (const std::string& project : value_.autoApproveProjects)
            if (!Contains(candidate.autoApproveProjects, project))
                std::erase(remembered, project);
        for (const std::string& project : candidate.autoApproveProjects)
            if (!Contains(value_.autoApproveProjects, project)) {
                std::erase(remembered, project);
                remembered.push_back(project);
            }
        auto data = source_;
        data["version"] = 1;
        data["language"] = candidate.language == TEXT::Language::Chinese    ? "zh"
                           : candidate.language == TEXT::Language::Japanese ? "ja"
                                                                            : "en";
        data["uiScale"] = candidate.uiScale;
        data["sidebarWidth"] = candidate.sidebarWidth;
        data["sidebarPage"] = candidate.sidebarPage;
        data["projectParentDirectory"] = candidate.projectParentDirectory;
        data["compact"] = candidate.compact;
        data["tooltips"] = candidate.tooltips;
        data["navigationLabels"] = candidate.navigationLabels;
        data["highContrast"] = candidate.highContrast;
        data["logCapacity"] = candidate.logCapacity;
        candidate.autoApproveProjects = NormalizeProjects(std::move(remembered));
        data["autoApproveProjects"] = candidate.autoApproveProjects;
        temporary = target;
        temporary += L".tmp." + std::to_wstring(GetCurrentProcessId());
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output << data.dump(2) << '\n';
            output.flush();
            if (!output)
                throw std::runtime_error("Cannot write editor preferences");
        }
        if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot replace editor preferences");
        value_ = candidate;
        source_ = std::move(data);
        error_.clear();
        return true;
    } catch (const std::exception& e) {
        error_ = e.what();
        if (!temporary.empty()) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
        }
        HIKARI_LOG_ERROR("[EditorPreferences] Cannot save editor preferences.");
        return false;
    }
}
} // namespace HIKARI::EDITOR
