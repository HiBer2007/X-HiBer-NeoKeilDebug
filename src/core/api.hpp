#ifndef XH_DEBUG_API_HPP
#define XH_DEBUG_API_HPP

#include <mutex>
#include <string>

#include "json.hpp"
#include "session.hpp"

namespace xh::debug
{
/**
 * @brief 调试 API 分发器：HTTP /api/rpc 与 MCP tools/call 共用
 */
class Api
{
 public:
    explicit Api(DebugSession* session) : session_(session) {}

    Json call(const std::string& method, const Json& params);
    Json tools() const;

 private:
    Json start(const Json& params);
    Json status();

    DebugSession* session_ = nullptr;
    std::mutex mutex_;
};
}  // namespace xh::debug

#endif
