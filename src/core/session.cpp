#include "session.hpp"

#include <chrono>
#include <cstdlib>
#include <functional>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <cctype>

namespace xh::debug
{
namespace
{
std::string quote_mi(const std::string& s)
{
    std::string out = "\"";
    for (char c : s)
    {
        if (c == '\\' || c == '"') out += '\\';
        out += c;
    }
    out += '"';
    return out;
}

void sleep_ms(int ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

std::string json_escape(const std::string& s) { return Json(s).dump(); }
}  // namespace

DebugSession::~DebugSession() { Stop(); }

bool DebugSession::exec(const std::string& cmd, MiRecord* out, std::string* err, int timeout)
{
    /* 会话可能刚被 Stop() 断开（gdb_ 为空），这里必须兜底，
     * 否则空指针解引用会在 GdbClient::Exec 里直接崩溃。 */
    if (!gdb_)
    {
        if (err != nullptr) *err = "not connected";
        return false;
    }
    return gdb_->Exec(cmd, out, err, timeout);
}

bool DebugSession::exec_console(const std::string& cmd, MiRecord* out, std::string* err,
                                int timeout)
{
    if (!gdb_)
    {
        if (err != nullptr) *err = "not connected";
        return false;
    }
    return gdb_->ExecConsole(cmd, out, err, timeout);
}

Json DebugSession::ok(Json value)
{
    Json r = Json::Object();
    r["ok"] = true;
    if (!value.is_null()) r["data"] = std::move(value);
    return r;
}

Json DebugSession::fail(const std::string& message)
{
    last_error_ = message;
    Json r = Json::Object();
    r["ok"] = false;
    r["error"] = message;
    return r;
}

bool DebugSession::Start(const SessionConfig& cfg, std::string* error)
{
    if (started_) return true;
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);

    cfg_ = cfg;
    if (cfg_.elf.empty())
    {
        if (error != nullptr) *error = "elf path required";
        return false;
    }

    std::string server_cmd = cfg_.server_cmd;
    std::string target = cfg_.target;

    if (cfg_.mode == "openocd")
    {
        if (server_cmd.empty())
        {
            /* 4444/6666 可能被 Windows 动态端口排除（如 Hyper-V 预留），
             * 默认关掉 telnet/tcl，只保留 GDB 端口 */
            server_cmd =
                "openocd -f interface/stlink.cfg -f target/stm32f4x.cfg "
                "-c \"telnet_port disabled\" -c \"tcl_port disabled\" -c \"gdb_port 3333\"";
        }
        if (target.empty()) target = "extended-remote localhost:3333";
    }
    else if (cfg_.mode == "jlink")
    {
        if (server_cmd.empty())
        {
            server_cmd =
                "JLinkGDBServerCL -device STM32F407IG -if SWD -speed 4000 -port 2331 -noir";
        }
        if (target.empty()) target = "extended-remote localhost:2331";
    }
    else if (cfg_.mode == "stlink")
    {
        if (server_cmd.empty())
        {
            server_cmd = "ST-LINK_gdbserver -p 61234";
        }
        if (target.empty()) target = "extended-remote localhost:61234";
    }
    else if (cfg_.mode == "attach")
    {
        if (target.empty()) target = "extended-remote localhost:3333";
    }
    else if (cfg_.mode == "local")
    {
        target.clear();
    }
    else if (cfg_.mode != "custom")
    {
        if (error != nullptr) *error = "unknown mode: " + cfg_.mode;
        return false;
    }

    std::string server_log;
    if (!server_cmd.empty() && !target.empty())
    {
        server_ = std::make_unique<Process>();
        std::string serr;
        if (!server_->Start(server_cmd, &serr))
        {
            if (error != nullptr) *error = "start debug server failed: " + serr;
            return false;
        }

        /* 等服务器就绪：失败（找不到探针等）要立刻报错，
         * 否则会一直等到 GDB 连接超时（实测 40s+）。 */
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
        bool ready = false;
        std::string& log_tail = server_log;
        while (std::chrono::steady_clock::now() < deadline)
        {
            std::string line;
            if (server_->ReadLine(&line, 200))
            {
                if (log_tail.size() < 4000) log_tail += line + "\n";
                if (line.find("Listening on port") != std::string::npos)
                {
                    ready = true;
                    break;
                }
                if (line.find("Error:") != std::string::npos) break;
            }
            if (!server_->running()) break;
        }
        if (!ready)
        {
            const bool alive = server_->running();
            if (!alive || log_tail.find("Error:") != std::string::npos)
            {
                server_->Terminate();
                server_.reset();
                if (error != nullptr)
                {
                    *error = "调试服务器启动失败";
                    if (!log_tail.empty()) *error += ": " + log_tail;
                }
                return false;
            }
        }
    }

