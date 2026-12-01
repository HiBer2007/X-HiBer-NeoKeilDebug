#include <chrono>
#include <cstdio>
#include <thread>
#include "core/gdb.hpp"
using namespace xh::debug;
int main() {
  GdbClient gdb; std::string err;
  if (!gdb.Start(GDB_PATH, {FIXTURE_PATH}, &err)) { std::printf("start fail %s\n", err.c_str()); return 1; }
  MiRecord r;
  bool ok = gdb.Exec("-break-insert main", &r, &err, 5000);
  std::printf("break ok=%d err=%s\n", ok, err.c_str());
  const auto t0 = std::chrono::steady_clock::now();
  ok = gdb.Exec("-exec-run", &r, &err, 5000);
  const auto dt = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-t0).count();
  std::printf("run ok=%d err=%s dt=%lldms cls=%s\n", ok, err.c_str(), (long long)dt, r.cls.c_str());
  for (int i = 0; i < 50; i++) {
    MiRecord ev;
    if (!gdb.WaitEvent(&ev, 100)) continue;
    std::printf("ev %c%s\n", ev.type, ev.cls.c_str());
    if (ev.cls == "stopped") break;
  }
  ok = gdb.Exec("-data-evaluate-expression g_counter", &r, &err, 5000);
  std::printf("eval ok=%d err=%s value=%s\n", ok, err.c_str(), r.payload.find("value") ? r.payload.find("value")->as_string().c_str() : "-");
  gdb.Stop();
  return 0;
}