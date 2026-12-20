"use strict";
const byId = (id) => document.getElementById(id);

function element(tag, value, className) {
  const node = document.createElement(tag);
  if (value !== undefined) node.textContent = value;
  if (className) node.className = className;
  return node;
}

async function api(path, body) {
  const options =
    body === undefined
      ? {}
      : {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify(body),
        };
  const response = await fetch(path, options);
  const payload = await response.json();
  if (!response.ok) throw new Error(payload.code ? `${payload.code} · ${payload.error}` : payload.error);
  return payload;
}

const $ = byId,
  el = element;
const paths = {
  overview: "M3 3h7v7H3zM14 3h7v7h-7zM3 14h7v7H3zM14 14h7v7h-7z",
  query: "M4 5l6 6-6 6m9 1h7",
  catalog: "M3 7h18v14H3zM3 7V3h7l3 4M8 12h8M8 16h6",
  plans: "M3 3h7v6H3zM14 15h7v6h-7zM6 9v6q0 3 3 3h5M16 6h5M18.5 3.5v5",
  layers: "M2 7l10-5 10 5-10 5zM2 12l10 5 10-5M2 17l10 5 10-5",
  transactions: "M3 7h17l-4-4m5 14H4l4 4M20 7l-4 4M4 17l4-4",
  history: "M3 11a9 9 0 1 1 2 7M3 4v7h6M12 7v6l4 2",
  cluster: "M9 2h6v6H9zM2 16h6v6H2zM16 16h6v6h-6zM12 8v4H5v4m7-4h7v4",
  tree: "M2 3h7v6H2zM5 9v10h9M5 13h9M14 10h7v5h-7zM14 17h7v5h-7z",
  panel: "M3 4h18v16H3zM9 4v16",
  database: "M3 6a9 4 0 1 1 18 0 9 4 0 1 1-18 0v12a9 4 0 0 0 18 0V6M3 12a9 4 0 0 0 18 0",
  search: "M17 10a7 7 0 1 1-14 0 7 7 0 1 1 14 0ZM15 15l6 6",
  lock: "M5 10h14v11H5zM8 10V7a4 4 0 1 1 8 0v3M12 14v3",
  sun: "M17 12a5 5 0 1 1-10 0 5 5 0 1 1 10 0M12 1v2m0 18v2M1 12h2m18 0h2M4 4l2 2m12 12 2 2M4 20l2-2M18 6l2-2",
  moon: "M21 14A9 9 0 0 1 10 3a9 9 0 1 0 11 11Z",
  settings:
    "M10 2h4l1 3 2 1 3-.5 2 3-2 2.5v2l2 2.5-2 3-3-.5-2 1-1 3h-4l-1-3-2-1-3 .5-2-3L4 13v-2L2 8.5l2-3L7 6l2-1zM16 12a4 4 0 1 1-8 0 4 4 0 0 1 8 0",
  flow: "M3 3h6v6H3zM15 3h6v6h-6zM9 15h6v6H9zM6 9v3h12V9m-6 3v3",
  right: "M9 5l7 7-7 7",
  bolt: "M14 2 4 14h7l-1 8 10-12h-7z",
  table: "M3 4h18v16H3zM3 9h18M3 15h18M10 9v11",
  pulse: "M2 12h5l3-9 4 18 3-9h5",
  refresh: "M20 10a8 8 0 0 0-14-4L3 9m0-6v6h6m-5 5a8 8 0 0 0 14 4l3-3m0 6v-6h-6",
  copy: "M8 8h13v13H8zM4 16H3V3h13v1",
  clear: "M3 6h18m-12 0V3h6v3M5 6l2 15h10l2-15m-9 4v7m4-7v7",
  play: "M6 4v16l14-8z",
  close: "M5 5l14 14M19 5 5 19",
  frames: "M5 5h14v14H5zM9 9h6v6H9zM9 2v3m6-3v3M9 19v3m6-3v3M2 9h3m-3 6h3m14-6h3m-3 6h3",
  users: "M14 8a4 4 0 1 1-8 0 4 4 0 1 1 8 0M2 21v-2q0-4 8-4t8 4v2M17 5q5 3 0 6m2 4q4 1 3 6",
  key: "M12 9a5 5 0 1 1-2-4 5 5 0 0 1 2 4ZM11 12l9 9m-4-4 2-2m0 4 2-2",
  arrow: "M4 12h16m-7-7 7 7-7 7",
  download: "M12 2v13m-5-5 5 5 5-5M4 16v5h16v-5",
  help: "M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0M9 9a3 3 0 1 1 5 2l-2 2v1m0 3v.1",
};
function icon(name) {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  svg.setAttribute("viewBox", "0 0 24 24");
  svg.setAttribute("class", "icon");
  svg.setAttribute("aria-hidden", "true");
  const path = document.createElementNS(svg.namespaceURI, "path");
  path.setAttribute("d", paths[name]);
  svg.append(path);
  return svg;
}
document.querySelectorAll("[data-icon]").forEach((node) => {
  node.prepend(icon(node.dataset.icon));
  if (node.title) node.setAttribute("aria-label", node.title);
});
function button(label, action, glyph, style = "") {
  const b = el("button", label, style);
  b.type = "button";
  b.onclick = action;
  if (glyph) b.prepend(icon(glyph));
  return b;
}
function group(...nodes) {
  const box = el("div", undefined, "actions");
  box.append(...nodes);
  return box;
}
function signal(target, message, error = false) {
  target.replaceChildren(el("p", message, error ? "error" : "subtle"));
}
let noticeTimer;
function notify(msg) {
  $("notice").textContent = msg;
  clearTimeout(noticeTimer);
  noticeTimer = setTimeout(() => ($("notice").textContent = ""), 2600);
}
async function copy(text) {
  try {
    await navigator.clipboard.writeText(text);
    notify("Copied");
  } catch {
    notify("Clipboard unavailable");
  }
}
function pref(key, value) {
  try {
    if (value === undefined) return localStorage.getItem("studio." + key);
    localStorage.setItem("studio." + key, value);
  } catch {}
}
const body = document.body;
function light(on) {
  body.classList.toggle("light", on);
  $("theme").replaceChildren(icon(on ? "moon" : "sun"));
  pref("theme", on ? "light" : "dark");
}
light(pref("theme") === "light");
$("theme").onclick = () => light(!body.classList.contains("light"));
const compact = matchMedia("(max-width: 980px)");
body.classList.toggle("collapsed", pref("nav") === "small");
function syncMenu() {
  $("collapse").setAttribute(
    "aria-expanded",
    compact.matches ? body.classList.contains("drawer") : !body.classList.contains("collapsed"),
  );
}
syncMenu();
function drawer(on) {
  body.classList.toggle("drawer", on);
  $("shade").hidden = !on;
  if (on) $("nav").querySelector('[aria-current="page"]')?.focus();
  else if (compact.matches && $("nav").contains(document.activeElement)) $("collapse").focus();
  syncMenu();
}
$("collapse").onclick = () =>
  compact.matches
    ? drawer(!body.classList.contains("drawer"))
    : pref("nav", body.classList.toggle("collapsed") ? "small" : "wide");
$("shade").onclick = () => drawer(false);
$("collapse").addEventListener("click", syncMenu);
compact.onchange = () => drawer(false);
const modes = {
  overview: ["Overview", "Live status of your local database", "overview"],
  query: ["SQL workspace", "Standalone · SELECT statements only", "query"],
  catalog: ["Database explorer", "Browse tables, columns and indexes", "catalog"],
  plans: ["Execution plans", "Native operators in execution order", "plans"],
  engine: ["Storage engine", "Inspecting pages can change buffer residency", "layers"],
  transactions: ["Transactions", "Session admission and bounded event history", "transactions"],
  recovery: ["Recovery", "Server-local redo events and startup replay", "history"],
  cluster: ["Raft cluster", "Separate replicated database · fixed membership", "cluster"],
};
const kinds = {
  engine: ["pages", "frames", "buffer", "tree", "slots"],
  transactions: ["sessions", "scheduler", "transactions"],
  recovery: ["redo", "recovery"],
};
let current,
  inspectionRequest = 0,
  clusterRequest = 0,
  inspectOffset = 0;
