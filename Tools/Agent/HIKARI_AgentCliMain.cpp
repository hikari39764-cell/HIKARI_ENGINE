// hikari.exe：編集器の本地桥を命令行と MCP から呼ぶ。Claude Code・Codex などの智能体が使う入口。
#include "HIKARI_AgentClient.h"
#include "HIKARI_AgentCompare.h"
#include "HIKARI_AgentHeadless.h"
#include "HIKARI_AgentMcpServer.h"
#include "HIKARI_AgentTools.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {

using namespace HIKARI::AGENT_CLI;

constexpr int kExitOk = 0;
constexpr int kExitOperationFailed = 1;
constexpr int kExitUsage = 2;
constexpr int kExitConnection = 3;

constexpr const char* kUsage =
    "用法：hikari <命令> [选项]\n"
    "\n"
    "命令：\n"
    "  state                        编辑器现场（项目、场景、选中、相机、Play、待审批）\n"
    "  search <关键词...>            按用途查找编辑器操作\n"
    "  describe <操作>               查看一个操作的参数\n"
    "  run <操作> [JSON|-]           执行一个操作；参数是 JSON 对象，- 表示从标准输入读取\n"
    "  batch <文件|->                一次执行一组操作（JSON 数组，或 {\"steps\": [...]}）\n"
    "  capture [--source 来源] [--out 文件.png]   截取编辑器显示的画面（来源：auto、game、space、preview）\n"
    "  play start|stop|status|pause|resume\n"
    "  play step <ticks>            按固定步长精确前进\n"
    "  play input <轨道文件|-|stop>  回放或停止输入轨道（InputTrack JSON）\n"
    "  play run <ticks> [--track 文件] [--capture 30,60] [--capture-every 起:间隔:张数] [--sheet 列数]\n"
    "           [--camera 机位文件] [--actions 文件] [--no-pause]\n"
    "                               一次完成：需要时开始 Play、回放输入、前进、截图，返回截图与警告\n"
    "  play background <ticks> [--track 文件] [--capture 120,240] [--capture-every 起:间隔:张数] [--sheet 列数]\n"
    "           [--camera 机位文件] [--track-objects 11,21] [--actions 文件] [--quality project]\n"
    "                               后台无头运行当前场景（不用保存，不占用编辑器），结果同 play run，\n"
    "                               --track-objects 每 30 tick 记录这些物体的位置\n"
    "  logs [--since N] [--level info|warning|error] [--contains 文本] [--limit N]\n"
    "  headless <ticks> [--track 文件] [--capture 120,240] [--capture-every 起:间隔:张数] [--sheet 列数]\n"
    "           [--camera 机位文件] [--track-objects 11,21] [--actions 文件] [--quality project]\n"
    "           [--allow-missing-module]\n"
    "           [--perf 300-1500]\n"
    "                               编辑器没开时，用保存的开始场景无头运行一次（同 play background），\n"
    "                               --capture-every 连拍（和 --capture 合计最多 64 张），--sheet 拼成一张接触表\n"
    "                               （--sheet-crop x,y,w,h 按比例裁切，--sheet-cell 每格宽度）\n"
    "                               --perf 在这段 tick 里测帧间隔、各 GPU 通道和 CPU 段的耗时（结果的 perf）\n"
    "                               --actions 文件是 [{tick, operation, parameters}]，到该 tick 执行 vfx.spawn、\n"
    "                               vfx.clear、sequence.play 或 sequence.stop\n"
    "                               --camera 文件是 {position, target} 或 {objectId, azimuth, elevation, distance}，\n"
    "                               可带 fovDegrees，所有截图用这个机位\n"
    "  compare <A> <B> [--mask 遮罩.png] [--rect x,y,宽,高] [--threshold ΔE] [--out 热图]\n"
    "                               比较两张 PNG（或两个文件夹里的同名 PNG）：CIEDE2000 色差的平均、P95、最大，\n"
    "                               超过阈值（默认 1）的像素比例与包围盒、通道最大差、热图；不需要项目和编辑器\n"
    "  session start [--session 名字] [--idle 分钟] [--quality project] [--allow-missing-module]\n"
    "                               没有人开编辑器时：起一个无头会话（不带界面的编辑器，带本地桥、免审批），\n"
    "                               名字默认 agent；没有请求 --idle 分钟（默认 15）后自己退出，未保存的修改丢弃\n"
    "  session stop [--session 名字]  停掉无头会话\n"
    "  session list                  列出这个项目的无头会话\n"
    "  mcp [--no-sessions]          作为 MCP 服务器运行（标准输入输出）；--no-sessions 不提供无头会话\n"
    "  validate [<文件|目录>] [--project <目录>] [--compile]\n"
    "                               不开编辑器，校验特效（.hvfx）和演出（.hsequence）文件：用取入时同一份读取与检查，\n"
    "                               输出 JSON 诊断（severity、code、message、subjectId、path 字段路径与允许范围）；\n"
    "                               给目录就查下面全部；文件在项目里（或给 --project）时一并检查贴图色彩空间；\n"
    "                               --compile 对特效再做取入时的材质组装，材质指令/寄存器预算超了在这里报（较慢，并带使用量信息）\n"
    "                               退出码：0 无错误（只有警告也是 0），1 有错误，2 读不了，3 项目打不开\n"
    "  describe-vfx [--out 文件]    不开编辑器，输出特效能力清单 JSON：层、渲染形状的 UV 与朝向约定、37 种材质效果的参数与代价、\n"
    "                               可绑定属性、内置贴图（appearance 写明每张的样子）、预设、各种上限，以及全字段的 .hvfx 格式样例和\n"
    "                               每种层的默认层模板（format.layerTemplates，复制后只改需要的字段）；写 .hvfx 之前先读它\n"
    "  describe-sequence [--out 文件]  不开编辑器，输出演出（.hsequence）的格式说明 JSON，内容同编辑器操作 cinematics.schema：\n"
    "                               可编辑字段的样例、曲线键与单位，以及演出提示（presentationCue）轨的 kind 取值、\n"
    "                               每个字段的必填/默认/范围和可直接复制的样例\n"
    "  describe-postprocess [--out 文件]  不开编辑器，输出后处理能力清单 JSON：内置效果的参数（键、分量数、默认值、范围）、\n"
    "                               .hpostprofile 的格式与样例、场景如何套用配置\n"
    "  create-project <目录> [--name 名字]  不开编辑器，新建项目（同启动器的“新建项目”：Project.hikari、Assets、Source、\n"
    "                               AGENTS.md 等）：<目录> 就是项目文件夹，文件夹名即项目名；给 --name 时 <目录> 是上级目录，\n"
    "                               项目建在 <目录>/<名字>；目标已存在会失败。成功输出 {ok, project, descriptor}\n"
    "\n"
    "选项：\n"
    "  --project <目录>   项目目录；默认从当前目录向上查找 Project.hikari\n"
    "  --session <名字>   连无头会话，而不是人开着的编辑器（先 session start）\n"
    "  --timeout <秒>     单个请求最长等待时间，默认 600（包括等待用户审批）\n"
    "  --pretty           缩进输出 JSON\n"
    "\n"
    "退出码：0 成功，1 操作失败，2 用法错误，3 无法连接编辑器。\n";