    gdb_ = std::make_unique<GdbClient>();
    std::vector<std::string> args;
    args.push_back(cfg_.elf);
    if (!cfg_.gdb_args.empty())
    {
        std::string cur;
        for (char c : cfg_.gdb_args)
        {
            if (c == ' ')
            {
                if (!cur.empty()) args.push_back(cur);
                cur.clear();
            }
            else
            {
                cur += c;
            }
        }
        if (!cur.empty()) args.push_back(cur);
    }

    std::string gerr;
    if (!gdb_->Start(cfg_.gdb_path, args, &gerr))
    {
        if (error != nullptr) *error = "start gdb failed: " + gerr;
        Stop();
        return false;
    }

    if (!target.empty())
    {
        MiRecord r;
        std::string cerr;
        bool connected = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::chrono::steady_clock::now() < deadline)
        {
            /* ST-LINK_gdbserver 连接 + halt 实测约 2.1 s；这里给 5 s 足够，
             * 连不上（端口没监听）就快速失败，不再干等 40 s。 */
            if (exec("-target-select " + target, &r, &cerr, 5000))
            {
                connected = true;
                break;
            }
            if (cerr.find("Connection timed out") != std::string::npos ||
                cerr.find("Connection refused") != std::string::npos ||
                cerr.find("No route to host") != std::string::npos)
            {
                break;
            }
            sleep_ms(200);
        }
        if (!connected)
        {
            std::string detail = cerr;
            if (server_)
            {
                std::string line;
                while (server_->ReadLine(&line, 30)) server_log += line + "\n";
                if (!server_->running()) detail += "；调试服务器已退出";
            }
            if (server_log.find("Error:") != std::string::npos)
            {
                const size_t pos = server_log.find("Error:");
                detail += "；服务器输出: " + server_log.substr(pos, 300);
            }
            if (error != nullptr) *error = "target connect failed: " + detail;
            Stop();
            return false;
        }

        if (cfg_.load_after_connect)
        {
            exec_console("load", &r, &cerr, 60000);
        }
        if (cfg_.reset_on_connect)
        {
            /* ST-LINK_gdbserver 不认 "reset halt" 选项，退化为 "reset"；
             * 失败也无妨：连接后目标本来就在复位向量处停住。 */
            if (!exec_console("monitor reset halt", &r, &cerr, 5000))
            {
                exec_console("monitor reset", &r, &cerr, 5000);
            }
        }
    }

    /* 非停止模式（运行中读内存）在多数 GDB stub 上不可用，且会让 run 直接失败，
     * 这里保持关闭；运行中观测走“短暂停机读取”。 */
    non_stop_live_ = false;

    started_ = true;
    {
        std::lock_guard<std::mutex> lk(state_mutex_);
        state_ = "stopped";
        stop_reason_ = "connect";
    }
    return true;
}

void DebugSession::Stop()
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    started_ = false;
    if (gdb_)
    {
        gdb_->Stop();
        gdb_.reset();
    }
    if (server_)
    {
        server_->Terminate();
        server_.reset();
    }
    non_stop_live_ = false;
    var_cache_.clear();
    std::lock_guard<std::mutex> lk(state_mutex_);
    state_ = "disconnected";
    stop_reason_.clear();
    location_.clear();
    read_halt_ = false;
}

void DebugSession::Pump()
{
    if (!gdb_) return;
    std::vector<MiRecord> events;
    gdb_->DrainEvents(&events);
    std::lock_guard<std::mutex> lock(state_mutex_);
    for (const auto& ev : events)
    {
        if (ev.is_async() && ev.cls == "stopped")
        {
            state_ = "stopped";
            const MiValue* reason = ev.payload.find("reason");
            stop_reason_ = (reason != nullptr) ? reason->as_string() : "";
            const MiValue* frame = ev.payload.find("frame");
            if (frame != nullptr)
            {
                const MiValue* file = frame->find("file");
                const MiValue* line = frame->find("line");
                const MiValue* func = frame->find("func");
                location_.clear();
                if (file != nullptr) location_ = file->as_string();
                if (line != nullptr) location_ += ":" + line->as_string();
                if (func != nullptr) location_ += " " + func->as_string();
            }
        }
        else if (ev.is_async() && ev.cls == "running")
        {
            state_ = "running";
        }
        else if (ev.is_async() && (ev.cls == "exited-normally" || ev.cls == "exited"))
        {
            state_ = "exited";
        }
    }
}