const dialog = $("dialog"),
  labels = {
    pages: "Physical pages",
    frames: "Buffer frames",
    buffer: "Buffer counters",
    tree: "B+ Tree",
    slots: "Heap slots",
    sessions: "Live sessions",
    transactions: "Transaction history",
    recovery: "Startup recovery",
    redo: "Redo history",
    scheduler: "Session admission",
  };
let activeKind, inspectorOrigin;
function closeInspector() {
  if ($("inspector").contains(document.activeElement)) inspectorOrigin?.focus({ preventScroll: true });
  $("inspector").hidden = true;
  body.classList.remove("inspecting");
}
$("close").onclick = closeInspector;
function details(name, data, ...extras) {
  if (!$("inspector").contains(document.activeElement)) inspectorOrigin = document.activeElement;
  $("property-name").textContent = name;
  const dl = el("dl");
  for (const [key, value] of Object.entries(data)) {
    if (value === undefined) continue;
    dl.append(
      el("dt", key.replaceAll("_", " ")),
      el("dd", value == null ? "—" : typeof value === "object" ? JSON.stringify(value) : String(value)),
    );
  }
  $("properties").replaceChildren(dl, ...extras);
  $("inspector").hidden = false;
  body.classList.add("inspecting");
  if (compact.matches) $("close").focus({ preventScroll: true });
}
function navigate(name, kind, index = "", offset = 0) {
  if (["tree", "frames"].includes(name)) {
    kind = name;
    name = "engine";
  }
  const [title, description] = modes[name];
  leaveFocus();
  current = name;
  inspectionRequest++;
  clusterRequest++;
  drawer(false);
  closeInspector();
  document
    .querySelectorAll("[data-view]")
    .forEach((b) => b.setAttribute("aria-current", b.dataset.view === name ? "page" : "false"));
  const root = kinds[name] ? "engine" : name;
  for (const section of document.querySelectorAll(".workspace"))
    section.hidden = section.id !== root + "-view";
  $("heading").textContent = title;
  $("subtitle").textContent = description;
  $("context").textContent = name === "cluster" ? "Replica endpoints" : "Standalone";
  const tools = $("tools");
  tools.replaceChildren();
  const refresh = (fn) => button("Refresh", fn, "refresh");
  const open = button("SQL workspace", () => navigate("query"), "query", "primary");
  if (name === "overview") {
    tools.append(refresh(overview), open);
    overview();
  }
  if (name === "query") {
    requestAnimationFrame(() => results.querySelector(".canvas")?.reframe());
    tools.append(
      button(
        "Explorer",
        () => {
          $("side-schema").hidden = !$("side-schema").hidden;
        },
        "panel",
      ),
    );
    tools.append(
      button("History", openHistory, "history"),
      button("Focus editor", () => focusPanel($("query-view"))),
    );
    if (!catalogLoaded) loadCatalog();
  }
  if (name === "catalog") {
    tools.append(refresh(loadCatalog), open);
    loadCatalog();
  }
  if (name === "plans") {
    tools.append(open);
    if (sheet.plan) drawPlan($("plan"), sheet.plan.data.plan, sheet.plan.statement);
    else signal($("plan"), "Choose Explain or Explain analyze in SQL workspace to load a plan.");
  }
  if (kinds[name]) {
    activeKind = kind || kinds[name][0];
    $("engine-index").value = index ?? "";
    if (activeKind === "tree" && index === "")
      $("engine-index").value =
        lastIndex || schemas.get(chosen)?.indexes.rows[0]?.[0] || indexNames()[0] || "";
    inspectEngine(offset);
  }
  if (name === "cluster") {
    tools.append(refresh(cluster));
    cluster();
  }
  window.scrollTo(0, 0);
}
for (const [id, [name, , glyph]] of Object.entries(modes)) {
  if (["overview", "engine", "cluster"].includes(id))
    $("nav").append(el("small", { overview: "Workspace", engine: "Internals", cluster: "Distributed" }[id]));
  const item = button("", () => navigate(id), glyph);
  item.append(el("span", name));
  item.title = name;
  item.dataset.view = id;
  item.setAttribute("aria-label", name);
  $("nav").append(item);
}
const help = button("", () => preferences(), "help", "help");
help.append(el("span", "Shortcuts & help"));
help.title = "Shortcuts & help";
$("nav").append(help);
document.querySelectorAll("[data-go]").forEach((b) => (b.onclick = () => navigate(b.dataset.go)));
function modal(title, ...content) {
  $("dialog-title").textContent = title;
  $("options").replaceChildren(...content);
  dialog.showModal();
}
function panelSize(name, label, min, max, value) {
  const slider = el("input");
  slider.type = "range";
  slider.min = min;
  slider.max = max;
  slider.step = 5;
  slider.value = pref(name) || value;
  slider.setAttribute("aria-label", label);
  slider.oninput = () => {
    body.style.setProperty("--" + name, slider.value + "px");
    pref(name, slider.value);
  };
  body.style.setProperty("--" + name, slider.value + "px");
  return group(label, slider);
}
const explorerSize = panelSize("explorer", "Explorer width", 175, 330, 235);
const inspectorSize = panelSize("side", "Inspector width", 245, 410, 300);
const phone = matchMedia("(max-width:720px)");
function adaptEditor() {
  $("side-schema").hidden = phone.matches;
}
phone.addEventListener("change", adaptEditor);
adaptEditor();
function preferences() {
  const size = el("input");
  size.type = "range";
  size.min = 12;
  size.max = 21;
  size.value = pref("font") || 15;
  size.setAttribute("aria-label", "SQL font size");
  size.oninput = () => {
    body.style.setProperty("--editor-font", size.value + "px");
    pref("font", size.value);
  };
  modal(
    "Studio settings",
    group("SQL font size", size),
    explorerSize,
    inspectorSize,
    button(body.classList.contains("dense") ? "Use comfortable rows" : "Use compact rows", () => {
      density(!body.classList.contains("dense"));
      dialog.close();
    }),
    button("Toggle theme", $("theme").onclick, "sun"),
    el(
      "p",
      "⌘ / Ctrl + Enter runs SQL. Ctrl + Space lists catalog suggestions. Escape dismisses panels. Use the command menu to switch views.",
    ),
    el(
      "p",
      "Studio is read-only. Results are limited to 64 rows. Only appearance and layout preferences are saved.",
    ),
  );
}
$("settings").onclick = preferences;
$("dismiss").onclick = () => dialog.close();
$("search").onclick = () => {
  const input = el("input"),
    list = el("div");
  input.placeholder = "Search commands…";
  input.setAttribute("aria-label", "Search commands");
  const commands = Object.entries(modes).map(([id, [name, , glyph]]) => [name, () => navigate(id), glyph]);
  commands.push(
    ["Buffer frames", () => navigate("frames"), "frames"],
    ["Switch theme", $("theme").onclick, "sun"],
  );
  input.oninput = () =>
    list.replaceChildren(
      ...commands
        .filter(([name]) => name.toLowerCase().includes(input.value.toLowerCase()))
        .map(([name, fn, g]) =>
          button(
            name,
            () => {
              dialog.close();
              fn();
            },
            g,
          ),
        ),
    );
  input.onkeydown = (e) => {
    if (e.key === "Enter") list.firstElementChild?.click();
  };
  input.oninput();
  modal("Commands", input, list);
  input.focus();
};
document.addEventListener("keydown", (e) => {
  if (e.key === "Escape" && !dialog.open) {
    drawer(false);
    closeInspector();
  }
  if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === "k" && !dialog.open) {
    e.preventDefault();
    $("search").click();
  }
});
let telemetry,
  pending = false;
