#include "Core/Text/HIKARI_Localization.h"
#include "HIKARI_GameRuntimePanel.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

#include "Editor/Selection/HIKARI_EditorSelection.h"
#include "Editor/Shell/HIKARI_EditorDockLayout.h"
#include "Runtime/Game/HIKARI_GameDiagnostics.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_RuntimeObjectHandle.h"
#include "Scene/HIKARI_World.h"

#include "imgui.h"

namespace HIKARI {
namespace {

using Json = nlohmann::json;

constexpr ImVec4 kStoppedColor{0.95f, 0.34f, 0.32f, 1.0f};
constexpr ImVec4 kDroppedColor{0.95f, 0.72f, 0.25f, 1.0f};

unsigned long long AsUnsigned(const Json& value) {
    return value.is_number_unsigned() ? static_cast<unsigned long long>(value.get<uint64_t>()) : 0ull;
}

std::string TextOf(const Json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

bool ContainsNoCase(const std::string& text, const char* needle) {
    const std::string_view wanted(needle);
    if (wanted.empty()) {
        return true;
    }
    return std::search(text.begin(), text.end(), wanted.begin(), wanted.end(), [](char left, char right) {
               return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right));
           }) != text.end();
}

// 物体の行を押した時：その物体が今も居れば選ぶ。居なければ何もしない（false）。
bool SelectRuntimeObject(World& world, EditorSelection& selection, uint64_t entity) {
    if (entity == 0u) {
        return false;
    }
    GameObject* object = world.FindObject(RuntimeObjectHandle::FromValue(entity));
    if (object == nullptr) {
        return false;
    }
    selection.SelectObject(world, object);
    return true;
}

void DrawStopped(const Json& runtime, World& world, EditorSelection& selection) {
    const Json& stopped = runtime.at("stopped");
    if (stopped.empty()) {
        ImGui::TextDisabled("%s", TEXT::Localize("editor.gameRuntime.stoppedNone").c_str());
        return;
    }
    ImGui::TextDisabled("%s", TEXT::Localize("editor.gameRuntime.stoppedHint").c_str());
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("GameRuntimeStopped", 5, flags)) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.object").c_str(), ImGuiTableColumnFlags_None, 1.0f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.component").c_str(), ImGuiTableColumnFlags_None,
                            1.4f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.callback").c_str(), ImGuiTableColumnFlags_None,
                            0.7f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.location").c_str(), ImGuiTableColumnFlags_None,
                            1.6f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.reason").c_str(), ImGuiTableColumnFlags_None, 2.0f);
    ImGui::TableHeadersRow();
    int rowIndex = 0;
    for (const Json& fault : stopped) {
        ImGui::TableNextRow();
        ImGui::PushID(rowIndex++);
        const uint64_t entity = fault.contains("entity") && fault.at("entity").is_number_unsigned()
                                    ? fault.at("entity").get<uint64_t>()
                                    : 0u;
        const bool isSystem = fault.value("system", false);
        const bool alive =
            !isSystem && entity != 0u && world.FindObject(RuntimeObjectHandle::FromValue(entity)) != nullptr;
        std::string objectText = TextOf(fault, "object");
        if (objectText.empty()) {
            objectText = TEXT::Localize("editor.gameRuntime.systemRow");
        }
        ImGui::TableSetColumnIndex(0);
        if (!alive) {
            ImGui::BeginDisabled();
        }
        if (ImGui::Selectable(objectText.c_str(), false, ImGuiSelectableFlags_SpanAllColumns) && alive) {
            (void)SelectRuntimeObject(world, selection, entity);
        }
        if (!alive) {
            ImGui::EndDisabled();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", alive ? TEXT::Localize("editor.gameRuntime.stoppedHint").c_str()
                                          : TEXT::Localize("editor.gameRuntime.objectGone").c_str());
        }
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(TextOf(fault, "owner").c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextUnformatted(TextOf(fault, "callback").c_str());
        ImGui::TableSetColumnIndex(3);
        ImGui::TextUnformatted(TextOf(fault, "location").c_str());
        if (const std::string function = TextOf(fault, "function"); !function.empty() && ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", function.c_str());
        }
        ImGui::TableSetColumnIndex(4);
        ImGui::TextColored(kStoppedColor, "%s", TextOf(fault, "reason").c_str());
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void DrawTimings(const Json& runtime) {
    const Json& timings = runtime.at("timings");
    if (timings.empty()) {
        ImGui::TextDisabled("%s", TEXT::Localize("editor.gameRuntime.timingsNone").c_str());
        return;
    }
    double total = 0.0;
    for (const Json& timing : timings) {
        total += timing.value("msPerFrame", 0.0);
    }
    ImGui::Text(TEXT::Localize("editor.gameRuntime.timingsTotal").c_str(), total);
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("GameRuntimeTimings", 3, flags)) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.type").c_str(), ImGuiTableColumnFlags_None, 3.0f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.msPerFrame").c_str(), ImGuiTableColumnFlags_None,
                            1.0f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.calls").c_str(), ImGuiTableColumnFlags_None, 1.0f);
    ImGui::TableHeadersRow();
    for (const Json& timing : timings) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(TextOf(timing, "type").c_str());
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%.3f", timing.value("msPerFrame", 0.0));
        ImGui::TableSetColumnIndex(2);
        ImGui::Text("%llu", AsUnsigned(timing.at("calls")));
    }
    ImGui::EndTable();
}

