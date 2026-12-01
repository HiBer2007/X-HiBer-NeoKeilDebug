const vscode = require("vscode");
const { spawn } = require("child_process");
const fs = require("fs");
const path = require("path");
const { NeoKeilAdapter } = require("./dap");

let panel = null;            // 调试面板（右）
let scopePanel = null;       // FluxScope 面板（左）
let watchView = null;        // Run&Debug 区监视视图
let backend = null;
let backendPort = 0;
let statusItem = null;
let log = null;

const PINS_KEY = "xhNeoKeil.pins";
const FLUXSCOPE_URL_KEY = "xhNeoKeil.fluxscopeUrl";
const STUDIO_PATH_KEY = "xhNeoKeil.studioPath";

function output() {
  if (!log) log = vscode.window.createOutputChannel("NeoKeil Debug");
  return log;
}

/* ---------- STM32Cube for VS Code / CubeCLT 工具链自动探测 ---------- */
function detectCubeBundles() {
  const base = path.join(process.env.LOCALAPPDATA || "", "stm32cube", "bundles");
  const found = { gdb: "", stlinkServer: "", cubeProgrammer: "", openocd: "", openocdScripts: "" };
  const exe = (name) => (process.platform === "win32" ? name + ".exe" : name);
  const list = (dir) => {
    try {
      return fs.readdirSync(dir);
    } catch (e) {
      return [];
    }
  };
  const pick = (bundle, relParts) => {
    for (const version of list(path.join(base, bundle))) {
      const p = path.join(base, bundle, version, ...relParts);
      if (fs.existsSync(p)) return p;
    }
    return "";
  };
  found.gdb = pick("gnu-tools-for-stm32", ["bin", exe("arm-none-eabi-gdb")]);
  found.stlinkServer = pick("stlink-gdbserver", ["bin", exe("ST-LINK_gdbserver")]);
  found.cubeProgrammer = pick("programmer", ["bin", exe("STM32_Programmer_CLI")]);
  if (found.cubeProgrammer) found.cubeProgrammer = path.dirname(found.cubeProgrammer);
  found.openocd =
    pick("openocd-gdbserver", ["bin", exe("openocd")]) || pick("openocd", ["bin", exe("openocd")]);
  found.openocdScripts =
    pick("openocd-gdbserver", ["share", "openocd", "scripts"]) ||
    pick("openocd", ["share", "openocd", "scripts"]);
  if (found.openocdScripts) found.openocdScripts = path.dirname(path.dirname(found.openocdScripts));
  return found;
}

let detected = null;
function detectedOrEmpty() {
  if (detected) return detected;
  const cfg = vscode.workspace.getConfiguration("xhNeoKeil");
  detected = cfg.get("autoDetect", true) ? detectCubeBundles() : { gdb: "", stlinkServer: "", cubeProgrammer: "", openocd: "", openocdScripts: "" };
  return detected;
}

function defaultServerCmd(mode) {
  const d = detectedOrEmpty();
  if (mode === "stlink" && d.stlinkServer) {
    return `"${d.stlinkServer}" -p 61234 -e -cp "${d.cubeProgrammer}"`;
  }
  if (mode === "openocd" && d.openocd) {
    return `"${d.openocd}" -s "${d.openocdScripts}" -f interface/stlink.cfg -f target/stm32f4x.cfg`;
  }
  return "";
}

async function rpcCall(port, method, params) {
  const resp = await fetch(`http://127.0.0.1:${port}/api/rpc`, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ method, params: params || {} }),
  });
  return resp.json();
}

async function startSessionWith(context, cfg) {
  const port = await startBackend(context);
  const d = detectedOrEmpty();
  const r = await rpcCall(port, "start", {
    elf: cfg.elf || "",
    gdb: cfg.gdb || d.gdb || "",
    mode: cfg.mode || "openocd",
    server_cmd: cfg.server_cmd || "",
    target: cfg.target || "extended-remote localhost:3333",
    reset: cfg.reset !== false,
  });
  if (!r || !r.ok) throw new Error((r && r.error) || "启动调试会话失败");
  if (statusItem) statusItem.text = "$(debug-alt) NeoKeil :" + port;
  refreshWatchView(context);
  return port;
}

