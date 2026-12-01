#ifndef XH_DEBUG_API_HPP
#define XH_DEBUG_API_HPP

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "json.hpp"
#include "session.hpp"

namespace xh::debug
{
/**
 * @brief 调试 API 分发器：HTTP /api/rpc 与 MCP tools/call 共用
 *
 * 监视读取放在后台线程里采样，RPC 只返回最近一次快照，
 * 保证读变量不会阻塞 UI/状态轮询。
 */
class Api
{
 public:
    explicit Api(DebugSession* session);
    ~Api();

    Json call(const std::string& method, const Json& params);
    Json tools() const;

 private:
    Json start(const Json& params);
    Json status();
    Json vars_cached(const Json& params);
    void worker_loop();

    DebugSession* session_ = nullptr;
    std::mutex mutex_;

    std::thread worker_;
    std::mutex worker_mu_;
    std::condition_variable worker_cv_;
    std::vector<std::string> watch_exprs_;
    int watch_depth_ = 1;
    Json watch_snapshot_;
    std::atomic<bool> worker_run_{false};
    std::chrono::steady_clock::time_point last_request_{};
};
}  // namespace xh::debug

#endif
