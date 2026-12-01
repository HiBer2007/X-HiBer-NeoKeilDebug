"use strict";

/**
 * NeoKeil Debug Adapter（DAP）——让 VS Code 的“运行和调试”直接使用 NeoKeil。
 *
 * 不依赖 vscode 模块：由 extension.js 包装成 vscode.DebugAdapterInlineImplementation，
 * 也可在 Node 测试中直接驱动（见 tests/dap-test.js）。
 */

const REASON_MAP = {
  "breakpoint-hit": "breakpoint",
  "end-stepping-range": "step",
  "function-finished": "step",
  "signal-received": "exception",
  "watchpoint-trigger": "data breakpoint",
  "exited-normally": "exited",
  "exited": "exited",
};

class NeoKeilAdapter {
  constructor(options) {
    this.sendRaw = options.send;
    this.rpc = options.rpc; // async (method, params) => json
    this.startWith = options.startWith; // async (config) => Promise<void>
    this.disposeBackend = options.disposeBackend || (() => {});
    this.seq = 1;
    this.refs = new Map();
    this.nextRef = 100;
    this.pollTimer = null;
    this.lastState = "";
    this.stoppedSent = false;
    this.polling = false;
    this.sessionId = 1;
  }

  send(message) {
    this.sendRaw({ seq: this.seq++, ...message });
  }

  respond(req, body) {
    this.send({
      type: "response",
      request_seq: req.seq,
      command: req.command,
      success: true,
      body: body || {},
    });
  }

  fail(req, message) {
    this.send({
      type: "response",
      request_seq: req.seq,
      command: req.command,
      success: false,
      message: String(message),
      body: { error: { id: 1, format: String(message) } },
    });
  }

  refFor(expr) {
    const ref = this.nextRef++;
    this.refs.set(ref, expr);
    return ref;
  }

  async handleMessage(msg) {
    const cmd = msg.command;
    try {
      switch (cmd) {
        case "initialize":
          this.respond(msg, {
            supportsConfigurationDoneRequest: true,
            supportsEvaluateForHovers: true,
            supportsSetVariable: true,
            supportsTerminateRequest: true,
            supportsRestartRequest: false,
            supportsFunctionBreakpoints: false,
            supportsConditionalBreakpoints: false,
            supportsHitConditionalBreakpoints: false,
            supportsStepBack: false,
            exceptionBreakpointFilters: [],
          });
          break;
        case "launch":
        case "attach":
          await this.launch(msg);
          break;
        case "setBreakpoints":
          await this.setBreakpoints(msg);
          break;
        case "setExceptionBreakpoints":
        case "configurationDone":
          this.respond(msg);
          if (cmd === "configurationDone") this.startPolling();
          break;
        case "threads":
          this.respond(msg, { threads: [{ id: 1, name: "Target (Cortex-M)" }] });
          break;
        case "stackTrace":
          await this.stackTrace(msg);
          break;
        case "scopes":
          this.respond(msg, {
            scopes: [{ name: "全局对象", variablesReference: 1, expensive: false }],
          });
          break;
        case "variables":
          await this.variables(msg);
          break;
        case "evaluate":
          await this.evaluate(msg);
          break;
        case "setVariable":
          await this.setVariable(msg);
          break;
        case "continue":
          await this.action(msg, "run", "continue");
          break;
        case "next":
          await this.action(msg, "step_over", "next");
          break;
        case "stepIn":
          await this.action(msg, "step_in", "stepIn");
          break;
        case "stepOut":
          await this.action(msg, "step_out", "stepOut");
          break;
        case "pause":
          await this.action(msg, "pause", "pause");
          break;
        case "disconnect":
        case "terminate":
          await this.disconnect(msg);
          break;
        default:
          this.respond(msg);
          break;
      }
    } catch (e) {
      this.fail(msg, e && e.message ? e.message : e);
    }
  }

  async launch(msg) {
    const cfg = msg.arguments || {};
    await this.startWith({
      elf: cfg.elf || cfg.program || "",
      gdb: cfg.gdb || "",
      mode: cfg.mode || "openocd",
      server_cmd: cfg.serverCmd || cfg.server_cmd || "",
      target: cfg.target || "",
      reset: cfg.reset !== false,
    });
    this.respond(msg);
    this.send({ type: "event", event: "initialized" });
    this.lastState = "";
    this.stoppedSent = false;
    this.polling = false;
  }

  async setBreakpoints(msg) {
    const list = await this.rpc("break_list", {});
    if (list && list.ok && Array.isArray(list.data)) {
      for (const b of list.data) {
        await this.rpc("break_delete", { number: b.number });
      }
    }
    const requested = (msg.arguments && msg.arguments.breakpoints) || [];
    const source = msg.arguments && msg.arguments.source && msg.arguments.source.path;
    const bps = [];
    for (const bp of requested) {
      const loc = source ? `${source}:${bp.line}` : `*${bp.line}`;
      const r = await this.rpc("break_insert", { location: loc });
      bps.push({ verified: !!(r && r.ok), line: bp.line, source: msg.arguments.source });
    }
    this.respond(msg, { breakpoints: bps });
  }

