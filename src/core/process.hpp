#ifndef XH_DEBUG_PROCESS_HPP
#define XH_DEBUG_PROCESS_HPP

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace xh::debug
{
/**
 * @brief 子进程封装：可写 stdin、按行读 stdout/stderr
 *
 * Windows 用 CreateProcess + 匿名管道；POSIX 用 pipe + fork/exec。
 * 读取在后台线程完成，调用方按超时取行。
 */
class Process
{
 public:
    Process() = default;
    ~Process();

    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    bool Start(const std::string& command_line, std::string* error);
    bool Write(const std::string& data);
    void CloseStdin();

    /// timeout_ms < 0 表示一直等；超时返回 false
    bool ReadLine(std::string* line, int timeout_ms);

    bool running() const { return running_.load(); }
    void Terminate();
    void Wait();

    const std::string& command_line() const { return command_line_; }

 private:
    void reader_loop();
    void push_line(const std::string& line);

    std::string command_line_;
    std::atomic<bool> running_{false};

#ifdef _WIN32
    void* process_ = nullptr;  // HANDLE
    void* stdin_ = nullptr;
    void* stdout_ = nullptr;
    void* stderr_ = nullptr;
#else
    int pid_ = -1;
    int stdin_ = -1;
    int stdout_ = -1;
    int stderr_ = -1;
#endif

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::string> lines_;
    std::thread reader_;
    std::thread err_reader_;
};
}  // namespace xh::debug

#endif
