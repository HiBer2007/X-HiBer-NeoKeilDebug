"use strict";
const vscode = require("vscode");
const assert = require("assert");

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}

async function waitFor(fn, timeoutMs, label) {
  const t0 = Date.now();
  for (;;) {
    try {
      const v = await fn();
      if (v) return v;
    } catch (e) {
      /* retry */
    }
    if (Date.now() - t0 > timeoutMs) throw new Error("timeout: " + label);
    await sleep(200);
  }
}

async function run() {
  const ext = vscode.extensions.getExtension("HiBer2007.xh-neokeil-debug");
  assert.ok(ext, "extension not found");
  await ext.activate();
  console.log("extension activated:", ext.packageJSON.version);

  const elf = process.env.XH_TEST_ELF;
  const gdb = process.env.XH_TEST_GDB;
  const target = process.env.XH_TEST_TARGET || "extended-remote localhost:3333";
  assert.ok(elf && gdb, "XH_TEST_ELF / XH_TEST_GDB not set");

  const mainCpp = process.env.XH_TEST_SOURCE;
  assert.ok(mainCpp, "XH_TEST_SOURCE not set");

  const bp = new vscode.SourceBreakpoint(
    new vscode.Location(vscode.Uri.file(mainCpp), new vscode.Position(75, 0))
  );
  vscode.debug.addBreakpoints([bp]);

  const folder = (vscode.workspace.workspaceFolders || [])[0];
  const started = await vscode.debug.startDebugging(folder, {
    type: "neokeil",
    request: "launch",
    name: "NeoKeil DAP Test",
    elf,
    gdb,
    mode: "attach",
    target,
    reset: false,
  });
  assert.ok(started, "startDebugging returned false");

  const session = await waitFor(() => vscode.debug.activeDebugSession, 15000, "active session");
  console.log("session type:", session.type);

  // 等待断点命中：能读到变量即已停止
  const value = await waitFor(
    async () => {
      const r = await session.customRequest("evaluate", { expression: "g_ctrl.kp" });
      return r && r.result;
    },
    20000,
    "stopped at breakpoint"
  );
  console.log("stopped, g_ctrl.kp =", value);

  const threads = await session.customRequest("threads", {});
  assert.strictEqual(threads.threads[0].id, 1);

  const stack = await session.customRequest("stackTrace", { threadId: 1, startFrame: 0, levels: 20 });
  assert.ok(stack.stackFrames.length > 0, "no frames");
  console.log("top frame:", stack.stackFrames[0].name, "@", stack.stackFrames[0].line);

  const scopes = await session.customRequest("scopes", { frameId: stack.stackFrames[0].id });
  const vars = await session.customRequest("variables", {
    variablesReference: scopes.scopes[0].variablesReference,
  });
  const gctrl = vars.variables.find((v) => v.name === "g_ctrl");
  assert.ok(gctrl, "g_ctrl not found");
  const children = await session.customRequest("variables", { variablesReference: gctrl.variablesReference });
  const kp = children.variables.find((v) => v.name === "kp");
  assert.ok(kp, "g_ctrl.kp not found");

  const setv = await session.customRequest("setVariable", {
    variablesReference: gctrl.variablesReference,
    name: "kp",
    value: "4.5",
  });
  assert.strictEqual(setv.value, "4.5");
  const after = await session.customRequest("evaluate", { expression: "g_ctrl.kp" });
  assert.strictEqual(after.result, "4.5");
  console.log("setVariable/evaluate ok");

  await vscode.debug.stopDebugging(session);
  await sleep(500);
  console.log("VSCODE EXTENSION DAP TEST PASSED");
}

module.exports = { run };
