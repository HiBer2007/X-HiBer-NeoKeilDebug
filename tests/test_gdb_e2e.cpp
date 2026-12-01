#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "core/gdb.hpp"
#include "core/mi.hpp"

using namespace xh::debug;

static int g_fail = 0;

static void check(bool ok, const char* what)
{
    if (!ok)
    {
        std::printf("FAIL: %s\n", what);
        ++g_fail;
    }
}

static std::string val(const MiRecord& r, const char* key)
{
    const MiValue* v = r.payload.find(key);
    return (v != nullptr) ? v->as_string() : std::string("<missing>");
}

static bool wait_stop(GdbClient& gdb, MiRecord* stop, int timeout_ms)
{
    const auto start = std::chrono::steady_clock::now();
    while (true)
    {
        MiRecord ev;
        if (gdb.WaitEvent(&ev, 200))
        {
            if (ev.is_async() && ev.cls == "stopped")
            {
                *stop = ev;
                return true;
            }
            if (ev.is_async() && ev.cls == "thread-created")
            {
                continue;
            }
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - start)
                                 .count();
        if (elapsed > timeout_ms) return false;
    }
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("step: start\n");

    const std::string gdb_path = GDB_PATH;
    const std::string fixture = FIXTURE_PATH;

    GdbClient gdb;
    std::string err;
    if (!gdb.Start(gdb_path, {fixture}, &err))
    {
        std::printf("FAIL: start gdb: %s\n", err.c_str());
        return 1;
    }
    std::printf("step: gdb started\n");

    MiRecord r;
    check(gdb.Exec("-break-insert main", &r, &err), "break main");
    std::printf("step: break set\n");
    check(gdb.Exec("-exec-run", &r, &err), "run");

    MiRecord stop;
    check(wait_stop(gdb, &stop, 15000), "stopped at main");
    std::printf("step: stopped\n");

    check(gdb.Exec("-data-evaluate-expression g_counter", &r, &err), "eval g_counter");
    check(val(r, "value") == "0", "g_counter==0");

    check(gdb.Exec("-data-evaluate-expression g_demo.a", &r, &err), "eval g_demo.a");
    check(val(r, "value") == "42", "g_demo.a==42");

    check(gdb.Exec("-data-evaluate-expression \"g_demo.name\"", &r, &err), "eval g_demo.name");
    std::printf("step: eval ok\n");

    check(gdb.Exec("-stack-list-frames", &r, &err), "stack list");
    const MiValue* stack = r.payload.find("stack");
    check(stack != nullptr && stack->is_list() && !stack->list.empty(), "stack non-empty");

    check(gdb.Exec("-exec-next", &r, &err), "next");
    check(wait_stop(gdb, &stop, 15000), "stopped after next");
    std::printf("step: stepped\n");

    check(gdb.Exec("-data-evaluate-expression g_counter", &r, &err), "eval g_counter after step");

    check(gdb.Exec("-symbol-info-variables --name g_", &r, &err), "symbol info");
    const MiValue* symbols = r.payload.find("symbols");
    check(symbols != nullptr && symbols->is_tuple(), "symbols tuple");
    const MiValue* debug = (symbols != nullptr) ? symbols->find("debug") : nullptr;
    check(debug != nullptr && debug->is_list() && !debug->list.empty(), "debug list");

    bool found = false;
    if ((debug != nullptr) && debug->is_list())
    {
        for (const auto& file : debug->list)
        {
            const MiValue* syms = file.find("symbols");
            if (syms == nullptr || !syms->is_list()) continue;
            for (const auto& sym : syms->list)
            {
                const MiValue* name = sym.find("name");
                if (name == nullptr) continue;
                if (name->as_string() == "g_counter" || name->as_string() == "g_demo" ||
                    name->as_string() == "g_array")
                {
                    found = true;
                }
            }
        }
    }
    check(found, "instances found by symbol info");

    check(gdb.Exec("-data-evaluate-expression g_array[2]", &r, &err), "eval array element");
    check(val(r, "value") == "3", "g_array[2]==3");

    std::printf("step: before stop\n");
    gdb.Stop();
    std::printf("step: after stop\n");

    if (g_fail == 0)
    {
        std::printf("ALL PASS\n");
        return 0;
    }
    std::printf("%d FAILED\n", g_fail);
    return 1;
}
