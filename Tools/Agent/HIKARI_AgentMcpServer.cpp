#include "HIKARI_AgentMcpServer.h"

#include "HIKARI_AgentImage.h"
#include "HIKARI_AgentTools.h"

#include "Core/Text/HIKARI_Base64.h"
#include "Core/Text/HIKARI_UtfPath.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <string_view>

#include <fcntl.h>
#include <io.h>

namespace HIKARI::AGENT_CLI {
namespace {

// 縮めても 4 MiB を超える画像はパスだけ返す（文脈を圧迫しないため。省いたことは text で知らせる）。
constexpr std::uintmax_t kMaximumInlineImageBytes = 4u * 1024u * 1024u;
constexpr std::array<std::string_view, 3> kSupportedProtocols = {"2025-06-18", "2025-03-26", "2024-11-05"};
constexpr std::string_view kSessionToolName = "hikari_session";
constexpr const char* kSessionsUnavailable =
    "Sessions are not available to agents started from the editor panel; the editor's own approvals apply.";

void Send(const nlohmann::json& message) {
    const std::string text = message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
    std::fwrite(text.data(), 1u, text.size(), stdout);
    std::fflush(stdout);
}

void Reply(const nlohmann::json& id, nlohmann::json result) {
    Send({{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}});
}

void ReplyError(const nlohmann::json& id, int code, const std::string& message) {
    Send({{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}});
}

nlohmann::json ErrorResult(const std::string& text) {
    return {{"content", {{{"type", "text"}, {"text", text}}}}, {"isError", true}};
}

// 無頭の会話を使わせない時（--no-sessions）は hikari_session を出さず、どの道具からも session 引数を外す。
nlohmann::json ToolList(bool allowSessions) {
    nlohmann::json tools = nlohmann::json::array();
    for (const AgentTool& tool : AgentTools()) {
        if (!allowSessions && tool.name == kSessionToolName)
            continue;
        nlohmann::json schema = tool.inputSchema;
        if (!allowSessions)
            schema["properties"].erase("session");
        tools.push_back({{"name", tool.name}, {"description", tool.description}, {"inputSchema", std::move(schema)}});
    }
    return {{"tools", std::move(tools)}};
}

nlohmann::json CallTool(std::map<std::string, AgentClient>& clients, const AgentClientOptions& options,
                        bool allowSessions, const nlohmann::json& params) {
    const std::string name = params.value("name", std::string{});
    const AgentTool* tool = FindAgentTool(name);
    if (tool == nullptr)
        return ErrorResult("Unknown tool: " + name);
    nlohmann::json arguments = params.value("arguments", nlohmann::json::object());
    if (!arguments.is_object())
        arguments = nlohmann::json::object();
    // 一覧に出さなくても、呼ばれたら断る（正規化で session 引数を「知らない引数」にするより、理由が伝わる）。
    if (!allowSessions && (name == kSessionToolName || arguments.contains("session")))
        return ErrorResult(kSessionsUnavailable);
    if (const std::optional<std::string> invalid = NormalizeAgentToolArguments(*tool, arguments))
        return ErrorResult(*invalid);
    // session があればその無頭の会話へ、無ければ既定（hikari mcp --session、通常は人の編集器）へ送る。
    AgentClientOptions target = options;
    if (const auto session = arguments.find("session"); session != arguments.end()) {
        if (!session->is_string())
            return ErrorResult("session must be a string.");
        target.session = session->get<std::string>();
    }
    AgentClient& client = clients.try_emplace(target.session, target).first->second;
    std::string error;
    const std::optional<AgentToolOutcome> outcome = tool->invoke(client, arguments, error);
    if (!outcome)
        return ErrorResult(error);
    nlohmann::json content = nlohmann::json::array();
    content.push_back(
        {{"type", "text"}, {"text", outcome->result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)}});
    for (const std::filesystem::path& image : outcome->images) {
        const std::string bytes = ReadImageForModel(
            image, outcome->fullSizeImages ? (std::numeric_limits<uint32_t>::max)() : outcome->imageLongSide);
        if (bytes.empty())
            continue;
        if (bytes.size() <= kMaximumInlineImageBytes)
            content.push_back({{"type", "image"}, {"data", TEXT::EncodeBase64(bytes)}, {"mimeType", "image/png"}});
        else
            content.push_back({{"type", "text"},
                               {"text", "Image omitted (over " + std::to_string(kMaximumInlineImageBytes >> 20u) +
                                            " MB after scaling): " + TEXT::PathToUtf8(image)}});
    }
    return {{"content", std::move(content)}, {"isError", !outcome->result.value("ok", false)}};
}

} // namespace

int RunMcpServer(const AgentClientOptions& options, bool allowSessions) {
    // 会話の名前ごとの客户端（空は人の編集器）。
    std::map<std::string, AgentClient> clients;
    // 標準入出力は改行区切りの JSON-RPC。CRLF 変換で壊さないようにバイナリにする。stdout には応答だけを書く。
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        const nlohmann::json message = nlohmann::json::parse(line, nullptr, false);
        if (message.is_discarded() || !message.is_object()) {
            ReplyError(nullptr, -32700, "Parse error");
            continue;
        }
        // id の無いものは通知。応答しない。
        if (!message.contains("id"))
            continue;
        const nlohmann::json& id = message["id"];
        const std::string method = message.value("method", std::string{});
        const nlohmann::json params = message.value("params", nlohmann::json::object());
        if (method == "initialize") {
            const std::string requested = params.is_object() ? params.value("protocolVersion", std::string{}) : "";
            std::string_view version = kSupportedProtocols.front();
            for (std::string_view supported : kSupportedProtocols)
                if (supported == requested)
                    version = supported;
            Reply(id, {{"protocolVersion", std::string(version)},
                       {"capabilities", {{"tools", {{"listChanged", false}}}}},
                       {"serverInfo", {{"name", "hikari"}, {"version", "1"}}},
                       {"instructions", AgentUsageInstructions(allowSessions)}});
        } else if (method == "ping") {
            Reply(id, nlohmann::json::object());
        } else if (method == "tools/list") {
            Reply(id, ToolList(allowSessions));
        } else if (method == "tools/call") {
            // 引数の型違いなどの例外で、智能体のセッションの間動き続ける MCP サーバーごと終わらせない。
            try {
                Reply(id, CallTool(clients, options, allowSessions, params));
            } catch (const std::exception& exception) {
                Reply(id, ErrorResult(std::string("Tool call failed: ") + exception.what()));
            }
        } else {
            ReplyError(id, -32601, "Method not found: " + method);
        }
    }
    return 0;
}

} // namespace HIKARI::AGENT_CLI