const time = () => new Date().toLocaleTimeString();
async function connection() {
  if (pending) return;
  pending = true;
  try {
    telemetry = await api("/api/telemetry");
  } catch {
    telemetry = null;
  }
  pending = false;
  $("health").classList.toggle("offline", !telemetry);
  $("connection").textContent = telemetry ? "SQL server connected" : "SQL server unavailable";
  $("state").textContent = telemetry ? "Connected" : "Disconnected";
  $("updated").textContent = "Connection checked " + time();
  if (current === "overview") updateSessions();
}
$("native").onclick = () => details("Native server", telemetry || { status: "Unavailable" });
let timer;
function polling() {
  clearInterval(timer);
  if (!document.hidden) {
    connection();
    timer = setInterval(connection, 15000);
  }
}
document.addEventListener("visibilitychange", polling);
window.addEventListener("pagehide", () => clearInterval(timer));
window.addEventListener("pageshow", polling);
function table(columns, rows, choose) {
  const t = el("table"),
    h = t.createTHead().insertRow();
  for (const c of columns) h.append(el("th", c));
  const tbody = t.createTBody();
  for (const row of rows) {
    const tr = tbody.insertRow();
    row.forEach((value, i) => {
      const cell = tr.insertCell();
      cell.textContent = value ?? "NULL";
      if (value === null) cell.className = "null";
      else if (typeof value === "number" || /^-?\d{16,}$/.test(String(value))) cell.className = "num";
      if (choose) choose(cell, value, i, tr);
    });
  }
  const wrap = el("div", undefined, "scroll");
  wrap.append(t);
  return wrap;
}
const inspect = (view, index = "", offset = 0) =>
  api("/api/inspect?" + new URLSearchParams({ view, index, offset })).then((d) => d.rows);
const optional = (p) => p.catch(() => null);
let overviewID = 0,
  catalogID = 0,
  catalogLoaded = false,
  schemas = new Map(),
  demo = {};
const indexNames = () => Array.from(schemas.values()).flatMap((d) => d?.indexes.rows.map((r) => r[0]) || []);
function metric(label, value, caption, glyph, go) {
  const card = button("", go, null, "metric");
  const title = el("span", label);
  title.prepend(icon(glyph));
  card.append(title, el("strong", value ?? "—"), el("small", caption));
  return card;
}
function updateSessions() {
  const card = $("metrics").lastElementChild;
  if (!card) return;
  card.querySelector("strong").textContent = telemetry?.active ?? "—";
  card.querySelector("small").textContent = telemetry
    ? telemetry.waiting_sessions + " waiting"
    : "Unavailable";
}
async function overview() {
  const id = ++overviewID;
  connection();
  const [catalog, buffer, frames, redo, nodes] = await Promise.all([
    loadCatalog(),
    optional(inspect("buffer")),
    optional(inspect("frames")),
    optional(inspect("redo")),
    optional(api("/api/cluster")),
  ]);
  if (id !== overviewID || current !== "overview") return;
  $("subtitle").textContent = "Standalone · sampled " + time() + " · refresh for latest data";
  const counters = buffer?.[0],
    total = counters?.hits + counters?.misses;
  const hit = total ? ((counters.hits / total) * 100).toFixed(1) + "%" : "—";
  const names = catalog?.tables || [],
    known = catalog && names.every((n) => schemas.get(n)),
    bound = catalog?.truncated ? "+" : "";
  $("metrics").replaceChildren(
    metric("Tables", catalog ? names.length + bound : null, "In catalog", "table", () => navigate("catalog")),
    metric("Indexes", known ? indexNames().length + bound : null, "B+ Trees", "tree", () => navigate("tree")),
    metric(
      "Buffer hit rate",
      hit,
      frames
        ? frames.filter((f) => f.page != null).length + " / " + frames.length + " frames in view"
        : "Unavailable",
      "frames",
      () => navigate("frames"),
    ),
    metric("Active sessions", telemetry?.active, "Waiting", "users", () => navigate("transactions")),
  );
  updateSessions();
  const leader = nodes?.nodes.find((n) => n.status?.role === "leader");
  $("raft-summary").textContent = !nodes
    ? "Unavailable"
    : nodes.nodes.length
      ? nodes.nodes.filter((n) => n.status).length +
        "/" +
        nodes.nodes.length +
        " available · " +
        (leader ? "Leader " + leader.status.replica.node_id : "No leader")
      : "Not configured";
  const rows = names
    .slice(0, 5)
    .map((n) => [n, schemas.get(n)?.schema.rows.length ?? "—", schemas.get(n)?.indexes.rows.length ?? "—"]);
  $("overview-tables").replaceChildren(
    table(["Table name", "Columns", "Indexes"], rows, (cell, n, i) => {
      if (!i)
        cell.replaceChildren(
          button(
            n,
            () => {
              navigate("catalog");
              showSchema(n);
            },
            "table",
            "ghost",
          ),
        );
    }),
  );
  if (!rows.length) signal($("overview-tables"), catalog ? "No tables" : "Catalog unavailable");
  $("activity").replaceChildren();
  for (const event of redo?.slice(0, 3) || []) {
    const line = button(event.event.replaceAll("_", " "), () => navigate("recovery"), "history", "line");
    line.append(el("small", "#" + event.sequence));
    $("activity").append(line);
  }
  if (!redo?.length) signal($("activity"), redo ? "No runtime redo events" : "Redo history unavailable");
}
async function presets() {
  demo = (await optional(api("/api/samples")))?.queries || {};
  const selector = $("samples");
  selector.add(new Option("Demo queries", ""));
  const labels = ["search", "layers", "plans", "table"];
  Object.entries(demo).forEach(([name, sql], i) => {
    selector.add(new Option(name, sql));
    const row = button(name, () => edit(sql), labels[i], "line");
    row.append(icon("arrow"));
    $("quick").append(row);
  });
  selector.hidden = !Object.keys(demo).length;
  selector.onchange = () => {
    if (selector.value) edit(selector.value);
    selector.selectedIndex = 0;
  };
  if (selector.hidden) {
    $("quick-title").lastChild.textContent = "Quick access";
    for (const k of ["query", "catalog", "engine", "transactions"])
      $("quick").append(button(modes[k][0], () => navigate(k), modes[k][2], "line"));
  }
}

// Schema metadata is fetched sequentially to avoid flooding the single gateway.
async function loadCatalog() {
  const id = ++catalogID;
  catalogLoaded = false;
  try {
    const data = await api("/api/catalog");
    if (id !== catalogID) return;
    schemas = new Map(data.tables.map((n) => [n, null]));
    for (const n of data.tables) {
      if (id !== catalogID) return;
      const d = await optional(api("/api/catalog?table=" + encodeURIComponent(n)));
      if (id !== catalogID) return;
      schemas.set(n, d);
    }
    catalogLoaded = true;
    for (const target of [$("tables"), $("inline-catalog")]) catalogList(target, data.truncated);
    if (current === "catalog" && data.tables.length)
      showSchema(schemas.has(chosen) ? chosen : data.tables[0]);
    if (!data.tables.length) signal($("schema"), "No tables.");
    return data;
  } catch (e) {
    if (id === catalogID) {
      schemas.clear();
      for (const t of ["tables", "inline-catalog", "schema"]) signal($(t), e.message, true);
    }
  }
}
let chosen;
function catalogList(target, truncated) {
  const input = el("input"),
    list = el("div");
  input.type = "search";
  input.placeholder = "Find tables or columns";
  input.setAttribute("aria-label", input.placeholder);
  input.oninput = () => {
    const filter = input.value.toLowerCase();
    list.replaceChildren();
    for (const [name, d] of schemas) {
      const fields = d?.schema.rows || [];
      if (![name, ...fields.map((f) => f[0])].some((s) => s.toLowerCase().includes(filter))) continue;
      const children = el("div", undefined, "branches");
      const b = button(
        name,
        () => {
          children.hidden = !children.hidden;
          b.setAttribute("aria-expanded", !children.hidden);
          if (current === "catalog") showSchema(name);
        },
        "table",
        "line",
      );
      children.hidden = !filter && name !== chosen;
      b.setAttribute("aria-expanded", !children.hidden);
      b.append(icon("right"));
      list.append(b, children);
      if (!d) {
        signal(children, "Metadata unavailable");
        continue;
      }
      children.append(button("Preview", () => preview(name), "play"));
      for (const [field, type, , , pk] of fields) {
        const c = button(
          field,
          () =>
            current === "query"
              ? insert(field)
              : details(
                  field,
                  { Table: name, Type: type, Primary: pk },
                  button("Copy name", () => copy(field), "copy"),
                ),
          pk ? "key" : null,
        );
        c.append(el("small", type));
        children.append(c);
      }
      for (const [index] of d.indexes.rows)
        children.append(button(index, () => navigate("engine", "tree", index), "tree"));
      if (current === "query") children.append(button("Insert " + name, () => insert(name), "query"));
    }
    if (!list.childElementCount) signal(list, "No matching tables");
  };
  target.replaceChildren(
    input,
    el("small", truncated ? "Tables · first 100" : "Tables · " + schemas.size),
    list,
  );
  input.oninput();
}
$("reload-schema").onclick = loadCatalog;
const selectSQL = (name) => "SELECT * FROM " + name + " LIMIT 64";
function preview(name) {
  edit(selectSQL(name));
  $("query-form").requestSubmit(document.querySelector('button[value="query"]'));
}
function showSchema(name) {
  chosen = name;
  const data = schemas.get(name),
    target = $("schema");
  if (!data) {
    signal(target, "Metadata unavailable");
    return;
  }
  const { schema, indexes } = data;
  const top = group(
    el("h2", name),
    button("Copy name", () => copy(name), "copy"),
    button("Generate SELECT", () => edit(selectSQL(name)), "query"),
    button("Preview", () => preview(name), "play", "primary"),
  );
  top.classList.add("bar");
  target.replaceChildren(
    top,
    table(
      ["Column", "Type", "Nullable", "Primary key", "Unique"],
      schema.rows.map(([field, type, length, nullable, pk, unique]) => [
        field,
        length > 0 && /char/i.test(type) ? type + "(" + length + ")" : type,
        nullable ? "Allowed" : "Required",
        pk ? "Primary" : "—",
        unique ? "Unique" : "—",
      ]),
      (cell, v, i, row) => {
        if (!i)
          cell.replaceChildren(
            button(
              v,
              () =>
                details(
                  v,
                  Object.fromEntries(schema.columns.map((c, j) => [c, schema.rows[row.sectionRowIndex][j]])),
                  button("Copy column", () => copy(v), "copy"),
                ),
              schema.rows[row.sectionRowIndex][4] ? "key" : null,
              "ghost",
            ),
          );
      },
    ),
    el("h3", "Indexes"),
  );
  if (!indexes.rows.length) target.append(el("p", "No indexes"));
  for (const [index, col] of indexes.rows)
    target.append(
      button("Inspect " + index + " · " + col, () => navigate("engine", "tree", index), "tree", "line"),
    );
}
const sql = $("sql"),
  form = $("query-form"),
  results = $("results"),
  statusLine = $("query-status");