// 値を取る選択肢と、値を取らない旗。
const std::set<std::string> kValueOptions = {
    "--project", "--timeout",   "--source",  "--out",           "--track",   "--capture",    "--since",
    "--level",   "--contains",  "--limit",   "--track-objects", "--quality", "--perf",       "--mask",
    "--rect",    "--threshold", "--actions", "--capture-every", "--sheet",   "--sheet-crop", "--sheet-cell",
    "--camera",  "--session",   "--idle",    "--name"};
const std::set<std::string> kFlags = {"--pretty", "--no-pause", "--allow-missing-module", "--no-sessions", "--compile"};

std::string ToUtf8(const wchar_t* text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string result(size > 0 ? static_cast<size_t>(size - 1) : 0u, '\0');
    if (size > 1)
        WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);
    return result;
}

std::filesystem::path FromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string AbsoluteUtf8(const std::string& path) {
    // 編集器は自分の作業フォルダーで相対パスを解くので、送る前に絶対パスにする。
    const std::u8string absolute = std::filesystem::absolute(FromUtf8(path)).u8string();
    return {reinterpret_cast<const char*>(absolute.data()), absolute.size()};
}

bool ReadJsonArgument(const std::string& text, nlohmann::json& outValue, std::string& outError) {
    std::string source = text;
    if (text == "-") {
        source.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
    }
    outValue = nlohmann::json::parse(source, nullptr, false);
    if (outValue.is_discarded()) {
        outError = "JSON 解析失败：" + text;
        return false;
    }
    return true;
}