Json DebugSession::status()
{
    /* 与 Stop()/Start() 串行：否则 live_start 里的 session_->Stop() 会把 gdb_ 置空，
     * 而 UI 的状态轮询正在 Pump()，造成 use-after-free 崩溃。 */
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    Pump();
    Json s = Json::Object();
    s["started"] = started_.load();
    s["mode"] = cfg_.mode;
    s["elf"] = cfg_.elf;
    s["gdb"] = cfg_.gdb_path;
    s["error"] = last_error_;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        /* 读取期间的临时停机不要暴露给 UI，避免面板“已停止/运行中”闪烁 */
        s["state"] = (read_halt_ && state_ == "stopped") ? "running" : state_;
        s["stop_reason"] = stop_reason_;
        s["location"] = location_;
    }
    return ok(s);
}

Json DebugSession::run()
{
    if (!started_.load()) return fail("not started");
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    Pump();
    if (state_snapshot() == "running") return status();
    MiRecord r;
    std::string err;
    if (state_snapshot() == "exited")
    {
        first_run_ = true;
    }
    const char* cmd = "-exec-continue";
    if (first_run_)
    {
        cmd = "-exec-run";
        first_run_ = false;
    }
    if (!exec(cmd, &r, &err))
    {
        return fail("run failed: " + err);
    }
    set_state("running");
    /* 给目标一点时间跑到断点，尽快把状态同步给 UI */
    for (int i = 0; i < 10; ++i)
    {
        sleep_ms(20);
        Pump();
        const std::string st = state_snapshot();
        if (st == "stopped" || st == "exited") break;
    }
    return status();
}

Json DebugSession::pause()
{
    if (!started_.load()) return fail("not started");
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    Pump();
    if (state_snapshot() != "running") return status();
    MiRecord r;
    std::string err;
    if (!exec("-exec-interrupt", &r, &err, 3000))
    {
        return fail("interrupt failed: " + err);
    }
    for (int i = 0; i < 60; ++i)
    {
        sleep_ms(5);
        Pump();
        const std::string st = state_snapshot();
        if (st == "stopped" || st == "exited") break;
    }
    return status();
}

Json DebugSession::reset()
{
    if (!started_.load()) return fail("not started");
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    MiRecord r;
    std::string err;
    if (cfg_.mode == "local")
    {
        return fail("reset not supported in local mode");
    }
    if (!exec_console("monitor reset halt", &r, &err, 5000))
    {
        return fail("reset failed: " + err);
    }
    {
        std::lock_guard<std::mutex> lk(state_mutex_);
        state_ = "stopped";
        stop_reason_ = "reset";
        read_halt_ = false;
    }
    return status();
}

Json DebugSession::step_over()
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    MiRecord r;
    std::string err;
    if (!exec("-exec-next", &r, &err))
    {
        return fail("step over failed: " + err);
    }
    for (int i = 0; i < 25; ++i)
    {
        sleep_ms(20);
        Pump();
        const std::string st = state_snapshot();
        if (st == "stopped" || st == "exited") break;
    }
    return status();
}

Json DebugSession::step_in()
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    MiRecord r;
    std::string err;
    if (!exec("-exec-step", &r, &err))
    {
        return fail("step in failed: " + err);
    }
    for (int i = 0; i < 25; ++i)
    {
        sleep_ms(20);
        Pump();
        const std::string st = state_snapshot();
        if (st == "stopped" || st == "exited") break;
    }
    return status();
}

Json DebugSession::step_out()
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    MiRecord r;
    std::string err;
    if (!exec("-exec-finish", &r, &err))
    {
        return fail("step out failed: " + err);
    }
    for (int i = 0; i < 50; ++i)
    {
        sleep_ms(20);
        Pump();
        const std::string st = state_snapshot();
        if (st == "stopped" || st == "exited") break;
    }
    return status();
}

