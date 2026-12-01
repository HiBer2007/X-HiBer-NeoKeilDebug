#include "mcp.hpp"

#include <cstdio>
#include <string>

namespace xh::debug
{
namespace
{
Json rpc_error(const Json& id, int code, const std::string& message)
{
    Json r = Json::Object();
    r["jsonrpc"] = "2.0";
    r["id"] = id;
    Json err = Json::Object();
    err["code"] = code;
    err["message"] = message;
    r["error"] = err;
    return r;
}

Json rpc_result(const Json& id, Json result)
{
    Json r = Json::Object();
    r["jsonrpc"] = "2.0";
    r["id"] = id;
    r["result"] = std::move(result);
    return r;
}

const char* ToolToApi(const std::string& tool)
{
    if (tool == "debug_status") return "status";
    if (tool == "debug_start") return "start";
    if (tool == "debug_stop") return "stop";
    if (tool == "debug_run") return "run";
    if (tool == "debug_pause") return "pause";
    if (tool == "debug_reset") return "reset";
    if (tool == "debug_step_over") return "step_over";
    if (tool == "debug_step_in") return "step_in";
    if (tool == "debug_step_out") return "step_out";
    if (tool == "debug_break_insert") return "break_insert";
    if (tool == "debug_break_delete") return "break_delete";
    if (tool == "debug_break_list") return "break_list";
    if (tool == "debug_eval") return "eval";
    if (tool == "debug_var") return "var";
    if (tool == "debug_live_start") return "live_start";
    if (tool == "debug_live_stop") return "live_stop";
    if (tool == "debug_live_state") return "live_state";
    if (tool == "debug_registers") return "registers";
    if (tool == "debug_memory") return "memory";
    if (tool == "debug_instances") return "instances";
    if (tool == "debug_stack") return "stack";
    if (tool == "debug_threads") return "threads";
    if (tool == "debug_console") return "console";
    if (tool == "debug_servers") return "servers";
    return nullptr;
}
}  // namespace

Json McpHandle(Api* api, const Json& request)
{
    if (!request.is_object())
    {
        return rpc_error(Json(), -32700, "parse error");
    }

    const bool is_notification = !request.has("id");
    const Json id = request["id"];
    const std::string method = request["method"].as_string();

    if (method == "initialize")
    {
        Json result = Json::Object();
        result["protocolVersion"] = "2024-11-05";
        Json caps = Json::Object();
        caps["tools"] = Json::Object();
        result["capabilities"] = caps;
        Json info = Json::Object();
        info["name"] = "xh-neokeil-debug";
        info["version"] = "0.1.0";
        result["serverInfo"] = info;
        return rpc_result(id, result);
    }

    if (method == "notifications/initialized" || method == "initialized")
    {
        return Json();
    }

    if (method == "ping")
    {
        return rpc_result(id, Json::Object());
    }

    if (method == "tools/list")
    {
        Json result = Json::Object();
        result["tools"] = api->tools();
        return rpc_result(id, result);
    }

    if (method == "tools/call")
    {
        const Json params = request["params"];
        const std::string name = params["name"].as_string();
        const Json args = params["arguments"];
        const char* api_method = ToolToApi(name);
        if (api_method == nullptr)
        {
            return rpc_error(id, -32602, "unknown tool: " + name);
        }
        Json value = api->call(api_method, args);

        const bool ok = value["ok"].as_bool(false);
        Json result = Json::Object();
        Json content = Json::Object();
        content["type"] = "text";
        content["text"] = value.dump();
        Json items = Json::Array();
        items.push_back(content);
        result["content"] = items;
        result["isError"] = !ok;
        return rpc_result(id, result);
    }

    if (method == "resources/list")
    {
        Json result = Json::Object();
        result["resources"] = Json::Array();
        return rpc_result(id, result);
    }

    if (is_notification)
    {
        return Json();
    }
    return rpc_error(id, -32601, "method not found: " + method);
}

int RunMcpStdio(Api* api)
{
    std::string line;
    char buffer[65536];
    while (std::fgets(buffer, sizeof(buffer), stdin) != nullptr)
    {
        line = buffer;
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.empty()) continue;

        std::string err;
        Json req = Json::parse(line, &err);
        if (!err.empty())
        {
            Json resp = rpc_error(Json(), -32700, "parse error: " + err);
            std::printf("%s\n", resp.dump().c_str());
            std::fflush(stdout);
            continue;
        }

        Json resp = McpHandle(api, req);
        if (!resp.is_null())
        {
            std::printf("%s\n", resp.dump().c_str());
            std::fflush(stdout);
        }
    }
    return 0;
}
}  // namespace xh::debug
