#ifndef XH_DEBUG_HTTP_SERVER_HPP
#define XH_DEBUG_HTTP_SERVER_HPP

#include <atomic>
#include <string>
#include <thread>

#include "api.hpp"

namespace xh::debug
{
/**
 * @brief 内置 HTTP 服务：静态 UI + /api/rpc + /mcp + /api/events(SSE)
 */
class HttpServer
{
 public:
    HttpServer(Api* api, DebugSession* session) : api_(api), session_(session) {}
    ~HttpServer();

    /// port=0 时由系统分配
    bool Start(int port, std::string* error);
    void Run();  // 阻塞 accept 循环
    void Stop();

    int port() const { return port_; }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(port_) + "/"; }

 private:
    void accept_loop();
    void handle_client(intptr_t fd);

    Api* api_ = nullptr;
    DebugSession* session_ = nullptr;
    intptr_t listen_fd_ = -1;
    int port_ = 0;
    std::atomic<bool> running_{false};
    std::thread accept_thread_;
};
}  // namespace xh::debug

#endif
