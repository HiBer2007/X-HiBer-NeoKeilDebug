#include "api.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

#include "dap.hpp"
#include "pyocd_bridge.inc"
#include "elf.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>
#include <vector>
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

namespace
{
bool DapAvailableImpl();
}

namespace
{
std::string find_openocd()
{
    /* PATH 里找 */
    const char* path = std::getenv("PATH");
    if (path != nullptr)
    {
        std::string p(path);
        size_t start = 0;
        while (start <= p.size())
        {
            const size_t end = p.find(';', start);
            std::string dir = p.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!dir.empty())
            {
                std::filesystem::path exe = std::filesystem::path(dir) / "openocd.exe";
                std::error_code ec;
                if (std::filesystem::exists(exe, ec)) return exe.string();
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    /* 常见安装位置：版本号可能变，按目录前缀扫描 */
    static const char* kRoots[] = {"C:\\Program Files", "D:\\Files", "D:\\Program Files"};
    for (const char* root : kRoots)
    {
        std::error_code ec;
        if (!std::filesystem::exists(root, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(root, ec))
        {
            if (!entry.is_directory()) continue;
            const std::string name = entry.path().filename().string();
            if (name.rfind("xpack-openocd-", 0) != 0) continue;
            const auto exe = entry.path() / "bin" / "openocd.exe";
            if (std::filesystem::exists(exe, ec)) return exe.string();
        }
    }
    return "";
}
}  // namespace

Json Api::start(const Json& params)
{
    if (session_ == nullptr) return Json::Object();

    SessionConfig cfg;
    cfg.elf = params["elf"].as_string();
    if (params.has("gdb")) cfg.gdb_path = params["gdb"].as_string();
    if (params.has("mode")) cfg.mode = params["mode"].as_string();
    if (params.has("server_cmd")) cfg.server_cmd = params["server_cmd"].as_string();
    if (cfg.mode == "openocd" && cfg.server_cmd.empty())
    {
        /* 默认命令要按实际探针选 interface，否则 CMSIS-DAP 探针用 stlink.cfg 会连不上 */
        const std::string oc = find_openocd();
        if (oc.empty())
        {
            return jobj({{"ok", Json(false)},
                         {"error", Json("找不到 openocd.exe：请安装 xpack-openocd 或在 server_cmd 里写全路径")}});
        }
        const char* iface = "interface/cmsis-dap.cfg";
        if (!dap_cached_.load() && stlink_cached_.load()) iface = "interface/stlink.cfg";
        cfg.server_cmd = "\"" + oc + "\" -f " + iface +
                         " -f target/stm32f4x.cfg -c \"telnet_port disabled\" -c \"tcl_port disabled\""
                         " -c \"gdb_port 3333\"";
    }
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
    last_cfg_ = cfg;
    have_cfg_ = true;
    probe_scanned_ = false;
    Json st = session_->status();
    if (!probe_scanned_.load())
    {
        dap_cached_ = DapAvailableImpl();
        stlink_cached_ = StLinkProbe::Present();
        probe_scanned_ = true;
    }
    st["dap_available"] = dap_cached_.load();
    if (dap_cached_.load())
    {
        st["hint"] =
            "检测到 CMSIS-DAP 探针：可用 debug_live_start(live) 进入零停机观测"
            "（GDB 会断开、探针由 DAP 独占；关闭后自动重连）。";
    }
    return st;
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
namespace
{
std::string utf8_fix(std::string s);
}

namespace
{
std::string lower_copy(std::string s)
{
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string format_scalar(const std::string& type, const std::vector<uint8_t>& b, unsigned size)
{
    const std::string t = lower_copy(type);
    char buf[96];
    if ((t.find("float") != std::string::npos || t.find("fp32") != std::string::npos) && size == 4)
    {
        float v = 0;
        std::memcpy(&v, b.data(), 4);
        std::snprintf(buf, sizeof(buf), "%.6g", v);
        return buf;
    }
    if (t.find("double") != std::string::npos && size == 8)
    {
        double v = 0;
        std::memcpy(&v, b.data(), 8);
        std::snprintf(buf, sizeof(buf), "%.6g", v);
        return buf;
    }
    if (t.find("uint8") != std::string::npos || t == "bool" || t == "u8")
        return std::to_string(static_cast<unsigned>(b[0]));
    if (t.find("uint16") != std::string::npos)
    {
        uint16_t v = 0;
        std::memcpy(&v, b.data(), 2);
        return std::to_string(v);
    }
    if (t.find("uint32") != std::string::npos || t.find("unsigned int") != std::string::npos)
    {
        uint32_t v = 0;
        std::memcpy(&v, b.data(), 4);
        return std::to_string(v);
    }
    if (t.find("int8") != std::string::npos || t.find("char") != std::string::npos)
        return std::to_string(static_cast<int>(static_cast<int8_t>(b[0])));
    if (t.find("int16") != std::string::npos)
    {
        int16_t v = 0;
        std::memcpy(&v, b.data(), 2);
        return std::to_string(v);
    }
    if (size == 4)
    {
        int32_t v = 0;
        std::memcpy(&v, b.data(), 4);
        return std::to_string(v);
    }
    std::string hex;
    for (uint8_t x : b)
    {
        std::snprintf(buf, sizeof(buf), "%02x", x);
        hex += buf;
    }
    return hex;
}
}  // namespace

Api::Api(DebugSession* session) : session_(session) {}

Api::~Api()
{
    worker_run_ = false;
    worker_cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    live_run_ = false;
    if (live_thread_.joinable()) live_thread_.join();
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

        bool running = false;
        if (session_ != nullptr)
        {
            const Json st = session_->status();
            running = st["state"].as_string() == "running";
        }
        if (running && !live_active_ && !allow_run_halt_.load())
        {
            /* 目标在跑且未开“运行中读取”：不主动停机，保持监视值为空等状态 */
            std::lock_guard<std::mutex> lk(worker_mu_);
            watch_snapshot_ = Json();
            continue;
        }

        const auto t0 = std::chrono::steady_clock::now();
        Json snap = (session_ != nullptr) ? session_->vars(exprs, depth) : Json();
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        {
            std::lock_guard<std::mutex> lk(worker_mu_);
            watch_snapshot_ = std::move(snap);
            watch_sample_ms_ = ms;
            watch_sample_at_ = std::chrono::steady_clock::now();
        }
    }
}

Json Api::maybe_live(const std::vector<std::string>& exprs)
{
    std::string sig;
    for (const auto& e : exprs)
    {
        sig += e;
        sig.push_back('\x1f');
    }

    {
        std::lock_guard<std::mutex> lk(live_mu_);
        if (sig == live_sig_ && !live_items_.empty())
        {
            if (live_snapshot_.is_null())
            {
                Json d = Json::Object();
                d["items"] = Json::Array();
                Json out = Json::Object();
                out["ok"] = true;
                out["data"] = d;
                out["pending"] = true;
                out["live"] = true;
                return out;
            }
            return live_snapshot_;
        }
        if (sig == live_failed_sig_) return Json();
    }

    if (session_ == nullptr) return Json();
    Json resolved = session_->resolve_live(exprs);
    if (!resolved["ok"].as_bool(false)) return Json();

    const Json& items = resolved["data"];
    std::vector<LiveItem> vec;
    for (size_t i = 0; i < items.size(); ++i)
    {
        const Json& it = items[i];
        if (!it["ok"].as_bool(false))
        {
            std::lock_guard<std::mutex> lk(live_mu_);
            live_failed_sig_ = sig;
            return Json();
        }
        LiveItem li;
        li.expr = it["expr"].as_string();
        li.type = it["type"].as_string();
        li.addr = static_cast<unsigned>(it["addr"].as_int(0));
        li.size = static_cast<unsigned>(it["size"].as_int(0));
        vec.push_back(li);
    }
    if (vec.empty())
    {
        std::lock_guard<std::mutex> lk(live_mu_);
        live_failed_sig_ = sig;
        return Json();
    }

    if (!live_probe_.opened())
    {
        std::string err;
        if (!live_probe_.Open(&err))
        {
            std::lock_guard<std::mutex> lk(live_mu_);
            live_failed_sig_ = sig;
            return Json();
        }
    }

    {
        /* 用第一个地址做一次探活，读不到就退回 GDB，避免把死掉的 DAP 当成数据源 */
        std::vector<uint8_t> probe_buf;
        std::string probe_err;
        if (vec.empty() || !live_probe_.ReadMem(vec[0].addr, vec[0].size, &probe_buf, &probe_err))
        {
            std::lock_guard<std::mutex> lk(live_mu_);
            live_failed_sig_ = sig;
            return Json();
        }
    }

    {
        std::lock_guard<std::mutex> lk(live_mu_);
        live_items_ = std::move(vec);
        live_sig_ = sig;
        live_snapshot_ = Json();
        if (!live_thread_.joinable())
        {
            live_run_ = true;
            live_thread_ = std::thread([this] { live_loop(); });
        }
    }

    Json d = Json::Object();
    d["items"] = Json::Array();
    Json out = Json::Object();
    out["ok"] = true;
    out["data"] = d;
    out["pending"] = true;
    out["live"] = true;
    return out;
}

void Api::live_loop()
{
    while (live_run_)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if (!live_run_) break;

        if (stlink_mode_)
        {
            std::vector<LiveItem> snapshot_items;
            {
                std::lock_guard<std::mutex> lk(live_mu_);
                snapshot_items = live_items_;
            }
            Json arr = Json::Array();
            for (const auto& it : snapshot_items)
            {
                Json one = Json::Object();
                Json data = Json::Object();
                data["name"] = it.expr;
                data["type"] = it.type;
                data["children"] = Json::Array();
                data["has_children"] = false;
                std::vector<uint8_t> buf;
                std::string err;
                if (live_stlink_.ReadMem(it.addr, it.size, &buf, &err))
                {
                    data["value"] = format_scalar(it.type, buf, it.size);
                    one["ok"] = true;
                    one["data"] = data;
                }
                else
                {
                    data["value"] = "";
                    one["ok"] = false;
                    one["error"] = err;
                    one["data"] = data;
                }
                arr.push_back(one);
            }
            Json snap = Json::Object();
            Json dd = Json::Object();
            dd["items"] = arr;
            snap["ok"] = true;
            snap["data"] = dd;
            snap["live"] = true;
            snap["transport"] = "stlink";
            {
                std::lock_guard<std::mutex> lk(live_mu_);
                live_snapshot_ = snap;
            }
            continue;
        }

        if (pyocd_mode_)
        {
            std::string line;
            if (!pyocd_proc_ || !pyocd_proc_->ReadLine(&line, 2000)) continue;
            Json msg = Json::parse(line);
            const Json& vals = msg["values"];
            std::vector<LiveItem> snapshot_items;
            {
                std::lock_guard<std::mutex> lk(live_mu_);
                snapshot_items = live_items_;
            }
            if (vals.is_array() && vals.size() == snapshot_items.size())
            {
                Json arr = Json::Array();
                for (size_t i = 0; i < snapshot_items.size(); ++i)
                {
                    Json one = Json::Object();
                    Json data = Json::Object();
                    data["name"] = snapshot_items[i].expr;
                    data["type"] = snapshot_items[i].type;
                    data["children"] = Json::Array();
                    data["has_children"] = false;
                    if (vals[i]["ok"].as_bool(false))
                    {
                        const std::string hex = vals[i]["hex"].as_string();
                        std::vector<uint8_t> buf;
                        for (size_t k = 0; k + 1 < hex.size(); k += 2)
                        {
                            buf.push_back(static_cast<uint8_t>(
                                std::strtoul(hex.substr(k, 2).c_str(), nullptr, 16)));
                        }
                        data["value"] = format_scalar(snapshot_items[i].type, buf,
                                                      snapshot_items[i].size);
                        one["ok"] = true;
                        one["data"] = data;
                    }
                    else
                    {
                        data["value"] = "";
                        one["ok"] = false;
                        one["error"] = utf8_fix(vals[i]["error"].as_string());
                        one["data"] = data;
                    }
                    arr.push_back(one);
                }
                Json snap = Json::Object();
                Json dd = Json::Object();
                dd["items"] = arr;
                snap["ok"] = true;
                snap["data"] = dd;
                snap["live"] = true;
                snap["transport"] = "pyocd";
                std::lock_guard<std::mutex> lk(live_mu_);
                live_snapshot_ = snap;
            }
            continue;
        }

        std::vector<LiveItem> items;
        {
            std::lock_guard<std::mutex> lk(live_mu_);
            items = live_items_;
        }
        if (items.empty()) continue;

        Json arr = Json::Array();
        for (const auto& it : items)
        {
            Json one = Json::Object();
            Json data = Json::Object();
            data["name"] = it.expr;
            data["type"] = it.type;
            data["children"] = Json::Array();
            data["has_children"] = false;
            std::vector<uint8_t> buf;
            std::string err;
            std::lock_guard<std::mutex> lk(dap_mu_);
            bool read_ok = live_probe_.ReadMem(it.addr, it.size, &buf, &err);
            if (!read_ok && live_probe_.Reinit(&err))
            {
                read_ok = live_probe_.ReadMem(it.addr, it.size, &buf, &err);
            }
            if (read_ok)
            {
                data["value"] = format_scalar(it.type, buf, it.size);
                one["ok"] = true;
                one["data"] = data;
            }
            else
            {
                data["value"] = "";
                one["ok"] = false;
                one["error"] = err;
                one["data"] = data;
            }
            arr.push_back(one);
        }

        Json snap = Json::Object();
        Json d = Json::Object();
        d["items"] = arr;
        snap["ok"] = true;
        snap["data"] = d;
        snap["live"] = true;
        {
            std::lock_guard<std::mutex> lk(live_mu_);
            live_snapshot_ = snap;
        }
    }
}

namespace
{
std::string bridge_script_path()
{
    const char* tmp = std::getenv("TEMP");
    std::filesystem::path dir = tmp != nullptr ? std::filesystem::path(tmp)
                                               : std::filesystem::temp_directory_path();
    const std::filesystem::path p = dir / "xh_pyocd_bridge.py";
    std::ofstream out(p, std::ios::binary);
    if (out) out << kPyocdBridgeScript;
    return p.string();
}

std::string escape_cmd_arg(const std::string& s)
{
    std::string out;
    for (char c : s)
    {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    return out;
}
}  // namespace

namespace
{
/* 外部进程（pyOCD/pyusb/Windows）的错误消息可能是 GBK 或 latin-1 乱码，
 * 统一转成合法 UTF-8，避免客户端报 "Failed to decode cstring"。 */
std::string utf8_fix(std::string s)
{
    if (s.empty()) return s;
    auto valid_utf8 = [](const std::string& x) {
        size_t i = 0;
        while (i < x.size())
        {
            const unsigned char c = static_cast<unsigned char>(x[i]);
            size_t extra = 0;
            if (c < 0x80) extra = 0;
            else if ((c & 0xE0) == 0xC0) extra = 1;
            else if ((c & 0xF0) == 0xE0) extra = 2;
            else if ((c & 0xF8) == 0xF0) extra = 3;
            else return false;
            if (i + extra >= x.size() + (extra == 0 ? 1 : 0)) return false;
            for (size_t k = 1; k <= extra; ++k)
            {
                if ((static_cast<unsigned char>(x[i + k]) & 0xC0) != 0x80) return false;
            }
            i += extra + 1;
        }
        return true;
    };
    if (!valid_utf8(s))
    {
        wchar_t wbuf[2048];
        const int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()),
                                          wbuf, 2048);
        if (n > 0)
        {
            char out[8192];
            const int m = WideCharToMultiByte(CP_UTF8, 0, wbuf, n, out, sizeof(out) - 1,
                                              nullptr, nullptr);
            if (m > 0) return std::string(out, static_cast<size_t>(m));
        }
        std::string out;
        for (unsigned char c : s) out.push_back(c < 0x80 ? static_cast<char>(c) : '?');
        return out;
    }
    /* 合法 UTF-8 但可能是 GBK 被当成 latin-1 的乱码（典型：ÏµÍ³...） */
    bool latinish = true;
    for (unsigned char c : s)
    {
        if (c >= 0x80 && c <= 0xFF) continue;
        if (c < 0x80) continue;
        latinish = false;
        break;
    }
    if (!latinish) return s;
    std::string bytes;
    for (size_t i = 0; i < s.size();)
    {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80)
        {
            bytes.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        if ((c & 0xE0) == 0xC0 && i + 1 < s.size())
        {
            const unsigned int cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
            if (cp <= 0xFF) bytes.push_back(static_cast<char>(cp));
            else return s;
            i += 2;
            continue;
        }
        return s;
    }
    wchar_t wbuf[2048];
    const int n = MultiByteToWideChar(936, 0, bytes.c_str(), static_cast<int>(bytes.size()),
                                      wbuf, 2048);
    if (n <= 0) return s;
    char out[8192];
    const int m = WideCharToMultiByte(CP_UTF8, 0, wbuf, n, out, sizeof(out) - 1, nullptr, nullptr);
    if (m <= 0) return s;
    return std::string(out, static_cast<size_t>(m));
}
}  // namespace

bool Api::StartPyocdBridge(std::vector<LiveItem>& vec, const Json& params, std::string* error)
{
    std::string python = (params.has("python") ? params["python"].as_string() : std::string("python"));
    const std::string script = bridge_script_path();

    Json items = Json::Array();
    for (const auto& li : vec)
    {
        Json o = Json::Object();
        o["addr"] = static_cast<long long>(li.addr);
        o["size"] = static_cast<long long>(li.size);
        items.push_back(o);
    }
    std::string cmd = "\"" + python + "\" -u \"" + script + "\" --items \"" +
                      escape_cmd_arg(items.dump()) + "\" --interval 200";
    const std::string probe = (params.has("probe") ? params["probe"].as_string() : std::string());
    if (!probe.empty()) cmd += " --unique-id \"" + escape_cmd_arg(probe) + "\"";
    const std::string target = (params.has("target_override") ? params["target_override"].as_string() : std::string());
    if (!target.empty()) cmd += " --target \"" + escape_cmd_arg(target) + "\"";

    auto proc = std::make_unique<Process>();
    if (!proc->Start(cmd, error)) return false;
    for (int i = 0; i < 60; ++i)
    {
        std::string line;
        if (!proc->ReadLine(&line, 500)) continue;
        if (line.find("READY") != std::string::npos)
        {
            pyocd_proc_ = std::move(proc);
            pyocd_mode_ = true;
            live_transport_ = "pyocd";
            return true;
        }
        Json msg = Json::parse(line);
        if (msg.has("error"))
        {
            if (error != nullptr) *error = utf8_fix(msg["error"].as_string());
            proc->Terminate();
            proc->Wait();
            return false;
        }
    }
    proc->Terminate();
    proc->Wait();
    if (error != nullptr) *error = "pyOCD 桥启动超时（检查 python / pyocd 安装）";
    return false;
}

Json Api::live_start(const Json& params)
{
    /* 串行化：UI 自动进入 / MCP 调用可能同时触发，并发 Stop/Open 会崩 */
    std::lock_guard<std::mutex> op_lock(live_op_mu_);
    if (session_ == nullptr) return jobj({{"ok", Json(false)}, {"error", Json("会话未初始化")}});
    if (live_active_) return jobj({{"ok", Json(true)}, {"data", Json::Object()}});
    if (!have_cfg_ || (last_cfg_.mode != "openocd" && last_cfg_.mode != "stlink"))
    {
        return jobj({{"ok", Json(false)},
                     {"error", Json("实时观测需要 openocd/stlink 模式（这样才能释放探针）；"
                                    "外部 GDB server 请用普通监视")}});
    }

    std::vector<std::string> exprs;
    const Json& arr = params["exprs"];
    if (arr.is_array())
    {
        for (size_t i = 0; i < arr.size(); ++i) exprs.push_back(arr[i].as_string());
    }
    if (exprs.empty()) return jobj({{"ok", Json(false)}, {"error", Json("没有监视表达式")}});

    /* 1) GDB 还连着：一次性解析地址（会短暂停机） */
    Json resolved = session_->resolve_live(exprs);
    if (!resolved["ok"].as_bool(false)) return resolved;

    const Json& items = resolved["data"];
    std::vector<LiveItem> vec;
    for (size_t i = 0; i < items.size(); ++i)
    {
        const Json& it = items[i];
        if (!it["ok"].as_bool(false))
        {
            return jobj({{"ok", Json(false)},
                         {"error", Json("表达式无法零停机读取: " + it["expr"].as_string() + " (" +
                                        it["error"].as_string() + ")")}});
        }
        LiveItem li;
        li.expr = it["expr"].as_string();
        li.type = it["type"].as_string();
        li.addr = static_cast<unsigned>(it["addr"].as_int(0));
        li.size = static_cast<unsigned>(it["size"].as_int(0));
        vec.push_back(li);
    }

    /* 2) 先让内核跑起来，再断开 GDB/openocd（否则 openocd 退出后内核常停在 halt） */
    session_->run();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    session_->Stop();

    std::string err;
    if (!probe_scanned_.load())
    {
        dap_cached_ = DapAvailableImpl();
        stlink_cached_ = StLinkProbe::Present();
        probe_scanned_ = true;
    }
    const bool dap_ok = dap_cached_.load();
    const bool stlink_ok = stlink_cached_.load();
    const std::string want = (params.has("transport") ? params["transport"].as_string() : std::string("auto"));
    if (!dap_ok && !stlink_ok && (want == "auto" || want == "dap" || want == "stlink"))
    {
        if (have_cfg_) session_->Start(last_cfg_, &err);
        return jobj({{"ok", Json(false)},
                     {"error", Json("没有检测到调试探针（CMSIS-DAP / ST-Link 都未连接），"
                                    "实时观测不可用；请接好探针或改用普通监视")}});
    }
    const bool force_pyocd = (want == "pyocd");
    const bool force_stlink = (want == "stlink");
    const bool use_pyocd = force_pyocd || (want == "auto" && !dap_ok && !stlink_ok);
    const bool use_stlink = !use_pyocd && (force_stlink || (want == "auto" && !dap_ok && stlink_ok));
    if (want == "dap" && !dap_ok)
    {
        if (have_cfg_) session_->Start(last_cfg_, &err);
        return jobj({{"ok", Json(false)}, {"error", Json("没有可用的 CMSIS-DAP 探针")}});
    }

    if (use_stlink)
    {
        if (!live_stlink_.Open(&err))
        {
            if (have_cfg_) session_->Start(last_cfg_, &err);
            return jobj({{"ok", Json(false)}, {"error", Json("ST-Link 打开失败: " + err)}});
        }
        uint32_t core = 0;
        if (!live_stlink_.Connect(&err, &core))
        {
            live_stlink_.Close();
            if (have_cfg_) session_->Start(last_cfg_, &err);
            return jobj({{"ok", Json(false)}, {"error", Json("ST-Link SWD 连接失败: " + err)}});
        }
        std::vector<uint8_t> probe_buf;
        if (!live_stlink_.ReadMem(vec[0].addr, vec[0].size, &probe_buf, &err))
        {
            live_stlink_.Close();
            if (have_cfg_) session_->Start(last_cfg_, &err);
            return jobj({{"ok", Json(false)}, {"error", Json("ST-Link 探活读取失败: " + err)}});
        }
        {
            std::string rerr;
            live_stlink_.ResumeIfHalted(&rerr);
        }
        stlink_mode_ = true;
        pyocd_mode_ = false;
        live_transport_ = "stlink";
        dap_idcode_ = core;
    }
    else if (use_pyocd)
    {
        if (!StartPyocdBridge(vec, params, &err))
        {
            if (have_cfg_) session_->Start(last_cfg_, &err);
            return jobj({{"ok", Json(false)}, {"error", Json("pyOCD 通道启动失败: " + err)}});
        }
    }
    else
    {
        if (!live_probe_.Open(&err))
        {
            if (have_cfg_) session_->Start(last_cfg_, &err);
            return jobj({{"ok", Json(false)}, {"error", Json("DAP 不可用: " + err)}});
        }
        uint32_t idcode = 0;
        if (!live_probe_.ConnectSwd(&idcode, &err))
        {
            live_probe_.Close();
            if (have_cfg_) session_->Start(last_cfg_, &err);
            return jobj({{"ok", Json(false)}, {"error", Json("SWD 连接失败: " + err)}});
        }
        std::vector<uint8_t> probe_buf;
        if (!live_probe_.ReadMem(vec[0].addr, vec[0].size, &probe_buf, &err))
        {
            live_probe_.Close();
            if (have_cfg_) session_->Start(last_cfg_, &err);
            return jobj({{"ok", Json(false)}, {"error", Json("探活读取失败: " + err)}});
        }
        {
            /* openocd 退出时内核可能仍是 halt，主动恢复运行，保证是"真·零停机" */
            std::string rerr;
            live_probe_.ResumeIfHalted(&rerr);
        }
        live_transport_ = live_probe_.transport();
        dap_idcode_ = idcode;
    }

    {
        std::lock_guard<std::mutex> lk(live_mu_);
        live_items_ = std::move(vec);
        std::string sig;
        for (const auto& e : exprs)
        {
            sig += e;
            sig.push_back('\x1f');
        }
        live_sig_ = sig;
        live_failed_sig_.clear();
        live_snapshot_ = Json();
        live_active_ = true;
        if (!live_thread_.joinable())
        {
            live_run_ = true;
            live_thread_ = std::thread([this] { live_loop(); });
        }
    }

    Json d = Json::Object();
    d["transport"] = live_transport_;
    d["idcode"] = static_cast<long long>(dap_idcode_);
    d["count"] = static_cast<long long>(items.size());
    d["notice"] = "实时观测已开启（" + live_transport_ +
                  "）：探针被独占，板子全程不停机；GDB/openocd 已断开，"
                  "运行/暂停/单步不可用，调用 debug_live_stop 后自动重连。";
    return jobj({{"ok", Json(true)}, {"data", d}, {"notice", d["notice"]}});
}

Json Api::live_stop()
{
    std::lock_guard<std::mutex> op_lock(live_op_mu_);
    live_active_ = false;
    live_run_ = false;
    if (live_thread_.joinable()) live_thread_.join();
    live_probe_.Close();
    live_stlink_.Close();
    stlink_mode_ = false;
    pyocd_mode_ = false;
    if (pyocd_proc_)
    {
        pyocd_proc_->CloseStdin();
        pyocd_proc_->Terminate();
        pyocd_proc_->Wait();
        pyocd_proc_.reset();
    }
    {
        std::lock_guard<std::mutex> lk(live_mu_);
        live_items_.clear();
        live_sig_.clear();
        live_snapshot_ = Json();
    }
    std::string err;
    if (have_cfg_)
    {
        session_->Stop();
        session_->Start(last_cfg_, &err);
    }
    return jobj({{"ok", Json(true)}, {"data", Json::Object()}});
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

    {
        bool running = false;
        if (session_ != nullptr)
        {
            const Json st = session_->status();
            running = st["state"].as_string() == "running";
        }
        if (running && !live_active_ && !allow_run_halt_.load())
        {
            Json cached;
            {
                std::lock_guard<std::mutex> lk(worker_mu_);
                cached = watch_snapshot_;
            }
            if (!cached.is_null())
            {
                cached["hint"] = "目标运行中：当前显示的是暂停前的值（不停机读取）。";
                cached["stale"] = true;
                return cached;
            }
            Json d = Json::Object();
            d["items"] = Json::Array();
            Json out = Json::Object();
            out["ok"] = true;
            out["data"] = d;
            out["hint"] = "目标运行中：默认不停机读取（避免卡顿）。可开启“运行中读取”或使用“实时观测”。";
            return out;
        }
    }
    {
        if (live_active_)
        {
            std::string sig;
            for (const auto& e : exprs)
            {
                sig += e;
                sig.push_back('\x1f');
            }
            if (sig == live_sig_)
            {
                std::lock_guard<std::mutex> lk(live_mu_);
                if (live_snapshot_.is_null())
                {
                    Json d = Json::Object();
                    d["items"] = Json::Array();
                    Json out = Json::Object();
                    out["ok"] = true;
                    out["data"] = d;
                    out["pending"] = true;
                    out["live"] = true;
                    return out;
                }
                return live_snapshot_;
            }
            return jobj({{"ok", Json(false)},
                         {"error", Json("实时观测中，监视列表已变更，请关闭再重新开启实时观测")}});
        }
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

    if (method == "set_allow_halt")
    {
        allow_run_halt_ = params["allow"].as_bool(false);
        Json d = Json::Object();
        d["allow"] = allow_run_halt_.load();
        return jobj({{"ok", Json(true)}, {"data", d}});
    }
    if (method == "status")
    {
        Json st = session_->status();
        Json d = Json::Object();
        d["active"] = live_active_;
        d["transport"] = live_transport_;
        {
            Json exprs = Json::Array();
            std::lock_guard<std::mutex> lk(live_mu_);
            for (const auto& it : live_items_) exprs.push_back(it.expr);
            d["exprs"] = exprs;
        }
        d["sample_ms"] = watch_sample_ms_;
        d["allow_halt"] = allow_run_halt_.load();
        st["watch"] = d;
        const bool dap = dap_cached_.load();
        st["build"] = std::string(__DATE__) + " " + __TIME__;
        st["dap_available"] = dap;
        st["stlink_available"] = stlink_cached_.load();
        if (dap && !live_active_)
        {
            st["hint"] =
                "检测到 CMSIS-DAP 探针：可用 debug_live_start 进入零停机观测（DAP 独占，GDB 断开）。";
        }
        else if (live_active_)
        {
            st["hint"] = "实时观测进行中：DAP 独占探针；debug_live_stop 可恢复 GDB。";
        }
        return st;
    }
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

    if (method == "live_start") return live_start(params);
    if (method == "live_stop") return live_stop();
    if (method == "live_state")
    {
        std::lock_guard<std::mutex> lk(live_mu_);
        Json d = Json::Object();
        d["active"] = live_active_;
        d["count"] = static_cast<long long>(live_items_.size());
        return jobj({{"ok", Json(true)}, {"data", d}});
    }
    if (method == "profile_vars")
    {
        std::vector<std::string> exprs;
        const Json& arr = params["exprs"];
        if (arr.is_array())
        {
            for (size_t i = 0; i < arr.size(); ++i) exprs.push_back(arr[i].as_string());
        }
        return session_->profile_vars(exprs);
    }
    if (method == "live_resolve")
    {
        std::vector<std::string> exprs;
        const Json& arr = params["exprs"];
        if (arr.is_array())
        {
            for (size_t i = 0; i < arr.size(); ++i) exprs.push_back(arr[i].as_string());
        }
        return session_->resolve_live(exprs);
    }
    if (method == "dap_list")
    {
        Json arr = Json::Array();
        for (const auto& e : DapProbe::ListHid())
        {
            Json d = Json::Object();
            d["vid"] = static_cast<long long>(e.vid);
            d["pid"] = static_cast<long long>(e.pid);
            d["product"] = e.product;
            d["path"] = e.path;
            arr.push_back(d);
        }
        return jobj({{"ok", Json(true)}, {"data", arr}});
    }
    if (method == "dap_info")
    {
        DapProbe probe;
        std::string err;
        if (!probe.Open(&err))
        {
            return jobj({{"ok", Json(false)}, {"error", Json(err)}});
        }
        Json d = Json::Object();
        d["vendor"] = probe.vendor();
        d["product"] = probe.product();
        return jobj({{"ok", Json(true)}, {"data", d}});
    }
    if (method == "dap_read")
    {
        std::lock_guard<std::mutex> lk(dap_mu_);
        std::string err;
        uint32_t idcode = 0;
        if (!live_probe_.opened())
        {
            if (!live_probe_.Open(&err)) return jobj({{"ok", Json(false)}, {"error", Json(err)}});
        }
        if (!live_probe_.ConnectSwd(&idcode, &err))
        {
            return jobj({{"ok", Json(false)}, {"error", Json(err)}});
        }
        DapProbe& probe = live_probe_;
        const uint32_t addr = static_cast<uint32_t>(params["addr"].as_int(0));
        uint32_t len = static_cast<uint32_t>(params["len"].as_int(16));
        if (len == 0 || len > 4096) len = 16;
        std::vector<uint8_t> buf;
        if (!probe.ReadMem(addr, len, &buf, &err))
        {
            return jobj({{"ok", Json(false)}, {"error", Json(err)}});
        }
        static const char* kHex = "0123456789abcdef";
        std::string hex;
        hex.reserve(buf.size() * 2);
        for (uint8_t b : buf)
        {
            hex.push_back(kHex[b >> 4]);
            hex.push_back(kHex[b & 0x0F]);
        }
        Json d = Json::Object();
        d["addr"] = static_cast<long long>(addr);
        d["len"] = static_cast<long long>(buf.size());
        d["idcode"] = static_cast<long long>(idcode);
        d["hex"] = hex;
        return jobj({{"ok", Json(true)}, {"data", d}});
    }
    if (method == "dap_write")
    {
        std::lock_guard<std::mutex> lk(dap_mu_);
        std::string err;
        uint32_t idcode = 0;
        if (!live_probe_.opened())
        {
            if (!live_probe_.Open(&err)) return jobj({{"ok", Json(false)}, {"error", Json(err)}});
        }
        if (!live_probe_.ConnectSwd(&idcode, &err)) return jobj({{"ok", Json(false)}, {"error", Json(err)}});
        DapProbe& probe = live_probe_;
        const uint32_t addr = static_cast<uint32_t>(params["addr"].as_int(0));
        const uint32_t value = static_cast<uint32_t>(params["value"].as_int(0));
        if (!probe.WriteMem(addr, value, &err)) return jobj({{"ok", Json(false)}, {"error", Json(err)}});
        Json d = Json::Object();
        d["addr"] = static_cast<long long>(addr);
        d["value"] = static_cast<long long>(value);
        return jobj({{"ok", Json(true)}, {"data", d}});
    }
    if (method == "dap_symbol")
    {
        std::map<std::string, ElfSymbol> syms;
        std::string err;
        if (!LoadElfSymbols(params["elf"].as_string(), &syms, &err))
        {
            return jobj({{"ok", Json(false)}, {"error", Json(err)}});
        }
        const std::string name = params["name"].as_string();
        auto it = syms.find(name);
        if (it == syms.end())
        {
            return jobj({{"ok", Json(false)}, {"error", Json("未找到符号: " + name)}});
        }
        Json d = Json::Object();
        d["name"] = name;
        d["addr"] = static_cast<long long>(it->second.addr);
        d["size"] = static_cast<long long>(it->second.size);
        return jobj({{"ok", Json(true)}, {"data", d}});
    }

    return jobj({{"ok", Json(false)}, {"error", Json("unknown method: " + method)}});
}

namespace
{
bool DapAvailableImpl()
{
    for (const auto& e : DapProbe::ListHid())
    {
        std::string low = e.product;
        for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (low.find("dap") != std::string::npos || low.find("cmsis") != std::string::npos ||
            low.find("atk") != std::string::npos)
            return true;
    }
    return false;
}
}  // namespace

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
    tools.push_back(tool(
        "debug_live_start",
        "Start zero-stall live watching through the CMSIS-DAP probe (probe is taken over; "
        "GDB is disconnected while live). Only scalar expressions are supported.",
        schema_object(jobj({{"exprs", prop("array", "Watch expressions, e.g. [\"chassis_balance.pitch\"]")},
                            {"transport", prop("string", "auto|dap|stlink|pyocd (default auto)")},
                            {"python", prop("string", "Python executable for pyocd bridge")},
                            {"probe", prop("string", "pyOCD probe unique id")},
                            {"target_override", prop("string", "pyOCD target name, e.g. stm32f407vg")}}),
                      jarr({Json("exprs")}))));
    tools.push_back(tool("debug_live_stop", "Stop live watching and reconnect GDB",
                         schema_object(Json::Object())));
    tools.push_back(tool("debug_live_state", "Query live watching state",
                         schema_object(Json::Object())));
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