function backendPath(context) {
  const cfg = vscode.workspace.getConfiguration("xhNeoKeil");
  const configured = (cfg.get("backendPath") || "").trim();
  if (configured) return configured;
  const exe = process.platform === "win32" ? "neokeil-debug.exe" : "neokeil-debug";
  return path.join(context.extensionPath, "bin", exe);
}

function startBackend(context) {
  return new Promise((resolve, reject) => {
    if (backend && backendPort) {
      resolve(backendPort);
      return;
    }
    const cfg = vscode.workspace.getConfiguration("xhNeoKeil");
    const exe = backendPath(context);
    if (!fs.existsSync(exe)) {
      reject(new Error("找不到后端可执行文件: " + exe + "（可在设置 xhNeoKeil.backendPath 指定）"));
      return;
    }
    const args = [];
    const d = detectedOrEmpty();
    const elf = (cfg.get("elf") || "").trim();
    const gdb = (cfg.get("gdb") || "").trim() || d.gdb || "arm-none-eabi-gdb";
    const mode = (cfg.get("mode") || "openocd").trim();
    const serverCmd = (cfg.get("serverCmd") || "").trim() || defaultServerCmd(mode);
    const target = (cfg.get("target") || "").trim();
    const port = Number(cfg.get("port") || 0);
    if (elf) args.push("--elf", elf);
    if (gdb) args.push("--gdb", gdb);
    if (mode) args.push("--mode", mode);
    if (serverCmd) args.push("--server-cmd", serverCmd);
    if (target) args.push("--target", target);
    args.push("--port", String(port || 0));

    output().appendLine("[start] " + exe + " " + args.join(" "));
    output().appendLine("[start] elf=" + (elf || "-") + " mode=" + (mode || "-") + " port=" + port);
    backend = spawn(exe, args, { stdio: ["ignore", "pipe", "pipe"], windowsHide: true });

    let buffer = "";
    const timer = setTimeout(() => {
      reject(new Error("后端启动超时"));
    }, 15000);

    backend.stdout.on("data", (data) => {
      buffer += data.toString();
      const lines = buffer.split(/\r?\n/);
      buffer = lines.pop() || "";
      for (const line of lines) {
        output().appendLine("[out] " + line);
        const m = line.match(/"ready"\s*:\s*true[^}]*"port"\s*:\s*(\d+)/);
        if (m && !backendPort) {
          backendPort = parseInt(m[1], 10);
          clearTimeout(timer);
          resolve(backendPort);
          refreshWatchView(context);
        }
      }
    });
    backend.stderr.on("data", (data) => {
      output().appendLine("[err] " + data.toString().trimEnd());
    });
    backend.on("exit", (code) => {
      output().appendLine("[exit] code=" + code);
      backend = null;
      backendPort = 0;
      if (statusItem) statusItem.text = "$(circle-slash) NeoKeil";
      if (panel) panel.webview.html = messageHtml("后端已退出，点击命令 \"NeoKeil: 连接目标\" 重新启动。");
      refreshWatchView(context);
    });
    backend.on("error", (err) => reject(err));
  });
}

