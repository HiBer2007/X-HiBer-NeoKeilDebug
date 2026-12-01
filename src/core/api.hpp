#ifndef XH_DEBUG_API_HPP
#define XH_DEBUG_API_HPP

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "dap.hpp"
#include "stlink.hpp"
#include "process.hpp"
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
    struct LiveItem
    {
        std::string expr;
        std::string type;
        unsigned addr = 0;
        unsigned size = 0;
    };

    Json start(const Json& params);
    Json status();
    Json vars_cached(const Json& params);
    Json live_start(const Json& params);
    bool StartPyocdBridge(std::vector<LiveItem>& vec, const Json& params, std::string* error);
    Json live_stop();
    Json maybe_live(const std::vector<std::string>& exprs);
    void worker_loop();
    void live_loop();

    DebugSession* session_ = nullptr;
    std::mutex mutex_;

    std::thread worker_;
    std::mutex worker_mu_;
    std::condition_variable worker_cv_;
    std::vector<std::string> watch_exprs_;
    int watch_depth_ = 1;
    Json watch_snapshot_;
    double watch_sample_ms_ = 0;
    std::atomic<bool> allow_run_halt_{false};
    std::chrono::steady_clock::time_point watch_sample_at_{};
    std::atomic<bool> worker_run_{false};
    std::chrono::steady_clock::time_point last_request_{};

    DapProbe live_probe_;
    StLinkProbe live_stlink_;
    std::unique_ptr<Process> pyocd_proc_;
    bool pyocd_mode_ = false;
    bool stlink_mode_ = false;
    std::string live_transport_;
    unsigned dap_idcode_ = 0;
    std::atomic<bool> dap_cached_{false};
    std::atomic<bool> stlink_cached_{false};
    std::atomic<bool> probe_scanned_{false};
    std::mutex dap_mu_;
    std::mutex live_op_mu_;
    std::thread live_thread_;
    std::atomic<bool> live_run_{false};
    std::mutex live_mu_;
    std::vector<LiveItem> live_items_;
    std::string live_sig_;
    std::string live_failed_sig_;
    Json live_snapshot_;
    bool live_active_ = false;

    SessionConfig last_cfg_;
    bool have_cfg_ = false;
};
}  // namespace xh::debug

#endif
