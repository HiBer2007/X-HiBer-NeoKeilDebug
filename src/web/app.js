(() => {
  "use strict";

  const $ = (id) => document.getElementById(id);
  // 集成到深色宿主（Debug Studio / VS Code）时通过 ?theme=dark 切换
  if (new URLSearchParams(location.search).get("theme") === "dark") {
    document.documentElement.classList.add("dark");
  }
  const LS_KEY = "xh.neokeil.settings.v2";
  // 独立网页版为空；VS Code 插件里由扩展注入后端地址
  const API_BASE = window.XH_DEBUG_API || "";

  const S = {
    status: {},
    watches: [],
    watchVals: {},
    changed: {},
    roots: [],
    sub: {},
    watchBusy: false,
    live: false,
    liveExprs: null,
    allowHalt: false,
    autoLive: false,
    liveTried: false,
    readonly: {},
    collapsed: {},
    breakpoints: [],
    instances: [],
    busy: false,
    lastError: "",
    rate: 500,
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
      return { ok: false, error: "后端未就绪（" + (e && e.message ? e.message : e) + "）", network: true };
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
    if (Array.isArray(s.watches)) S.watches = s.watches;
    if (s.readonly && typeof s.readonly === "object") S.readonly = s.readonly;
    if (s.collapsed && typeof s.collapsed === "object") S.collapsed = s.collapsed;
    S.rate = Number(s.rate) > 0 ? Number(s.rate) : 500;
    if ($("set-rate")) $("set-rate").value = String(S.rate);
    S.autoLive = !!s.autoLive;
    if ($("set-auto-live")) $("set-auto-live").checked = S.autoLive;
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
      readonly: S.readonly,
      collapsed: S.collapsed,
      rate: S.rate,
    };
    s.autoLive = S.autoLive;
    localStorage.setItem(LS_KEY, JSON.stringify(s));
  }

  // 监视列表持久化（后端存盘，换端口/换应用也能恢复）
  async function loadWatchesFromBackend() {
    const r = await rpc("watches_get");
    if (r && r.ok && r.data && Array.isArray(r.data.items)) {
      S.watches = r.data.items.slice();
      saveSettings();
    }
  }

  async function persistWatches() {
    await rpc("watches_set", { items: S.watches });
    saveSettings();
  }

  // ------------------------------------------------------------------ actions
  async function startSession() {
    saveSettings();
    setMessage("正在连接…");
    const params = {
      elf: $("set-elf").value.trim(),
      gdb: $("set-gdb").value.trim(),
      mode: $("set-mode").value,
      server_cmd: $("set-server").value.trim(),
      target: $("set-target").value.trim(),
      reset: $("set-reset").checked,
    };
    const r = await rpc("start", params);
    handle(r, "已连接");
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
      /* 如果是通过 MCP 启动的实时观测，面板也要跟上 */
      if (r.data && r.data.watch && r.data.watch.active) {
        const exprs = Array.isArray(r.data.watch.exprs) ? r.data.watch.exprs : [];
        S.liveExprs = exprs.length ? exprs : S.liveExprs;
        if (!S.live) {
          S.live = true;
          renderLiveButton();
          updateWatchMode();
        }
      }
    } else if (r && r.error) {
      setMessage(r.error, true);
    }
    renderStatus();
  }

  // ------------------------------------------------------------------ render
  function renderStatus() {
    const st = S.status || {};
    const state = st.state || "disconnected";
    const zh = {
      disconnected: "未连接",
      running: "运行中",
      stopped: "已停止",
      exited: "已退出",
      connected: "已连接",
    };
    const reasonZh = {
      "breakpoint-hit": "断点命中",
      "end-stepping-range": "单步结束",
      "function-finished": "函数返回",
      "signal-received": "收到信号",
      "watchpoint-trigger": "观察点命中",
      "exited-normally": "正常退出",
      "exited": "已退出",
    };
    const reason = (st.stop_reason && reasonZh[st.stop_reason]) || "";
    const stateText = state === "stopped" ? ("已停止" + (reason ? " · " + reason : "")) : (zh[state] || state);
    const led = $("status-led");
    led.className =
      "led " +
      (state === "running" ? "running" : state === "stopped" ? "stopped" : state === "exited" ? "error" : "off");
    if (S.live) stateText = "实时观测中（DAP 独占）";
    $("state-text").textContent = stateText;
    $("loc-text").textContent = st.location || "";
    $("sb-elf").textContent = st.elf || "";
    if ($("conn-state")) $("conn-state").textContent = stateText;
    if ($("conn-loc")) $("conn-loc").textContent = st.location || "";
    if ($("conn-elf")) $("conn-elf").textContent = st.elf || "";
    if (st.error && !S.lastError) setMessage(st.error, true);
  }

  // -------------------------------------------------------------- watch 树
  function exprJoin(parent, child) {
    if (!parent) return child;
    return String(child).startsWith("[") ? parent + child : parent + "." + child;
  }

  function watchRow(name, type, value, level, expr, isRoot, hasKids, collapsed, branch) {
    const ro = S.readonly[expr] ? " ro" : "";
    const changed = S.changed[expr] ? " changed" : "";
    const del = isRoot ? `<span class="del" title="移除该监视">✕</span>` : `<span class="del"></span>`;
    const arrow = hasKids
      ? `<span class="arrow" data-toggle="${escapeHtml(expr)}">${collapsed ? "▸" : "▾"}</span>`
      : `<span class="arrow"></span>`;
    const prefix = branch ? `<span class="branch">${branch}</span>` : "";
    return (
      `<div class="row lvl${level}" data-expr="${escapeHtml(expr)}">` +
      arrow +
      `<span class="name">${prefix}${escapeHtml(name)}</span>` +
      `<span class="type">${escapeHtml(type || "")}</span>` +
      `<span class="value${ro}${changed}" data-expr="${escapeHtml(expr)}" ` +
      `title="${S.readonly[expr] ? "只读变量" : "双击修改值"}">${escapeHtml(value || "")}</span>` +
      del +
      `</div>`
    );
  }

  function effectiveKids(node, expr) {
    const cached = S.sub[expr];
    if (cached && Array.isArray(cached.children) && cached.children.length) return cached.children;
    return node.children || [];
  }

  function renderTree(node, level, parentExpr, branch) {
    const expr = exprJoin(parentExpr, node.name);
    const kids = effectiveKids(node, expr);
    const collapsed = !!S.collapsed[expr];
    const hasKids = !!(node.has_children || kids.length);
    let html = watchRow(node.name, node.type, node.value, level, expr, level === 0 && parentExpr === null, hasKids, collapsed, branch);
    if (!collapsed) {
      kids.forEach((c, i) => {
        const last = i === kids.length - 1;
        html += renderTree(c, Math.min(level + 1, 6), expr, i + 1 >= kids.length ? "└─ " : "├─ ");
      });
    }
    return html;
  }

  function collectVals(node, parentExpr, out) {
    const expr = exprJoin(parentExpr, node.name);
    const kids = effectiveKids(node, expr);
    if (!kids.length) out[expr] = node.value;
    else kids.forEach((c) => collectVals(c, expr, out));
  }

  function renderWatchTree() {
    const box = $("watch-tree");
    let html = "";
    const vals = {};
    for (const root of S.roots) {
      if (!root) continue;
      html += renderTree(root, 0, null, "");
      collectVals(root, null, vals);
    }
    box.innerHTML = html || '<div class="row"><span class="value">（无数据）</span></div>';

    const changed = {};
    for (const k in vals) {
      if (S.watchVals[k] !== undefined && S.watchVals[k] !== vals[k]) changed[k] = true;
    }
    S.watchVals = vals;
    S.changed = changed;
    box.querySelectorAll(".value.changed").forEach((el) => el.classList.add("flash"));
    setTimeout(() => box.querySelectorAll(".value.flash").forEach((el) => el.classList.remove("flash")), 800);

    bindValueEdit(box);
    bindRemove(box);
    bindToggle(box);
  }

  async function refreshWatch() {
    const box = $("watch-tree");
    if (!S.watches.length) {
      box.innerHTML =
        '<div class="row"><span class="value">（还没有监视表达式：输入后点“添加”，双击值可修改）</span></div>';
      S.roots = [];
      return;
    }
    if (!S.status.started && !S.live) return;
    if (
      S.autoLive &&
      !S.live &&
      !S.liveTried &&
      S.status.mode === "openocd" &&
      S.watches.length &&
      document.visibilityState === "visible"
    ) {
      S.liveTried = true;
      toggleLive();
      return;
    }
    if (S.watchBusy) return;
    S.watchBusy = true;
    try {
      const rootExprs = (S.live && S.liveExprs && S.liveExprs.length
        ? S.liveExprs
        : S.watches
      ).slice(0, 16);
      /* 已展开的子节点也一起取，保证展开后数值持续刷新（实时模式下只读标量） */
      const subExprs = S.live ? [] : Object.keys(S.sub).slice(0, 32);
      const exprs = rootExprs.concat(subExprs);
      const batch = await rpc("vars", { exprs, depth: 1 });
      if (batch && batch.hint) {
        const el = $("watch-mode");
        if (el) { el.textContent = batch.hint; el.style.color = "#b7791f"; }
      }
      const items =
        batch && batch.ok && batch.data && Array.isArray(batch.data.items) ? batch.data.items : [];
      if (!items.length && batch && batch.pending && S.roots.length) return;
      S.roots = rootExprs.map((expr, i) => {
        const r = items[i];
        if (r && r.ok && r.data) return r.data;
        return {
          name: expr,
          type: "",
          value: (r && r.error) || "?",
          has_children: false,
          children: [],
        };
      });
      for (let j = 0; j < subExprs.length; j++) {
        const r = items[rootExprs.length + j];
        if (r && r.ok && r.data) S.sub[subExprs[j]] = r.data;
      }
      renderWatchTree();
    } finally {
      S.watchBusy = false;
    }
  }

  function bindValueEdit(box) {
    box.querySelectorAll(".value[data-expr]").forEach((el) => {
      el.addEventListener("dblclick", async () => {
        const expr = el.dataset.expr;
        const old = el.textContent;
        const v = prompt("写入 " + expr + "（当前值：" + old + "）", old);
        if (v === null) return;
        const r = await rpc("var_set", { expr, value: v.trim() });
        if (r && r.ok) {
          setMessage("已写入 " + expr + " = " + v.trim(), false);
          await refreshWatch();
        } else {
          if (r && r.readonly) {
            S.readonly[expr] = true;
            saveSettings();
            el.classList.add("ro");
            el.title = "只读变量，无法写入";
          }
          setMessage((r && r.error) || "写入失败", true);
        }
      });
    });
  }

  function bindToggle(box) {
    box.querySelectorAll(".arrow[data-toggle]").forEach((el) => {
      el.addEventListener("click", async (ev) => {
        ev.stopPropagation();
        const expr = el.dataset.toggle;
        S.collapsed[expr] = !S.collapsed[expr];
        saveSettings();
        /* 没展开过的节点：按需单独取一层子节点（只停一次，且仅在用户点击时） */
        if (!S.collapsed[expr] && !S.sub[expr]) {
          const r = await rpc("var", { expr, depth: 1 });
          if (r && r.ok && r.data) S.sub[expr] = r.data;
        }
        renderWatchTree();
      });
    });
  }

  function bindRemove(box) {
    box.querySelectorAll(".row.lvl0 .del").forEach((el) => {
      el.addEventListener("click", (ev) => {
        ev.stopPropagation();
        const row = el.closest(".row");
        const expr = row && row.dataset.expr;
        if (expr) removeWatch(expr);
      });
    });
  }

  async function refreshBreakpoints() {
    if (needSession($("bp-list"), "断点")) return;
    const r = await rpc("break_list");
    if (!r || !r.ok) {
      $("bp-list").innerHTML = '<div class="item"><span class="bad">' +
        escapeHtml((r && r.error) || "不可用") + "</span></div>";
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
            `<span class="bad" title="删除">✕</span></div>`
        )
        .join("") || '<div class="item">（无断点）</div>';
  }

  async function refreshInstances() {
    if (needSession($("inst-list"), "实例")) return;
    const filter = $("inst-filter").value.trim();
    const r = await rpc("instances", { filter, max: 200 });
    if (!r || !r.ok) {
      $("inst-list").innerHTML = '<div class="item"><span class="bad">' +
        escapeHtml((r && r.error) || "不可用") + "</span></div>";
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

  function notConnectedHtml(msg) {
    return '<div class="row"><span class="value">' + escapeHtml(msg) + "</span></div>";
  }

  function needSession(el, what) {
    if (!S.status || !S.status.started) {
      if (el) el.innerHTML = notConnectedHtml("未连接：请先在“连接设置”页连接目标后再查看" + what);
      return true;
    }
    return false;
  }

  async function readRegisters() {
    if (needSession($("reg-table"), "寄存器")) return;
    const r = await rpc("registers");
    if (!r || !r.ok) {
      $("reg-table").innerHTML = '<div class="row"><span class="bad">' +
        escapeHtml((r && r.error) || "不可用") + "</span></div>";
      return;
    }
    $("reg-table").innerHTML = (r.data || [])
      .map((x) => `<div class="row"><span>${escapeHtml(x.name)}</span><span>${escapeHtml(x.value)}</span><span></span></div>`)
      .join("");
  }

  async function readMemory() {
    if (needSession($("mem-dump"), "内存")) return;
    const r = await rpc("memory", { addr: $("mem-addr").value.trim(), len: parseInt($("mem-len").value, 10) || 64 });
    if (!r || !r.ok) {
      $("mem-dump").textContent = (r && r.error) || "不可用";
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
    if (needSession($("stack-list"), "调用栈")) return;
    const r = await rpc("stack");
    if (!r || !r.ok) {
      $("stack-list").innerHTML = '<div class="item"><span class="bad">' +
        escapeHtml((r && r.error) || "不可用") + "</span></div>";
      return;
    }
    $("stack-list").innerHTML = (r.data || [])
      .map((f) => `<div class="item">#${escapeHtml(f.level)} ${escapeHtml(f.func || "")} ${escapeHtml(f.file || "")}:${escapeHtml(f.line || "")} @${escapeHtml(f.addr || "")}</div>`)
      .join("") || '<div class="item">（空）</div>';
  }

  async function readConsole() {
    if (needSession($("console-out"), "控制台")) return;
    const r = await rpc("console", { max: 300 });
    if (!r || !r.ok) {
      $("console-out").textContent = (r && r.error) || "不可用";
      return;
    }
    const lines = r.data || [];
    const el = $("console-out");
    el.textContent += lines.join("");
    if (el.textContent.length > 200000) el.textContent = el.textContent.slice(-100000);
    el.scrollTop = el.scrollHeight;
  }

  // -------------------------------------------------------------------- init
  function activeTab() {
    const t = document.querySelector(".tab.active");
    return t ? t.dataset.tab : "";
  }

  let watchTimer = null;

  function startWatchTimer() {
    if (watchTimer) clearInterval(watchTimer);
    watchTimer = setInterval(() => {
      /* 运行时也刷新：后端会自动 暂停→读→继续（SWD 读内存必须停机） */
      if (S.status && S.status.started && activeTab() === "watch") refreshWatch();
    }, Math.max(120, S.rate));
  }

  function bind() {
    $("btn-start").onclick = startSession;
    $("btn-stop-conn").onclick = () => act("stop", {}, "会话已断开");
    $("btn-run").onclick = () => act("run", {}, "运行中");
    $("btn-pause").onclick = () => act("pause", {}, "已暂停");
    $("btn-reset").onclick = () => act("reset", {}, "已复位");
    $("btn-step").onclick = () => act("step_in", {}, "单步进入");
    $("btn-stepover").onclick = () => act("step_over", {}, "单步跳过");
    $("btn-stepout").onclick = () => act("step_out", {}, "单步返回");
    $("btn-stop").onclick = () => act("stop", {}, "会话已断开");
    $("btn-refresh").onclick = () => {
      refreshBreakpoints();
      refreshInstances();
      readRegisters();
      readConsole();
      refreshWatch();
    };

    if ($("set-rate")) {
      $("set-rate").onchange = () => {
        S.rate = parseInt($("set-rate").value, 10) || 500;
        saveSettings();
        startWatchTimer();
        setMessage("监视刷新周期：" + S.rate + " ms", false);
      };
    }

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
      await act("break_insert", { location: loc }, "断点已添加");
      $("bp-input").value = "";
      refreshBreakpoints();
    };
    $("btn-bp-refresh").onclick = refreshBreakpoints;
    $("bp-list").onclick = async (e) => {
      const item = e.target.closest(".item");
      if (!item) return;
      if (e.target.textContent === "✕") {
        await act("break_delete", { number: item.dataset.num }, "断点已删除");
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

    $("btn-live").onclick = toggleLive;
    if ($("set-auto-live")) $("set-auto-live").onchange = (e) => {
      S.autoLive = !!e.target.checked;
      S.liveTried = false;
      saveSettings();
    };
    $("chk-allow-halt").onchange = async (e) => {
      S.allowHalt = !!e.target.checked;
      await rpc("set_allow_halt", { allow: S.allowHalt }).catch(() => {});
      updateWatchMode();
      refreshWatch();
    };
    $("btn-watch-add").onclick = () => { stopLiveThen(() => addWatch($("watch-input").value.trim())); };
    $("watch-input").addEventListener("keydown", (e) => {
      if (e.key === "Enter") stopLiveThen(() => addWatch($("watch-input").value.trim()));
    });
    $("btn-watch-clear").onclick = async () => {
      if (S.live) await stopLive();
      S.watches = [];
      S.watchVals = {};
      S.changed = {};
      await persistWatches();
      refreshWatch();
    };
    $("btn-watch-save").onclick = async () => {
      await persistWatches();
      setMessage("监视列表已保存（" + S.watches.length + " 项）", false);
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
        if (tab.dataset.tab === "bp") refreshBreakpoints();
        if (tab.dataset.tab === "inst") refreshInstances();
        if (tab.dataset.tab === "watch") refreshWatch();
      };
    });

    document.addEventListener("keydown", (e) => {
      if (e.key === "F5") { e.preventDefault(); $("btn-run").click(); }
      if (e.key === "F6") { e.preventDefault(); $("btn-pause").click(); }
      if (e.key === "F10") { e.preventDefault(); $("btn-stepover").click(); }
      if (e.key === "F11") { e.preventDefault(); $("btn-step").click(); }
    });
  }

  function updateWatchMode() {
    const el = $("watch-mode");
    if (!el) return;
    if (S.live) {
      el.textContent = "采集模式：实时 DAP（板子不停机）";
      el.style.color = "#2e9e5b";
    } else if (S.allowHalt) {
      el.textContent = "采集模式：GDB 停机读取（运行中会短暂停核）";
      el.style.color = "#b7791f";
    } else {
      el.textContent = "采集模式：仅暂停时读取（运行中不停机）";
      el.style.color = "#666";
    }
  }

  function renderLiveButton() {
    const b = $("btn-live");
    if (!b) return;
    b.textContent = S.live ? "实时: 开" : "实时观测";
    b.classList.toggle("active", S.live);
    b.title = S.live
      ? "实时观测中：DAP 独占探针，板子不停；调试按钮已锁定"
      : "实时观测：DAP 独占探针，板子完全不停（需要 openocd 模式）";
    ["btn-run", "btn-pause", "btn-reset", "btn-step", "btn-stepover", "btn-stepout"].forEach((id) => {
      const el = $(id);
      if (el) el.disabled = S.live;
    });
  }

  async function stopLive() {
    if (!S.live) return;
    S.live = false;
    S.liveExprs = null;
    S.liveTried = true; /* 手动关闭后不要立刻自动重进 */
    renderLiveButton();
    updateWatchMode();
    await rpc("live_stop", {}).catch(() => {});
  }

  async function stopLiveThen(fn) {
    if (S.live) await stopLive();
    fn();
  }

  async function toggleLive() {
    if (S.live) {
      await stopLive();
      setMessage("实时观测已关闭，已重新连接 GDB", false);
      refreshWatch();
      return;
    }
    if (!S.watches.length) {
      setMessage("先添加监视表达式再开实时观测", true);
      return;
    }
    setMessage("正在解析地址并切换探针…", false);
    /* 先只挑出可零停机读取的标量；结构体等保留在普通监视里 */
    const resolved = await rpc("live_resolve", { exprs: S.watches.slice(0, 24) });
    const resolvable = [];
    if (resolved && resolved.ok && Array.isArray(resolved.data)) {
      for (const it of resolved.data) {
        if (it && it.ok) resolvable.push(it.expr);
      }
    }
    if (!resolvable.length) {
      setMessage("当前监视列表里没有可零停机读取的标量表达式（结构体请暂停查看）", true);
      return;
    }
    const r = await rpc("live_start", { exprs: resolvable });
    if (r && r.ok) {
      S.live = true;
      S.liveExprs = resolvable;
      renderLiveButton();
      updateWatchMode();
      setMessage(
        "实时观测已开启（" + (r.data.transport || "swd") + "，IDCODE 0x" +
          Number(r.data.idcode || 0).toString(16) + "），板子不停机",
        false
      );
      refreshWatch();
    } else {
      setMessage("实时观测失败：" + ((r && r.error) || "未知错误"), true);
    }
  }

  async function addWatch(expr) {
    if (!expr) return;
    if (!S.watches.includes(expr)) S.watches.push(expr);
    $("watch-input").value = "";
    await persistWatches();
    refreshWatch();
  }

  async function removeWatch(expr) {
    if (S.live) await stopLive();
    S.watches = S.watches.filter((w) => w !== expr);
    delete S.watchVals[expr];
    await persistWatches();
    refreshWatch();
  }

  function bindPages() {
    const key = "xh.neokeil.page";
    const show = (page) => {
      document.querySelectorAll(".pagebtn").forEach((b) => b.classList.toggle("active", b.dataset.page === page));
      document.querySelectorAll("#app .page").forEach((p) => p.classList.toggle("page-active", p.id === "page-" + page));
      localStorage.setItem(key, page);
    };
    document.querySelectorAll(".pagebtn").forEach((b) => {
      b.onclick = () => show(b.dataset.page);
    });
    const fromUrl = new URLSearchParams(location.search).get("page");
    show(fromUrl || localStorage.getItem(key) || "monitor");
  }

  async function pollStatus() {
    if (S.busy) return;
    const r = await rpc("status");
    if (r && r.ok) {
      S.status = r.data;
      renderStatus();
    }
  }

  async function init() {
    loadSettings();
    bind();
    bindPages();
    renderStatus();
    await loadWatchesFromBackend();
    refreshWatch();
    startWatchTimer();
    setInterval(pollStatus, 500);
  }

  init();
})();