function stripJsonComments(text) {
  return text
    .replace(/\/\*[\s\S]*?\*\//g, "")
    .replace(/(^|[^:])\/\/.*$/gm, "$1");
}

async function importLaunchConfig() {
  const folders = vscode.workspace.workspaceFolders || [];
  if (!folders.length) {
    vscode.window.showErrorMessage("NeoKeil: 请先打开一个工程文件夹");
    return;
  }
  const file = path.join(folders[0].uri.fsPath, ".vscode", "launch.json");
  if (!fs.existsSync(file)) {
    vscode.window.showErrorMessage("NeoKeil: 未找到 .vscode/launch.json");
    return;
  }
  let data = null;
  try {
    data = JSON.parse(stripJsonComments(fs.readFileSync(file, "utf8")));
  } catch (e) {
    vscode.window.showErrorMessage("NeoKeil: launch.json 解析失败: " + e.message);
    return;
  }
  const confs = (data.configurations || []).filter((c) => c && (c.executable || c.elf));
  if (!confs.length) {
    vscode.window.showErrorMessage("NeoKeil: launch.json 中没有带 executable/elf 的配置");
    return;
  }
  let conf = confs[0];
  if (confs.length > 1) {
    const pick = await vscode.window.showQuickPick(
      confs.map((c) => ({ label: c.name || c.executable || c.elf, conf: c })),
      { placeHolder: "选择要导入的调试配置" }
    );
    if (!pick) return;
    conf = pick.conf;
  }
  const cfg = vscode.workspace.getConfiguration("xhNeoKeil");
  const target = vscode.ConfigurationTarget.Workspace;
  const modeMap = { stlink: "stlink", openocd: "openocd", jlink: "jlink", external: "attach" };
  const updates = [];
  if (conf.executable || conf.elf) updates.push(["elf", conf.executable || conf.elf]);
  if (conf.gdbPath) updates.push(["gdb", conf.gdbPath]);
  if (conf.servertype) updates.push(["mode", modeMap[conf.servertype] || "attach"]);
  for (const [k, v] of updates) {
    await cfg.update(k, v, target);
  }
  output().appendLine("[import] " + JSON.stringify(updates));
  vscode.window.showInformationMessage("NeoKeil: 已从 launch.json 导入 " + updates.length + " 项设置");
}

function messageHtml(text) {
  return `<!doctype html><html><body style="font-family:sans-serif;padding:16px">
  <h3>X-HiBer NeoKeil Debug</h3><p>${text}</p></body></html>`;
}

/* ---------------- 调试面板（右） ---------------- */

function webviewHtml(context, webview, port) {
  const media = path.join(context.extensionPath, "media");
  let html = fs.readFileSync(path.join(media, "index.html"), "utf8");
  const styleUri = webview.asWebviewUri(vscode.Uri.file(path.join(media, "style.css")));
  const scriptUri = webview.asWebviewUri(vscode.Uri.file(path.join(media, "app.js")));
  const nonce = String(Date.now());
  const csp =
    `<meta http-equiv="Content-Security-Policy" content="default-src 'none'; ` +
    `style-src ${webview.cspSource} 'unsafe-inline'; ` +
    `script-src ${webview.cspSource} 'nonce-${nonce}' 'unsafe-inline'; ` +
    `connect-src http://127.0.0.1:*; img-src ${webview.cspSource} data:;">`;
  html = html.replace("<head>", "<head>\n" + csp);
  html = html.replace(
    '<link rel="stylesheet" href="style.css">',
    `<link rel="stylesheet" href="${styleUri}">`
  );
  html = html.replace(
    '<script src="app.js"></script>',
    `<script nonce="${nonce}">window.XH_DEBUG_API = "http://127.0.0.1:${port}";</script>\n` +
      `<script nonce="${nonce}" src="${scriptUri}"></script>`
  );
  return html;
}

async function openPanel(context, column) {
  const port = await startBackend(context);
  if (panel) {
    panel.reveal(column || vscode.ViewColumn.Beside);
  } else {
    panel = vscode.window.createWebviewPanel(
      "xhNeoKeil",
      "NeoKeil Debug",
      column || vscode.ViewColumn.Beside,
      { enableScripts: true, retainContextWhenHidden: true }
    );
    panel.onDidDispose(() => {
      panel = null;
    });
  }
  panel.webview.html = webviewHtml(context, panel.webview, port);
  if (statusItem) statusItem.text = "$(debug-alt) NeoKeil :" + port;
  refreshWatchView(context);
  return panel;
}

/* ---------------- FluxScope 面板（左） ---------------- */

function fluxScopeHtml(url) {
  const nonce = String(Date.now());
  const cfg = vscode.workspace.getConfiguration("xhNeoKeil");
  const studio = (cfg.get(STUDIO_PATH_KEY) || "").trim();
  const target = url || "http://127.0.0.1:18080/";
  return `<!doctype html><html><head><meta charset="utf-8">
  <meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; script-src 'nonce-${nonce}' 'unsafe-inline'; frame-src http://127.0.0.1:* http://localhost:*; img-src data:;">
  <style>
    html,body{height:100%;margin:0;background:#14181e;color:#d9e2ec;font-family:system-ui,Segoe UI,sans-serif}
    .wrap{display:flex;flex-direction:column;height:100%}
    .bar{display:flex;align-items:center;gap:10px;padding:6px 10px;background:#1b2028;border-bottom:1px solid #2c3440;font-size:12px}
    .bar .url{font-family:Consolas,monospace;opacity:.7;margin-left:auto}
    .main{flex:1;position:relative}
    iframe{width:100%;height:100%;border:0;background:#14181e}
    .hint{position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:10px;padding:20px;text-align:center;color:#aeb9c6}
    .hint button{background:#2d7dd2;color:#fff;border:0;padding:6px 14px;border-radius:4px;cursor:pointer}
    .hint code{background:#0f1319;padding:2px 6px;border-radius:3px;color:#82aaff}
    .err{color:#e0a21a}
  </style></head><body>
  <div class="wrap">
    <div class="bar"><b>FluxScope</b><span class="err" id="state">正在连接…</span><span class="url" id="url">${target}</span>
      <button id="reload" style="background:#262e38;color:#d9e2ec;border:1px solid #39434f;border-radius:4px;padding:3px 10px;cursor:pointer">重新加载</button>
    </div>
    <div class="main">
      <iframe id="frame" src="${target}"></iframe>
      <div class="hint" id="hint">
        <p>未检测到 FluxScope 本地服务。</p>
        <p>FluxScope 桌面工作台（X-HiBer-DebugStudio.exe）与本窗口共用同一套示波器界面；<br>
        在 VS Code 内查看时，请先启动它，或通过设置 <code>xhNeoKeil.fluxscopeUrl</code> 指向已运行的服务。</p>
        <button id="launch">启动桌面工作台</button>
      </div>
    </div>
  </div>
  <script nonce="${nonce}">
    const vscode = acquireVsCodeApi();
    const frame = document.getElementById("frame");
    const hint = document.getElementById("hint");
    const state = document.getElementById("state");
    const studio = ${JSON.stringify(studio)};
    function probe() {
      fetch(${JSON.stringify(target)}, { mode: "no-cors", cache: "no-store" })
        .then(() => { hint.style.display = "none"; state.textContent = "已连接"; })
        .catch(() => { hint.style.display = "flex"; state.textContent = "未连接"; });
    }
    probe();
    document.getElementById("reload").onclick = () => { frame.src = ${JSON.stringify(target)} + "?t=" + Date.now(); probe(); };
    document.getElementById("launch").onclick = () => {
      vscode.postMessage({ type: "launchStudio", path: studio });
    };
    setInterval(probe, 5000);
  </script>
  </body></html>`;
}

async function resolveBridgeUrl(context) {
  const cfg = vscode.workspace.getConfiguration("xhNeoKeil");
  const configured = (cfg.get(FLUXSCOPE_URL_KEY) || "").trim();
  const candidates = [];
  if (configured) candidates.push(configured.replace(/\/$/, ""));
  try {
    for (const dir of ["X-HiBer-NeoKeil", "X-HiBer-DebugStudio"]) {
      try {
        const j = JSON.parse(fs.readFileSync(path.join(process.env.LOCALAPPDATA || "", dir, "bridge.json"), "utf8"));
        if (j && j.port) candidates.push("http://127.0.0.1:" + j.port);
      } catch (e) {
        /* 尝试下一个目录 */
      }
    }
  } catch (e) {
    /* 无发现文件 */
  }
  for (let p = 18080; p <= 18089; p++) candidates.push("http://127.0.0.1:" + p);
  for (const c of candidates) {
    try {
      const r = await fetch(c + "/api/status", { signal: AbortSignal.timeout(700) });
      const j = await r.json();
      if (j && j.ok) return c + "/";
    } catch (e) {
      /* 尝试下一个 */
    }
  }
  return configured || "http://127.0.0.1:18080/";
}

async function openScopePanel(context, column) {
  const url = await resolveBridgeUrl(context);
  output().appendLine("[scope] bridge = " + url);
  if (scopePanel) {
    scopePanel.reveal(column || vscode.ViewColumn.One);
  } else {
    scopePanel = vscode.window.createWebviewPanel(
      "xhFluxScope",
      "FluxScope",
      column || vscode.ViewColumn.One,
      { enableScripts: true, retainContextWhenHidden: true }
    );
    scopePanel.onDidDispose(() => {
      scopePanel = null;
    });
    scopePanel.webview.onDidReceiveMessage((msg) => {
      if (msg && msg.type === "launchStudio") {
        launchStudio(msg.path);
      }
    });
  }
  scopePanel.webview.html = fluxScopeHtml(url);
  return scopePanel;
}

function launchStudio(configured) {
  const cfg = vscode.workspace.getConfiguration("xhNeoKeil");
  const exe = (configured && configured.trim()) || (cfg.get(STUDIO_PATH_KEY) || "").trim() || "X-HiBer-DebugStudio.exe";
  try {
    spawn(exe, [], { detached: true, stdio: "ignore", windowsHide: true }).unref();
    output().appendLine("[studio] spawned " + exe);
  } catch (e) {
    vscode.window.showErrorMessage("启动 X-HiBer Debug Studio 失败: " + e.message);
  }
}

/* ---------------- Run & Debug 区监视视图 ---------------- */

class WatchViewProvider {
  constructor(context) {
    this.context = context;
    this.view = null;
  }

  get pins() {
    return this.context.globalState.get(PINS_KEY, []);
  }

  async setPins(pins) {
    await this.context.globalState.update(PINS_KEY, pins);
    refreshWatchView(this.context);
  }

  resolveWebviewView(view) {
    this.view = view;
    view.webview.options = { enableScripts: true };
    view.webview.onDidReceiveMessage(async (msg) => {
      if (!msg) return;
      if (msg.type === "addPin" && msg.expr) {
        const pins = this.pins.slice();
        if (!pins.includes(msg.expr)) pins.push(msg.expr);
        await this.setPins(pins);
      } else if (msg.type === "removePin") {
        await this.setPins(this.pins.filter((p) => p !== msg.expr));
      } else if (msg.type === "openDebug") {
        await openPanel(this.context, vscode.ViewColumn.Beside);
      } else if (msg.type === "openScope") {
        await openScopePanel(this.context, vscode.ViewColumn.One);
      } else if (msg.type === "openWorkbench") {
        await openWorkbench(this.context);
      } else if (msg.type === "startBackend") {
        try {
          await startBackend(this.context);
        } catch (e) {
          vscode.window.showErrorMessage("NeoKeil: " + e.message);
        }
      }
    });
    this.render();
  }

  render() {
    if (!this.view) return;
    this.view.webview.html = watchHtml(backendPort, this.pins);
  }
}

function refreshWatchView(context) {
  if (watchView) watchView.render();
}

function watchHtml(port, pins) {
  const nonce = String(Date.now());
  return `<!doctype html><html><head><meta charset="utf-8">
  <meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; script-src 'nonce-${nonce}' 'unsafe-inline'; connect-src http://127.0.0.1:*;">
  <style>
    body{margin:0;padding:8px;background:transparent;color:var(--vscode-foreground);font-family:var(--vscode-font-family);font-size:12px}
    .card{border:1px solid var(--vscode-panel-border,#3a4450);border-radius:4px;padding:8px;margin-bottom:8px}
    .row{display:flex;align-items:center;gap:6px;margin:4px 0}
    .muted{opacity:.7}
    .pill{border-radius:8px;padding:0 6px;font-size:11px}
    .on{background:#1f7a3a;color:#fff}
    .off{background:#5a6470;color:#fff}
    code{font-family:var(--vscode-editor-font-family,monospace)}
    input{flex:1;background:var(--vscode-input-background);color:var(--vscode-input-foreground);border:1px solid var(--vscode-input-border,#3a4450);border-radius:3px;padding:3px}
    button{background:var(--vscode-button-background);color:var(--vscode-button-foreground);border:0;border-radius:3px;padding:3px 8px;cursor:pointer}
    table{width:100%;border-collapse:collapse}
    td{padding:2px 4px;border-bottom:1px solid var(--vscode-panel-border,#2a2f36);vertical-align:top}
    td.v{font-family:var(--vscode-editor-font-family,monospace)}
    .del{cursor:pointer;opacity:.6}
  </style></head><body>
  <div class="card">
    <div class="row"><b>连接</b><span class="pill ${port ? "on" : "off"}" id="state">${port ? "后端已启动" : "未启动"}</span></div>
    <div class="row muted" id="link">${port ? "http://127.0.0.1:" + port : "点击下方按钮启动调试后端"}</div>
    <div class="row"><button id="start">启动后端</button><button id="openDebug">打开调试面板</button></div>
  </div>
  <div class="card">
    <div class="row"><b>固定监视</b></div>
    <div class="row"><input id="expr" placeholder="表达式，如 chassis_balance.pitch"/><button id="add">固定</button></div>
    <table id="pins"></table>
  </div>
  <div class="card">
    <div class="row"><button id="openWorkbench">打开左右工作区</button><button id="openScope">打开 FluxScope 面板</button></div>
  </div>
  <script nonce="${nonce}">
    const vscode = acquireVsCodeApi();
    const port = ${port};
    const pins = ${JSON.stringify(pins)};
    const $ = (id) => document.getElementById(id);
    $("start").onclick = () => vscode.postMessage({ type: "startBackend" });
    $("openDebug").onclick = () => vscode.postMessage({ type: "openDebug" });
    $("openScope").onclick = () => vscode.postMessage({ type: "openScope" });
    $("openWorkbench").onclick = () => vscode.postMessage({ type: "openWorkbench" });
    $("add").onclick = () => {
      const e = $("expr").value.trim();
      if (e) { vscode.postMessage({ type: "addPin", expr: e }); $("expr").value = ""; }
    };
    $("expr").addEventListener("keydown", (ev) => { if (ev.key === "Enter") $("add").click(); });
    const table = $("pins");
    function row(expr, value) {
      const tr = document.createElement("tr");
      const td1 = document.createElement("td");
      td1.textContent = expr;
      const td2 = document.createElement("td");
      td2.className = "v";
      td2.textContent = value == null ? "…" : value;
      const td3 = document.createElement("td");
      td3.className = "del";
      td3.textContent = "✕";
      td3.title = "取消固定";
      td3.onclick = () => vscode.postMessage({ type: "removePin", expr });
      tr.append(td1, td2, td3);
      return tr;
    }
    for (const p of pins) table.appendChild(row(p, "…"));
    async function rpc(method, params) {
      const r = await fetch("http://127.0.0.1:" + port + "/api/rpc", {
        method: "POST", headers: { "content-type": "application/json" },
        body: JSON.stringify({ method, params: params || {} }),
      });
      return r.json();
    }
    async function tick() {
      if (!port) return;
      try {
        const st = await rpc("status");
        $("state").textContent = st.ok ? (st.data.state || "connected") : "错误";
        $("state").className = "pill " + (st.ok ? "on" : "off");
        $("link").textContent = "http://127.0.0.1:" + port + " · " + (st.data.stop_reason || st.data.location || "");
        const vals = [];
        for (const p of pins) {
          try {
            const r = await rpc("var", { expr: p, depth: 1 });
            vals.push(r.ok ? (r.data.value && r.data.value !== "{...}" ? r.data.value : summarize(r.data)) : (r.error || "错误"));
          } catch (e) {
            vals.push("错误");
          }
        }
        table.innerHTML = "";
        pins.forEach((p, i) => table.appendChild(row(p, vals[i])));
      } catch (e) {
        /* ignore */
      }
    }
    function summarize(node) {
      if (!node || !node.children) return node && node.value;
      return node.children.map((c) => c.name + "=" + (c.value && c.value !== "{...}" ? c.value : summarize(c))).join(" ");
    }
    tick();
    setInterval(tick, 1500);
  </script>
  </body></html>`;
}

/* ---------------- 命令 ---------------- */

async function openWorkbench(context) {
  const scope = await openScopePanel(context, vscode.ViewColumn.One);
  scope.reveal(vscode.ViewColumn.One);
  await openPanel(context, vscode.ViewColumn.Two);
  refreshWatchView(context);
}

function stopBackend() {
  if (backend) {
    backend.kill();
    backend = null;
    backendPort = 0;
  }
  if (statusItem) statusItem.text = "$(circle-slash) NeoKeil";
}

function activate(context) {
  // 激活时就创建输出通道，使其出现在“输出”下拉列表（NeoKeil Debug）
  output().appendLine("[activate] X-HiBer NeoKeil Debug " + context.extension.packageJSON.version + " 已激活");
  const d = detectedOrEmpty();
  output().appendLine("[detect] gdb=" + (d.gdb || "-") + " stlink=" + (d.stlinkServer || "-") + " programmer=" + (d.cubeProgrammer || "-") + " openocd=" + (d.openocd || "-"));
  statusItem = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 50);
  statusItem.command = "xhNeoKeil.openWorkbench";
  statusItem.text = "$(circle-slash) NeoKeil";
  statusItem.show();

  const provider = new WatchViewProvider(context);
  watchView = provider;

  // VS Code “运行和调试”调试器（DAP in-process）
  if (vscode.debug && vscode.debug.registerDebugAdapterDescriptorFactory) {
    context.subscriptions.push(
      vscode.debug.registerDebugAdapterDescriptorFactory("neokeil", {
        createDebugAdapterDescriptor: (session) => {
          const emitter = new vscode.EventEmitter();
          const impl = new NeoKeilAdapter({
            send: (m) => emitter.fire(m),
            rpc: (method, params) => {
              if (!backendPort) return Promise.resolve({ ok: false, error: "后端未启动" });
              return rpcCall(backendPort, method, params);
            },
            startWith: (cfg) => startSessionWith(context, cfg),
            disposeBackend: () => {},
          });
          const delegate = {
            onDidSendMessage: emitter.event,
            handleMessage: (msg) => {
              impl.handleMessage(msg);
            },
            dispose: () => {
              impl.dispose();
              emitter.dispose();
            },
          };
          return new vscode.DebugAdapterInlineImplementation(delegate);
        },
      })
    );
  }
  context.subscriptions.push(
    vscode.window.registerWebviewViewProvider("xhNeoKeil.watch", provider, {
      webviewOptions: { retainContextWhenHidden: true },
    })
  );

  context.subscriptions.push(
    statusItem,
    vscode.commands.registerCommand("xhNeoKeil.open", async () => {
      try {
        await openPanel(context);
      } catch (e) {
        vscode.window.showErrorMessage("NeoKeil: " + e.message);
      }
    }),
    vscode.commands.registerCommand("xhNeoKeil.start", async () => {
      stopBackend();
      try {
        await openPanel(context);
      } catch (e) {
        vscode.window.showErrorMessage("NeoKeil: " + e.message);
      }
    }),
    vscode.commands.registerCommand("xhNeoKeil.openWorkbench", async () => {
      try {
        await openWorkbench(context);
      } catch (e) {
        vscode.window.showErrorMessage("NeoKeil: " + e.message);
      }
    }),
    vscode.commands.registerCommand("xhNeoKeil.openDebugPanel", async () => {
      try {
        await openPanel(context);
      } catch (e) {
        vscode.window.showErrorMessage("NeoKeil: " + e.message);
      }
    }),
    vscode.commands.registerCommand("xhNeoKeil.openScopePanel", async () => {
      try {
        await openScopePanel(context);
      } catch (e) {
        vscode.window.showErrorMessage("NeoKeil: " + e.message);
      }
    }),
    vscode.commands.registerCommand("xhNeoKeil.stop", () => {
      stopBackend();
      output().appendLine("[stop] 后端已停止");
      vscode.window.showInformationMessage("NeoKeil: 后端已停止");
    }),
    vscode.commands.registerCommand("xhNeoKeil.showOutput", () => {
      output().show(true);
    }),
    vscode.commands.registerCommand("xhNeoKeil.importLaunch", () => importLaunchConfig()),
    vscode.commands.registerCommand("xhNeoKeil.addPin", async () => {
      const expr = await vscode.window.showInputBox({
        prompt: "要固定的表达式（如 chassis_balance.pitch）",
        placeHolder: "chassis_balance.pitch",
      });
      if (!expr) return;
      const pins = provider.pins.slice();
      if (!pins.includes(expr.trim())) pins.push(expr.trim());
      await provider.setPins(pins);
    })
  );
}

function deactivate() {
  stopBackend();
}

module.exports = { activate, deactivate };
