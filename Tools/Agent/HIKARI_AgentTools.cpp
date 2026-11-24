#include "HIKARI_AgentTools.h"

#include "HIKARI_AgentCompare.h"
#include "HIKARI_AgentHeadless.h"

#include <algorithm>
#include <chrono>

namespace HIKARI::AGENT_CLI {
namespace {

// 非同期の操作（截图・書き出し・構築）を待つ上限。超えたら pending の結果と poll をそのまま返す。
constexpr std::chrono::seconds kPollWait{30};

std::filesystem::path FromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

// 截图（data.images）と play.run の截图（data.captures）のパス。模型へ渡すのは kMaximumModelImages 枚まで。
std::vector<std::filesystem::path> CollectImages(const nlohmann::json& result) {
    std::vector<std::filesystem::path> images;
    if (!result.contains("data") || !result["data"].is_object())
        return images;
    for (const char* list : {"images", "captures"}) {
        const auto found = result["data"].find(list);
        if (found == result["data"].end() || !found->is_array())
            continue;
        for (const nlohmann::json& image : *found) {
            if (image.is_object() && image.contains("path") && image["path"].is_string())
                images.push_back(FromUtf8(image["path"].get<std::string>()));
        }
    }
    if (images.size() > kMaximumModelImages)
        images.resize(kMaximumModelImages);
    return images;
}

// play.run の接触表（data.contactSheet.path）。
std::optional<std::filesystem::path> FindContactSheet(const nlohmann::json& result) {
    if (!result.contains("data") || !result["data"].is_object())
        return std::nullopt;
    const auto sheet = result["data"].find("contactSheet");
    if (sheet == result["data"].end() || !sheet->is_object() || !sheet->contains("path") ||
        !(*sheet)["path"].is_string())
        return std::nullopt;
    return FromUtf8((*sheet)["path"].get<std::string>());
}

std::optional<AgentToolOutcome> Finish(std::optional<nlohmann::json> result, bool fullSizeImages = false) {
    if (!result)
        return std::nullopt;
    AgentToolOutcome outcome{};
    // 接触表があれば模型にはその一枚だけ渡す（コマの原图は結果のパスから読める）。
    if (const std::optional<std::filesystem::path> sheet = FindContactSheet(*result)) {
        outcome.images = {*sheet};
        outcome.imageLongSide = kContactSheetLongSide;
    } else {
        outcome.images = CollectImages(*result);
    }
    outcome.result = std::move(*result);
    outcome.fullSizeImages = fullSizeImages;
    return outcome;
}

std::optional<AgentToolOutcome> InvokeState(AgentClient& client, const nlohmann::json&, std::string& outError) {
    return Finish(client.Call("editor.state", nlohmann::json::object(), outError));
}

std::optional<AgentToolOutcome> InvokeSearch(AgentClient& client, const nlohmann::json& arguments,
                                             std::string& outError) {
    nlohmann::json parameters{{"keyword", arguments.value("keyword", std::string{})}};
    for (const char* key : {"workspace", "limit", "offset", "includeParameters"}) {
        if (arguments.contains(key))
            parameters[key] = arguments[key];
    }
    return Finish(client.Call("operations.search", parameters, outError));
}

std::optional<AgentToolOutcome> InvokeDescribe(AgentClient& client, const nlohmann::json& arguments,
                                               std::string& outError) {
    return Finish(
        client.Call("operations.describe", {{"operation", arguments.value("operation", std::string{})}}, outError));
}

std::optional<AgentToolOutcome> InvokeRun(AgentClient& client, const nlohmann::json& arguments, std::string& outError) {
    const nlohmann::json parameters = arguments.value("parameters", nlohmann::json::object());
    if (!parameters.is_object()) {
        outError = "parameters must be a JSON object";
        return std::nullopt;
    }
    return Finish(
        client.CallFollowingPoll(arguments.value("operation", std::string{}), parameters, kPollWait, outError),
        arguments.value("full", false));
}

std::optional<AgentToolOutcome> InvokeBatch(AgentClient& client, const nlohmann::json& arguments,
                                            std::string& outError) {
    nlohmann::json parameters{{"steps", arguments.value("steps", nlohmann::json{})}};
    if (arguments.contains("rollbackOnError"))
        parameters["rollbackOnError"] = arguments["rollbackOnError"];
    return Finish(client.Call("operations.batch", parameters, outError));
}

std::optional<AgentToolOutcome> InvokeCapture(AgentClient& client, const nlohmann::json& arguments,
                                              std::string& outError) {
    nlohmann::json parameters{{"source", arguments.value("source", std::string("auto"))}};
    if (arguments.contains("path"))
        parameters["path"] = arguments["path"];
    return Finish(client.CallFollowingPoll("capture.preview", parameters, kPollWait, outError),
                  arguments.value("full", false));
}

std::optional<AgentToolOutcome> InvokePlay(AgentClient& client, const nlohmann::json& arguments,
                                           std::string& outError) {
    const std::string action = arguments.value("action", std::string{});
    nlohmann::json parameters = nlohmann::json::object();
    for (const char* key : {"ticks", "track", "path", "captureAt", "captureEvery", "camera", "contactSheet",
                            "trackObjects", "actions", "perf", "pauseAfter"}) {
        if (arguments.contains(key))
            parameters[key] = arguments[key];
    }
    std::string operation = "play." + action;
    if (action == "background") {
        // 後ろの無頭の编辑器で play.run を一回。pauseAfter は使わない。
        parameters.erase("pauseAfter");
        if (arguments.contains("quality"))
            parameters["quality"] = arguments["quality"];
        // 引擎の起動と资产の読み込みに数十秒かかる。
        const auto wait = std::chrono::seconds(90 + arguments.value("ticks", 600) / 20);
        return Finish(client.CallFollowingPoll(operation, parameters, wait, outError), arguments.value("full", false));
    }
    if (action == "pause" || action == "resume") {
        operation = "play.pause";
        parameters = {{"paused", action == "pause"}};
    } else if (action == "input" && arguments.value("stop", false)) {
        parameters = {{"stop", true}};
    } else if (action != "start" && action != "stop" && action != "status" && action != "step" && action != "input" &&
               action != "run") {
        outError = "action must be background, start, stop, status, pause, resume, step, input or run";
        return std::nullopt;
    }
    // play.run は ticks に比例して待つ（锁步は 1 フレーム 1 tick）。
    const auto wait = action == "run" ? std::chrono::seconds(30 + arguments.value("ticks", 0) / 20) : kPollWait;
    return Finish(client.CallFollowingPoll(operation, parameters, wait, outError));
}

std::optional<AgentToolOutcome> InvokeLogs(AgentClient& client, const nlohmann::json& arguments,
                                           std::string& outError) {
    nlohmann::json parameters = nlohmann::json::object();
    for (const char* key : {"since", "minLevel", "contains", "limit"}) {
        if (arguments.contains(key))
            parameters[key] = arguments[key];
    }
    return Finish(client.Call("log.read", parameters, outError));
}

std::optional<AgentToolOutcome> InvokeSession(AgentClient& client, const nlohmann::json& arguments,
                                              std::string& outError) {
    const std::string action = arguments.value("action", std::string{});
    const std::filesystem::path& project = client.Options().projectRoot;
    const std::string session = arguments.value("session", std::string(kDefaultHeadlessSession));
    if (action == "start") {
        HeadlessSessionOptions options{};
        options.projectRoot = project;
        options.session = session;
        // 型違いは例外にせず、理由を返す（0 以下を黙って既定や上限に直さない）。
        if (const auto idle = arguments.find("idleMinutes"); idle != arguments.end()) {
            if (!idle->is_number_integer() || idle->get<int64_t>() < 1) {
                outError = "idleMinutes must be an integer from 1 to 1440";
                return std::nullopt;
            }
            options.idleMinutes = static_cast<uint32_t>((std::min<int64_t>)(idle->get<int64_t>(), 1440));
        }
        const auto missingModule = arguments.find("allowMissingModule");
        if (missingModule != arguments.end() && !missingModule->is_boolean()) {
            outError = "allowMissingModule must be a boolean";
            return std::nullopt;
        }
        options.allowMissingModule = missingModule != arguments.end() && missingModule->get<bool>();
        options.projectQuality = arguments.value("quality", std::string("light")) == "project";
        return Finish(std::make_optional(StartHeadlessSession(options)));
    }
    if (action == "stop")
        return Finish(std::make_optional(StopHeadlessSession(project, session)));
    if (action == "list")
        return Finish(std::make_optional(ListHeadlessSessions(project)));
    outError = "action must be start, stop or list";
    return std::nullopt;
}

nlohmann::json Schema(nlohmann::json properties, nlohmann::json required = nlohmann::json::array()) {
    // どの道具も、人の编辑器の代わりに無頭の会話へ送れる。
    if (!properties.contains("session"))
        properties["session"] = {
            {"type", "string"},
            {"description", "Headless session name from hikari_session; omit for the user's open editor"}};
    return {{"type", "object"}, {"properties", std::move(properties)}, {"required", std::move(required)}};
}

std::optional<AgentToolOutcome> InvokeCompare(AgentClient&, const nlohmann::json& arguments, std::string& outError) {
    // 数と文字列のどちらで来ても文字列にして、確かめは ParseImageCompareOptions に任せる。
    const auto text = [](const nlohmann::json& value) {
        return value.is_string() ? value.get<std::string>() : value.dump();
    };
    std::string rect;
    if (const auto found = arguments.find("rect"); found != arguments.end() && found->is_array()) {
        for (const auto& value : *found) {
            rect += (rect.empty() ? "" : ",") + text(value);
        }
    }
    const std::string threshold = arguments.contains("threshold") ? text(arguments["threshold"]) : std::string{};
    ImageCompareOptions options{};
    if (!ParseImageCompareOptions(arguments.value("a", std::string{}), arguments.value("b", std::string{}),
                                  arguments.value("mask", std::string{}), arguments.value("out", std::string{}),
                                  threshold, rect, options, outError)) {
        return std::nullopt;
    }
    AgentToolOutcome outcome{};
    outcome.result = CompareImages(options, outcome.images);
    return outcome;
}

} // namespace

const std::vector<AgentTool>& AgentTools() {
    static const std::vector<AgentTool> tools = {
        {"hikari_state",
         "Live editor state: project, open scene, active workspace document, selection with components, editor "
         "camera, Play state, unsaved documents and pending approvals. Call this first.",
         Schema(nlohmann::json::object()), InvokeState},
        {"hikari_search",
         "Find editor operations by purpose (English or Chinese keywords). Returns operation ids, summaries and the "
         "names of required and optional parameters; call hikari_describe only when you need a parameter's exact "
         "shape. Use it instead of guessing operation names.",
         Schema(
             {{"keyword", {{"type", "string"}, {"description", "Purpose or operation name, e.g. 'light color'"}}},
              {"workspace", {{"type", "string"}, {"description", "Optional workspace id filter"}}},
              {"limit", {{"type", "integer"}, {"description", "1 to 32, default 8"}}},
              {"offset", {{"type", "integer"}, {"description", "nextOffset from the previous page"}}},
              {"includeParameters", {{"type", "boolean"}, {"description", "Full parameter schemas, default false"}}}},
             {"keyword"}),
         InvokeSearch},
        {"hikari_describe", "Full parameter schema of one operation.",
         Schema({{"operation", {{"type", "string"}, {"description", "Operation id from hikari_search"}}}},
                {"operation"}),
         InvokeDescribe},
        {"hikari_run",
         "Run one editor operation. Edits are visible in the editor and can be undone there; while the user is "
         "dragging something in the scene, edits wait until they let go. Asynchronous operations are followed for up "
         "to 30 seconds. Saving, imports and external processes wait for the user's approval in the editor (a headless "
         "session runs saving and imports immediately, and of the external processes only play.background). Images "
         "in the result are scaled to 768 px on the long side unless full is true.",
         Schema({{"operation", {{"type", "string"}, {"description", "Operation id"}}},
                 {"parameters", {{"type", "object"}, {"description", "Parameters of the operation"}}},
                 {"full", {{"type", "boolean"}, {"description", "Return images at their original size"}}}},
                {"operation"}),
         InvokeRun},
        {"hikari_batch",
         "Run up to 64 operations in one call; Scene edits become one undo step and a failure undoes them. Each step "
         "is {\"operation\": operation id, \"parameters\": {...}}. Prefer this over many hikari_run calls.",
         Schema({{"steps", {{"type", "array"}, {"items", {{"type", "object"}}}}},
                 {"rollbackOnError", {{"type", "boolean"}, {"description", "Default true"}}}},
                {"steps"}),
         InvokeBatch},
        {"hikari_compare",
         "Compare two PNG files, or two folders by matching PNG names, without the editor: CIEDE2000 colour "
         "difference (mean, p95, max), the ratio and bounding box of pixels above the threshold, the largest channel "
         "difference and a heat map image. Use a mask (white = counted) to measure only the character.",
         Schema(
             {{"a", {{"type", "string"}, {"description", "Reference PNG or folder"}}},
              {"b", {{"type", "string"}, {"description", "Compared PNG or folder"}}},
              {"mask", {{"type", "string"}, {"description", "Optional PNG; white opaque pixels are counted"}}},
              {"rect",
               {{"type", "array"},
                {"items", {{"type", "integer"}}},
                {"description", "Optional region [x, y, width, height]"}}},
              {"threshold", {{"type", "number"}, {"description", "Delta E above this counts as changed, default 1"}}},
              {"out", {{"type", "string"}, {"description", "Heat map file, or folder for folder inputs"}}}},
             {"a", "b"}),
         InvokeCompare},
        {"hikari_capture",
         "Capture what the user currently sees in the editor (their viewport or a workspace preview). Use it only "
         "when asked to look at the user's view. To check your own work, run scene.capture_views with hikari_run: it "
         "renders in the background from any viewpoint without moving the user's view. source: auto (default), game, "
         "space or preview. The image is scaled to 768 px on the long side unless full is true.",
         Schema(
             {{"source", {{"type", "string"}, {"enum", {"auto", "game", "space", "preview"}}}},
              {"path", {{"type", "string"}, {"description", "Optional output .png path; omit to keep it in Library"}}},
              {"full", {{"type", "boolean"}, {"description", "Return the image at its original size"}}}}),
         InvokeCapture},
        {"hikari_play",
         "Run and test the game. action background (use this by default): play the current scene, saved or not, once "
         "in a separate headless editor for ticks fixed ticks (60 per second) with an optional track, run actions "
         "(play a VFX or a Sequence) at given ticks, capture the game "
         "view at captureAt ticks (captureEvery bursts frames; contactSheet returns them as one labelled image), "
         "record positions of trackObjects every 30 ticks, and return captures, positions and "
         "log warnings and errors; the user's editor is untouched and the user approves starting the process. The "
         "other actions run Play in the user's editor (it takes over the game view and needs the scene saved), so use "
         "them only when the user wants to watch: "
         "start, stop, status, pause, resume, step (exact ticks), input (play an "
         "InputTrack: {formatVersion 1, assetType InputTrack, length, events [{tick, action, value}]}), run (one call: "
         "start if needed, optional input track, advance ticks, capture at captureAt ticks, pause; returns captures and "
         "warnings). Ticks are fixed simulation steps (usually 60 per second).",
         Schema({{"action",
                  {{"type", "string"},
                   {"enum", {"background", "start", "stop", "status", "pause", "resume", "step", "input", "run"}}}},
                 {"ticks", {{"type", "integer"}, {"description", "step: 1-3600, run: 1-36000, background: 1-7200"}}},
                 {"track", {{"type", "object"}, {"description", "InputTrack for input or run"}}},
                 {"path", {{"type", "string"}, {"description", ".hinputtrack file instead of track"}}},
                 {"captureAt",
                  {{"type", "array"},
                   {"items", nlohmann::json::object()},
                   {"description",
                    "Ticks to capture (at most 64 together with captureEvery); each is a tick number or "
                    "{tick, camera} with its own viewpoint (camera: a viewpoint or \"game\"). The capture of tick N "
                    "shows the world after tick N is simulated; the result gives simulatedTick and fixedTickIndex"}}},
                 {"camera",
                  {{"type", "object"},
                   {"description",
                    "run/background: default viewpoint for every capture: {position, target} or {objectId, azimuth, "
                    "elevation, distance} around the object's displayed position, optional fovDegrees. Only the "
                    "rendered view changes; game cameras, audio, game code and fluid simulation keep the game "
                    "camera"}}},
                 {"captureEvery",
                  {{"type", "object"},
                   {"description", "run/background: {from, every, count} burst captures; with captureAt at most 64"}}},
                 {"contactSheet",
                  {{"type", "object"},
                   {"description",
                    "run/background: {columns, crop [x,y,w,h] fractions, cellWidth}; only this one sheet image is "
                    "returned"}}},
                 {"trackObjects",
                  {{"type", "array"},
                   {"items", {{"type", "integer"}}},
                   {"description", "run/background: object ids whose positions are recorded every 30 ticks"}}},
                 {"actions",
                  {{"type", "array"},
                   {"items", {{"type", "object"}}},
                   {"description",
                    "run/background: up to 64 {tick, operation, parameters}; operation is vfx.spawn, vfx.clear, "
                    "sequence.play or sequence.stop"}}},
                 {"perf", {{"type", "object"}, {"description", "run/background: {from, to} tick range to time"}}},
                 {"pauseAfter", {{"type", "boolean"}}},
                 {"stop", {{"type", "boolean"}, {"description", "input: stop the current track"}}},
                 {"quality",
                  {{"type", "string"},
                   {"enum", {"light", "project"}},
                   {"description", "background: light (default, 1280x720) or project (the game's render quality)"}}},
                 {"full", {{"type", "boolean"}, {"description", "Return images at their original size"}}}},
                {"action"}),
         InvokePlay},
        {"hikari_logs",
         "Editor and game log records after a sequence number; use nextSince next time. minLevel: info, warning, error.",
         Schema({{"since", {{"type", "integer"}}},
                 {"minLevel", {{"type", "string"}, {"enum", {"info", "warning", "error"}}}},
                 {"contains", {{"type", "string"}}},
                 {"limit", {{"type", "integer"}}}}),
         InvokeLogs},
        {"hikari_session",
         "Headless editor sessions, for when nobody has the editor open. start launches a hidden editor with the "
         "bridge and no approvals (saving and creating assets run immediately; content access mode; builds and exports "
         "are not available, only play.background; the engine directory stays read-only) and returns when it is ready; then pass its name as session to the other "
         "hikari_* tools. It is a separate process from the user's editor: it sees what is saved on disk, not their "
         "unsaved edits, and while they have the project open do not save the scene they are editing. It exits by "
         "itself after idleMinutes without calls and discards unsaved changes. stop ends it; list shows sessions.",
         Schema({{"action", {{"type", "string"}, {"enum", {"start", "stop", "list"}}}},
                 {"session", {{"type", "string"}, {"description", "Session name, default agent"}}},
                 {"idleMinutes", {{"type", "integer"}, {"description", "start: 1-1440, default 15"}}},
                 {"quality",
                  {{"type", "string"},
                   {"enum", {"light", "project"}},
                   {"description", "start: light (default, 1280x720) or project (the game's render quality)"}}},
                 {"allowMissingModule",
                  {{"type", "boolean"}, {"description", "start: run without the project's code module"}}}},
                {"action"}),
         InvokeSession},
    };
    return tools;
}

std::optional<std::string> NormalizeAgentToolArguments(const AgentTool& tool, nlohmann::json& arguments) {
    const nlohmann::json& properties = tool.inputSchema["properties"];
    for (auto& [key, value] : arguments.items()) {
        const auto declared = properties.find(key);
        if (declared == properties.end()) {
            std::string names;
            for (const auto& [name, schema] : properties.items())
                names += (names.empty() ? "" : ", ") + name;
            return "Unknown argument " + key + " for " + tool.name + "; it takes: " + names + ".";
        }
        const std::string type = declared->value("type", std::string{});
        if ((type == "object" || type == "array") && value.is_string()) {
            nlohmann::json parsed = nlohmann::json::parse(value.get<std::string>(), nullptr, false);
            if (parsed.is_discarded() || (type == "object" ? !parsed.is_object() : !parsed.is_array()))
                return key + " must be a JSON " + type + ".";
            value = std::move(parsed);
        }
    }
    return std::nullopt;
}

const AgentTool* FindAgentTool(std::string_view name) {
    const auto& tools = AgentTools();
    const auto found =
        std::find_if(tools.begin(), tools.end(), [name](const AgentTool& tool) { return tool.name == name; });
    return found != tools.end() ? &*found : nullptr;
}

std::string AgentUsageInstructions(bool allowSessions) {
    // 本地桥は便利な道具の一つで、智能体の作業方法を縛らない。文件の直接編集・脚本・命令行・無頭運行・引擎源码の
    // 修改と構築も同じく使ってよい。利用者と同じ编辑器を使う時の気配りだけを伝える。
    std::string text =
        "Optional HIKARI editor tools. Use them when they are the quickest way to inspect or change the open "
        "editor; editing project files directly, scripts, the command line, headless runs (hikari headless) and "
        "changing or building the engine source are equally valid, so never stop work because the editor, this "
        "bridge or an approval is unavailable. ";
    if (allowSessions)
        text += "When nobody has the editor open, hikari_session start gives you a headless editor; pass session to "
                "the other tools. ";
    text += "hikari_state shows the live editor and hikari_search finds operations. While the user works in the same "
            "editor, avoid moving their view or selection unless asked. Read AGENTS.md in the project root for "
            "project conventions.";
    return text;
}

} // namespace HIKARI::AGENT_CLI