// Statements and responses are confined to this page's lifetime.
const sheets = [],
  recent = [];
let sheet,
  serial = 0,
  focusTarget,
  focusReturn,
  lastIndex;
function leaveFocus() {
  if (!focusTarget) return;
  focusTarget.classList.remove("expanded");
  const leaving = focusTarget;
  requestAnimationFrame(() => leaving.reframe?.());
  focusTarget.querySelector(".exit-focus")?.remove();
  focusTarget = null;
  focusReturn?.focus({ preventScroll: true });
}
function focusPanel(panel) {
  if (focusTarget) return leaveFocus();
  focusReturn = document.activeElement;
  focusTarget = panel;
  const exit = button("Exit focus", leaveFocus, "close", "exit-focus");
  panel.classList.add("expanded");
  panel.prepend(exit);
  exit.focus();
}
document.addEventListener(
  "keydown",
  (e) => {
    if (
      e.key === "Escape" &&
      !dialog.open &&
      !body.classList.contains("inspecting") &&
      !body.classList.contains("drawer")
    )
      leaveFocus();
  },
  true,
);
function density(compact) {
  body.classList.toggle("dense", compact);
  pref("density", compact ? "compact" : "comfortable");
}
density(pref("density") === "compact");
function newSheet(value = "") {
  const next = { label: "Query " + ++serial, text: value, pane: "Results", generation: 0 };
  sheets.push(next);
  switchSheet(next);
}
function switchSheet(next) {
  if (sheet) sheet.text = sql.value;
  sheet = next;
  closeInspector();
  sql.value = next.text;
  highlight();
  renderSheets();
  renderOutput();
}
function renderSheets() {
  const tabs = sheets.map((item) => {
    const b = button(item.label, () => {
      switchSheet(item);
      $("sheets").querySelector("[aria-pressed=true]").focus();
    });
    b.title = item.label;
    b.setAttribute("aria-pressed", item === sheet);
    return b;
  });
  const strip = el("div", undefined, "sheet-list");
  strip.append(...tabs);
  $("sheets").replaceChildren(
    strip,
    button("+ New", () => {
      newSheet();
      sql.focus();
    }),
    button("Rename", () => {
      const name = el("input");
      name.maxLength = 40;
      name.value = sheet.label;
      name.setAttribute("aria-label", "Query name");
      const save = button("Save", () => {
        if (name.value.trim()) {
          sheet.label = name.value.trim();
          dialog.close();
          renderSheets();
          $("sheets").querySelector("[aria-pressed=true]").focus();
        }
      });
      name.onkeydown = (e) => {
        if (e.key === "Enter") save.click();
      };
      modal("Rename query", name, save);
      name.select();
    }),
    button("Close tab", () => {
      const i = sheets.indexOf(sheet);
      sheet.generation++;
      sheets.splice(i, 1);
      if (sheets.length) switchSheet(sheets[Math.max(0, i - 1)]);
      else newSheet();
    }),
  );
  const active = strip.querySelector("[aria-pressed=true]");
  strip.scrollLeft = active.offsetLeft - strip.offsetLeft;
}
function openHistory() {
  const list = el("div", undefined, "history-list");
  for (const item of recent) {
    const b = button("", () => {
      dialog.close();
      newSheet(item.statement);
      sql.focus();
    });
    b.append(
      el("code", item.statement.slice(0, 140)),
      el("small", item.at + " · " + item.mode + " · " + item.report),
    );
    list.append(b);
  }
  if (!recent.length) signal(list, "No executions yet.");
  modal(
    "Query history",
    el(
      "p",
      "Last 30 completed requests in this browser tab. Reloading clears history. Select a statement to reopen it without running it.",
    ),
    list,
    button("Clear history", () => {
      recent.length = 0;
      dialog.close();
    }),
  );
}
function selectedRun() {
  return sheet.pane === "Results" ? sheet.rows : sheet.pane === "Execution plan" ? sheet.plan : sheet.message;
}
function updateStatus() {
  const run = selectedRun();
  statusLine.textContent = sheet.running
    ? "Running…"
    : run
      ? run.report + (run.statement === sql.value ? "" : " · earlier execution · editor changed")
      : "Ready";
}
function renderOutput() {
  $("outputs").replaceChildren(
    ...["Results", "Execution plan", "Messages"].map((name) => {
      const b = button(name, () => {
        closeInspector();
        sheet.pane = name;
        renderOutput();
      });
      b.setAttribute("aria-pressed", sheet.pane === name);
      return b;
    }),
  );
  updateStatus();
  const run = selectedRun();
  if (sheet.running) return signal(results, "Waiting for the SQL server…");
  if (!run)
    return signal(
      results,
      sheet.pane === "Results"
        ? "Run a SELECT statement to see results here."
        : sheet.pane === "Messages"
          ? "No messages yet."
          : "Use Explain or Explain analyze to inspect a plan.",
    );
  const { data, statement } = run;
  if (sheet.pane === "Messages") {
    signal(results, run.error || run.report, !!run.error);
    results.append(el("pre", statement, "source"));
    return;
  }
  if (sheet.pane === "Execution plan") return drawPlan(results, data.plan, statement);
  results.replaceChildren(
    group(
      el("small", "Preview limit · 64 rows"),
      button(
        "Copy rows",
        () => copy(data.rows.map((r) => r.map((v) => v ?? "NULL").join("\t")).join("\n")),
        "copy",
      ),
      button("CSV", () => exportGrid(data), "download"),
    ),
    resultGrid(data),
  );
  if (!data.rows.length) results.append(el("p", "No matching rows."));
  if (statement !== sql.value) results.prepend(el("pre", statement, "source"));
}
function edit(value) {
  if (current !== "query") navigate("query");
  sql.value = value;
  sql.focus();
  sql.setSelectionRange(value.length, value.length);
  sql.oninput();
}
function insert(value) {
  sql.setRangeText(value, sql.selectionStart, sql.selectionEnd, "end");
  sql.focus();
  sql.oninput();
}
const resize = $("resize");
resize.value = pref("height") || 230;
resize.oninput = () => {
  body.style.setProperty("--editor-height", resize.value + "px");
  pref("height", resize.value);
};
resize.oninput();
body.style.setProperty("--editor-font", (Number(pref("font")) || 15) + "px");
$("clear").onclick = () => edit("");
$("copy-sql").onclick = () => copy(sql.value);
function highlight() {
  const code = sql.value,
    cursor = sql.selectionStart,
    line = code.slice(0, cursor).split("\n").length;
  const pre = $("highlight"),
    nums = $("lines");
  pre.replaceChildren();
  nums.replaceChildren();
  const stack = [],
    pairs = new Map();
  const tokens = Array.from(
    code.matchAll(/'(?:''|[^'])*'|--[^\n]*|\b\w+\b|[()]|[^\w()]+?(?=[\w()'-]|$)|./gs),
  );
  for (const { 0: t, index } of tokens) {
    if (t === "(") stack.push(index);
    if (t === ")" && stack.length) {
      const a = stack.pop();
      pairs.set(a, index);
      pairs.set(index, a);
    }
  }
  const match = pairs.has(cursor) ? cursor : cursor - 1;
  for (const { 0: t, index } of tokens) {
    const style =
      /^(select|from|where|as|by|order|group|limit|and|or|on|join|having|asc|desc|distinct|null|is|not|in|offset)$/i.test(
        t,
      )
        ? "kw"
        : /^(sum|count|avg|max|min)$/i.test(t)
          ? "fn"
          : /^('|--|\d)/.test(t)
            ? "literal"
            : pairs.has(match) && [match, pairs.get(match)].includes(index)
              ? "match"
              : "";
    pre.append(el("span", t, style));
  }
  pre.append("\n");
  code.split("\n").forEach((_, i) => nums.append(el("div", i + 1, i + 1 === line ? "active" : "")));
  sql.onscroll();
}
sql.onscroll = () => {
  $("highlight").scrollTo(sql.scrollLeft, sql.scrollTop);
  $("lines").scrollTop = sql.scrollTop;
};
sql.oninput = () => {
  highlight();
  sheet.text = sql.value;
  updateStatus();
};
sql.onclick = sql.onkeyup = highlight;
sql.onkeydown = (e) => {
  if ((e.metaKey || e.ctrlKey) && e.key === "Enter") {
    e.preventDefault();
    form.requestSubmit(form.querySelector(".primary"));
  } else if (e.key === "Enter" && !e.shiftKey) {
    const pad = sql.value.slice(0, sql.selectionStart).split("\n").pop().match(/^\s*/)[0];
    if (pad) {
      e.preventDefault();
      insert("\n" + pad);
    }
  } else if (e.ctrlKey && e.code === "Space") {
    e.preventDefault();
    const list = el("div");
    for (const [n, d] of schemas)
      for (const field of [n, ...(d?.schema.rows.map((r) => n + "." + r[0]) || [])])
        list.append(
          button(
            field,
            () => {
              dialog.close();
              insert(field);
            },
            "table",
          ),
        );
    if (!list.childElementCount) signal(list, "No catalog suggestions.");
    modal("Insert identifier", list);
  }
};
function csvText(data) {
  return [data.columns, ...data.rows]
    .map((row) => row.map((v) => '"' + String(v ?? "").replaceAll('"', '""') + '"').join(","))
    .join("\r\n");
}
function exportGrid(data) {
  const link = el("a");
  link.href = URL.createObjectURL(new Blob([csvText(data)], { type: "text/csv" }));
  link.download = "stratadb-preview.csv";
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 1000);
}
function resultGrid(data) {
  const wrap = table(
    ["#", ...data.columns],
    data.rows.map((r, i) => [i + 1, ...r]),
    (cell, v, i) => {
      if (!i) return;
      cell.tabIndex = 0;
      cell.onclick = () => {
        wrap.querySelector(".selected")?.classList.remove("selected");
        cell.classList.add("selected");
        details(
          data.columns[i - 1],
          { Row: cell.parentNode.sectionRowIndex + 1, Value: v ?? "NULL", "Returned column": i },
          button("Copy value", () => copy(String(v ?? "NULL")), "copy"),
        );
      };
      cell.onkeydown = (e) => {
        if (e.key === "Enter") cell.click();
        if ((e.ctrlKey || e.metaKey) && e.key === "c") {
          e.preventDefault();
          copy(cell.textContent);
        }
      };
    },
  );
  wrap.classList.add("grid-results");
  wrap.querySelectorAll("th").forEach((h, i) => {
    if (!i) return;
    const label = button(
      h.textContent,
      () =>
        details(data.columns[i - 1], {
          Position: i,
          Rows: data.rows.length,
          "NULL in preview": data.rows.filter((r) => r[i - 1] === null).length,
        }),
      null,
      "ghost",
    );
    const grip = el("span", "", "grip");
    grip.onpointerdown = (e) => {
      const start = e.clientX,
        w = h.offsetWidth;
      grip.setPointerCapture(e.pointerId);
      grip.onpointermove = (ev) => (h.style.minWidth = Math.max(60, w + ev.clientX - start) + "px");
      grip.onlostpointercapture = () => (grip.onpointermove = null);
    };
    h.replaceChildren(label, grip);
  });
  return wrap;
}
form.onsubmit = async (e) => {
  e.preventDefault();
  if (!sql.value.trim()) return sql.focus();

  const tab = sheet,
    generation = ++tab.generation,
    statement = sql.value,
    mode = e.submitter?.value || "query",
    start = performance.now();
  tab.text = statement;
  tab.running = true;
  closeInspector();
  renderOutput();
  const run = { statement, mode, at: new Date().toLocaleString() };
  try {
    const data = await api("/api/query", { sql: statement, mode });
    run.data = data;
    run.report = data.plan
      ? "Plan ready" +
        (data.plan.actual?.emitted != null ? " · " + data.plan.actual.emitted + " emitted" : "")
      : data.truncated
        ? "First 64 rows · truncated"
        : data.rows.length + " rows";
  } catch (err) {
    run.error = err.message;
    run.report = "Query failed";
  }
  if (tab.generation !== generation) return;
  run.report += " · round trip " + Math.round(performance.now() - start) + " ms";
  recent.unshift({ statement, mode, at: run.at, report: (run.error ? "" : "Success · ") + run.report });
  recent.length = Math.min(30, recent.length);
  tab.running = false;
  tab.message = run;
  if (run.error) tab.pane = "Messages";
  else if (run.data.plan) {
    tab.plan = run;
    tab.pane = "Execution plan";
  } else {
    tab.rows = run;
    tab.pane = "Results";
  }
  if (tab === sheet) {
    renderOutput();
    if (current === "plans" && run.data?.plan) drawPlan($("plan"), run.data.plan, statement);
  }
};
newSheet();