Json DebugSession::break_insert(const std::string& location)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    MiRecord r;
    std::string err;
    if (!exec("-break-insert " + location, &r, &err))
    {
        return fail("break insert failed: " + err);
    }
    const MiValue* bkpt = r.payload.find("bkpt");
    Json b = Json::Object();
    if (bkpt != nullptr)
    {
        const MiValue* num = bkpt->find("number");
        const MiValue* file = bkpt->find("file");
        const MiValue* line = bkpt->find("line");
        const MiValue* func = bkpt->find("func");
        const MiValue* addr = bkpt->find("addr");
        b["number"] = (num != nullptr) ? num->as_string() : "";
        b["file"] = (file != nullptr) ? file->as_string() : "";
        b["line"] = (line != nullptr) ? line->as_string() : "";
        b["func"] = (func != nullptr) ? func->as_string() : "";
        b["addr"] = (addr != nullptr) ? addr->as_string() : "";
    }
    return ok(b);
}

Json DebugSession::break_delete(const std::string& number)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    MiRecord r;
    std::string err;
    if (!exec("-break-delete " + number, &r, &err))
    {
        return fail("break delete failed: " + err);
    }
    return ok();
}

Json DebugSession::breakpoints()
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    MiRecord r;
    std::string err;
    if (!exec("-break-list", &r, &err))
    {
        return fail("break list failed: " + err);
    }
    Json out = Json::Array();
    const MiValue* table = r.payload.find("BreakpointTable");
    if (table != nullptr)
    {
        const MiValue* body = table->find("body");
        if (body != nullptr && body->is_list())
        {
            for (const auto& item : body->list)
            {
                const MiValue* bkpt = item.find("bkpt");
                if (bkpt == nullptr) continue;
                Json b = Json::Object();
                for (const char* key : {"number", "type", "disp", "enabled", "addr", "func", "file",
                                        "fullname", "line", "times", "thread"})
                {
                    const MiValue* v = bkpt->find(key);
                    b[key] = (v != nullptr) ? v->as_string() : "";
                }
                out.push_back(b);
            }
        }
    }
    return ok(out);
}

std::string DebugSession::state_snapshot()
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return state_;
}

void DebugSession::set_state(const std::string& state)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    state_ = state;
}

bool DebugSession::begin_read(bool* resumed)
{
    if (resumed != nullptr) *resumed = false;
    if (!started_.load() || gdb_ == nullptr) return false;

    Pump();
    if (state_snapshot() != "running") return true;

    /* 目标运行中时 GDB 读不到内存：临时停机读一次，读完恢复运行。 */
    MiRecord r;
    std::string err;
    if (!exec("-exec-interrupt", &r, &err, 3000)) return false;

    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        read_halt_ = true;
    }
    for (int i = 0; i < 300; ++i)
    {
        sleep_ms(2);
        Pump();
        const std::string st = state_snapshot();
        if (st == "stopped" || st == "exited") break;
    }
    if (state_snapshot() != "stopped")
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        read_halt_ = false;
        return false;
    }
    if (resumed != nullptr) *resumed = true;
    return true;
}

void DebugSession::end_read(bool resumed)
{
    if (!resumed) return;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        read_halt_ = false;
    }
    MiRecord r;
    std::string err;
    if (exec("-exec-continue", &r, &err, 3000))
    {
        set_state("running");
        Pump();
    }
}

namespace
{
bool all_ok(const Json& items)
{
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (!items[i]["ok"].as_bool(false)) return false;
    }
    return true;
}
}  // namespace

Json DebugSession::eval(const std::string& expr)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    Pump();
    bool resumed = false;
    if (state_snapshot() == "running" && !non_stop_live_)
    {
        if (!begin_read(&resumed)) return fail("未连接或目标忙");
    }
    MiRecord r;
    std::string err;
    bool got = exec("-data-evaluate-expression " + quote_mi(expr), &r, &err);
    if (!got && state_snapshot() == "running" && non_stop_live_ && begin_read(&resumed))
    {
        got = exec("-data-evaluate-expression " + quote_mi(expr), &r, &err);
    }
    end_read(resumed);
    if (!got) return fail("eval failed: " + err);
    const MiValue* v = r.payload.find("value");
    Json data = Json::Object();
    data["expr"] = expr;
    data["value"] = (v != nullptr) ? v->as_string() : "";
    return ok(std::move(data));
}

