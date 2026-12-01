#include "process.hpp"

#include <cstring>

#ifdef _WIN32
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace xh::debug
{
namespace
{
#ifdef _WIN32
std::string quote_win(const std::string& arg)
{
    if (arg.find_first_of(" \t\"") == std::string::npos) return arg;
    std::string out = "\"";
    for (char c : arg)
    {
        if (c == '"') out += "\\\"";
        else out += c;
    }
    out += '"';
    return out;
}
#endif
}  // namespace

Process::~Process() { Terminate(); }

bool Process::Start(const std::string& command_line, std::string* error)
{
    command_line_ = command_line;
    running_ = true;

#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE in_read = nullptr, in_write = nullptr;
    HANDLE out_read = nullptr, out_write = nullptr;

    if (!CreatePipe(&in_read, &in_write, &sa, 0) || !SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0) ||
        !CreatePipe(&out_read, &out_write, &sa, 0) ||
        !SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0))
    {
        if (error != nullptr) *error = "pipe creation failed";
        running_ = false;
        return false;
    }

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_read;
    si.hStdOutput = out_write;
    si.hStdError = out_write;

    PROCESS_INFORMATION pi{};
    std::string cmd = command_line;
    const BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                   nullptr, nullptr, &si, &pi);
    CloseHandle(in_read);
    CloseHandle(out_write);
    if (!ok)
    {
        if (error != nullptr) *error = "CreateProcess failed: " + std::to_string(GetLastError());
        CloseHandle(in_write);
        CloseHandle(out_read);
        running_ = false;
        return false;
    }

    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    stdin_ = in_write;
    stdout_ = out_read;
    reader_ = std::thread([this] { reader_loop(); });
    return true;
#else
    int in_pipe[2], out_pipe[2];
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0)
    {
        if (error != nullptr) *error = "pipe creation failed";
        running_ = false;
        return false;
    }

    const pid_t pid = fork();
    if (pid < 0)
    {
        if (error != nullptr) *error = "fork failed";
        running_ = false;
        return false;
    }
    if (pid == 0)
    {
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(out_pipe[1], STDERR_FILENO);
        close(in_pipe[0]);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(out_pipe[1]);
        execl("/bin/sh", "sh", "-c", command_line.c_str(), nullptr);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);
    pid_ = pid;
    stdin_ = in_pipe[1];
    stdout_ = out_pipe[0];
    reader_ = std::thread([this] { reader_loop(); });
    return true;
#endif
}

void Process::reader_loop()
{
#ifdef _WIN32
    char buffer[4096];
    std::string pending;
    DWORD read = 0;
    while (running_ || stdout_ != nullptr)
    {
        if (!ReadFile(static_cast<HANDLE>(stdout_), buffer, sizeof(buffer), &read, nullptr) || read == 0)
        {
            break;
        }
        pending.append(buffer, read);
        size_t pos = 0;
        while (true)
        {
            const size_t nl = pending.find('\n', pos);
            if (nl == std::string::npos) break;
            std::string line = pending.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            push_line(line);
            pos = nl + 1;
        }
        pending.erase(0, pos);
    }
    if (!pending.empty()) push_line(pending);
    running_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cv_.notify_all();
    }
#else
    char buffer[4096];
    std::string pending;
    while (true)
    {
        const ssize_t n = read(stdout_, buffer, sizeof(buffer));
        if (n <= 0) break;
        pending.append(buffer, static_cast<size_t>(n));
        size_t pos = 0;
        while (true)
        {
            const size_t nl = pending.find('\n', pos);
            if (nl == std::string::npos) break;
            std::string line = pending.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            push_line(line);
            pos = nl + 1;
        }
        pending.erase(0, pos);
    }
    if (!pending.empty()) push_line(pending);
    running_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cv_.notify_all();
    }
#endif
}

void Process::push_line(const std::string& line)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        lines_.push_back(line);
    }
    cv_.notify_all();
}

bool Process::Write(const std::string& data)
{
#ifdef _WIN32
    DWORD written = 0;
    return WriteFile(static_cast<HANDLE>(stdin_), data.data(), static_cast<DWORD>(data.size()),
                     &written, nullptr) != 0;
#else
    size_t done = 0;
    while (done < data.size())
    {
        const ssize_t n = write(stdin_, data.data() + done, data.size() - done);
        if (n <= 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
#endif
}

void Process::CloseStdin()
{
#ifdef _WIN32
    if (stdin_ != nullptr)
    {
        CloseHandle(static_cast<HANDLE>(stdin_));
        stdin_ = nullptr;
    }
#else
    if (stdin_ >= 0)
    {
        close(stdin_);
        stdin_ = -1;
    }
#endif
}

bool Process::ReadLine(std::string* line, int timeout_ms)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (timeout_ms < 0)
    {
        cv_.wait(lock, [this] { return !lines_.empty() || !running_; });
    }
    else
    {
        cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                     [this] { return !lines_.empty() || !running_; });
    }
    if (lines_.empty()) return false;
    *line = lines_.front();
    lines_.pop_front();
    return true;
}

void Process::Terminate()
{
#ifdef _WIN32
    if (process_ != nullptr)
    {
        TerminateProcess(static_cast<HANDLE>(process_), 0);
        CloseHandle(static_cast<HANDLE>(process_));
        process_ = nullptr;
    }
    /* 先等读取线程退出（子进程结束后管道 EOF 会唤醒它），再关句柄，
     * 否则读线程可能在 WriteFile/ReadFile 里踩到已关闭的句柄。 */
    running_ = false;
    if (reader_.joinable()) reader_.join();
    if (stdin_ != nullptr)
    {
        CloseHandle(static_cast<HANDLE>(stdin_));
        stdin_ = nullptr;
    }
    if (stdout_ != nullptr)
    {
        CloseHandle(static_cast<HANDLE>(stdout_));
        stdout_ = nullptr;
    }
#else
    if (pid_ > 0)
    {
        kill(pid_, SIGTERM);
        int status = 0;
        waitpid(pid_, &status, 0);
        pid_ = -1;
    }
    if (stdin_ >= 0) close(stdin_);
    if (stdout_ >= 0) close(stdout_);
    stdin_ = -1;
    stdout_ = -1;
#endif
    running_ = false;
    if (reader_.joinable()) reader_.join();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cv_.notify_all();
    }
}

void Process::Wait()
{
    if (reader_.joinable()) reader_.join();
}
}  // namespace xh::debug