  startPolling() {
    if (this.pollTimer) return;
    this.pollTimer = setInterval(() => this.poll(), 300);
  }

  async poll() {
    if (this.polling) return;
    this.polling = true;
    let st;
    try {
      st = await this.rpc("status", {});
    } catch (e) {
      this.polling = false;
      return;
    }
    this.polling = false;
    if (!st || !st.ok) return;
    const d = st.data || {};
    const state = d.state || "disconnected";
    if (state === this.lastState) return;
    this.lastState = state;
    if (state === "stopped") {
      this.send({
        type: "event",
        event: "stopped",
        body: {
          reason: REASON_MAP[d.stop_reason] || "pause",
          description: d.stop_reason || "",
          threadId: 1,
          allThreadsStopped: true,
        },
      });
      this.stoppedSent = true;
    } else if (state === "running") {
      this.send({ type: "event", event: "continued", body: { threadId: 1, allThreadsContinued: true } });
    } else if (state === "exited" || state === "disconnected") {
      this.send({ type: "event", event: "exited", body: { exitCode: 0 } });
      this.send({ type: "event", event: "terminated" });
      this.stopPolling();
    }
  }

  stopPolling() {
    if (this.pollTimer) {
      clearInterval(this.pollTimer);
      this.pollTimer = null;
    }
  }

  async action(msg, method, command) {
    const r = await this.rpc(method, {});
    if (!r || !r.ok) {
      this.fail(msg, (r && r.error) || "操作失败");
      return;
    }
    this.respond(msg);
    if (command === "continue") {
      this.send({ type: "event", event: "continued", body: { threadId: 1, allThreadsContinued: true } });
    }
    this.lastState = "";
    this.stoppedSent = false;
    this.polling = false;
  }

  async stackTrace(msg) {
    const r = await this.rpc("stack", {});
    if (!r || !r.ok) {
      this.fail(msg, (r && r.error) || "读取调用栈失败");
      return;
    }
    const frames = (r.data || []).map((f, i) => ({
      id: i + 1,
      name: f.func || "?",
      source: f.file ? { name: f.file.split(/[\\/]/).pop(), path: f.file } : undefined,
      line: parseInt(f.line, 10) || 1,
      column: 1,
    }));
    this.respond(msg, { stackFrames: frames, totalFrames: frames.length });
  }

  async variables(msg) {
    const ref = (msg.arguments && msg.arguments.variablesReference) || 0;
    if (ref === 1) {
      const r = await this.rpc("instances", { filter: "", max: 200 });
      if (!r || !r.ok) {
        this.fail(msg, (r && r.error) || "读取全局对象失败");
        return;
      }
      const vars = (r.data || []).map((i) => ({
        name: i.name,
        value: i.type || "",
        type: i.type || "",
        variablesReference: this.refFor(i.name),
      }));
      this.respond(msg, { variables: vars });
      return;
    }
    const expr = this.refs.get(ref);
    if (!expr) {
      this.respond(msg, { variables: [] });
      return;
    }
    const r = await this.rpc("var", { expr, depth: 1 });
    if (!r || !r.ok) {
      this.fail(msg, (r && r.error) || "读取变量失败");
      return;
    }
    const node = r.data || {};
    const vars = (node.children || []).map((c) => {
      const childExpr = String(c.name).startsWith("[") ? expr + c.name : expr + "." + c.name;
      const hasKids = Array.isArray(c.children) && c.children.length > 0;
      return {
        name: c.name,
        value: c.value || "",
        type: c.type || "",
        variablesReference: hasKids ? this.refFor(childExpr) : 0,
        evaluateName: childExpr,
      };
    });
    this.respond(msg, { variables: vars });
  }

  async evaluate(msg) {
    const expr = (msg.arguments && msg.arguments.expression) || "";
    const r = await this.rpc("eval", { expr });
    if (!r || !r.ok) {
      this.fail(msg, (r && r.error) || "求值失败");
      return;
    }
    const value = (r.data && r.data.value) || "";
    const structLike = value === "{...}";
    this.respond(msg, {
      result: value,
      type: "",
      variablesReference: structLike ? this.refFor(expr) : 0,
    });
  }

  async setVariable(msg) {
    const ref = (msg.arguments && msg.arguments.variablesReference) || 0;
    const name = (msg.arguments && msg.arguments.name) || "";
    const value = (msg.arguments && msg.arguments.value) || "";
    const base = this.refs.get(ref);
    if (!base) {
      this.fail(msg, "未知的变量作用域");
      return;
    }
    const expr = String(name).startsWith("[") ? base + name : base + "." + name;
    const r = await this.rpc("var_set", { expr, value });
    if (!r || !r.ok) {
      this.fail(msg, (r && r.error) || "写入失败");
      return;
    }
    this.respond(msg, { value, type: "" });
  }

  async disconnect(msg) {
    this.stopPolling();
    try {
      await this.rpc("stop", {});
    } catch (e) {
      /* ignore */
    }
    this.respond(msg);
    this.disposeBackend();
  }

  dispose() {
    this.stopPolling();
  }
}

module.exports = { NeoKeilAdapter, REASON_MAP };
