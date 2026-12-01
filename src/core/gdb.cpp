#include "gdb.hpp"

#include <chrono>

namespace xh::debug
{
namespace
{
std::string quote_arg(const std::string& arg)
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
}  // namespace

GdbClient::~GdbClient() { Stop(); }

void GdbClient::notify()
{
    std::lock_guard<std::mutex> lock(mutex_);
    cv_.notify_all();
}

bool GdbClient::Start(const std::string& gdb_path, const std::vector<std::string>& args,
                      std::string* error)
{
    command_line_ = quote_arg(gdb_path) + " --interpreter=mi3 --quiet";
    for (const auto& a : args)
    {
        command_line_ += " " + quote_arg(a);
    }

    if (!proc_.Start(command_line_, error))
    {
        return false;
    }

    reader_ = std::thread([this] {
        std::string line;
        /* 阻塞读取：空闲超时不能被当作 EOF，否则 gdb 静默 200ms 后读取线程会退出 */
        while (proc_.ReadLine(&line, -1))
        {
            handle_line(line);
        }
        notify();
    });

    /* 基础设置（不关心结果） */
    MiRecord r;
    std::string err;
    Exec("-gdb-set confirm off", &r, &err, 5000);
    Exec("-gdb-set pagination off", &r, &err, 5000);
    Exec("-gdb-set mi-async on", &r, &err, 5000);
    Exec("-gdb-set print object on", &r, &err, 5000);
    Exec("-gdb-set print pretty on", &r, &err, 5000);
    return true;
}

void GdbClient::Stop()
{
    if (proc_.running())
    {
        MiRecord r;
        std::string err;
        Exec("-gdb-exit", &r, &err, 2000);
    }
    proc_.Terminate();
    if (reader_.joinable()) reader_.join();
}

void GdbClient::handle_line(const std::string& line)
{
    if (line.empty()) return;

    MiRecord rec;
    if (!rec.parse(line, nullptr))
    {
        if (line == "(gdb) " || line == "(gdb)")
        {
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        console_.push_back(line);
        if (console_.size() > 2000) console_.pop_front();
        cv_.notify_all();
        return;
    }

    if (rec.is_result() && !rec.token.empty())
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_[rec.token] = rec;
        cv_.notify_all();
        return;
    }

    if (rec.is_stream())
    {
        std::lock_guard<std::mutex> lock(mutex_);
        console_.push_back(rec.stream);
        while (!console_.empty() && console_.back().empty()) console_.pop_back();
        if (console_.size() > 2000) console_.pop_front();
        cv_.notify_all();
        return;
    }

    push_event(rec);
}

void GdbClient::push_event(const MiRecord& rec)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        events_.push_back(rec);
        if (events_.size() > 500) events_.pop_front();
    }
    cv_.notify_all();
}

bool GdbClient::Exec(const std::string& command, MiRecord* result, std::string* error,
                     int timeout_ms)
{
    if (!proc_.running())
    {
        if (error != nullptr) *error = "gdb not running";
        return false;
    }

    const std::string token = std::to_string(++token_);
    if (!proc_.Write(token + command + "\n"))
    {
        if (error != nullptr) *error = "write to gdb failed";
        return false;
    }

    std::unique_lock<std::mutex> lock(mutex_);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(
                                                               timeout_ms < 0 ? 3600000 : timeout_ms);
    while (pending_.find(token) == pending_.end())
    {
        if (cv_.wait_until(lock, deadline) == std::cv_status::timeout)
        {
            if (pending_.find(token) == pending_.end())
            {
                if (error != nullptr) *error = "timeout waiting for: " + command;
                last_error_ = *error;
                return false;
            }
            break;
        }
    }

    MiRecord rec = pending_[token];
    pending_.erase(token);
    lock.unlock();

    if (result != nullptr) *result = rec;
    if (rec.is_error())
    {
        const MiValue* msg = rec.payload.find("msg");
        last_error_ = (msg != nullptr) ? msg->as_string() : "gdb error";
        if (error != nullptr) *error = last_error_;
        return false;
    }
    return true;
}

bool GdbClient::ExecConsole(const std::string& command, MiRecord* result, std::string* error,
                            int timeout_ms)
{
    return Exec("-interpreter-exec console \"" + command + "\"", result, error, timeout_ms);
}

bool GdbClient::WaitEvent(MiRecord* event, int timeout_ms)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (events_.empty())
    {
        if (timeout_ms == 0) return false;
        cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms < 0 ? 3600000 : timeout_ms),
                     [this] { return !events_.empty(); });
    }
    if (events_.empty()) return false;
    *event = events_.front();
    events_.pop_front();
    return true;
}

void GdbClient::DrainEvents(std::vector<MiRecord>* out)
{
    std::lock_guard<std::mutex> lock(mutex_);
    while (!events_.empty())
    {
        out->push_back(events_.front());
        events_.pop_front();
    }
}

bool GdbClient::WaitConsole(std::string* line, int timeout_ms)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (console_.empty())
    {
        if (timeout_ms == 0) return false;
        cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms < 0 ? 3600000 : timeout_ms),
                     [this] { return !console_.empty(); });
    }
    if (console_.empty()) return false;
    *line = console_.front();
    console_.pop_front();
    return true;
}

void GdbClient::ClearConsole()
{
    std::lock_guard<std::mutex> lock(mutex_);
    console_.clear();
}
}  // namespace xh::debug
