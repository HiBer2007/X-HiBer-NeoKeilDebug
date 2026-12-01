#ifndef XH_DEBUG_SESSION_HPP
#define XH_DEBUG_SESSION_HPP

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "gdb.hpp"
#include "json.hpp"
#include "process.hpp"

namespace xh::debug
{
struct SessionConfig
{
    std::string elf;
    std::string gdb_path = "gdb";
    /// attach | openocd | stlink | jlink | custom | local
    std::string mode = "attach";
    std::string server_cmd;  ///< 调试服务器命令行；留空则用内置默认
    std::string target;      ///< 例如 "extended-remote localhost:3333"
    std::string gdb_args;    ///< 追加给 gdb 的参数
    bool reset_on_connect = true;
    bool load_after_connect = false;
};

/**
 * @brief 一次调试会话：可选调试服务器 + GDB/MI，封装 Keil 风格调试操作
 */
class DebugSession
{
 public:
    DebugSession() = default;
    ~DebugSession();

    DebugSession(const DebugSession&) = delete;
    DebugSession& operator=(const DebugSession&) = delete;

    bool Start(const SessionConfig& cfg, std::string* error);
    void Stop();
    bool started() const { return started_.load(); }

    /// 处理挂起的异步事件（HTTP/MCP 调用前自动调用）
    void Pump();

    Json status();
    Json run();
    Json pause();
    Json reset();
    Json step_over();
    Json step_in();
    Json step_out();

    Json break_insert(const std::string& location);
    Json break_delete(const std::string& number);
    Json breakpoints();

    Json eval(const std::string& expr);
    Json var_tree(const std::string& expr, int depth = 2);
    Json var_set(const std::string& expr, const std::string& value);
    Json registers();
    Json memory(const std::string& addr, int len);
    Json instances(const std::string& filter = "", int max_results = 200);
    Json stack();
    Json threads();
    Json console_tail(int max_lines = 100, int timeout_ms = 0);

    /// 该会话的配置（用于 /api/session 展示）
    const SessionConfig& config() const { return cfg_; }

    /// 可用调试服务器探测（openocd / ST-LINK_gdbserver / JLinkGDBServer）
    static Json DetectServers();

 private:
    Json ok(Json value = Json());
    Json fail(const std::string& message);
    bool exec(const std::string& cmd, MiRecord* out, std::string* err, int timeout = 10000);
    bool exec_console(const std::string& cmd, MiRecord* out, std::string* err, int timeout = 10000);
    void set_error(const std::string& message) { last_error_ = message; }

    SessionConfig cfg_;
    std::atomic<bool> started_{false};
    std::unique_ptr<Process> server_;
    std::unique_ptr<GdbClient> gdb_;
    std::mutex mutex_;

    std::string state_ = "disconnected";  // disconnected/stopped/running/exited
    std::string stop_reason_;
    std::string location_;
    int run_token_ = 0;
    bool first_run_ = true;
    std::string last_error_;
};
}  // namespace xh::debug

#endif
