#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif
#include <string>
#include <thread>
#include <vector>

#include "core/api.hpp"
#include "core/http_server.hpp"
#include "core/mcp.hpp"
#include "core/mi.hpp"
#include "core/session.hpp"

using namespace xh::debug;

namespace
{
std::string arg_value(int argc, char** argv, int* i, const char* name)
{
    const std::string a = argv[*i];
    if (a.rfind(std::string(name) + "=", 0) == 0)
    {
        return a.substr(std::strlen(name) + 1);
    }
    if ((*i + 1) < argc) return argv[++(*i)];
    return "";
}

void print_usage()
{
    std::printf(
        "xh-neokeil-debug - Keil-like GDB debug panel with MCP\n\n"
        "Usage:\n"
        "  neokeil-debug [options]\n\n"
        "Options:\n"
        "  --elf <path>          ELF file to debug\n"
        "  --gdb <path>          gdb executable (default: gdb in PATH)\n"
        "  --mode <name>         attach|openocd|stlink|jlink|custom|local (default attach)\n"
        "  --server-cmd <cmd>    debug server command line (openocd / ST-LINK / JLink)\n"
        "  --target <target>     gdb remote target (e.g. extended-remote localhost:3333)\n"
        "  --gdb-args <args>     extra gdb arguments\n"
        "  --port <n>            HTTP port (0 = auto, default 7890)\n"
        "  --no-start            do not auto-start the session\n"
        "  --no-reset            do not reset/halt after connect\n"
        "  --mcp-stdio           also serve MCP over stdin/stdout\n  --hide-console        hide the console window (used by the desktop app sidecar)\n"
        "  --open                open the UI in the default browser\n"
        "  --version             show version\n"
        "  --help                show this help\n");
}

void open_browser(const std::string& url)
{
#ifdef _WIN32
    std::string cmd = "cmd /c start \"\" \"" + url + "\"";
    std::system(cmd.c_str());
#elif defined(__APPLE__)
    std::system(("open \"" + url + "\"").c_str());
#else
    std::system(("xdg-open \"" + url + "\" >/dev/null 2>&1 &").c_str());
#endif
}
}  // namespace

int main(int argc, char** argv)
{
    SessionConfig cfg;
    cfg.mode = "attach";
    int port = 7890;
    bool auto_start = true;
    bool mcp_stdio = false;
    bool open_ui = false;
    bool hide_console = false;

    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--version" || a == "-V")
        {
            std::printf("xh-neokeil-debug 0.1.11\n");
            return 0;
        }
        if (a == "--help" || a == "-h")
        {
            print_usage();
            return 0;
        }
        if (a == "--elf") cfg.elf = arg_value(argc, argv, &i, "--elf");
        else if (a == "--gdb") cfg.gdb_path = arg_value(argc, argv, &i, "--gdb");
        else if (a == "--mode") cfg.mode = arg_value(argc, argv, &i, "--mode");
        else if (a == "--server-cmd") cfg.server_cmd = arg_value(argc, argv, &i, "--server-cmd");
        else if (a == "--target") cfg.target = arg_value(argc, argv, &i, "--target");
        else if (a == "--gdb-args") cfg.gdb_args = arg_value(argc, argv, &i, "--gdb-args");
        else if (a == "--port") port = std::atoi(arg_value(argc, argv, &i, "--port").c_str());
        else if (a == "--no-start") auto_start = false;
        else if (a == "--no-reset") cfg.reset_on_connect = false;
        else if (a == "--mcp-stdio") mcp_stdio = true;
        else if (a == "--hide-console") hide_console = true;
        else if (a == "--open") open_ui = true;
    }

#ifdef _WIN32
    if (hide_console)
    {
        HWND console = GetConsoleWindow();
        if (console != nullptr)
        {
            ShowWindow(console, SW_HIDE);
        }
    }
#endif

    DebugSession session;
    Api api(&session);

    if (auto_start && !cfg.elf.empty())
    {
        std::string err;
        if (!session.Start(cfg, &err))
        {
            std::fprintf(stderr, "[neokeil] start failed: %s\n", err.c_str());
        }
    }

    HttpServer server(&api, &session);
    std::string err;
    if (!server.Start(port, &err))
    {
        std::fprintf(stderr, "[neokeil] HTTP server failed: %s\n", err.c_str());
        return 1;
    }

    /* mcp-stdio 时 stdout 必须保持纯 JSON-RPC，ready 行改走 stderr */
    FILE* ready_out = mcp_stdio ? stderr : stdout;
    std::fprintf(ready_out, "{\"ready\":true,\"port\":%d,\"url\":\"%s\",\"pid\":%d}\n", server.port(),
                server.url().c_str(), static_cast<int>(
#ifdef _WIN32
                                         0
#else
                                         getpid()
#endif
                                             ));
    std::fflush(ready_out);

    if (open_ui) open_browser(server.url());

    if (mcp_stdio)
    {
        std::thread([&server] { server.Run(); }).detach();
        RunMcpStdio(&api);
        server.Stop();
        return 0;
    }

    server.Run();
    return 0;
}
