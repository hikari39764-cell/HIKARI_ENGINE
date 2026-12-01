#include "Editor/Workspaces/Cinematics/HIKARI_SequenceEventCatalog.h"

#include <chrono>
#include <cstdio>

#include <json.hpp>

#include "Core/Serialization/Json/HIKARI_JsonFile.h"

namespace HIKARI::EDITOR {
namespace {
// "#RRGGBB" か "#RRGGBBAA" を ImGui の色（ABGR）へ。読めなければ 0。
uint32_t ParseColor(const std::string& text) {
    if (text.size() != 7u && text.size() != 9u)
        return 0u;
    if (text[0] != '#')
        return 0u;
    unsigned value = 0u;
    for (size_t i = 1; i < text.size(); ++i) {
        const char c = text[i];
        unsigned digit = 0u;
        if (c >= '0' && c <= '9')
            digit = static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f')
            digit = static_cast<unsigned>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            digit = static_cast<unsigned>(c - 'A' + 10);
        else
            return 0u;
        value = value * 16u + digit;
    }
    const unsigned alpha = text.size() == 9u ? (value & 0xFFu) : 0xFFu;
    const unsigned rgb = text.size() == 9u ? (value >> 8u) : value;
    const unsigned r = (rgb >> 16u) & 0xFFu, g = (rgb >> 8u) & 0xFFu, b = rgb & 0xFFu;
    return (alpha << 24u) | (b << 16u) | (g << 8u) | r;
}

double NowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

void SequenceEventCatalog::Refresh(const std::filesystem::path& projectRoot) {
    const std::filesystem::path path =
        projectRoot.empty() ? std::filesystem::path{} : projectRoot / "ProjectSettings" / "SequenceEventCatalog.json";
    const double now = NowSeconds();
    if (path == path_ && now < nextCheck_)
        return;
    nextCheck_ = now + 1.0;
    std::error_code ec;
    const bool exists = !path.empty() && std::filesystem::is_regular_file(path, ec);
    const auto stamp = exists ? std::filesystem::last_write_time(path, ec) : std::filesystem::file_time_type{};
    if (path == path_ && exists == exists_ && stamp == stamp_)
        return;
    path_ = path;
    exists_ = exists;
    stamp_ = stamp;
    entries_.clear();
    error_.clear();
    if (!exists)
        return;
    nlohmann::json root;
    std::string message;
    if (!::HIKARI::SERIALIZATION::JSON::ReadJsonFile(path, root, &message)) {
        error_ = "SequenceEventCatalog.json: " + message;
        return;
    }
    const auto events = root.is_object() ? root.find("events") : root.end();
    if (!root.is_object() || events == root.end() || !events->is_array()) {
        error_ = "SequenceEventCatalog.json: \"events\" array is missing";
        return;
    }
    for (const auto& node : *events) {
        if (!node.is_object())
            continue;
        SequenceEventCatalogEntry entry;
        entry.name = node.value("name", std::string{});
        entry.prefix = node.value("prefix", std::string{});
        if (entry.name.empty() == entry.prefix.empty()) {
            error_ = "SequenceEventCatalog.json: each event needs exactly one of name / prefix";
            continue;
        }
        entry.label = node.value("label", std::string{});
        entry.description = node.value("description", std::string{});
        entry.color = ParseColor(node.value("color", std::string{}));
        entry.previewInEditor = node.value("preview", std::string("none")) == "game";
        entries_.push_back(std::move(entry));
    }
}

const SequenceEventCatalogEntry* SequenceEventCatalog::Find(std::string_view name) const noexcept {
    for (const auto& entry : entries_)
        if (!entry.name.empty() && entry.name == name)
            return &entry;
    const SequenceEventCatalogEntry* best = nullptr;
    for (const auto& entry : entries_)
        if (!entry.prefix.empty() && name.starts_with(entry.prefix) &&
            (best == nullptr || entry.prefix.size() > best->prefix.size()))
            best = &entry;
    return best;
}

bool SequenceEventCatalog::IsRuntimeOnly(std::string_view name) const noexcept {
    const auto* entry = Find(name);
    return entry == nullptr || !entry->previewInEditor;
}

std::string SequenceEventCatalog::DisplayLabel(std::string_view name) const {
    const auto* entry = Find(name);
    if (entry == nullptr || entry->label.empty())
        return std::string(name);
    // 接頭辞の登記は、残りの部分を添えて見分けられるようにする（Anim.Shift_Fire → 动作 Shift_Fire）。
    if (!entry->prefix.empty() && name.size() > entry->prefix.size())
        return entry->label + " " + std::string(name.substr(entry->prefix.size()));
    return entry->label;
}
} // namespace HIKARI::EDITOR
