static const char* kPyocdBridgeScript = R"PYBRIDGE(#!/usr/bin/env python3
"""pyOCD 非侵入式读取桥。

sidecar 通过 stdin/stdout 与它交互：
  启动参数: --items <json>   形如 [{"addr":536870912,"size":4}, ...]
            --unique-id <id> 探针唯一 ID（可空，空则取第一个）
            --target <name>  目标名（默认 cortex_m）
            --frequency <hz>
            --interval <ms>
  启动后先输出一行 READY，然后每 interval 输出一行:
      {"values":[{"i":0,"ok":true,"hex":"0000803f"}, ...]}
  出错时输出 {"error":"..."} 并退出。
"""
import argparse
import json
import sys
import time

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass


def clean_error(exc):
    """把 Windows/pyusb 的本地编码错误消息尽量还原成可读 UTF-8。"""
    text = str(exc)
    for enc in ("latin-1", "cp1252"):
        try:
            return text.encode(enc).decode("gbk")
        except Exception:
            continue
    return text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--items", required=True)
    ap.add_argument("--unique-id", default="")
    ap.add_argument("--target", default="cortex_m")
    ap.add_argument("--frequency", type=int, default=1000000)
    ap.add_argument("--interval", type=int, default=200)
    args = ap.parse_args()

    try:
        from pyocd.core.helpers import ConnectHelper
    except Exception as e:  # noqa: BLE001
        print(json.dumps({"error": "pyocd import failed: " + clean_error(e)}, ensure_ascii=False), flush=True)
        return 2

    items = json.loads(args.items)
    opts = {"target_override": args.target, "frequency": args.frequency}
    try:
        probes = ConnectHelper.get_all_connected_probes(blocking=False)
        if not probes:
            print(json.dumps({"error": "没有检测到调试探针（pyOCD）"}), flush=True)
            return 3
        session = ConnectHelper.session_with_chosen_probe(
            unique_id=args.unique_id or None, options=opts
        )
        session.open()
        target = session.target
        ap = target.aps[0]
        target.resume()
    except Exception as e:  # noqa: BLE001
        print(json.dumps({"error": "connect failed: " + clean_error(e)}, ensure_ascii=False), flush=True)
        return 3

    print("READY", flush=True)
    try:
        while True:
            out = []
            for i, it in enumerate(items):
                addr = int(it["addr"])
                size = int(it.get("size", 4))
                try:
                    if size <= 1:
                        v = ap.read8(addr)
                        raw = bytes([v])
                    elif size <= 2:
                        v = ap.read16(addr)
                        raw = v.to_bytes(2, "little")
                    else:
                        words = (size + 3) // 4
                        raw = b"".join(ap.read32(addr + 4 * w).to_bytes(4, "little") for w in range(words))[:size]
                    out.append({"i": i, "ok": True, "hex": raw.hex()})
                except Exception as e:  # noqa: BLE001
                    out.append({"i": i, "ok": False, "error": str(e)})
            print(json.dumps({"values": out}), flush=True)
            time.sleep(args.interval / 1000.0)
    except KeyboardInterrupt:
        pass
    finally:
        try:
            session.close()
        except Exception:  # noqa: BLE001
            pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
)PYBRIDGE";
