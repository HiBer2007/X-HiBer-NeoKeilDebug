#include "http_server.hpp"

#include <chrono>
#include <cstring>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using sock_t = SOCKET;
#define XH_CLOSE_SOCKET closesocket
#define XH_INVALID_SOCKET INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
#define XH_CLOSE_SOCKET close
#define XH_INVALID_SOCKET (-1)
#endif

#include "assets.hpp"
#include "mcp.hpp"

namespace xh::debug
{
namespace
{
bool send_all(sock_t fd, const char* data, size_t len)
{
    size_t done = 0;
    while (done < len)
    {
#ifdef _WIN32
        const int n = ::send(fd, data + done, static_cast<int>(len - done), 0);
#else
        const ssize_t n = ::send(fd, data + done, len - done, MSG_NOSIGNAL);
#endif
        if (n <= 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

void send_text(sock_t fd, int status, const char* content_type, const std::string& body)
{
    const char* reason = (status == 200)   ? "OK"
                         : (status == 204) ? "No Content"
                         : (status == 202) ? "Accepted"
                         : (status == 400) ? "Bad Request"
                         : (status == 404) ? "Not Found"
                                           : "Internal Server Error";
    std::string head = "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\n";
    head += "Content-Type: ";
    head += content_type;
    head += "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    head += "Access-Control-Allow-Origin: *\r\n";
    head += "Access-Control-Allow-Headers: Content-Type\r\n";
    head += "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
    head += "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    send_all(fd, head.data(), head.size());
    if (!body.empty()) send_all(fd, body.data(), body.size());
}

std::string url_decode_path(const std::string& in)
{
    std::string out;
    for (size_t i = 0; i < in.size(); ++i)
    {
        if (in[i] == '?' || in[i] == '#') break;
        if (in[i] == '%' && i + 2 < in.size())
        {
            char hex[3] = {in[i + 1], in[i + 2], 0};
            out += static_cast<char>(std::strtol(hex, nullptr, 16));
            i += 2;
        }
        else
        {
            out += in[i];
        }
    }
    return out;
}

const assets::Asset* find_asset(const std::string& path)
{
    std::string p = path;
    if (p.empty() || p == "/") p = "/index.html";
    if (!p.empty() && p[0] != '/') p = "/" + p;
    for (size_t i = 0; i < assets::kAssetCount; ++i)
    {
        if (p == assets::kAssets[i].path) return &assets::kAssets[i];
    }
    return nullptr;
}
}  // namespace

HttpServer::~HttpServer() { Stop(); }

bool HttpServer::Start(int port, std::string* error)
{
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        if (error != nullptr) *error = "WSAStartup failed";
        return false;
    }
#endif
    listen_fd_ = static_cast<intptr_t>(::socket(AF_INET, SOCK_STREAM, 0));
    if (static_cast<sock_t>(listen_fd_) == XH_INVALID_SOCKET)
    {
        if (error != nullptr) *error = "socket() failed";
        return false;
    }

    int yes = 1;
#ifdef _WIN32
    setsockopt(static_cast<SOCKET>(listen_fd_), SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&yes), sizeof(yes));
#else
    setsockopt(static_cast<int>(listen_fd_), SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<unsigned short>(port));
    if (::bind(static_cast<sock_t>(listen_fd_), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0)
    {
        if (error != nullptr) *error = "bind failed on port " + std::to_string(port);
        XH_CLOSE_SOCKET(static_cast<sock_t>(listen_fd_));
        listen_fd_ = -1;
        return false;
    }
    if (::listen(static_cast<sock_t>(listen_fd_), 16) != 0)
    {
        if (error != nullptr) *error = "listen failed";
        XH_CLOSE_SOCKET(static_cast<sock_t>(listen_fd_));
        listen_fd_ = -1;
        return false;
    }

    sockaddr_in bound{};
#ifdef _WIN32
    int len = sizeof(bound);
#else
    socklen_t len = sizeof(bound);
#endif
    ::getsockname(static_cast<sock_t>(listen_fd_), reinterpret_cast<sockaddr*>(&bound), &len);
    port_ = ntohs(bound.sin_port);
    return true;
}

void HttpServer::Run()
{
    running_ = true;
    accept_loop();
}

void HttpServer::accept_loop()
{
    while (running_ && listen_fd_ >= 0)
    {
        sockaddr_in client{};
#ifdef _WIN32
        int len = sizeof(client);
#else
        socklen_t len = sizeof(client);
#endif
        const sock_t fd =
            ::accept(static_cast<sock_t>(listen_fd_), reinterpret_cast<sockaddr*>(&client), &len);
        if (fd == XH_INVALID_SOCKET) continue;
#ifdef _WIN32
        const BOOL nodelay = TRUE;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay),
                   sizeof(nodelay));
#else
        const int nodelay = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
#endif
        std::thread([this, fd] { handle_client(static_cast<intptr_t>(fd)); }).detach();
    }
}

void HttpServer::handle_client(intptr_t fd_raw)
{
    const sock_t fd = static_cast<sock_t>(fd_raw);
    std::string request;
    char buf[8192];
    size_t header_end = std::string::npos;

    while (true)
    {
#ifdef _WIN32
        const int n = ::recv(fd, buf, sizeof(buf), 0);
#else
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
#endif
        if (n <= 0) break;
        request.append(buf, static_cast<size_t>(n));
        header_end = request.find("\r\n\r\n");
        if (header_end != std::string::npos) break;
        if (request.size() > 65536) break;
    }

    if (header_end == std::string::npos)
    {
        XH_CLOSE_SOCKET(fd);
        return;
    }

    const size_t line_end = request.find("\r\n");
    const std::string first_line = request.substr(0, line_end);
    std::string method, path;
    {
        const size_t sp1 = first_line.find(' ');
        const size_t sp2 = first_line.find(' ', sp1 + 1);
        method = first_line.substr(0, sp1);
        path = (sp2 == std::string::npos) ? first_line.substr(sp1 + 1)
                                          : first_line.substr(sp1 + 1, sp2 - sp1 - 1);
    }

    size_t content_length = 0;
    bool chunked = false;
    {
        std::string headers = request.substr(line_end + 2, header_end - line_end - 2);
        size_t pos = 0;
        while (pos < headers.size())
        {
            const size_t nl = headers.find("\r\n", pos);
            std::string line = headers.substr(pos, (nl == std::string::npos) ? std::string::npos : nl - pos);
            std::string lower = line;
            for (auto& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (lower.compare(0, 15, "content-length:") == 0)
            {
                content_length = static_cast<size_t>(std::atol(line.c_str() + 15));
            }
            else if (lower.compare(0, 18, "transfer-encoding:") == 0 &&
                     lower.find("chunked") != std::string::npos)
            {
                chunked = true;
            }
            if (nl == std::string::npos) break;
            pos = nl + 2;
        }
    }

    std::string body;
    std::string raw = request.substr(header_end + 4);
    auto read_more = [&]() -> bool {
#ifdef _WIN32
        const int n = ::recv(fd, buf, sizeof(buf), 0);
#else
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
#endif
        if (n <= 0) return false;
        raw.append(buf, static_cast<size_t>(n));
        return true;
    };

    if (chunked)
    {
        /* HTTP/1.1 Transfer-Encoding: chunked（Node fetch / undici 默认） */
        for (;;)
        {
            size_t eol = raw.find("\r\n");
            while (eol == std::string::npos)
            {
                if (!read_more()) break;
                eol = raw.find("\r\n");
            }
            if (eol == std::string::npos) break;
            const size_t chunk_len = static_cast<size_t>(std::strtoul(raw.c_str(), nullptr, 16));
            if (chunk_len == 0) break;
            while (raw.size() < eol + 2 + chunk_len + 2)
            {
                if (!read_more()) break;
            }
            if (raw.size() < eol + 2 + chunk_len) break;
            body.append(raw.substr(eol + 2, chunk_len));
            raw.erase(0, eol + 2 + chunk_len + 2);
        }
    }
    else
    {
        body = raw;
        while (body.size() < content_length)
        {
            if (!read_more()) break;
            body = raw;
        }
        if (body.size() > content_length) body.resize(content_length);
    }

    const std::string clean_path = url_decode_path(path);

    if (method == "OPTIONS")
    {
        send_text(fd, 204, "text/plain", "");
        XH_CLOSE_SOCKET(fd);
        return;
    }

    if (method == "GET" && clean_path == "/api/events")
    {
        const std::string head =
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n"
            "Access-Control-Allow-Origin: *\r\nConnection: keep-alive\r\n\r\n";
        if (!send_all(fd, head.data(), head.size()))
        {
            XH_CLOSE_SOCKET(fd);
            return;
        }
        int ticks = 0;
        while (running_)
        {
            Json st = api_->call("status", Json());
            const std::string payload = "data: " + st.dump() + "\n\n";
            if (!send_all(fd, payload.data(), payload.size())) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            if (++ticks > 100000) break;
        }
        XH_CLOSE_SOCKET(fd);
        return;
    }

    if (method == "POST" && (clean_path == "/api/rpc" || clean_path == "/mcp"))
    {
        std::string err;
        Json req = Json::parse(body, &err);
        if (!err.empty())
        {
            Json e = Json::Object();
            e["ok"] = false;
            e["error"] = "bad json: " + err;
            send_text(fd, 200, "application/json", e.dump());
            XH_CLOSE_SOCKET(fd);
            return;
        }

        if (clean_path == "/api/rpc")
        {
            Json resp = api_->call(req["method"].as_string(), req["params"]);
            send_text(fd, 200, "application/json", resp.dump());
        }
        else
        {
            Json resp = McpHandle(api_, req);
            if (resp.is_null())
            {
                send_text(fd, 202, "application/json", "");
            }
            else
            {
                send_text(fd, 200, "application/json", resp.dump());
            }
        }
        XH_CLOSE_SOCKET(fd);
        return;
    }

    if (method == "GET")
    {
        const assets::Asset* a = find_asset(clean_path);
        if (a == nullptr)
        {
            send_text(fd, 404, "text/plain; charset=utf-8", "not found");
        }
        else
        {
            const std::string body_text(reinterpret_cast<const char*>(a->data), a->len);
            send_text(fd, 200, a->mime, body_text);
        }
        XH_CLOSE_SOCKET(fd);
        return;
    }

    send_text(fd, 404, "text/plain; charset=utf-8", "not found");
    XH_CLOSE_SOCKET(fd);
}

void HttpServer::Stop()
{
    running_ = false;
    if (listen_fd_ >= 0)
    {
        XH_CLOSE_SOCKET(static_cast<sock_t>(listen_fd_));
        listen_fd_ = -1;
    }
#ifdef _WIN32
    WSACleanup();
#endif
}
}  // namespace xh::debug
