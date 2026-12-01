#include "api.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace xh::debug
{
namespace
{
Json jobj(std::initializer_list<std::pair<std::string, Json>> items)
{
    Json j = Json::Object();
    for (const auto& kv : items)
    {
        j[kv.first] = kv.second;
    }
    return j;
}

Json jarr(std::initializer_list<Json> items)
{
    Json j = Json::Array();
    for (const auto& v : items)
    {
        j.push_back(v);
    }
    return j;
}

Json prop(const std::string& type, const std::string& description)
{
    return jobj({{"type", Json(type)}, {"description", Json(description)}});
}

Json schema_object(Json properties, Json required = Json::Array())
{
    return jobj({{"type", Json("object")},
                 {"properties", std::move(properties)},
                 {"required", std::move(required)}});
}

Json tool(const std::string& name, const std::string& description, Json input_schema)
{
    return jobj({{"name", Json(name)},
                 {"description", Json(description)},
                 {"inputSchema", std::move(input_schema)}});
}
}  // namespace

Json Api::status()
{
    if (session_ == nullptr) return Json::Object();
    return session_->status();
}

Json Api::start(const Json& params)
{
    if (session_ == nullptr) return Json::Object();

    SessionConfig cfg;
    cfg.elf = params["elf"].as_string();
    if (params.has("gdb")) cfg.gdb_path = params["gdb"].as_string();
    if (params.has("mode")) cfg.mode = params["mode"].as_string();
    if (params.has("server_cmd")) cfg.server_cmd = params["server_cmd"].as_string();
    if (params.has("target")) cfg.target = params["target"].as_string();
    if (params.has("gdb_args")) cfg.gdb_args = params["gdb_args"].as_string();
    if (params.has("reset")) cfg.reset_on_connect = params["reset"].as_bool(true);
    if (params.has("load")) cfg.load_after_connect = params["load"].as_bool(false);

    session_->Stop();
    std::string err;
    if (!session_->Start(cfg, &err))
    {
        return jobj({{"ok", Json(false)}, {"error", Json(err)}});
    }
    return session_->status();
}


namespace
{
std::string watches_file()
{
    const char* la = std::getenv("LOCALAPPDATA");
    std::filesystem::path dir =
        la != nullptr ? std::filesystem::path(la) / "X-HiBer-NeoKeil"
                      : std::filesystem::temp_directory_path() / "X-HiBer-NeoKeil";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / "watches.json").string();
}

Json watches_load()
{
    const std::string path = watches_file();
    std::ifstream in(path);
    Json items = Json::Array();
    if (in)
    {
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!text.empty())
        {
            Json root = Json::parse(text);
            const Json& arr = root["items"];
            if (arr.is_array()) items = arr;
        }
    }
    Json d = Json::Object();
    d["items"] = items;
    Json out = Json::Object();
    out["ok"] = true;
    out["data"] = d;
    return out;
}

Json watches_save(const Json& items)
{
    if (!items.is_array())
    {
        Json out = Json::Object();
        out["ok"] = false;
        out["error"] = "items 必须是数组";
        return out;
    }
    Json root = Json::Object();
    root["items"] = items;
    std::ofstream out_file(watches_file(), std::ios::binary | std::ios::trunc);
    if (out_file)
    {
        const std::string text = root.dump();
        out_file.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
    Json out = Json::Object();
    out["ok"] = true;
    return out;
}
} // namespace
Api::Api(DebugSession* session) : session_(session) {}

Api::~Api()
{
    worker_run_ = false;
    worker_cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void Api::worker_loop()
{
    while (worker_run_)
    {
        {
            std::unique_lock<std::mutex> lk(worker_mu_);
            worker_cv_.wait_for(lk, std::chrono::milliseconds(700));
            if (!worker_run_) break;
        }

        std::vector<std::string> exprs;
        int depth = 1;
        {
            std::lock_guard<std::mutex> lk(worker_mu_);
            /* 面板关闭 / 不再轮询 5 s 后停止采样，避免无意义的停机 */
            if (watch_exprs_.empty()) continue;
            const auto idle = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - last_request_)
                                  .count();
            if (idle > 5000)
            {
                watch_exprs_.clear();
                continue;
            }
            exprs = watch_exprs_;
            depth = watch_depth_;
        }

        Json snap = (session_ != nullptr) ? session_->vars(exprs, depth) : Json();
        {
            std::lock_guard<std::mutex> lk(worker_mu_);
            watch_snapshot_ = std::move(snap);
        }
    }
}

Json Api::vars_cached(const Json& params)
{
    std::vector<std::string> exprs;
    const Json& arr = params["exprs"];
    if (arr.is_array())
    {
        for (size_t i = 0; i < arr.size(); ++i) exprs.push_back(arr[i].as_string());
    }
    if (exprs.empty())
    {
        Json d = Json::Object();
        d["items"] = Json::Array();
        Json out = Json::Object();
        out["ok"] = true;
        out["data"] = d;
        return out;
    }

    bool start_worker = false;
    {
        std::lock_guard<std::mutex> lk(worker_mu_);
        watch_exprs_ = exprs;
        watch_depth_ = static_cast<int>(params["depth"].as_int(1));
        last_request_ = std::chrono::steady_clock::now();
        if (!worker_.joinable())
        {
            worker_run_ = true;
            worker_ = std::thread([this] { worker_loop(); });
            start_worker = true;
        }
    }
    if (start_worker) worker_cv_.notify_all();

    std::lock_guard<std::mutex> lk(worker_mu_);
    if (watch_snapshot_.is_null())
    {
        Json d = Json::Object();
        d["items"] = Json::Array();
        Json out = Json::Object();
        out["ok"] = true;
        out["data"] = d;
        out["pending"] = true;
        return out;
    }
    return watch_snapshot_;
}

