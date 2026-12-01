#ifndef XH_DEBUG_MCP_HPP
#define XH_DEBUG_MCP_HPP

#include <string>

#include "api.hpp"
#include "json.hpp"

namespace xh::debug
{
/// 处理一条 MCP JSON-RPC 请求；通知（无 id）返回 null Json
Json McpHandle(Api* api, const Json& request);

/// MCP stdio 模式（每行一条 JSON-RPC），读到 EOF 返回
int RunMcpStdio(Api* api);
}  // namespace xh::debug

#endif