Json DebugSession::var_tree(const std::string& expr, int depth)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    Pump();
    bool resumed = false;
    if (state_snapshot() == "running" && !non_stop_live_)
    {
        if (!begin_read(&resumed)) return fail("未连接或目标忙");
    }
    Json r = var_tree_impl(expr, depth);
    if (!r["ok"].as_bool(false) && state_snapshot() == "running" && non_stop_live_ && begin_read(&resumed))
    {
        r = var_tree_impl(expr, depth);
    }
    end_read(resumed);
    return r;
}

Json DebugSession::vars(const std::vector<std::string>& exprs, int depth)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    Pump();
    bool resumed = false;
    if (state_snapshot() == "running" && !non_stop_live_)
    {
        if (!begin_read(&resumed)) return fail("未连接或目标忙");
    }
    Json items = Json::Array();
    for (const auto& e : exprs) items.push_back(var_tree_impl(e, depth));
    if (state_snapshot() == "running" && non_stop_live_ && !all_ok(items) &&
        begin_read(&resumed))
    {
        items = Json::Array();
        for (const auto& e : exprs) items.push_back(var_tree_impl(e, depth));
    }
    end_read(resumed);
    Json data = Json::Object();
    data["items"] = std::move(items);
    return ok(std::move(data));
}

namespace
{
double ms_since(std::chrono::steady_clock::time_point t0)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}
}  // namespace

Json DebugSession::profile_vars(const std::vector<std::string>& exprs)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    Pump();
    const auto t_begin = std::chrono::steady_clock::now();
    bool resumed = false;
    if (state_snapshot() == "running" && !non_stop_live_)
    {
        if (!begin_read(&resumed)) return fail("未连接或目标忙");
    }
    const double halt_ms = ms_since(t_begin);

    Json items = Json::Array();
    double sum_ms = 0;
    for (const auto& e : exprs)
    {
        const auto t0 = std::chrono::steady_clock::now();
        Json tree = var_tree_impl(e, 1);
        const double ms = ms_since(t0);
        sum_ms += ms;
        Json it = Json::Object();
        it["expr"] = e;
        it["ms"] = ms;
        it["ok"] = tree["ok"].as_bool(false);
        items.push_back(it);
    }

    const auto t_resume = std::chrono::steady_clock::now();
    end_read(resumed);
    const double resume_ms = ms_since(t_resume);

    Json d = Json::Object();
    d["halt_ms"] = halt_ms;
    d["resume_ms"] = resume_ms;
    d["expr_ms"] = sum_ms;
    d["total_ms"] = halt_ms + sum_ms + resume_ms;
    d["items"] = items;
    return ok(d);
}

Json DebugSession::resolve_live(const std::vector<std::string>& exprs)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    Pump();
    bool resumed = false;
    if (state_snapshot() == "running" && !non_stop_live_)
    {
        if (!begin_read(&resumed)) return fail("未连接或目标忙");
    }

    Json arr = Json::Array();
    for (const auto& e : exprs)
    {
        Json item = Json::Object();
        item["expr"] = e;
        MiRecord r;
        std::string err;
        if (!exec("-var-create - * " + quote_mi(e), &r, &err))
        {
            item["ok"] = false;
            item["error"] = err.empty() ? "var-create 失败" : err;
            arr.push_back(item);
            continue;
        }
        const MiValue* name_v = r.payload.find("name");
        const MiValue* type_v = r.payload.find("type");
        const MiValue* num_v = r.payload.find("numchild");
        const std::string var = (name_v != nullptr) ? name_v->as_string() : "";
        const std::string type = (type_v != nullptr) ? type_v->as_string() : "";
        const bool scalar = !(num_v != nullptr && num_v->as_string() != "0");

        item["ok"] = false;
        if (scalar)
        {
            MiRecord ar;
            std::string aerr;
            uint32_t addr = 0;
            uint32_t size = 0;
            bool have_addr = false;
            if (exec("-data-evaluate-expression " + quote_mi("&(" + e + ")"), &ar, &aerr))
            {
                const MiValue* av = ar.payload.find("value");
                const std::string text = (av != nullptr) ? av->as_string() : "";
                const size_t p0 = text.find("0x");
                if (p0 != std::string::npos)
                {
                    addr = static_cast<uint32_t>(std::strtoul(text.c_str() + p0, nullptr, 16));
                    have_addr = addr != 0;
                }
            }
            MiRecord sr;
            std::string serr;
            if (exec("-data-evaluate-expression " + quote_mi("sizeof(" + e + ")"), &sr, &serr))
            {
                const MiValue* sv = sr.payload.find("value");
                if (sv != nullptr) size = static_cast<uint32_t>(std::strtoul(sv->as_string().c_str(), nullptr, 10));
            }
            if (have_addr && size > 0 && size <= 8)
            {
                item["ok"] = true;
                item["type"] = type;
                item["addr"] = static_cast<long long>(addr);
                item["size"] = static_cast<long long>(size);
            }
            else
            {
                item["error"] = "无法解析地址/大小";
            }
        }
        else
        {
            item["error"] = "非标量（结构体/数组）暂不支持零停机读取";
        }
        if (!var.empty()) exec("-var-delete " + var, &r, &err, 3000);
        arr.push_back(item);
    }

    end_read(resumed);
    return ok(arr);
}

