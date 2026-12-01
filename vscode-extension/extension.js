const vscode = require("vscode");
const { spawn } = require("child_process");
const fs = require("fs");
const path = require("path");

let panel = null;
let backend = null;
let backendPort = 0;
let statusItem = null;
let log = null;

function output() {
  if (!log) log = vscode.window.createOutputChannel("NeoKeil Debug");
  return log;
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
    const elf = (cfg.get("elf") || "").trim();
    const gdb = (cfg.get("gdb") || "").trim();
    const mode = (cfg.get("mode") || "openocd").trim();
    const serverCmd = (cfg.get("serverCmd") || "").trim();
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
    backend = spawn(exe, args, { stdio: ["ignore", "pipe", "pipe"] });

    let buffer = "";
    let stderr = "";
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
        }
      }
    });
    backend.stderr.on("data", (data) => {
      stderr += data.toString();
      output().appendLine("[err] " + data.toString().trimEnd());
    });
    backend.on("exit", (code) => {
      output().appendLine("[exit] code=" + code);
      backend = null;
      backendPort = 0;
      if (statusItem) statusItem.text = "$(circle-slash) NeoKeil";
      if (panel) panel.webview.html = messageHtml("后端已退出，点击命令 \"NeoKeil: 连接目标\" 重新启动。");
    });
    backend.on("error", (err) => reject(err));
  });
}

function messageHtml(text) {
  return `<!doctype html><html><body style="font-family:sans-serif;padding:16px">
  <h3>X-HiBer NeoKeil Debug</h3><p>${text}</p></body></html>`;
}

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

async function openPanel(context) {
  const port = await startBackend(context);
  if (panel) {
    panel.reveal(vscode.ViewColumn.Beside);
  } else {
    panel = vscode.window.createWebviewPanel(
      "xhNeoKeil",
      "NeoKeil Debug",
      vscode.ViewColumn.Beside,
      { enableScripts: true, retainContextWhenHidden: true }
    );
    panel.onDidDispose(() => {
      panel = null;
    });
  }
  panel.webview.html = webviewHtml(context, panel.webview, port);
  if (statusItem) statusItem.text = "$(debug-alt) NeoKeil :" + port;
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
  statusItem = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 50);
  statusItem.command = "xhNeoKeil.open";
  statusItem.text = "$(circle-slash) NeoKeil";
  statusItem.show();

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
    vscode.commands.registerCommand("xhNeoKeil.stop", () => {
      stopBackend();
      output().appendLine("[stop] 后端已停止");
      vscode.window.showInformationMessage("NeoKeil: 后端已停止");
    }),
    vscode.commands.registerCommand("xhNeoKeil.showOutput", () => {
      output().show(true);
    })
  );
}

function deactivate() {
  stopBackend();
}

module.exports = { activate, deactivate };
