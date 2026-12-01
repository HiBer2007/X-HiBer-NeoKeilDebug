(() => {
  "use strict";

  const $ = (id) => document.getElementById(id);
  // 集成到深色宿主（Debug Studio / VS Code）时通过 ?theme=dark 切换
  if (new URLSearchParams(location.search).get("theme") === "dark") {
    document.documentElement.classList.add("dark");
  }
  const LS_KEY = "xh.neokeil.settings.v1";
  // 独立网页版为空；VS Code 插件里由扩展注入后端地址
  const API_BASE = window.XH_DEBUG_API || "";

  const S = {
    status: {},
    watches: [],
    breakpoints: [],
    instances: [],
    busy: false,
    lastError: "",
  };

  // ------------------------------------------------------------- RPC helpers
  async function rpc(method, params) {
    try {
      const resp = await fetch(API_BASE + "/api/rpc", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ method, params: params || {} }),
      });
      return await resp.json();
    } catch (e) {
      return { ok: false, error: String(e) };
    }
  }

  function setMessage(msg, isError) {
    const el = $("sb-msg");
    el.textContent = msg;
    el.style.color = isError ? "#c4372b" : "";
  }

  function escapeHtml(s) {
    return String(s)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;");
  }

  // ---------------------------------------------------------------- settings
  function loadSettings() {
    let s = {};
    try {
      s = JSON.parse(localStorage.getItem(LS_KEY) || "{}");
    } catch (e) {
      s = {};
    }
    $("set-elf").value = s.elf || "";
    $("set-gdb").value = s.gdb || "arm-none-eabi-gdb";
    $("set-mode").value = s.mode || "openocd";
    $("set-server").value = s.server || "";
    $("set-target").value = s.target || "";
    $("set-reset").checked = s.reset !== false;
    S.watches = Array.isArray(s.watches) ? s.watches : [];
  }

  function saveSettings() {
    const s = {
      elf: $("set-elf").value.trim(),
      gdb: $("set-gdb").value.trim(),
      mode: $("set-mode").value,
      server: $("set-server").value.trim(),
      target: $("set-target").value.trim(),
      reset: $("set-reset").checked,
      watches: S.watches,
    };
    localStorage.setItem(LS_KEY, JSON.stringify(s));
  }

  // ------------------------------------------------------------------ actions
  async function startSession() {
    saveSettings();
    setMessage("connecting...");
    const params = {
      elf: $("set-elf").value.trim(),
      gdb: $("set-gdb").value.trim(),
      mode: $("set-mode").value,
      server_cmd: $("set-server").value.trim(),
      target: $("set-target").value.trim(),
      reset: $("set-reset").checked,
    };
    const r = await rpc("start", params);
    handle(r, "connected");
  }

  async function act(method, params, okMsg) {
    const r = await rpc(method, params || {});
    handle(r, okMsg);
    return r;
  }

  function handle(r, okMsg) {
    if (r && r.ok) {
      if (okMsg) setMessage(okMsg, false);
      if (r.data && r.data.state !== undefined) S.status = r.data;
    } else if (r && r.error) {
      setMessage(r.error, true);
    }
    renderStatus();
  }

  // ------------------------------------------------------------------ render
  function renderStatus() {
    const st = S.status || {};
    const state = st.state || "disconnected";
    const led = $("status-led");
    led.className = "led " + (state === "running" ? "running" : state === "stopped" ? "stopped" : state === "exited" ? "error" : "off");
    $("state-text").textContent = state;
    $("loc-text").textContent = st.location || "";
    $("sb-elf").textContent = st.elf || "";
    if (st.error && !S.lastError) setMessage(st.error, true);
  }

  function watchRow(name, type, value, level) {
    return (
      `<div class="row lvl${level}">` +
      `<span class="name">${escapeHtml(name)}</span>` +
      `<span class="type">${escapeHtml(type || "")}</span>` +
      `<span class="value">${escapeHtml(value || "")}</span>` +
      `</div>`
    );
  }

  function renderTree(node, level) {
    let html = watchRow(node.name, node.type, node.value, level);
    (node.children || []).forEach((c) => {
      html += renderTree(c, Math.min(level + 1, 3));
    });
    return html;
  }

  async function refreshWatch() {
    const box = $("watch-tree");
    if (!S.watches.length) {
      box.innerHTML = '<div class="row"><span class="value">（添加表达式后在此显示）</span></div>';
      return;
    }
    if (!S.status.started) return;
    let html = "";
    for (const expr of S.watches.slice(0, 12)) {
      const r = await rpc("var", { expr, depth: 1 });
      if (r && r.ok && r.data) {
        html += renderTree(r.data, 0);
      } else {
        html += watchRow(expr, "", (r && r.error) || "?", 0);
      }
    }
    box.innerHTML = html || '<div class="row"><span class="value">（无数据）</span></div>';
  }

  async function refreshBreakpoints() {
    const r = await rpc("break_list");
    if (!r || !r.ok) {
      $("bp-list").innerHTML = '<div class="item"><span class="bad">' +
        escapeHtml((r && r.error) || "unavailable") + "</span></div>";
      return;
    }
    S.breakpoints = r.data || [];
    $("bp-list").innerHTML =
      S.breakpoints
        .map(
          (b) =>
            `<div class="item" data-num="${escapeHtml(b.number)}">` +
            `<b>${escapeHtml(b.number)}</b> ${escapeHtml(b.func || "")} ` +
            `${escapeHtml(b.file || "")}:${escapeHtml(b.line || "")} ` +
            `<span class="bad" title="delete">✕</span></div>`
        )
        .join("") || '<div class="item">（无断点）</div>';
  }

  async function refreshInstances() {
    const filter = $("inst-filter").value.trim();
    const r = await rpc("instances", { filter, max: 200 });
    if (!r || !r.ok) {
      $("inst-list").innerHTML = '<div class="item"><span class="bad">' +
        escapeHtml((r && r.error) || "unavailable") + "</span></div>";
      return;
    }
    S.instances = r.data || [];
    $("inst-list").innerHTML =
      S.instances
        .map(
          (i) =>
            `<div class="item" data-name="${escapeHtml(i.name)}" title="${escapeHtml(i.file || "")}:${escapeHtml(i.line || "")}">` +
            `<span class="name">${escapeHtml(i.name)}</span> ` +
            `<span class="type">${escapeHtml(i.type || "")}</span></div>`
        )
        .join("") || '<div class="item">（无匹配实例）</div>';
  }

  async function readRegisters() {
    const r = await rpc("registers");
    if (!r || !r.ok) {
      $("reg-table").innerHTML = '<div class="row"><span class="bad">' +
        escapeHtml((r && r.error) || "unavailable") + "</span></div>";
      return;
    }
    $("reg-table").innerHTML = (r.data || [])
      .map((x) => `<div class="row"><span>${escapeHtml(x.name)}</span><span>${escapeHtml(x.value)}</span><span></span></div>`)
      .join("");
  }

  async function readMemory() {
    const r = await rpc("memory", { addr: $("mem-addr").value.trim(), len: parseInt($("mem-len").value, 10) || 64 });
    if (!r || !r.ok) {
      $("mem-dump").textContent = (r && r.error) || "unavailable";
      return;
    }
    const hex = (r.data && r.data.hex) || "";
    let out = "";
    for (let i = 0; i < hex.length; i += 32) {
      const line = hex.slice(i, i + 32);
      const bytes = line.match(/../g) || [];
      out += line + "  " + bytes.map((b) => (parseInt(b, 16) >= 32 && parseInt(b, 16) < 127 ? String.fromCharCode(parseInt(b, 16)) : ".")).join("") + "\n";
    }
    $("mem-dump").textContent = out || "（空）";
  }

  async function readStack() {
    const r = await rpc("stack");
    if (!r || !r.ok) {
      $("stack-list").innerHTML = '<div class="item"><span class="bad">' +
        escapeHtml((r && r.error) || "unavailable") + "</span></div>";
      return;
    }
    $("stack-list").innerHTML = (r.data || [])
      .map((f) => `<div class="item">#${escapeHtml(f.level)} ${escapeHtml(f.func || "")} ${escapeHtml(f.file || "")}:${escapeHtml(f.line || "")} @${escapeHtml(f.addr || "")}</div>`)
      .join("") || '<div class="item">（空）</div>';
  }

  async function readConsole() {
    const r = await rpc("console", { max: 300 });
    if (!r || !r.ok) {
      $("console-out").textContent = (r && r.error) || "unavailable";
      return;
    }
    const lines = r.data || [];
    const el = $("console-out");
    el.textContent += lines.join("");
    if (el.textContent.length > 200000) el.textContent = el.textContent.slice(-100000);
    el.scrollTop = el.scrollHeight;
  }

  // -------------------------------------------------------------------- init
  function bind() {
    $("btn-start").onclick = startSession;
    $("btn-run").onclick = () => act("run", {}, "running");
    $("btn-pause").onclick = () => act("pause", {}, "paused");
    $("btn-reset").onclick = () => act("reset", {}, "reset");
    $("btn-step").onclick = () => act("step_in", {}, "stepped");
    $("btn-stepover").onclick = () => act("step_over", {}, "stepped");
    $("btn-stepout").onclick = () => act("step_out", {}, "stepped");
    $("btn-stop").onclick = () => act("stop", {}, "stopped session");
    $("btn-refresh").onclick = () => {
      refreshBreakpoints();
      refreshInstances();
      readRegisters();
      readConsole();
      refreshWatch();
    };

    $("btn-servers").onclick = async () => {
      const r = await rpc("servers");
      if (r && r.ok) {
        const found = Object.entries(r.data || {})
          .map(([k, v]) => `${k}=${v || "-"}`)
          .join("\n");
        setMessage(found.replace(/\n/g, " | "));
      }
    };

    $("btn-bp-add").onclick = async () => {
      const loc = $("bp-input").value.trim();
      if (!loc) return;
      await act("break_insert", { location: loc }, "breakpoint added");
      $("bp-input").value = "";
      refreshBreakpoints();
    };
    $("btn-bp-refresh").onclick = refreshBreakpoints;
    $("bp-list").onclick = async (e) => {
      const item = e.target.closest(".item");
      if (!item) return;
      if (e.target.textContent === "✕") {
        await act("break_delete", { number: item.dataset.num }, "breakpoint deleted");
        refreshBreakpoints();
      }
    };

    $("btn-inst-search").onclick = refreshInstances;
    $("btn-inst-refresh").onclick = refreshInstances;
    $("inst-filter").addEventListener("keydown", (e) => {
      if (e.key === "Enter") refreshInstances();
    });
    $("inst-list").onclick = (e) => {
      const item = e.target.closest(".item");
      if (!item || !item.dataset.name) return;
      addWatch(item.dataset.name);
    };

    $("btn-watch-add").onclick = () => addWatch($("watch-input").value.trim());
    $("watch-input").addEventListener("keydown", (e) => {
      if (e.key === "Enter") addWatch($("watch-input").value.trim());
    });
    $("btn-watch-clear").onclick = () => {
      S.watches = [];
      saveSettings();
      refreshWatch();
    };
    $("btn-reg-refresh").onclick = readRegisters;
    $("btn-mem-read").onclick = readMemory;
    $("btn-stack-refresh").onclick = readStack;
    $("btn-console-refresh").onclick = readConsole;

    document.querySelectorAll(".tab").forEach((tab) => {
      tab.onclick = () => {
        document.querySelectorAll(".tab").forEach((t) => t.classList.remove("active"));
        document.querySelectorAll(".tabpane").forEach((p) => p.classList.remove("active"));
        tab.classList.add("active");
        $("pane-" + tab.dataset.tab).classList.add("active");
        if (tab.dataset.tab === "registers") readRegisters();
        if (tab.dataset.tab === "stack") readStack();
        if (tab.dataset.tab === "console") readConsole();
      };
    });

    document.addEventListener("keydown", (e) => {
      if (e.key === "F5") { e.preventDefault(); $("btn-run").click(); }
      if (e.key === "F6") { e.preventDefault(); $("btn-pause").click(); }
      if (e.key === "F10") { e.preventDefault(); $("btn-stepover").click(); }
      if (e.key === "F11") { e.preventDefault(); $("btn-step").click(); }
    });
  }

  function addWatch(expr) {
    if (!expr) return;
    if (!S.watches.includes(expr)) S.watches.push(expr);
    $("watch-input").value = "";
    saveSettings();
    refreshWatch();
  }

  async function pollStatus() {
    if (S.busy) return;
    const r = await rpc("status");
    if (r && r.ok) {
      S.status = r.data;
      renderStatus();
    }
  }

  loadSettings();
  bind();
  renderStatus();
  setInterval(pollStatus, 500);
  setInterval(() => {
    if (S.status && S.status.state === "stopped" && document.querySelector('.tab.active')?.dataset.tab === "watch") {
      refreshWatch();
    }
  }, 900);
})();
