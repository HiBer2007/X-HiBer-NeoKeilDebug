#include <cstdio>
#include <string>

#include "core/json.hpp"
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

static void test_json()
{
    std::string err;
    Json j = Json::parse(R"({"a":1,"b":[true,null,"x\n\"y\""],"c":{"d":-2.5e2}})", &err);
    check(err.empty(), "json parse error");
    check(j["a"].as_int() == 1, "json int");
    check(j["b"].is_array() && j["b"].size() == 3, "json array size");
    check(j["b"][0].as_bool(), "json bool");
    check(j["b"][1].is_null(), "json null");
    check(j["b"][2].as_string() == "x\n\"y\"", "json escapes");
    check(j["c"]["d"].as_number() == -250.0, "json number");

    std::string out = j.dump();
    Json k = Json::parse(out, &err);
    check(err.empty() && k.dump() == out, "json roundtrip");

    Json arr = Json::Array();
    arr.push_back(1);
    arr.push_back("two");
    check(arr.dump() == R"([1,"two"])", "json array dump");
}

static void test_mi()
{
    MiRecord r;
    std::string err;

    check(r.parse("1^done,stack=[frame={level=\"0\",addr=\"0x8000123\"}]", &err), "mi done parse");
    check(r.token == "1" && r.is_result() && r.cls == "done", "mi done fields");
    const MiValue* stack = r.payload.find("stack");
    check(stack != nullptr && stack->is_list() && stack->list.size() == 1, "mi stack list");
    check(stack->list[0].find("frame") != nullptr, "mi nested tuple");

    MiRecord s;
    check(s.parse("*stopped,reason=\"breakpoint-hit\",bkptno=\"2\"", &err), "mi stopped parse");
    check(s.is_async() && s.cls == "stopped", "mi stopped fields");
    check(s.payload.find("reason")->as_string() == "breakpoint-hit", "mi stopped reason");

    MiRecord e;
    check(e.parse("2^error,msg=\"No symbol table\"", &err), "mi error parse");
    check(e.is_error() && e.payload.find("msg")->as_string() == "No symbol table", "mi error msg");

    MiRecord c;
    check(c.parse("~\"hello\\nworld\"", &err), "mi stream parse");
    check(c.is_stream() && c.stream == "hello\nworld", "mi stream text");

    MiRecord t;
    check(t.parse("=thread-created,id=\"1\",group-id=\"i1\"", &err), "mi notify parse");
    check(t.is_async() && t.cls == "thread-created", "mi notify fields");
}

int main()
{
    test_json();
    test_mi();
    if (g_fail == 0)
    {
        std::printf("ALL PASS\n");
        return 0;
    }
    std::printf("%d FAILED\n", g_fail);
    return 1;
}
