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
  inspectOffset = 0,
  lastPlan,
  lastSQL;
const dialog = $("dialog"),
  nativeKind = $("engine-kind");
function closeInspector() {
  $("inspector").hidden = true;
  body.classList.remove("inspecting");
}
$("close").onclick = closeInspector;
function details(name, data, ...extras) {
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
}
function navigate(name, kind, index = "", offset = 0) {
  if (["tree", "frames"].includes(name)) {
    kind = name;
    name = "engine";
  }
  const [title, description] = modes[name];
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
    tools.append(
      button(
        "Explorer",
        () => {
          $("side-schema").hidden = !$("side-schema").hidden;
        },
        "panel",
      ),
    );
    if (!catalogLoaded) loadCatalog();
  }
  if (name === "catalog") {
    tools.append(refresh(loadCatalog), open);
    loadCatalog();
  }
  if (name === "plans") {
    tools.append(open);
    if (lastPlan) drawPlan($("plan"), lastPlan);
    else signal($("plan"), "Choose Explain or Explain analyze in SQL workspace to load a plan.");
  }
  if (kinds[name]) {
    nativeKind.value = kind || kinds[name][0];
    $("engine-index").value = index ?? "";
    if (nativeKind.value === "tree" && index === "") $("engine-index").value = indexNames()[0] || "";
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
if (matchMedia("(max-width:720px)").matches) $("side-schema").hidden = true;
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
    table(schema.columns, schema.rows, (cell, v, i, row) => {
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
    }),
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
let requestID = 0,
  displayed,
  report;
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
  if (displayed !== undefined)
    statusLine.textContent = report + (displayed === sql.value ? "" : " · editor changed");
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
function exportGrid(data) {
  const csv = [data.columns, ...data.rows]
    .map((row) => row.map((v) => '"' + String(v ?? "").replaceAll('"', '""') + '"').join(","))
    .join("\r\n");
  const link = el("a");
  link.href = URL.createObjectURL(new Blob([csv], { type: "text/csv" }));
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
  const id = ++requestID,
    statement = sql.value,
    start = performance.now(),
    mode = e.submitter?.value || "query";
  closeInspector();
  statusLine.textContent = "Running";
  signal(results, "Waiting for the SQL server…");
  displayed = undefined;
  try {
    const data = await api("/api/query", { sql: statement, mode });
    if (id !== requestID) return;
    if (data.plan) {
      lastSQL = statement;
      lastPlan = data.plan;
      drawPlan(results, lastPlan);
      statusLine.textContent = "Execution plan";
    } else {
      const tools = group(
        el("small", "Preview limit · 64 rows"),
        button(
          "Copy rows",
          () => copy(data.rows.map((r) => r.map((v) => v ?? "NULL").join("\t")).join("\n")),
          "copy",
        ),
        button("CSV", () => exportGrid(data), "download"),
      );
      results.replaceChildren(tools, resultGrid(data));
      if (!data.rows.length) results.append(el("p", "No matching rows."));
      statusLine.textContent = data.truncated ? "First 64 rows · truncated" : data.rows.length + " rows";
    }
  } catch (err) {
    if (id === requestID) {
      statusLine.textContent = "Query failed";
      signal(results, err.message, true);
    }
  }
  if (id === requestID) {
    displayed = statement;
    report = statusLine.textContent + " · round trip " + Math.round(performance.now() - start) + " ms";
    statusLine.textContent = report + (sql.value === statement ? "" : " · editor changed");
  }
};

// Native order is authoritative. Execution steps do not describe a join tree.
function canvas(content) {
  const shell = el("div", undefined, "canvas"),
    view = el("div", undefined, "viewport dots");
  view.tabIndex = 0;
  view.setAttribute("aria-label", "Scrollable diagram");
  const stage = el("div", undefined, "stage");
  stage.append(content);
  view.append(stage);
  let scale = 1;
  function zoom(v) {
    scale = Math.max(0.01, Math.min(v, 2));
    stage.style.zoom = scale;
  }
  const controls = group(
    button("−", () => zoom(scale / 1.25)),
    button("+", () => zoom(scale * 1.25)),
    button("Fit", () => zoom(Math.min(1, (view.clientWidth - 8) / stage.offsetWidth))),
    button("100%", () => zoom(1)),
  );
  controls.children[0].title = "Zoom out";
  controls.children[1].title = "Zoom in";
  view.onpointerdown = (e) => {
    if (e.target.closest("button") || e.pointerType === "touch") return;
    view.setPointerCapture(e.pointerId);
    const x = e.clientX + view.scrollLeft,
      y = e.clientY + view.scrollTop;
    view.onpointermove = (ev) => view.scrollTo(x - ev.clientX, y - ev.clientY);
    view.onlostpointercapture = () => (view.onpointermove = null);
  };
  shell.append(controls, view);
  requestAnimationFrame(() => {
    if (!view.clientWidth) return;
    if (content.classList.contains("tree-graph")) view.scrollLeft = (view.scrollWidth - view.clientWidth) / 2;
    else if (view.clientWidth >= 600) controls.children[2].click();
  });
  return shell;
}
function drawPlan(target, plan) {
  const metrics = el("div", undefined, "stats");
  for (const [name, v] of Object.entries({
    "Estimated rows": plan.estimated_access_rows,
    Cost: plan.estimated_cost,
    "Rows scanned": plan.actual?.scanned,
    "Rows emitted": plan.actual?.emitted,
    "Elapsed µs": plan.actual?.elapsed_microseconds,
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
      button("Copy SQL", () => copy(lastSQL), "copy"),
    ),
    metrics,
    graph,
    raw,
    info,
  );
  if (target === $("plan")) target.prepend(el("pre", lastSQL, "source"));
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
  return canvas(diagram);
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
        r,
        ...(view !== "pages" && r.page != null ? [pageButton(r.page)] : []),
      );
    if (view === "tree") {
      const name = index.split("/")[0];
      if (name !== index) actions.append(button("Return to root", () => chooseKind("tree", name)));
      if (r.children)
        r.children
          .split(", ")
          .forEach((n, i) =>
            actions.append(button("Child " + n, () => chooseKind("tree", name + r.path + "/" + i))),
          );
      detail.append(
        el("strong", "Page " + r.page + " · " + r.occupancy + " / " + r.capacity + " keys"),
        pageButton(r.page),
      );
    } else if (view === "pages") {
      detail.append(el("strong", "Page " + r.page + " · " + r.type));
      if (r.type === "heap") {
        actions.append(button("Inspect slots", () => chooseKind("slots", String(r.page)), "layers"));
        const bar = el("div", undefined, "bytes");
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
        }
        detail.append(
          bar,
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
      const label = frame ? (r.page == null ? "Empty" : "Page " + r.page) : r.type;
      const tile = button("", () => select(r, tile));
      tile.append(el("strong", title), el("code", label));
      if (frame) {
        const tags = [r.pins && "Pinned", r.dirty && "Dirty", r.evictable && "Eligible"].filter(Boolean);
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
  output.append(graphic, detail, actions);
}
async function inspectEngine(offset = 0) {
  const id = ++inspectionRequest,
    view = nativeKind.value,
    named = ["tree", "slots"].includes(view),
    index = named ? indexField.value.trim() : "";
  closeInspector();
  $("tabs").replaceChildren(
    ...kinds[current].map((k) => {
      const b = button(Array.from(nativeKind.options).find((o) => o.value === k).textContent, () =>
        chooseKind(k),
      );
      b.setAttribute("aria-pressed", view === k);
      return b;
    }),
  );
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
          "Writer " + (s.writer ? "active" : "idle"),
          s.waiting + " waiting",
          s.admissions + " admissions",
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
        const events = el("div", undefined, "timeline");
        for (const r of rows) {
          const name = r.event || r.state || r.status || "Startup replay";
          const b = button(name.replaceAll("_", " "), () => details(name, r), "pulse", "line");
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
nativeKind.onchange = () => {
  const v = nativeKind.value;
  chooseKind(v, null);
};
$("engine-prev").onclick = () => inspectEngine(Math.max(0, inspectOffset - 32));
$("engine-next").onclick = () => inspectEngine(inspectOffset + 32);

function replicaDetails(s, port) {
  const { replica, peers, snapshot, ...state } = s;
  const props = { port, ...replica, ...state };
  if (s.role === "leader") {
    for (const peer of peers) {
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
      graph.append(card);
    }
    if (nodes.some((n) => String(n.port) === old && n.status)) choices.value = old;
    target.append(
      group(stamp, button("Refresh roles", cluster, "refresh")),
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