// Native order is authoritative. Execution steps do not describe a join tree.
function canvas(content) {
  const shell = el("div", undefined, "canvas"),
    view = el("div", undefined, "viewport dots");
  view.tabIndex = 0;
  view.setAttribute("aria-label", "Scrollable diagram");
  const stage = el("div", undefined, "stage");
  stage.append(content);
  view.append(stage);

  const tree = content.classList.contains("tree-graph");
  let scale = 1;
  const level = el("small", "100%");
  function center() {
    const item = content.querySelector("[aria-pressed=true]") || content;
    const a = item.getBoundingClientRect(),
      b = view.getBoundingClientRect();
    view.scrollBy(
      a.left + a.width / 2 - b.left - view.clientWidth / 2,
      a.top + a.height / 2 - b.top - view.clientHeight / 2,
    );
  }
  function zoom(v) {
    scale = Math.max(0.01, Math.min(v, 2));
    stage.style.zoom = scale;
    level.textContent = Math.round(scale * 100) + "%";
    center();
  }
  function fit(initial = false) {
    if (!view.clientWidth) return;
    if (tree) content.limitBranches?.(initial ? view.clientWidth : Infinity);
    const factor = Math.min(
      (view.clientWidth - 6) / stage.offsetWidth,
      (view.clientHeight - 6) / stage.offsetHeight,
      1,
    );
    zoom(initial ? Math.max(tree ? 0.82 : 0.76, factor) : factor);
  }
  const controls = group(
    button("−", () => zoom(scale / 1.2)),
    level,
    button("+", () => zoom(scale * 1.2)),
    button("Fit", () => fit()),
    button("Center", center),
    button("Reset", () => fit(true)),
    button("Expand", () => {
      focusPanel(shell);
      requestAnimationFrame(() => fit(true));
    }),
  );
  for (const [i, label] of [
    [0, "Zoom out"],
    [2, "Zoom in"],
  ]) {
    controls.children[i].title = label;
    controls.children[i].setAttribute("aria-label", label);
  }
  const height = el("input");
  height.type = "range";
  height.min = 210;
  height.max = 850;
  height.value = tree ? 415 : 340;
  height.setAttribute("aria-label", "Canvas height");
  height.oninput = () => (view.style.height = height.value + "px");
  controls.prepend(height);
  view.onkeydown = (e) => {
    if (e.key === "+") zoom(scale * 1.2);
    if (e.key === "-") zoom(scale / 1.2);
  };
  shell.reframe = () => fit(true);
  shell.center = center;
  view.onpointerdown = (e) => {
    if (e.target.closest("button") || e.pointerType === "touch") return;
    view.setPointerCapture(e.pointerId);
    const x = e.clientX + view.scrollLeft,
      y = e.clientY + view.scrollTop;
    view.onpointermove = (ev) => view.scrollTo(x - ev.clientX, y - ev.clientY);
    view.onlostpointercapture = () => (view.onpointermove = null);
  };
  shell.append(controls, view);
  requestAnimationFrame(shell.reframe);
  return shell;
}
// Keep one observer for the live workspace rather than retaining detached diagrams.
const layoutObserver = new ResizeObserver(([entry]) => {
  if (previousWidth === entry.contentRect.width) return;
  previousWidth = entry.contentRect.width;
  for (const graph of document.querySelectorAll(".canvas")) if (graph.clientWidth) graph.reframe();
});
let previousWidth;
const mainLayout = document.querySelector("main");
layoutObserver.observe(mainLayout);
function drawPlan(target, plan, statement) {
  const metrics = el("div", undefined, "stats");
  for (const [name, v] of Object.entries({
    "Estimated rows": plan.estimated_access_rows,
    Cost: plan.estimated_cost,
    "Rows scanned": plan.actual?.scanned,
    "Rows emitted": plan.actual?.emitted,
    "Native elapsed µs": plan.actual?.elapsed_microseconds,
    "Peak bytes": plan.actual?.memory_bytes,
  })) {
    if (v != null) {
      const part = el("div", name);
      part.append(el("strong", v));
      metrics.append(part);
    }
  }
  const flow = el("ol", undefined, "operator-flow"),
    info = el("div", undefined, "operator-details");
  plan.steps.forEach((step, i) => {
    const item = el("li"),
      op = button("", () => {
        flow.querySelectorAll("button").forEach((other, j) => {
          other.setAttribute("aria-pressed", i === j);
          other.classList.toggle("linked", Math.abs(i - j) === 1);
        });
        const props = { ...step };
        if (!i)
          Object.assign(props, {
            Index: plan.index,
            Range: plan.range,
            estimated_table_rows: plan.estimated_table_rows,
          });
        info.replaceChildren(
          el("strong", step.operation),
          button("Properties", () => details("Operator", props), "panel"),
        );
        details("Operator", props);
      });
    op.append(el("small", "STEP " + (i + 1)), el("strong", step.operation.replaceAll("_", " ")));
    if (step.relation) op.append(el("code", step.relation));
    if (step.output_rows != null) op.append(el("span", step.output_rows + " rows out"));
    op.dataset.operation = step.operation;
    op.className = /join/.test(step.operation)
      ? "violet"
      : /scan|index/.test(step.operation)
        ? "blue"
        : "teal";
    item.append(op);
    flow.append(item);
  });
  const graph = canvas(flow),
    raw = el("pre", JSON.stringify(plan, null, 2), "raw");
  raw.hidden = true;
  const switcher = button("Plan JSON", () => {
    graph.hidden = !graph.hidden;
    raw.hidden = !graph.hidden;
    switcher.textContent = graph.hidden ? "Diagram" : "Plan JSON";
    info.hidden = graph.hidden;
  });
  target.replaceChildren(
    group(
      el("strong", "Execution order"),
      switcher,
      button("Copy SQL", () => copy(statement), "copy"),
    ),
    metrics,
    graph,
    raw,
    info,
  );
  if (target === $("plan") || statement !== sql.value) target.prepend(el("pre", statement, "source"));
  if (statement !== sql.value) target.prepend(el("p", "Earlier execution · editor changed"));
  const first = flow.querySelector("button");
  if (first) {
    first.setAttribute("aria-pressed", "true");
    info.append(
      el("strong", plan.steps[0].operation),
      button("Properties", () => first.click(), "panel"),
    );
  }
}
function chooseKind(kind, index = "", offset = 0) {
  navigate(
    Object.keys(kinds).find((n) => kinds[n].includes(kind)),
    kind,
    index,
    offset,
  );
}
const output = $("engine-data"),
  indexField = $("engine-index");