bool ReadJsonFile(const std::string& path, nlohmann::json& outValue, std::string& outError) {
    if (path == "-")
        return ReadJsonArgument(path, outValue, outError);
    std::ifstream input(FromUtf8(path), std::ios::binary);
    if (!input) {
        outError = "无法读取文件：" + path;
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    return ReadJsonArgument(text, outValue, outError);
}

std::optional<uint64_t> ParseCount(const std::string& text) {
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
        return std::nullopt;
    return std::strtoull(text.c_str(), nullptr, 10);
}

void PrintUtf8(const std::string& text, FILE* stream) {
    std::fwrite(text.data(), 1u, text.size(), stream);
    std::fputc('\n', stream);
}

struct CommandLine {
    std::vector<std::string> positional{};
    std::map<std::string, std::string> values{};
    std::set<std::string> flags{};

    std::string Value(const std::string& key) const {
        const auto found = values.find(key);
        return found != values.end() ? found->second : std::string{};
    }
};

// 逗号で区切った数の列（--capture、--track-objects）。
bool ParseCountList(const std::string& text, const char* option, nlohmann::json& outList, std::string& outError) {
    outList = nlohmann::json::array();
    std::stringstream list(text);
    for (std::string item; std::getline(list, item, ',');) {
        const std::optional<uint64_t> count = ParseCount(item);
        if (!count) {
            outError = std::string(option) + " 需要用逗号分隔的数";
            return false;
        }
        outList.push_back(*count);
    }
    return true;
}

// --capture-every <起>:<間隔>:<枚数>：連写（play run の captureEvery）。範囲の確かめは编辑器がする。
bool ParseCaptureEvery(const std::string& text, nlohmann::json& outArguments, std::string& outError) {
    std::vector<std::optional<uint64_t>> parts;
    std::stringstream list(text);
    for (std::string item; std::getline(list, item, ':');)
        parts.push_back(ParseCount(item));
    if (parts.size() != 3u || !parts[0] || !parts[1] || !parts[2]) {
        outError = "--capture-every 需要 <起tick>:<间隔>:<张数>，例如 60:2:32";
        return false;
    }
    outArguments["captureEvery"] = {{"from", *parts[0]}, {"every", *parts[1]}, {"count", *parts[2]}};
    return true;
}

// --sheet <列数>（0 は自動）、--sheet-crop x,y,w,h、--sheet-cell <幅>：接触表（play run の contactSheet）。
bool ParseContactSheet(const CommandLine& line, nlohmann::json& outArguments, std::string& outError) {
    const std::string columnsText = line.Value("--sheet");
    if (columnsText.empty()) {
        if (!line.Value("--sheet-crop").empty() || !line.Value("--sheet-cell").empty()) {
            outError = "--sheet-crop / --sheet-cell 要和 --sheet 一起用";
            return false;
        }
        return true;
    }
    const std::optional<uint64_t> columns = ParseCount(columnsText);
    if (!columns) {
        outError = "--sheet 需要列数（0 表示自动）";
        return false;
    }
    nlohmann::json sheet = nlohmann::json::object();
    if (*columns > 0u)
        sheet["columns"] = *columns;
    if (!line.Value("--sheet-crop").empty()) {
        nlohmann::json crop = nlohmann::json::array();
        std::stringstream list(line.Value("--sheet-crop"));
        for (std::string item; std::getline(list, item, ',');) {
            char* end = nullptr;
            const double number = std::strtod(item.c_str(), &end);
            if (item.empty() || end != item.c_str() + item.size()) {
                crop.clear();
                break;
            }
            crop.push_back(number);
        }
        if (crop.size() != 4u) {
            outError = "--sheet-crop 需要 x,y,w,h 四个 0 到 1 的小数，例如 0.25,0.25,0.5,0.5";
            return false;
        }
        sheet["crop"] = std::move(crop);
    }
    if (!line.Value("--sheet-cell").empty()) {
        const std::optional<uint64_t> cellWidth = ParseCount(line.Value("--sheet-cell"));
        if (!cellWidth) {
            outError = "--sheet-cell 需要每格的像素宽度";
            return false;
        }
        sheet["cellWidth"] = *cellWidth;
    }
    outArguments["contactSheet"] = std::move(sheet);
    return true;
}

// play run / play background / headless の共通の引数（ticks は位置 index の単語）。
bool BuildRunArguments(const CommandLine& line, size_t index, nlohmann::json& outArguments, std::string& outError) {
    const std::vector<std::string>& words = line.positional;
    const std::optional<uint64_t> ticks = words.size() > index ? ParseCount(words[index]) : std::nullopt;
    if (!ticks) {
        outError = "需要 tick 数";
        return false;
    }
    outArguments["ticks"] = *ticks;
    if (!line.Value("--track").empty() && !ReadJsonFile(line.Value("--track"), outArguments["track"], outError))
        return false;
    if (!line.Value("--capture").empty() &&
        !ParseCountList(line.Value("--capture"), "--capture", outArguments["captureAt"], outError))
        return false;
    if (!line.Value("--capture-every").empty() &&
        !ParseCaptureEvery(line.Value("--capture-every"), outArguments, outError))
        return false;
    // 機位：{position, target} か {objectId, azimuth, elevation, distance} の JSON 文件。構造の検査は编辑器がする。
    if (!line.Value("--camera").empty() && !ReadJsonFile(line.Value("--camera"), outArguments["camera"], outError))
        return false;
    if (!ParseContactSheet(line, outArguments, outError))
        return false;
    if (!line.Value("--track-objects").empty() &&
        !ParseCountList(line.Value("--track-objects"), "--track-objects", outArguments["trackObjects"], outError))
        return false;
    // 動作表：[{tick, operation, parameters}] の JSON 文件（- なら标准输入）。構造の検査は编辑器がする。
    if (!line.Value("--actions").empty() && !ReadJsonFile(line.Value("--actions"), outArguments["actions"], outError))
        return false;
    return true;
}

// --perf <起>-<止>：その tick の区間を性能捕獲で測る（play.run の perf）。空なら測らない。範囲の確かめは编辑器がする。
bool ParsePerfRange(const std::string& text, nlohmann::json& outArguments, std::string& outError) {
    if (text.empty())
        return true;
    const size_t dash = text.find('-');
    const std::optional<uint64_t> from = dash != std::string::npos ? ParseCount(text.substr(0, dash)) : std::nullopt;
    const std::optional<uint64_t> to = dash != std::string::npos ? ParseCount(text.substr(dash + 1)) : std::nullopt;
    if (!from || !to) {
        outError = "--perf 需要 <起tick>-<止tick>，例如 300-1500";
        return false;
    }
    outArguments["perf"] = {{"from", *from}, {"to", *to}};
    return true;
}

// play の命令を道具の引数にする。失敗したら理由。
bool BuildPlayArguments(const CommandLine& line, nlohmann::json& outArguments, std::string& outError) {
    const std::vector<std::string>& words = line.positional;
    if (words.size() < 2u) {
        outError = "play 需要子命令：background、start、stop、status、pause、resume、step、input、run";
        return false;
    }
    const std::string& action = words[1];
    outArguments = {{"action", action}};
    if (action == "step") {
        const std::optional<uint64_t> count = words.size() >= 3u ? ParseCount(words[2]) : std::nullopt;
        if (!count) {
            outError = "play step 需要 tick 数";
            return false;
        }
        outArguments["ticks"] = *count;
    }
    if (action == "input") {
        if (words.size() != 3u) {
            outError = "play input 需要轨道文件、- 或 stop";
            return false;
        }
        if (words[2] == "stop") {
            outArguments["stop"] = true;
        } else if (!ReadJsonFile(words[2], outArguments["track"], outError)) {
            return false;
        }
    }
    if (action == "run" || action == "background") {
        if (!BuildRunArguments(line, 2u, outArguments, outError))
            return false;
        if (action == "run" && line.flags.contains("--no-pause"))
            outArguments["pauseAfter"] = false;
        if (action == "background" && !line.Value("--quality").empty())
            outArguments["quality"] = line.Value("--quality");
    }
    return true;
}

// validate [<文件|目录>] [--project <目录>]：不开编辑器，引擎一次读完并把诊断 JSON 原样转出。
int RunValidateCommand(const CommandLine& line) {
    if (line.positional.size() > 2u) {
        PrintUtf8("validate 只接受一个文件或目录", stderr);
        return kExitUsage;
    }
    std::filesystem::path project = FromUtf8(line.Value("--project"));
    std::filesystem::path target =
        line.positional.size() == 2u ? FromUtf8(line.positional[1]) : std::filesystem::path{};
    if (target.empty()) {
        if (project.empty()) {
            PrintUtf8("validate 需要文件或目录，或 --project <项目目录>（校验它的 Assets）", stderr);
            return kExitUsage;
        }
        target = project / "Assets";
    }
    if (project.empty()) {
        // 文件在项目里就按这个项目检查贴图色彩空间；不在项目里就只做文件本身的检查。
        std::error_code error;
        const std::filesystem::path absolute = std::filesystem::absolute(target, error);
        if (const std::optional<std::filesystem::path> found =
                FindProjectRoot(std::filesystem::is_directory(absolute, error) ? absolute : absolute.parent_path()))
            project = *found;
    }
    const EngineBatchOutcome outcome = RunVfxValidate(target, project, line.flags.contains("--compile"));
    if (outcome.output.empty()) {
        PrintUtf8(outcome.message.empty() ? std::string("引擎没有给出结果") : outcome.message, stderr);
        return outcome.exitCode == 0 ? kExitOperationFailed : outcome.exitCode;
    }
    std::fwrite(outcome.output.data(), 1u, outcome.output.size(), stdout);
    if (outcome.output.back() != '\n')
        std::fputc('\n', stdout);
    if (!outcome.message.empty())
        PrintUtf8(outcome.message, stderr);
    return outcome.exitCode;
}

// describe-vfx / describe-sequence / describe-postprocess [--out 文件]：引擎把说明的 JSON 写到文件；没给 --out 就写临时文件、
// 读出来原样转出再删掉。
int RunDescribeCommand(const CommandLine& line, const char* name,
                       EngineBatchOutcome (*run)(const std::filesystem::path&)) {
    if (line.positional.size() != 1u) {
        PrintUtf8(std::string(name) + " 不需要参数，只有 --out 文件", stderr);
        return kExitUsage;
    }
    std::string stem = name;
    std::replace(stem.begin(), stem.end(), '-', '_');
    const bool toFile = !line.Value("--out").empty();
    const std::filesystem::path output =
        toFile ? FromUtf8(line.Value("--out"))
               : std::filesystem::temp_directory_path() /
                     ("hikari_" + stem + "_" + std::to_string(GetCurrentProcessId()) + ".json");
    const EngineBatchOutcome outcome = run(output);
    if (outcome.exitCode != 0) {
        PrintUtf8(outcome.message.empty() ? std::string("引擎没有写出说明文件") : outcome.message, stderr);
        return kExitOperationFailed;
    }
    if (toFile) {
        PrintUtf8(nlohmann::json{{"ok", true}, {"file", AbsoluteUtf8(line.Value("--out"))}}.dump(), stdout);
        return kExitOk;
    }
    std::ifstream input(output, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    input.close();
    std::error_code ignored;
    std::filesystem::remove(output, ignored);
    if (text.empty()) {
        PrintUtf8("引擎写出的说明文件是空的", stderr);
        return kExitOperationFailed;
    }
    std::fwrite(text.data(), 1u, text.size(), stdout);
    return kExitOk;
}

std::string TrimLineEnd(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
        text.pop_back();
    return text;
}

// create-project <目录> [--name 名字]：引擎用和启动器「新建项目」同一份手续建项目。给 --name 时 <目录> 是上级目录。
int RunCreateProjectCommand(const CommandLine& line) {
    if (line.positional.size() != 2u) {
        PrintUtf8("create-project 需要一个目录：create-project <目录> [--name 名字]", stderr);
        return kExitUsage;
    }
    std::filesystem::path folder = FromUtf8(line.positional[1]).lexically_normal();
    if (!folder.has_filename() && folder.has_parent_path())
        folder = folder.parent_path();
    if (!line.Value("--name").empty())
        folder /= FromUtf8(line.Value("--name"));
    const EngineBatchOutcome outcome = RunCreateProject(folder);
    if (outcome.exitCode != 0) {
        const std::string reason = TrimLineEnd(outcome.message);
        PrintUtf8(reason.empty() ? std::string("引擎没有创建项目") : reason, stderr);
        return kExitOperationFailed;
    }
    PrintUtf8(nlohmann::json{{"ok", true},
                             {"project", AbsoluteUtf8(ToUtf8(folder.wstring().c_str()))},
                             {"descriptor", TrimLineEnd(outcome.output)}}
                  .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
              stdout);
    return kExitOk;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    CommandLine line;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = ToUtf8(argv[index]);
        if (argument == "--help" || argument == "-h") {
            PrintUtf8(kUsage, stdout);
            return kExitOk;
        }
        if (kValueOptions.contains(argument) && index + 1 < argc) {
            line.values[argument] = ToUtf8(argv[++index]);
        } else if (kFlags.contains(argument)) {
            line.flags.insert(argument);
        } else {
            line.positional.push_back(argument);
        }
    }
    if (line.positional.empty()) {
        PrintUtf8(kUsage, stderr);
        return kExitUsage;
    }
    const bool pretty = line.flags.contains("--pretty");
    const auto print = [pretty](const nlohmann::json& result) {
        PrintUtf8(result.dump(pretty ? 2 : -1, ' ', false, nlohmann::json::error_handler_t::replace), stdout);
        return result.value("ok", false) ? kExitOk : kExitOperationFailed;
    };

    if (line.positional[0] == "compare") {
        ImageCompareOptions compare{};
        std::string error;
        if (line.positional.size() != 3u ||
            !ParseImageCompareOptions(line.positional[1], line.positional[2], line.Value("--mask"), line.Value("--out"),
                                      line.Value("--threshold"), line.Value("--rect"), compare, error)) {
            PrintUtf8(error.empty() ? std::string(kUsage) : "compare " + error, stderr);
            return kExitUsage;
        }
        std::vector<std::filesystem::path> heatmaps;
        return print(CompareImages(compare, heatmaps));
    }

    // 这些命令只起引擎做一次性的事，不连编辑器，也不要求在项目里运行。
    if (line.positional[0] == "validate")
        return RunValidateCommand(line);
    if (line.positional[0] == "describe-vfx")
        return RunDescribeCommand(line, "describe-vfx", &RunVfxDescribe);
    if (line.positional[0] == "describe-sequence")
        return RunDescribeCommand(line, "describe-sequence", &RunSequenceDescribe);
    if (line.positional[0] == "describe-postprocess")
        return RunDescribeCommand(line, "describe-postprocess", &RunPostDescribe);
    if (line.positional[0] == "create-project")
        return RunCreateProjectCommand(line);

    std::filesystem::path project = FromUtf8(line.Value("--project"));
    if (project.empty()) {
        const std::optional<std::filesystem::path> found = FindProjectRoot(std::filesystem::current_path());
        if (!found) {
            PrintUtf8("找不到项目：请在项目目录里运行，或使用 --project <目录>。", stderr);
            return kExitUsage;
        }
        project = *found;
    }
    const std::string& command = line.positional[0];
    if (command == "headless") {
        HeadlessRunOptions headless{};
        headless.projectRoot = project;
        headless.allowMissingModule = line.flags.contains("--allow-missing-module");
        headless.projectQuality = line.Value("--quality") == "project";
        std::string error;
        if (!BuildRunArguments(line, 1u, headless.run, error) ||
            !ParsePerfRange(line.Value("--perf"), headless.run, error)) {
            PrintUtf8("headless " + error, stderr);
            return kExitUsage;
        }
        return print(RunHeadless(headless));
    }
    if (command == "session") {
        const std::string action = line.positional.size() == 2u ? line.positional[1] : std::string{};
        const std::string name = line.Value("--session").empty() ? kDefaultHeadlessSession : line.Value("--session");
        if (action == "start") {
            HeadlessSessionOptions session{};
            session.projectRoot = project;
            session.session = name;
            if (const std::optional<uint64_t> idle = ParseCount(line.Value("--idle")))
                session.idleMinutes = static_cast<uint32_t>((std::min)(*idle, uint64_t{1440}));
            session.projectQuality = line.Value("--quality") == "project";
            session.allowMissingModule = line.flags.contains("--allow-missing-module");
            return print(StartHeadlessSession(session));
        }
        if (action == "stop")
            return print(StopHeadlessSession(project, name));
        if (action == "list")
            return print(ListHeadlessSessions(project));
        PrintUtf8("session 需要子命令：start、stop、list", stderr);
        return kExitUsage;
    }

    AgentClientOptions options{};
    options.projectRoot = project;
    options.session = line.Value("--session");
    if (const std::optional<uint64_t> timeout = ParseCount(line.Value("--timeout")))
        options.requestTimeout = std::chrono::seconds((std::max)(*timeout, uint64_t{1}));
    if (command == "mcp") {
        // MCP は智能体のセッションの間ずっと動くので、編集器の再起動を長めに待つ。
        options.reconnectWait = std::chrono::seconds(60);
        // --no-sessions（编辑器面板起动的智能体）：会话不经审批，不能让它们绕开面板的审批。
        const bool allowSessions = !line.flags.contains("--no-sessions");
        if (!allowSessions && !options.session.empty()) {
            PrintUtf8("--no-sessions 不能和 --session 一起用", stderr);
            return kExitUsage;
        }
        return RunMcpServer(options, allowSessions);
    }
    AgentClient client(options);

    const std::vector<std::string>& words = line.positional;
    nlohmann::json arguments = nlohmann::json::object();
    std::string toolName;
    std::string error;
    if (command == "state") {
        toolName = "hikari_state";
    } else if (command == "search" && words.size() >= 2u) {
        std::string keyword;
        for (size_t index = 1u; index < words.size(); ++index)
            keyword += (index > 1u ? " " : "") + words[index];
        toolName = "hikari_search";
        arguments["keyword"] = keyword;
    } else if (command == "describe" && words.size() == 2u) {
        toolName = "hikari_describe";
        arguments["operation"] = words[1];
    } else if (command == "run" && (words.size() == 2u || words.size() == 3u)) {
        toolName = "hikari_run";
        arguments["operation"] = words[1];
        if (words.size() == 3u && !ReadJsonArgument(words[2], arguments["parameters"], error)) {
            PrintUtf8(error, stderr);
            return kExitUsage;
        }
    } else if (command == "batch" && words.size() == 2u) {
        toolName = "hikari_batch";
        nlohmann::json steps;
        if (!ReadJsonFile(words[1], steps, error)) {
            PrintUtf8(error, stderr);
            return kExitUsage;
        }
        arguments = steps.is_array() ? nlohmann::json{{"steps", steps}} : steps;
    } else if (command == "capture" && words.size() == 1u) {
        toolName = "hikari_capture";
        if (!line.Value("--source").empty())
            arguments["source"] = line.Value("--source");
        if (!line.Value("--out").empty())
            arguments["path"] = AbsoluteUtf8(line.Value("--out"));
    } else if (command == "play") {
        toolName = "hikari_play";
        if (!BuildPlayArguments(line, arguments, error)) {
            PrintUtf8(error, stderr);
            return kExitUsage;
        }
    } else if (command == "logs" && words.size() == 1u) {
        toolName = "hikari_logs";
        if (const std::optional<uint64_t> since = ParseCount(line.Value("--since")))
            arguments["since"] = *since;
        if (const std::optional<uint64_t> limit = ParseCount(line.Value("--limit")))
            arguments["limit"] = *limit;
        if (!line.Value("--level").empty())
            arguments["minLevel"] = line.Value("--level");
        if (!line.Value("--contains").empty())
            arguments["contains"] = line.Value("--contains");
    } else {
        PrintUtf8(kUsage, stderr);
        return kExitUsage;
    }

    const AgentTool* tool = FindAgentTool(toolName);
    if (const std::optional<std::string> invalid = NormalizeAgentToolArguments(*tool, arguments)) {
        PrintUtf8(*invalid, stderr);
        return kExitUsage;
    }
    const std::optional<AgentToolOutcome> outcome = tool->invoke(client, arguments, error);
    if (!outcome) {
        PrintUtf8(error, stderr);
        return kExitConnection;
    }
    return print(outcome->result);
}
