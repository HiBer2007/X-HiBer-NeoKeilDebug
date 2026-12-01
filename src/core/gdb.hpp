#ifndef XH_DEBUG_GDB_HPP
#define XH_DEBUG_GDB_HPP

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mi.hpp"
#include "process.hpp"

namespace xh::debug
{
/**
 * @brief GDB/MI 客户端：启动 gdb 子进程，按 token 收发命令，收集异步事件
 */
class GdbClient
{
 public:
    GdbClient() = default;
    ~GdbClient();

    GdbClient(const GdbClient&) = delete;
    GdbClient& operator=(const GdbClient&) = delete;

    /// args 会原样拼到 gdb 之后（例如目标 ELF 路径）
    bool Start(const std::string& gdb_path, const std::vector<std::string>& args,
               std::string* error);

    void Stop();
    bool running() const { return proc_.running(); }

    /// 发送 MI 命令并等待同 token 的 ^done/^error；timeout_ms<0 表示不限时
    bool Exec(const std::string& command, MiRecord* result, std::string* error,
              int timeout_ms = 10000);

    /// -interpreter-exec console "<cmd>"
    bool ExecConsole(const std::string& command, MiRecord* result, std::string* error,
                     int timeout_ms = 10000);

    /// 取一个异步事件（*stopped / =thread-* / ^running 等）
    bool WaitEvent(MiRecord* event, int timeout_ms);
    void DrainEvents(std::vector<MiRecord>* out);

    /// 取一行 console 输出（~ / & / 纯文本）
    bool WaitConsole(std::string* line, int timeout_ms);
    void ClearConsole();

    /// 上一条命令的错误信息
    const std::string& last_error() const { return last_error_; }

 private:
    void handle_line(const std::string& line);
    void push_event(const MiRecord& rec);
    void notify();

    Process proc_;
    std::atomic<int> token_{0};
    std::string command_line_;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::map<std::string, MiRecord> pending_;
    std::deque<MiRecord> events_;
    std::deque<std::string> console_;
    std::thread reader_;
    std::string last_error_;
};
}  // namespace xh::debug

#endif