Json DebugSession::var_tree_impl(const std::string& expr, int depth)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    if (depth < 0) depth = 0;
    if (depth > 4) depth = 4;

    MiRecord r;
    std::string err;
    if (!exec("-var-create - * " + quote_mi(expr), &r, &err))
    {
        return fail("var-create failed: " + err);
    }
    const MiValue* name_v = r.payload.find("name");
    const std::string var = (name_v != nullptr) ? name_v->as_string() : "";
    const MiValue* type_v = r.payload.find("type");
    const MiValue* value_v = r.payload.find("value");
    const MiValue* numchild_v = r.payload.find("numchild");

    Json node = Json::Object();
    node["name"] = expr;
    node["type"] = (type_v != nullptr) ? type_v->as_string() : "";
    node["value"] = (value_v != nullptr) ? value_v->as_string() : "";
    node["has_children"] = (numchild_v != nullptr) && (numchild_v->as_string() != "0");
    node["children"] = Json::Array();

    /* GDB 对 C++ 结构体/类会插入 public/protected/private 伪节点；
     * 这里把它当透明节点展开，让成员直接出现在父层。 */
    std::function<void(const std::string&, int, Json&, int)> list_children =
        [&](const std::string& var_name, int depth_left, Json& out, int count_limit) {
            MiRecord cr;
            std::string cerr;
            if (!exec("-var-list-children --all-values " + var_name, &cr, &cerr, 5000))
            {
                return;
            }
            const MiValue* children = cr.payload.find("children");
            if (children == nullptr || !children->is_list())
            {
                return;
            }
            int count = 0;
            for (const auto& child_wrap : children->list)
            {
                const MiValue* child = child_wrap.find("child");
                if (child == nullptr) continue;
                const MiValue* cname = child->find("name");
                const MiValue* cexp = child->find("exp");
                const MiValue* ctype = child->find("type");
                const MiValue* cval = child->find("value");
                const MiValue* cnum = child->find("numchild");

                const std::string exp =
                    (cexp != nullptr) ? cexp->as_string()
                                      : ((cname != nullptr) ? cname->as_string() : "");

                const bool access_node = (exp == "public") || (exp == "protected") ||
                                         (exp == "private");
                if (access_node && (depth_left >= 1) && (cname != nullptr))
                {
                    list_children(cname->as_string(), depth_left - 1, out, count_limit);
                    continue;
                }

                Json c = Json::Object();
                c["name"] = exp;
                c["type"] = (ctype != nullptr) ? ctype->as_string() : "";
                c["value"] = (cval != nullptr) ? cval->as_string() : "";
                c["children"] = Json::Array();

                const bool has_more =
                    (cnum != nullptr) && (cnum->as_string() != "0") && (cname != nullptr);
                c["has_children"] = has_more;
                if ((depth_left > 1) && has_more)
                {
                    list_children(cname->as_string(), depth_left - 1, c["children"], 128);
                }
                out.push_back(c);
                if (++count >= count_limit) break;
            }
        };

    if ((numchild_v != nullptr) && (numchild_v->as_string() != "0"))
    {
        list_children(var, depth, node["children"], 128);
    }

    if (gdb_ != nullptr && !var.empty())
    {
        MiRecord del;
        std::string derr;
        exec("-var-delete " + var, &del, &derr, 3000);
    }
    return ok(node);
}
Json DebugSession::var_set(const std::string& expr, const std::string& value)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    if (gdb_ == nullptr) return fail("未连接");

    MiRecord r;
    std::string err;
    if (exec("-gdb-set var " + expr + "=" + value, &r, &err, 5000))
    {
        Json d = Json::Object();
        d["expr"] = expr;
        d["value"] = value;
        return ok(d);
    }

    std::string low = err;
    for (auto& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const bool readonly =
        low.find("cannot") != std::string::npos ||
        low.find("read-only") != std::string::npos ||
        low.find("readonly") != std::string::npos ||
        low.find("not assignable") != std::string::npos ||
        low.find("memory access") != std::string::npos ||
        low.find("forbidden") != std::string::npos ||
        low.find("protected") != std::string::npos;

    Json e = fail("写入失败: " + err);
    e["readonly"] = readonly;
    return e;
}
Json DebugSession::registers()
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    bool resumed = false;
    if (!begin_read(&resumed)) return fail("未连接或目标忙");
    MiRecord names;
    MiRecord values;
    std::string err;
    if (!exec("-data-list-register-names", &names, &err))
    {
        end_read(resumed);
        return fail("register names failed: " + err);
    }
    if (!exec("-data-list-register-values x", &values, &err))
    {
        end_read(resumed);
        return fail("register values failed: " + err);
    }

    std::vector<std::string> name_list;
    const MiValue* reg_names = names.payload.find("register-names");
    if (reg_names != nullptr && reg_names->is_list())
    {
        for (const auto& n : reg_names->list) name_list.push_back(n.as_string());
    }

    Json out = Json::Array();
    const MiValue* reg_values = values.payload.find("register-values");
    if (reg_values != nullptr && reg_values->is_list())
    {
        for (const auto& item : reg_values->list)
        {
            const MiValue* number = item.find("number");
            const MiValue* value = item.find("value");
            Json reg = Json::Object();
            int idx = (number != nullptr) ? std::atoi(number->as_string().c_str()) : -1;
            reg["name"] = (idx >= 0 && idx < static_cast<int>(name_list.size()))
                              ? name_list[static_cast<size_t>(idx)]
                              : std::to_string(idx);
            reg["value"] = (value != nullptr) ? value->as_string() : "";
            out.push_back(reg);
        }
    }
    end_read(resumed);
    return ok(out);
}

