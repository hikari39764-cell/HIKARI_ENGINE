#pragma once

#include "HIKARI_AgentClient.h"

namespace HIKARI::AGENT_CLI {

// 標準入出力の MCP サーバー（JSON-RPC 2.0、改行区切り）。道具は AgentTools() の表。標準入力が閉じたら返る。
// 道具の session 引数ごとに客户端を持つ（無ければ options.session、通常は人の編集器）。
int RunMcpServer(const AgentClientOptions& options);

} // namespace HIKARI::AGENT_CLI