function pageButton(id) {
  return button(
    "Open page " + id,
    () => {
      focusPage = id;
      chooseKind("pages", "", Math.floor(id / 32) * 32);
    },
    "layers",
  );
}
let focusPage;
function treeGraph(rows, index, select) {
  const diagram = el("div", undefined, "tree-graph engine-grid"),
    byPage = new Map(rows.map((r) => [r.page, r]));
  const visible = new Set();
  function branch(row) {
    visible.add(row.page);
    const box = el("div", undefined, "branch");
    const keys = row.keys ? row.keys.split(", ") : [];
    const node = button("", () => select(row, node), null, row.leaf ? "teal" : row.depth ? "violet" : "blue");
    node.append(
      el("small", row.leaf ? "Leaf" : row.depth ? "Branch" : "Root"),
      el("strong", "Page " + row.page),
      el("code", keys.length ? keys[0] + " … " + keys.at(-1) : "Empty"),
      el("small", "Depth " + row.depth + (row.next_leaf != null ? " → " + row.next_leaf : "")),
    );
    node.dataset.page = row.page;
    const ids = row.children ? row.children.split(", ") : [];
    const outside = ids.filter((n) => !byPage.has(Number(n))).length;
    if (ids.length)
      node.append(el("small", ids.length + " children" + (outside ? " · " + outside + " outside view" : "")));
    if (row.next_leaf != null)
      node.lastElementChild.textContent = "Depth " + row.depth + " · Next leaf → " + row.next_leaf;
    box.append(node);
    const children = el("div", undefined, "children");
    for (const n of (row.children || "").split(", ")) {
      const child = byPage.get(Number(n));
      if (n && child && !visible.has(child.page)) children.append(branch(child));
    }
    if (children.childElementCount) box.append(children);
    return box;
  }
  for (const r of rows) if (!visible.has(r.page)) diagram.append(branch(r));
  // Frame a readable group of returned children. Fit reveals the entire metadata window.
  const siblings = [...diagram.querySelectorAll(".children")];
  diagram.limitBranches = (width) => {
    const capacity = Math.max(1, Math.floor((width - 44) / 168));
    let hidden = 0;
    for (const group of siblings) {
      const entries = Array.from(group.children);
      const item = entries.findIndex((b) => b.querySelector("[aria-pressed=true]"));
      const first = Math.max(0, Math.min(item - Math.floor(capacity / 2), entries.length - capacity));
      entries.forEach((branch, i) => {
        branch.hidden = i < first || i >= first + capacity;
        branch.classList.toggle("first-edge", i === first);
        branch.classList.toggle("last-edge", i === first + capacity - 1 || i === entries.length - 1);
        if (branch.hidden) hidden++;
      });
    }
    graph.querySelector(".coverage").textContent =
      rows.length + " pages returned" + (hidden ? " · Fit shows all" : "");
  };
  const graph = canvas(diagram);
  graph.querySelector(".actions").prepend(el("small", "", "coverage"));
  const map = el("div", undefined, "node-map");
  map.setAttribute("role", "group");
  map.setAttribute("aria-label", "Returned pages in native order");
  for (const r of rows) {
    const tile = diagram.querySelector('[data-page="' + r.page + '"]');
    const jump = button(String(r.page), () => {
      tile.click();
      graph.reframe();
      if (!compact.matches) graph.querySelector(".viewport").focus({ preventScroll: true });
      graph.center();
    });
    jump.title = (r.leaf ? "Leaf" : r.depth ? "Branch" : "Root") + " · Page " + r.page;
    jump.className = r.leaf ? "teal" : r.depth ? "violet" : "blue";
    map.append(jump);
  }
  graph.append(map);
  return graph;
}
function inspectTiles(view, rows, index) {
  const grid = el("div", undefined, "engine-grid " + view),
    detail = el("div", undefined, "engine-detail"),
    actions = group();
  let selected;
  function select(r, tile) {
    selected?.setAttribute("aria-pressed", "false");
    selected = tile;
    tile.setAttribute("aria-pressed", "true");
    actions.replaceChildren();
    detail.replaceChildren();
    const show = () =>
      details(
        view === "frames" ? "Frame " + r.frame : "Page " + r.page,
        view === "tree" ? { type: r.leaf ? "Leaf" : r.depth ? "Internal" : "Root", ...r } : r,
        ...(view !== "pages" && r.page != null ? [pageButton(r.page)] : []),
      );
    if (view === "tree") {
      const name = index.split("/")[0];
      lastIndex = name;
      const trail = group(button("Root · " + name, () => chooseKind("tree", name)));
      trail.classList.add("trail");
      let path = name;
      for (const part of r.path.split("/").filter(Boolean)) {
        path += "/" + part;
        const target = path;
        trail.append(button("› Child " + (Number(part) + 1), () => chooseKind("tree", target)));
      }
      trail.append(el("small", "Page " + r.page));
      if (index !== name || inspectOffset)
        trail.append(button("Return to root", () => chooseKind("tree", name)));
      if (r.path && name + r.path !== index)
        trail.append(button("Focus subtree", () => chooseKind("tree", name + r.path)));
      const ids = r.children ? r.children.split(", ") : [];
      if (ids.length) {
        const choice = el("select");
        choice.setAttribute("aria-label", "Child page");
        ids.forEach((n, i) =>
          choice.add(
            new Option(
              "Page " + n + (rows.some((v) => v.page === Number(n)) ? "" : " · outside view"),
              String(i),
            ),
          ),
        );
        trail.append(
          choice,
          button("Open child", () => chooseKind("tree", name + r.path + "/" + choice.value), "right"),
        );
      }
      graphic.querySelector(".trail")?.remove();
      graphic.prepend(trail);
      graphic
        .querySelectorAll(".node-map button")
        .forEach((b) => b.setAttribute("aria-pressed", b.textContent === String(r.page)));
      if (tile.isConnected) requestAnimationFrame(() => graphic.center());
      detail.append(
        el("strong", "Page " + r.page + " · " + r.occupancy + " / " + r.capacity + " keys"),
        pageButton(r.page),
      );
    } else if (view === "pages") {
      detail.append(el("strong", "Page " + r.page + " · " + r.type));
      if (r.type === "heap") {
        actions.append(button("Inspect slots", () => chooseKind("slots", String(r.page)), "layers"));
        const bar = el("div", undefined, "bytes"),
          legend = el("div", undefined, "byte-key");
        let start = 0;
        for (const [label, length] of [
          ["Header", 32],
          ["Directory", r.free_start - 32],
          ["Free", r.free_end - r.free_start],
          ["Payload region", 4096 - r.free_end],
        ]) {
          const seg = el("span");
          seg.style.width = (100 * length) / 4096 + "%";
          seg.title = label + " · " + length + " bytes";
          bar.append(seg);
          const part = el("div", label);
          part.append(
            el("strong", length + " B · " + ((100 * length) / 4096).toFixed(1) + "%"),
            el("small", "[" + start + ", " + (start + length) + ")"),
          );
          legend.append(part);
          start += length;
        }
        detail.append(
          bar,
          legend,
          el(
            "small",
            "Header 0–31 · Directory from 32 · Free [" +
              r.free_start +
              ", " +
              r.free_end +
              ") · Payload region to 4096 · " +
              r.live +
              " live slots",
          ),
        );
      }
    } else
      detail.append(
        el(
          "strong",
          "Frame " +
            r.frame +
            " · " +
            (r.page == null ? "Empty" : "Page " + r.page) +
            " · " +
            r.pins +
            " pins",
        ),
      );
    detail.append(button("Properties", show, "panel"));
    if (tile.isConnected) show();
  }
  let graphic;
  if (view === "tree") {
    graphic = treeGraph(rows, index, select);
    graphic.querySelector(".branch button").click();
  } else {
    for (const r of rows) {
      const frame = view === "frames",
        title = frame ? "Frame " + r.frame : "Page " + r.page;
      const label = frame ? (r.page == null ? "Empty" : "Page " + r.page) : r.type.replaceAll("_", " ");
      const tile = button("", () => select(r, tile));
      tile.append(el("strong", title), el("code", label));
      if (frame) {
        const tags = [
          r.pins && "Pinned",
          r.dirty && "Dirty",
          r.referenced && "Referenced",
          r.evictable && "Eligible",
        ].filter(Boolean);
        tile.append(el("small", tags.join(" · ")));
        tile.className = r.pins ? "amber" : r.dirty ? "violet" : r.evictable ? "teal" : "";
      } else tile.className = r.type === "heap" ? "blue" : r.type.startsWith("index") ? "violet" : "";
      grid.append(tile);
    }
    const choice = view === "pages" ? rows.findIndex((r) => r.page === focusPage) : -1;
    grid.children[Math.max(0, choice)].click();
    focusPage = undefined;
    graphic = grid;
  }
  if (view === "frames") {
    const states = {
      All: () => true,
      Empty: (r) => r.page == null,
      Resident: (r) => r.page != null,
      Pinned: (r) => r.pins > 0,
      Dirty: (r) => r.dirty,
      Referenced: (r) => r.referenced,
      Eligible: (r) => r.evictable,
    };
    const search = el("input");
    search.type = "search";
    search.placeholder = "Frame or page ID";
    search.setAttribute("aria-label", search.placeholder);
    const filters = group(search),
      summary = el("small");
    filters.classList.add("filters");
    let state = "All";
    function apply() {
      const q = search.value.trim();
      let count = 0;
      rows.forEach((r, i) => {
        const match = states[state](r) && (!q || [r.frame, r.page].some((v) => v != null && String(v) === q));
        grid.children[i].hidden = !match;
        if (match) count++;
      });
      summary.textContent = count + " of " + rows.length + " frames in this window · states overlap";
      filters
        .querySelectorAll("button")
        .forEach((b) => b.setAttribute("aria-pressed", state === b.dataset.state));
      if (selected?.hidden || !selected) {
        closeInspector();
        detail.replaceChildren();
        selected?.setAttribute("aria-pressed", "false");
        selected = null;
        signal(detail, count ? "Choose a matching frame." : "No matching frames.");
      }
    }
    for (const [label, test] of Object.entries(states)) {
      const b = button(label + " " + rows.filter(test).length, () => {
        state = label;
        apply();
      });
      b.dataset.state = label;
      filters.append(b);
    }
    filters.append(summary);
    search.oninput = apply;
    apply();
    output.append(filters);
  }
  output.append(graphic, detail, actions);
}
async function inspectEngine(offset = 0) {
  const id = ++inspectionRequest,
    view = activeKind,
    named = ["tree", "slots"].includes(view),
    index = named ? indexField.value.trim() : "";
  closeInspector();
  $("tabs").replaceChildren(
    ...kinds[current].map((k) => {
      const b = button(labels[k], () => chooseKind(k));
      b.setAttribute("aria-pressed", view === k);
      return b;
    }),
  );
  const selectedTab = $("tabs").querySelector("[aria-pressed=true]");
  if (selectedTab) $("tabs").scrollLeft = selectedTab.offsetLeft - $("tabs").offsetLeft - 10;
  $("engine-index-label").hidden = !named;
  $("engine-label").textContent = view === "tree" ? "Index / child path" : "Heap page ID";
  if (view === "tree") {
    $("indexes").replaceChildren(...indexNames().map((n) => new Option(n, n)));
    indexField.setAttribute("list", "indexes");
  } else indexField.removeAttribute("list");
  indexField.placeholder = view === "tree" ? "Name from explorer" : "Page number";
  $("engine-pager").hidden = true;
  if (named && !index) {
    signal(
      output,
      view === "tree" ? "Enter an index from Database explorer." : "Select a heap page or enter its ID.",
    );
    return;
  }
  signal(output, "Reading native metadata…");
  try {
    const [rows, scheduler] = await Promise.all([
      inspect(view, index, offset),
      current === "transactions" ? optional(inspect("scheduler")) : null,
    ]);
    if (id !== inspectionRequest) return;
    inspectOffset = offset;
    output.replaceChildren();
    if (scheduler?.length) {
      const s = scheduler[0];
      output.append(
        group(
          el("b", s.readers + " readers"),
          el("span", "Writer " + (s.writer ? "active" : "idle")),
          el("span", s.waiting + " waiting"),
          el("span", s.admissions + " admissions"),
        ),
      );
    }
    if (!rows.length)
      output.append(
        el(
          "p",
          !offset && view === "recovery"
            ? "No committed redo was replayed at startup."
            : "No entries at this offset.",
        ),
      );
    else {
      if (rows[0].truncated)
        output.append(el("p", "Truncated to 256 nodes. Select a branch to open a child."));
      if (["pages", "tree", "frames"].includes(view)) inspectTiles(view, rows, index);
      if (["redo", "transactions", "recovery", "sessions"].includes(view)) {
        output.append(
          group(
            el("strong", labels[view]),
            el(
              "small",
              rows.length +
                " in view" +
                (rows[0].sequence != null
                  ? " · sequence " + rows[0].sequence + " → " + rows.at(-1).sequence
                  : ""),
            ),
          ),
        );
        const events = el("div", undefined, "timeline");
        for (const r of rows) {
          const name = r.event || r.state || r.status || "Startup replay";
          const b = button(name.replaceAll("_", " "), () => details(name, r), "pulse", "line");
          b.dataset.stage = name;
          b.addEventListener("click", () =>
            events
              .querySelectorAll("button")
              .forEach((other) => other.setAttribute("aria-pressed", other === b)),
          );
          const meta =
            r.sequence != null ? "#" + r.sequence : r.session != null ? "Session " + r.session : "Startup";
          b.append(
            el(
              "small",
              meta +
                " · " +
                (r.elapsed_ms != null
                  ? r.elapsed_ms + " ms"
                  : r.monotonic_ms != null
                    ? r.monotonic_ms + " ms (monotonic)"
                    : r.mode || "Details"),
            ),
          );
          if (view === "sessions" && r.queue_position != null)
            b.append(el("small", r.mode + " · queue " + r.queue_position + " · " + r.wait_ms + " ms waited"));
          events.append(b);
        }
        output.append(events);
      }
      const columns = Object.keys(rows[0]);
      output.append(
        table(
          columns,
          rows.map((r) => columns.map((c) => r[c])),
        ),
      );
    }
    $("engine-pager").hidden = !offset && rows.length < 32;
    $("engine-prev").disabled = !offset;
    $("engine-next").disabled = rows.length < 32 || (view === "tree" && !rows[0]?.has_more);
    $("engine-position").textContent = "Offset " + offset;
  } catch (e) {
    if (id === inspectionRequest) signal(output, e.message, true);
  }
}
$("inspect-form").onsubmit = (e) => {
  e.preventDefault();
  inspectEngine();
};
$("engine-prev").onclick = () => inspectEngine(Math.max(0, inspectOffset - 32));
$("engine-next").onclick = () => inspectEngine(inspectOffset + 32);