Json DebugSession::memory(const std::string& addr, int len)
{
    if (len <= 0 || len > 4096) len = 64;
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    bool resumed = false;
    if (!begin_read(&resumed)) return fail("未连接或目标忙");
    MiRecord r;
    std::string err;
    if (!exec("-data-read-memory-bytes " + addr + " " + std::to_string(len), &r, &err))
    {
        end_read(resumed);
        return fail("memory read failed: " + err);
    }
    Json out = Json::Object();
    out["addr"] = addr;
    out["len"] = len;
    std::string hex;
    const MiValue* mem = r.payload.find("memory");
    if (mem != nullptr && mem->is_list())
    {
        for (const auto& block : mem->list)
        {
            const MiValue* contents = block.find("contents");
            if (contents != nullptr) hex += contents->as_string();
        }
    }
    out["hex"] = hex;
    end_read(resumed);
    return ok(out);
}

Json DebugSession::instances(const std::string& filter, int max_results)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    if (max_results <= 0) max_results = 200;
    std::string cmd = "-symbol-info-variables";
    if (!filter.empty())
    {
        cmd += " --name " + filter;
    }
    MiRecord r;
    std::string err;
    if (!exec(cmd, &r, &err))
    {
        return fail("symbol info failed: " + err);
    }

    Json out = Json::Array();
    int count = 0;
    const MiValue* symbols = r.payload.find("symbols");
    const MiValue* debug = (symbols != nullptr) ? symbols->find("debug") : nullptr;
    if (debug != nullptr && debug->is_list())
    {
        for (const auto& file : debug->list)
        {
            const MiValue* fname = file.find("filename");
            const MiValue* fullname = file.find("fullname");
            const MiValue* syms = file.find("symbols");
            if (syms == nullptr || !syms->is_list()) continue;
            for (const auto& sym : syms->list)
            {
                const MiValue* name = sym.find("name");
                const MiValue* type = sym.find("type");
                const MiValue* line = sym.find("line");
                Json item = Json::Object();
                item["name"] = (name != nullptr) ? name->as_string() : "";
                item["type"] = (type != nullptr) ? type->as_string() : "";
                item["line"] = (line != nullptr) ? line->as_string() : "";
                item["file"] = (fname != nullptr) ? fname->as_string() : "";
                item["fullname"] = (fullname != nullptr) ? fullname->as_string() : "";
                out.push_back(item);
                if (++count >= max_results) break;
            }
            if (count >= max_results) break;
        }
    }
    return ok(out);
}

