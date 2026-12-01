"use strict";

/**
 * DAP 适配器集成测试（真实硬件）：
 *   node tests/dap-test.js <elf> <gdb> [target]
 * 需要 OpenOCD 已在 target 上监听；sidecar 由本测试拉起。
 */
const { spawn } = require("child_process");
const path = require("path");
const assert = require("assert");
const net = require("net");
const { NeoKeilAdapter } = require("../vscode-extension/dap.js");

const elf = process.argv[2];
const gdb = process.argv[3];
const target = process.argv[4] || "extended-remote localhost:3333";
if (!elf || !gdb) {
  console.error("usage: node tests/dap-test.js <elf> <gdb> [target]");
  process.exit(2);
}

const exe = path.join(__dirname, "..", "build", process.platform === "win32" ? "neokeil-debug.exe" : "neokeil-debug");

function waitPort() {
  return new Promise((resolve, reject) => {
    const t0 = Date.now();
    const timer = setInterval(() => {
      try {
        const s = net.connect({ host: "127.0.0.1", port: 3333 });
        s.once("connect", () => {
          s.destroy();
          clearInterval(timer);
          resolve();
        });
        s.once("error", () => {});
      } catch (e) {}
      if (Date.now() - t0 > 8000) {
        clearInterval(timer);
        reject(new Error("target port 3333 not listening"));
      }
    }, 200);
  });
}

function parsePort(line) {
  try {
    const v = JSON.parse(line);
    if (v && v.ready && v.port) return v.port;
  } catch (e) {}
  return 0;
}

async function rpc(port, method, params) {
  const r = await fetch(`http://127.0.0.1:${port}/api/rpc`, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ method, params: params || {} }),
  });
  return r.json();
}

(async () => {
  await waitPort();
  const proc = spawn(exe, ["--port", "0"], { stdio: ["ignore", "pipe", "pipe"] });
  const port = await new Promise((resolve, reject) => {
    let buf = "";
    proc.stdout.on("data", (d) => {
      buf += d.toString();
      const lines = buf.split(/\r?\n/);
      buf = lines.pop();
      for (const l of lines) {
        const p = parsePort(l);
        if (p) return resolve(p);
      }
    });
    setTimeout(() => reject(new Error("sidecar timeout")), 10000);
  });
  console.log("[sidecar] port", port);

  const events = [];
  const responses = new Map();
  let seq = 1;
  const adapter = new NeoKeilAdapter({
    send: (m) => {
      if (m.type === "event") events.push(m);
      if (m.type === "response") responses.set(m.request_seq, m);
      console.log("[dap]", JSON.stringify(m).slice(0, 160));
    },
    rpc: (method, params) => rpc(port, method, params),
    startWith: async (cfg) => {
      const r = await rpc(port, "start", {
        elf: cfg.elf,
        gdb: cfg.gdb || gdb,
        mode: "attach",
        target,
        reset: false,
      });
      assert.ok(r.ok, "start failed: " + (r.error || ""));
    },
    disposeBackend: () => {},
  });

  function send(command, args) {
    const seqn = seq++;
    adapter.handleMessage({ seq: seqn, type: "request", command, arguments: args });
    return new Promise((resolve, reject) => {
      const t0 = Date.now();
      const timer = setInterval(() => {
        if (responses.has(seqn)) {
          clearInterval(timer);
          const r = responses.get(seqn);
          r.success ? resolve(r.body) : reject(new Error(r.message || "dap error"));
        } else if (Date.now() - t0 > 15000) {
          clearInterval(timer);
          reject(new Error("timeout waiting for " + command));
        }
      }, 50);
    });
  }

  await send("initialize", { adapterID: "neokeil", clientID: "test" });
  const launchBody = await send("launch", { elf, mode: "attach", reset: false });
  assert.ok(launchBody !== undefined);
  const bpBody = await send("setBreakpoints", {
    source: { path: path.join(__dirname, "board_f407zg", "main.cpp") },
    breakpoints: [{ line: 76 }],
  });
  assert.strictEqual(bpBody.breakpoints.length, 1);
  assert.ok(bpBody.breakpoints[0].verified, "breakpoint not verified");
  await send("configurationDone", {});
  await send("continue", { threadId: 1 });

  // 等待 stopped 事件
  await new Promise((resolve, reject) => {
    const t0 = Date.now();
    const timer = setInterval(() => {
      if (events.find((e) => e.event === "stopped")) {
        clearInterval(timer);
        resolve();
      } else if (Date.now() - t0 > 10000) {
        clearInterval(timer);
        reject(new Error("no stopped event"));
      }
    }, 100);
  });
  const stopped = events.find((e) => e.event === "stopped");
  console.log("[dap] stopped reason:", stopped.body.reason);
  assert.strictEqual(stopped.body.reason, "breakpoint");

  const threads = await send("threads", {});
  assert.strictEqual(threads.threads[0].id, 1);

  const stack = await send("stackTrace", { threadId: 1, startFrame: 0, levels: 20 });
  assert.ok(stack.stackFrames.length > 0, "no stack frames");
  console.log("[dap] top frame:", stack.stackFrames[0].name, stack.stackFrames[0].line);

  const scopes = await send("scopes", { frameId: stack.stackFrames[0].id });
  assert.strictEqual(scopes.scopes[0].variablesReference, 1);

  const vars = await send("variables", { variablesReference: 1 });
  const gctrl = vars.variables.find((v) => v.name === "g_ctrl");
  assert.ok(gctrl, "g_ctrl not listed");
  const children = await send("variables", { variablesReference: gctrl.variablesReference });
  const kp = children.variables.find((v) => v.name === "kp");
  assert.ok(kp, "g_ctrl.kp missing");
  console.log("[dap] g_ctrl.kp =", kp.value);

  const ev = await send("evaluate", { expression: "g_ctrl.target", frameId: stack.stackFrames[0].id });
  console.log("[dap] evaluate g_ctrl.target =", ev.result);

  const setv = await send("setVariable", {
    variablesReference: gctrl.variablesReference,
    name: "kp",
    value: "3.25",
  });
  console.log("[dap] setVariable kp ->", setv.value);
  const after = await send("evaluate", { expression: "g_ctrl.kp", frameId: stack.stackFrames[0].id });
  assert.strictEqual(after.result, "3.25");

  await send("continue", { threadId: 1 });
  await send("disconnect", { terminateDebuggee: false });
  adapter.dispose();
  proc.kill();
  console.log("\nDAP TEST PASSED");
  process.exit(0);
})().catch((e) => {
  console.error("DAP TEST FAILED:", e.message);
  process.exit(1);
});
