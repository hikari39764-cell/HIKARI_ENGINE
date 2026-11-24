#pragma once

#include "HIKARI_AgentClient.h"

namespace HIKARI::AGENT_CLI {

// 標準入出力の MCP サーバー（JSON-RPC 2.0、改行区切り）。道具は AgentTools() の表。標準入力が閉じたら返る。
// 道具の session 引数ごとに客户端を持つ（無ければ options.session、通常は人の編集器）。
// allowSessions が偽（hikari mcp --no-sessions）なら無頭の会話を使わせない：hikari_session を表に出さず、session 引数も
// 受けない。編集器の面板が起こす智能体向け（会話は審批なしで動くので、面板の审批を迂回できてしまう）。
int RunMcpServer(const AgentClientOptions& options, bool allowSessions = true);

} // namespace HIKARI::AGENT_CLI