function replicaDetails(s, port) {
  const { replica, peers, snapshot, ...state } = s;
  const props = { port, ...replica, ...state };
  if (s.role === "leader") {
    for (const peer of peers) {
      if (peer.node_id === replica.node_id) continue;
      const key = "Peer " + peer.node_id;
      props[key + " next / match"] = peer.next_index + " / " + peer.match_index;
      // Compare positions from one leader sample, never from separate polls.
      if (
        Number.isSafeInteger(s.last_log_index) &&
        Number.isSafeInteger(peer.match_index) &&
        s.last_log_index >= peer.match_index
      )
        props[key + " entries behind (last acknowledged)"] = s.last_log_index - peer.match_index;
    }
  }
  if (snapshot) {
    const { sending, ...fields } = snapshot;
    for (const [field, value] of Object.entries(fields)) props["Snapshot " + field] = value;
    for (const tx of sending)
      if (tx.total) props["Peer " + tx.peer + " bytes acknowledged"] = tx.acknowledged + " / " + tx.total;
  } else props.Snapshot = "Unavailable";
  return props;
}
let staleTimer;
async function cluster() {
  const id = ++clusterRequest,
    target = $("nodes"),
    choices = $("replica-port"),
    old = choices.value;
  clearTimeout(staleTimer);
  closeInspector();
  $("replicated").hidden = true;
  signal(target, "Refreshing replica roles…");
  try {
    const { nodes } = await api("/api/cluster");
    if (id !== clusterRequest) return;
    choices.replaceChildren();
    target.replaceChildren();
    if (!nodes.length) {
      signal(target, "No replica endpoints configured. The warehouse demo runs standalone.");
      const a = el("a", "Open replica setup instructions ↗");
      a.href = "https://github.com/avaiyadharm/StrataDB/blob/main/docs/DEMONSTRATION.md";
      target.append(a);
      return;
    }
    const stamp = el("small", "Observed " + time() + " · refresh for current state");
    staleTimer = setTimeout(() => (stamp.textContent = "Stale snapshot · refresh to check roles"), 15000);
    const graph = el("div", undefined, "topology dots"),
      rows = [];
    const leaders = nodes.filter((n) => n.status?.role === "leader");
    for (const { status: s, port, error } of nodes) {
      const r = s?.replica,
        snap = s?.snapshot;
      const name = r ? "Node " + r.node_id : "Port " + port;
      const card = button(
        "",
        () => details(name, s ? replicaDetails(s, port) : { port, error }),
        "cluster",
        "node " + (s?.role || "offline"),
      );
      card.append(el("strong", name), el("b", s?.role || "Unavailable"));
      if (r) {
        choices.add(new Option(name, port));
        card.append(el("small", "Term " + r.term + " · Applied " + r.index));
        if (
          leaders.length === 1 &&
          s.role === "follower" &&
          r.leader_id === leaders[0].status.replica.node_id &&
          r.term === leaders[0].status.replica.term
        )
          card.classList.add("peer");
        rows.push([
          name,
          s.role,
          r.term,
          s.commit_index,
          r.index,
          s.last_log_index,
          snap?.index ?? "Unavailable",
          snap?.retained ?? "—",
          snap?.expected ? snap.received + "/" + snap.expected : "—",
        ]);
      }
      card.addEventListener("click", () =>
        graph.querySelectorAll(".node").forEach((node) => node.setAttribute("aria-pressed", node === card)),
      );
      graph.append(card);
    }
    if (nodes.some((n) => String(n.port) === old && n.status)) choices.value = old;
    target.append(
      group(stamp, el("small", choices.length + " / " + nodes.length + " responding")),
      graph,
      table(
        [
          "Node",
          "Role",
          "Term",
          "Commit",
          "Applied",
          "Last log",
          "Snapshot index",
          "Retained",
          "Receiving bytes",
        ],
        rows,
      ),
    );
    $("replicated").hidden = !choices.length;
  } catch (e) {
    if (id === clusterRequest) signal(target, e.message, true);
  }
}