const char* ReasonKey(const std::string& reason) {
    if (reason == "deadTarget") {
        return "editor.gameRuntime.reason.deadTarget";
    }
    if (reason == "depthLimit") {
        return "editor.gameRuntime.reason.depthLimit";
    }
    if (reason == "frameLimit") {
        return "editor.gameRuntime.reason.frameLimit";
    }
    return "editor.gameRuntime.reason.typeMismatch";
}

void DrawEvents(const Json& runtime, std::array<char, 64>& filter) {
    const Json& totals = runtime.at("eventTotals");
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##GameRuntimeEventFilter", TEXT::Localize("editor.gameRuntime.eventFilter").c_str(),
                             filter.data(), filter.size());
    ImGui::SameLine();
    ImGui::TextDisabled(TEXT::Localize("editor.gameRuntime.eventTotals").c_str(), AsUnsigned(totals.at("logged")),
                        AsUnsigned(totals.at("delivered")),
                        AsUnsigned(totals.at("droppedDeadTarget")) + AsUnsigned(totals.at("droppedDepth")) +
                            AsUnsigned(totals.at("droppedOverflow")));
    const Json& events = runtime.at("events");
    if (events.empty()) {
        ImGui::TextDisabled("%s", TEXT::Localize("editor.gameRuntime.eventsNone").c_str());
        return;
    }
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("GameRuntimeEvents", 7, flags)) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.frame").c_str(), ImGuiTableColumnFlags_None, 0.6f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.round").c_str(), ImGuiTableColumnFlags_None, 0.4f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.type").c_str(), ImGuiTableColumnFlags_None, 2.0f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.from").c_str(), ImGuiTableColumnFlags_None, 1.3f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.to").c_str(), ImGuiTableColumnFlags_None, 1.3f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.received").c_str(), ImGuiTableColumnFlags_None,
                            0.8f);
    ImGui::TableSetupColumn(TEXT::Localize("editor.gameRuntime.col.result").c_str(), ImGuiTableColumnFlags_None, 1.4f);
    ImGui::TableHeadersRow();
    // 新しい物を上に。
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
        const Json& event = *it;
        const std::string type = TextOf(event, "type");
        if (!ContainsNoCase(type, filter.data())) {
            continue;
        }
        const bool dropped = TextOf(event, "outcome") == "dropped";
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::Text("%llu", AsUnsigned(event.at("frame")));
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%llu", AsUnsigned(event.at("round")));
        ImGui::TableSetColumnIndex(2);
        ImGui::TextUnformatted(type.c_str());
        ImGui::TableSetColumnIndex(3);
        const std::string from = TextOf(event, "from");
        ImGui::TextUnformatted(from.empty() ? "-" : from.c_str());
        ImGui::TableSetColumnIndex(4);
        const std::string to = TextOf(event, "to");
        if (TextOf(event, "toKind") == "broadcast") {
            ImGui::TextDisabled("%s", TEXT::Localize("editor.gameRuntime.broadcast").c_str());
        } else {
            ImGui::TextUnformatted(to.empty() ? "-" : to.c_str());
        }
        ImGui::TableSetColumnIndex(5);
        if (dropped) {
            ImGui::TextDisabled("-");
        } else {
            ImGui::Text("C%llu S%llu T%llu", AsUnsigned(event.at("components")), AsUnsigned(event.at("systems")),
                        AsUnsigned(event.at("tasks")));
        }
        ImGui::TableSetColumnIndex(6);
        if (dropped) {
            ImGui::TextColored(kDroppedColor, "%s", TEXT::Localize(ReasonKey(TextOf(event, "reason"))).c_str());
        } else {
            ImGui::TextUnformatted(TEXT::Localize("editor.gameRuntime.delivered").c_str());
        }
    }
    ImGui::EndTable();
}

} // namespace