Json DebugSession::stack()
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    bool resumed = false;
    if (!begin_read(&resumed)) return fail("未连接或目标忙");
    MiRecord r;
    std::string err;
    if (!exec("-stack-list-frames", &r, &err))
    {
        end_read(resumed);
        return fail("stack list failed: " + err);
    }
    Json out = Json::Array();
    const MiValue* stack = r.payload.find("stack");
    if (stack != nullptr && stack->is_list())
    {
        for (const auto& item : stack->list)
        {
            const MiValue* frame = item.find("frame");
            if (frame == nullptr) continue;
            Json f = Json::Object();
            for (const char* key : {"level", "addr", "func", "file", "fullname", "line"})
            {
                const MiValue* v = frame->find(key);
                f[key] = (v != nullptr) ? v->as_string() : "";
            }
            out.push_back(f);
        }
    }
    end_read(resumed);
    return ok(out);
}

Json DebugSession::threads()
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    MiRecord r;
    std::string err;
    if (!exec("-thread-info", &r, &err))
    {
        return fail("thread info failed: " + err);
    }
    Json out = Json::Array();
    const MiValue* threads = r.payload.find("threads");
    if (threads != nullptr && threads->is_list())
    {
        for (const auto& item : threads->list)
        {
            Json t = Json::Object();
            for (const char* key : {"id", "name", "state"})
            {
                const MiValue* v = item.find(key);
                t[key] = (v != nullptr) ? v->as_string() : "";
            }
            out.push_back(t);
        }
    }
    return ok(out);
}

Json DebugSession::console_tail(int max_lines, int timeout_ms)
{
    std::lock_guard<std::recursive_mutex> lock(read_mutex_);
    Json out = Json::Array();
    if (!gdb_) return ok(out);
    std::string line;
    while (static_cast<int>(out.size()) < max_lines && gdb_->WaitConsole(&line, timeout_ms))
    {
        out.push_back(line);
    }
    return ok(out);
}

Json DebugSession::DetectServers()
{
    Json out = Json::Object();
#ifdef _WIN32
    const char* candidates[][2] = {
        {"openocd", "openocd.exe"},
        {"stlink_gdbserver", "ST-LINK_gdbserver.exe"},
        {"jlink_gdbserver", "JLinkGDBServerCL.exe"},
        {"arm_gdb", "arm-none-eabi-gdb.exe"},
    };
    for (const auto& c : candidates)
    {
        std::string path;
        FILE* f = _popen((std::string("where ") + c[1] + " 2>nul").c_str(), "r");
        if (f != nullptr)
        {
            char buf[512];
            if (std::fgets(buf, sizeof(buf), f) != nullptr)
            {
                path = buf;
                while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
            }
            _pclose(f);
        }
        out[c[0]] = path;
    }
#else
    const char* candidates[][2] = {
        {"openocd", "openocd"},
        {"stlink_gdbserver", "ST-LINK_gdbserver"},
        {"jlink_gdbserver", "JLinkGDBServerCL"},
        {"arm_gdb", "arm-none-eabi-gdb"},
    };
    for (const auto& c : candidates)
    {
        std::string path;
        FILE* f = popen((std::string("command -v ") + c[1]).c_str(), "r");
        if (f != nullptr)
        {
            char buf[512];
            if (std::fgets(buf, sizeof(buf), f) != nullptr)
            {
                path = buf;
                while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
            }
            pclose(f);
        }
        out[c[0]] = path;
    }
#endif
    Json result = Json::Object();
    result["ok"] = true;
    result["data"] = std::move(out);
    return result;
}
}  // namespace xh::debug