byId("replica-source").addEventListener("change", (event) => {
  const sql = event.target.value === "sql";
  byId("replica-table-field").hidden = sql;
  byId("replica-table").disabled = sql;
  byId("replica-sql-field").hidden = !sql;
  byId("replica-sql").disabled = !sql;
  byId("replica-sql").required = sql;
});
let readRequest = 0;
byId("replica-form").addEventListener("submit", async (event) => {
  event.preventDefault();
  const target = byId("replica-rows"),
    id = ++readRequest;
  signal(target, "Reading replica…");
  const port = Number(byId("replica-port").value);
  const consistency = byId("consistency").value;
  try {
    const data =
      byId("replica-source").value === "sql"
        ? await api("/api/replica/sql", { port, consistency, sql: byId("replica-sql").value })
        : await api(
            `/api/replica/rows?${new URLSearchParams({ port, consistency, table: byId("replica-table").value })}`,
          );
    if (id !== readRequest) return;
    const mode = data.consistency === "quorum" ? "Quorum confirmed" : "Local · may be stale";
    target.replaceChildren(
      element(
        "p",
        `${mode} · node ${data.replica.node_id} · term ${data.replica.term} · applied ${data.replica.index}${data.truncated ? " · preview truncated" : ""}`,
      ),
      table(data.columns ?? ["id", "value"], data.rows),
    );
  } catch (error) {
    if (id === readRequest) signal(target, error.message, true);
  }
});

presets();
highlight();
navigate("overview");