void GameRuntimePanel::Draw(bool& open, bool revealRequested, World& world, bool playing, EditorSelection& selection) {
    if (!open) {
        return;
    }
    const std::string windowName = TEXT::LocalizeWindow("editor.gameRuntime.title", "Game Runtime");
    if (revealRequested) {
        EDITOR::RevealEditorWindow(windowName.c_str());
    }
    ImGui::SetNextWindowSize(ImVec2(760.0f, 420.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(windowName.c_str(), &open)) {
        ImGui::End();
        return;
    }
    const Json runtime = GAME::DescribeGameRuntime(world);
    if (!runtime.is_object()) {
        ImGui::TextDisabled("%s", TEXT::Localize("editor.gameRuntime.noData").c_str());
        ImGui::End();
        return;
    }
    if (playing) {
        ImGui::TextColored(ImVec4(0.28f, 0.82f, 0.45f, 1.0f), "%s",
                           TEXT::Localize("editor.gameRuntime.statusPlaying").c_str());
    } else {
        ImGui::TextDisabled("%s", TEXT::Localize("editor.gameRuntime.statusStopped").c_str());
    }
    ImGui::SameLine();
    ImGui::TextDisabled(TEXT::Localize("editor.gameRuntime.frames").c_str(), AsUnsigned(runtime.at("frames")));

    const size_t stoppedCount = runtime.at("stopped").size();
    if (ImGui::BeginTabBar("GameRuntimeTabs")) {
        const std::string stoppedLabel = TEXT::Localize("editor.gameRuntime.tab.stopped") + " (" +
                                         std::to_string(stoppedCount) + ")###gameRuntimeStopped";
        if (stoppedCount > 0u) {
            ImGui::PushStyleColor(ImGuiCol_Text, kStoppedColor);
        }
        const bool stoppedOpen = ImGui::BeginTabItem(stoppedLabel.c_str());
        if (stoppedCount > 0u) {
            ImGui::PopStyleColor();
        }
        if (stoppedOpen) {
            DrawStopped(runtime, world, selection);
            ImGui::EndTabItem();
        }
        const std::string timingsLabel = TEXT::Localize("editor.gameRuntime.tab.timings") + "###gameRuntimeTimings";
        if (ImGui::BeginTabItem(timingsLabel.c_str())) {
            DrawTimings(runtime);
            ImGui::EndTabItem();
        }
        const std::string eventsLabel = TEXT::Localize("editor.gameRuntime.tab.events") + "###gameRuntimeEvents";
        if (ImGui::BeginTabItem(eventsLabel.c_str())) {
            DrawEvents(runtime, eventFilter_);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

} // namespace HIKARI