Json Api::call(const std::string& method, const Json& params)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_ == nullptr)
    {
        return jobj({{"ok", Json(false)}, {"error", Json("no session")}});
    }

    if (method == "status") return session_->status();
    if (method == "start") return start(params);
    if (method == "stop")
    {
        session_->Stop();
        return session_->status();
    }
    if (method == "run") return session_->run();
    if (method == "pause") return session_->pause();
    if (method == "reset") return session_->reset();
    if (method == "step_over") return session_->step_over();
    if (method == "step_in") return session_->step_in();
    if (method == "step_out") return session_->step_out();
    if (method == "break_insert") return session_->break_insert(params["location"].as_string());
    if (method == "break_delete") return session_->break_delete(params["number"].as_string());
    if (method == "break_list") return session_->breakpoints();
    if (method == "eval") return session_->eval(params["expr"].as_string());
    if (method == "var")
        return session_->var_tree(params["expr"].as_string(),
                                  static_cast<int>(params["depth"].as_int(2)));
    if (method == "vars") return vars_cached(params);
    if (method == "var_set")
        return session_->var_set(params["expr"].as_string(), params["value"].as_string());
    if (method == "watches_get") return watches_load();
    if (method == "watches_set") return watches_save(params["items"]);
    if (method == "registers") return session_->registers();
    if (method == "memory")
        return session_->memory(params["addr"].as_string(),
                                static_cast<int>(params["len"].as_int(64)));
    if (method == "instances")
        return session_->instances(params["filter"].as_string(),
                                   static_cast<int>(params["max"].as_int(200)));
    if (method == "stack") return session_->stack();
    if (method == "threads") return session_->threads();
    if (method == "console")
        return session_->console_tail(static_cast<int>(params["max"].as_int(200)));
    if (method == "servers") return DebugSession::DetectServers();

    return jobj({{"ok", Json(false)}, {"error", Json("unknown method: " + method)}});
}

Json Api::tools() const
{
    Json tools = Json::Array();

    tools.push_back(tool("debug_status", "Get current debug session status", schema_object(Json::Object())));
    tools.push_back(tool(
        "debug_start",
        "Start a debug session against an ELF file (attach/openocd/stlink/jlink/custom/local)",
        schema_object(jobj({{"elf", prop("string", "Path to ELF file")},
                            {"gdb", prop("string", "Path to gdb executable")},
                            {"mode", prop("string", "attach|openocd|stlink|jlink|custom|local")},
                            {"server_cmd", prop("string", "Custom debug server command line")},
                            {"target", prop("string", "GDB remote target, e.g. extended-remote localhost:3333")},
                            {"reset", prop("boolean", "Reset and halt after connect")}}),
                      jarr({Json("elf")}))));
    tools.push_back(tool("debug_stop", "Stop the debug session", schema_object(Json::Object())));
    tools.push_back(tool("debug_run", "Continue / start the target", schema_object(Json::Object())));
    tools.push_back(tool("debug_pause", "Interrupt the running target", schema_object(Json::Object())));
    tools.push_back(tool("debug_reset", "Reset and halt the target", schema_object(Json::Object())));
    tools.push_back(tool("debug_step_over", "Step over one line", schema_object(Json::Object())));
    tools.push_back(tool("debug_step_in", "Step into a function", schema_object(Json::Object())));
    tools.push_back(tool("debug_step_out", "Run until current function returns",
                         schema_object(Json::Object())));
    tools.push_back(tool("debug_break_insert", "Insert a breakpoint",
                         schema_object(jobj({{"location", prop("string", "file:line, function or *addr")}}),
                                       jarr({Json("location")}))));
    tools.push_back(tool("debug_break_delete", "Delete a breakpoint",
                         schema_object(jobj({{"number", prop("string", "Breakpoint number")}}),
                                       jarr({Json("number")}))));
    tools.push_back(tool("debug_break_list", "List breakpoints", schema_object(Json::Object())));
    tools.push_back(tool("debug_eval", "Evaluate an expression in the target",
                         schema_object(jobj({{"expr", prop("string", "Expression")}}),
                                       jarr({Json("expr")}))));
    tools.push_back(tool("debug_var", "Read a variable/struct/object as a tree",
                         schema_object(jobj({{"expr", prop("string", "Expression")},
                                             {"depth", prop("integer", "Tree depth (0-4)")}}),
                                       jarr({Json("expr")}))));
    tools.push_back(tool("debug_registers", "Read all CPU registers", schema_object(Json::Object())));
    tools.push_back(tool("debug_memory", "Read target memory as hex",
                         schema_object(jobj({{"addr", prop("string", "Address, e.g. 0x20000000")},
                                             {"len", prop("integer", "Length in bytes")}}),
                                       jarr({Json("addr")}))));
    tools.push_back(tool("debug_instances",
                         "Query existing global/static variables by name regex (quick instance search)",
                         schema_object(jobj({{"filter", prop("string", "Name regex, e.g. chassis_.*")},
                                             {"max", prop("integer", "Max results")}}))));
    tools.push_back(tool("debug_stack", "Read the call stack", schema_object(Json::Object())));
    tools.push_back(tool("debug_threads", "List threads", schema_object(Json::Object())));
    tools.push_back(tool("debug_console", "Read recent gdb console output", schema_object(Json::Object())));
    tools.push_back(tool("debug_servers", "Detect available debug servers (openocd/ST-LINK/JLink)",
                         schema_object(Json::Object())));
    return tools;
}
}  // namespace xh::debug
