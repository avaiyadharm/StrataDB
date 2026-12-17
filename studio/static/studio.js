"use strict";
const byId = id => document.getElementById(id);

function element(tag, value, className) {
  const node = document.createElement(tag);
  if (value !== undefined) node.textContent = value;
  if (className) node.className = className;
  return node;
}

async function api(path, body) {
  const options = body === undefined ? {} : {
    method: "POST", headers: {"Content-Type": "application/json"}, body: JSON.stringify(body)
  };
  const response = await fetch(path, options);
  const payload = await response.json();
  if (!response.ok) throw new Error(payload.code ? `${payload.code} · ${payload.error}` : payload.error);
  return payload;
}

function table(columns, rows) {
  const output = element("table");
  const header = output.createTHead().insertRow();
  columns.forEach(column => header.append(element("th", column)));
  const body = output.createTBody();
  rows.forEach(row => {
    const record = body.insertRow();
    row.forEach(value => record.append(element("td", value === null ? "NULL" : String(value))));
  });
  return output;
}

function signal(target, message, failed = false) {
  target.replaceChildren(element("p", message, failed ? "error" : "subtle"));
}

const sql = byId("sql");
const samples = byId("samples");
api("/api/samples").then(({queries}) => {
  if (!Object.keys(queries).length) return;
  samples.add(new Option("Load a demo query…", ""));
  for (const [name, statement] of Object.entries(queries)) samples.add(new Option(name, statement));
  samples.hidden = false;
  samples.onchange = () => {
    if (!samples.value) return;
    sql.value = samples.value;
    samples.selectedIndex = 0;
    byId("query-status").textContent = "Ready";
    signal(byId("results"), "Run this statement to view results.");
    sql.focus();
  };
}).catch(() => { samples.hidden = true; });
const queryForm = byId("query-form");
queryForm.addEventListener("submit", async event => {
  event.preventDefault();
  const status = byId("query-status");
  const target = byId("results");
  if (!sql.value.trim()) { sql.focus(); return; }
  const buttons = queryForm.querySelectorAll("button");
  buttons.forEach(button => { button.disabled = true; });
  const started = performance.now();
  status.textContent = "Running";
  signal(target, "Waiting for the SQL server…");
  try {
    const data = await api("/api/query", {sql: sql.value, mode: event.submitter.value});
    if (data.plan) {
      target.replaceChildren(executionPlan(data.plan));
      status.textContent = "Execution plan";
    } else {
      target.replaceChildren(table(data.columns, data.rows));
      if (!data.rows.length) target.append(element("p", "No matching rows.", "subtle"));
      status.textContent = data.truncated ? `First ${data.rows.length} rows` : `${data.rows.length} ${data.rows.length === 1 ? "row" : "rows"}`;
    }
  } catch (error) {
    status.textContent = "Query failed";
    signal(target, error.message, true);
  } finally {
    status.textContent += " · round trip " + Math.round(performance.now() - started) + " ms";
    buttons.forEach(button => { button.disabled = false; });
  }
});
sql.addEventListener("keydown", event => {
  if (event.key === "Enter" && (event.metaKey || event.ctrlKey)) {
    event.preventDefault();
    const run = queryForm.querySelector(".primary");
    if (!run.disabled) queryForm.requestSubmit(run);
  }
});

async function schema(name) {
  byId("schema-name").textContent = name;
  const target = byId("schema");
  signal(target, "Loading schema…");
  try {
    const {schema: fields, indexes} = await api(`/api/catalog?table=${encodeURIComponent(name)}`);
    if (byId("schema-name").textContent !== name) return;
    target.replaceChildren(table(fields.columns, fields.rows), element("h3", "Indexes"));
    if (indexes.rows.length) {
      target.append(table(indexes.columns, indexes.rows));
      for (const [index] of indexes.rows) {
        const button = element("button", "Inspect " + index);
        button.onclick = () => {
          byId("engine-kind").value = "tree";
          byId("engine-index").value = index;
          document.querySelector('[data-view="engine"]').click();
        };
        target.append(button);
      }
    }
    else target.append(element("p", "No indexes."));
  } catch (error) {
    if (byId("schema-name").textContent === name) signal(target, error.message, true);
  }
}

async function catalog() {
  const target = byId("tables");
  signal(target, "Loading tables…");
  try {
    const data = await api("/api/catalog");
    target.replaceChildren();
    for (const name of data.tables) {
      const button = element("button", name);
      button.addEventListener("click", () => schema(name));
      target.append(button);
    }
    if (!data.tables.length) signal(target, "No tables in the configured database.");
    if (data.truncated) target.append(element("p", "Showing first 100 tables."));
  } catch (error) { signal(target, error.message, true); }
}

let clusterRequest = 0;
async function cluster() {
  const request = ++clusterRequest;
  const target = byId("nodes");
  const choices = byId("replica-port");
  const selected = choices.value;
  choices.replaceChildren();
  signal(target, "Contacting replicas…");
  try {
    const data = await api("/api/cluster");
    if (request !== clusterRequest) return;
    target.replaceChildren();
    choices.replaceChildren();
    if (!data.nodes.length) signal(target, "No replica client endpoints configured.");
    for (const node of data.nodes) {
      const box = element("article", undefined, "panel node");
      if (node.status) {
        const status = node.status;
        const title = element("h2", `Node ${status.replica.node_id}`);
        title.append(element("span", status.role, "tag"));
        box.append(title);
        const metrics = element("dl");
        for (const [label, value] of [
          ["Term", status.replica.term], ["Leader", status.replica.leader_id ?? "Unknown"],
          ["Last log", status.last_log_index], ["Commit", status.commit_index],
          ["Applied", status.replica.index], ["Elections", status.elections],
          ["Heartbeats sent", status.heartbeats], ["Dropped datagrams", status.dropped_datagrams],
          ...status.peers.map(peer => [`Peer ${peer.node_id} · next/match`, `${peer.next_index}/${peer.match_index}`])
        ]) metrics.append(element("dt", label), element("dd", String(value)));
        const snapshot = status.snapshot;
        if (snapshot) {
          for (const [key, value] of [
            ["Snapshot index", snapshot.index], ["Included term", snapshot.term],
            ["Database bytes at capture", snapshot.database_bytes], ["Retained entries", snapshot.retained],
            ["Installs since restart", snapshot.installed]
          ]) metrics.append(element("dt", key), element("dd", String(value)));
          if (snapshot.expected) metrics.append(element("dt", "Receiving bytes"),
            element("dd", snapshot.received + "/" + snapshot.expected));
          for (const tx of snapshot.sending.filter(item => item.total)) {
            metrics.append(element("dt", "Peer " + tx.peer + " · acknowledged bytes"),
              element("dd", tx.acknowledged + "/" + tx.total));
          }
          if (snapshot.retained) metrics.append(element("dt", "Retained range"),
            element("dd", (snapshot.index + 1) + "–" + status.last_log_index));
        } else box.append(element("p", "Snapshot telemetry unavailable"));
        box.append(metrics, element("small", "Observed " + new Date().toLocaleTimeString()));
        const option = element("option", `Node ${status.replica.node_id}`);
        option.value = node.port;
        choices.append(option);
      } else {
        box.append(element("h2", `Port ${node.port}`), element("p", "Unavailable", "error"));
      }
      target.append(box);
    }
    if ([...choices.options].some(option => option.value === selected)) choices.value = selected;
  } catch (error) { if (request === clusterRequest) signal(target, error.message, true); }
}
byId("replica-source").addEventListener("change", event => {
  const sql = event.target.value === "sql";
  byId("replica-table-field").hidden = sql;
  byId("replica-table").disabled = sql;
  byId("replica-sql-field").hidden = !sql;
  byId("replica-sql").disabled = !sql;
  byId("replica-sql").required = sql;
});
byId("replica-form").addEventListener("submit", async event => {
  event.preventDefault();
  const target = byId("replica-rows");
  signal(target, "Reading replica…");
  const port = Number(byId("replica-port").value);
  const consistency = byId("consistency").value;
  try {
    const data = byId("replica-source").value === "sql"
      ? await api("/api/replica/sql", {port, consistency, sql: byId("replica-sql").value})
      : await api(`/api/replica/rows?${new URLSearchParams({port, consistency, table: byId("replica-table").value})}`);
    const mode = data.consistency === "quorum" ? "Quorum confirmed" : "Local · may be stale";
    target.replaceChildren(element("p", `${mode} · node ${data.replica.node_id} · term ${data.replica.term} · applied ${data.replica.index}${data.truncated ? " · preview truncated" : ""}`),
      table(data.columns ?? ["id", "value"], data.rows));
  } catch (error) { signal(target, error.message, true); }
});

let inspectionRequest = 0;
let inspectionOffset = 0;
async function inspectEngine(offset = 0) {
  const request = ++inspectionRequest;
  const view = byId("engine-kind").value;
  const named = view === "tree" || view === "slots";
  const index = named ? byId("engine-index").value.trim() : "";
  const output = byId("engine-data");
  byId("engine-index-label").hidden = !named;
  byId("engine-label").textContent = view === "tree" ? "Index / child path" : "Heap page ID";
  byId("engine-index").placeholder = view === "tree" ? "Name from Catalog" : "Page number";
  byId("engine-pager").hidden = true;
  if (view === "slots" && !index) {
    signal(output, "Choose a heap page in Physical pages or enter its ID.");
    return;
  }
  if (view === "tree" && !index) {
    signal(output, "Enter an index name from Catalog and choose Refresh.");
    return;
  }
  signal(output, "Reading native engine state…");
  try {
    const query = new URLSearchParams({view, offset, index});
    const {rows} = await api("/api/inspect?" + query);
    if (request !== inspectionRequest) return;
    inspectionOffset = offset;
    output.replaceChildren();
    if (!rows.length) signal(output, view === "recovery" && !offset ?
      "No committed redo segment was replayed at startup." : "No entries at this offset.");
    else {
      const columns = Object.keys(rows[0]);
      if (view === "tree" || view === "frames" || view === "pages") {
        if (rows[0].truncated) output.append(element("p", "Truncated to 256 nodes. Select a branch and open a child to explore further."));
        const actions = element("div", undefined, "actions");
        const navigate = (kind, value, label) => {
          const button = element("button", label);
          button.onclick = () => {
            byId("engine-kind").value = kind;
            byId("engine-index").value = value;
            inspectEngine();
          };
          actions.append(button);
        };
        const grid = element("div", undefined, "engine-grid");
        const detail = element("p", undefined, "engine-detail");
        for (const row of rows) {
          const tile = element("button");
          const id = view === "frames" ? "Frame " + row.frame : "Page " + row.page;
          const kind = view === "tree" ? (row.leaf ? "Leaf" : "Branch") :
            view === "pages" ? row.type : row.page == null ? "Empty" : "Page " + row.page;
          tile.append(element("strong", id), element("code", kind));
          tile.addEventListener("click", () => {
            for (const other of grid.children) other.setAttribute("aria-pressed", String(tile === other));
            actions.replaceChildren();
            if (view === "pages" && row.type === "heap") navigate("slots", row.page, "Inspect slots");
            if (view === "tree") {
              const name = index.split("/")[0];
              if (index !== name) navigate("tree", name, "Return to root");
              if (row.children) row.children.split(", ").forEach((page, i) =>
                navigate("tree", name + row.path + "/" + i, "Child " + page));
            }
            detail.textContent = columns.map(key => key + " · " + (row[key] ?? "—")).join("    ");
          });
          grid.append(tile);
        }
        grid.firstElementChild.click();
        output.append(grid, detail, actions);
      }
      output.append(table(columns, rows.map(row => columns.map(key => row[key]))));
    }
    byId("engine-pager").hidden = !offset && rows.length < 32;
    byId("engine-prev").disabled = offset === 0;
    byId("engine-next").disabled = rows.length < 32 || (view === "tree" && !rows[0]?.has_more);
    byId("engine-position").textContent = "Offset " + offset + (view === "tree" && rows[0]?.truncated ? " · truncated" : "");
  } catch (error) {
    if (request === inspectionRequest) signal(output, error.message, true);
  }
}
byId("inspect-form").addEventListener("submit", event => { event.preventDefault(); inspectEngine(); });
byId("engine-kind").addEventListener("change", () => { byId("engine-index").value = ""; inspectEngine(); });
byId("engine-prev").addEventListener("click", () => inspectEngine(Math.max(0, inspectionOffset - 32)));
byId("engine-next").addEventListener("click", () => inspectEngine(inspectionOffset + 32));

const views = {engine: ["Engine", inspectEngine], query: ["Query"], catalog: ["Catalog", catalog], cluster: ["Replicas", cluster]};
document.querySelectorAll("nav button").forEach(button => button.addEventListener("click", () => {
  const section = button.dataset.view;
  for (const name of Object.keys(views)) byId(`${name}-view`).hidden = name !== section;
  document.querySelectorAll("nav button").forEach(item => item.removeAttribute("aria-current"));
  button.setAttribute("aria-current", "page");
  byId("breadcrumb").textContent = views[section][0];
  views[section][1]?.();
}));
byId("catalog-refresh").addEventListener("click", catalog);
byId("cluster-refresh").addEventListener("click", cluster);
function refreshConnection() {
  api("/api/telemetry").then(() => {
  byId("connection").textContent = "SQL server connected";
}).catch(() => { byId("connection").textContent = "SQL server unavailable"; });
}
refreshConnection();
setInterval(refreshConnection, 15000);

function executionPlan(plan) {
  const panel = element("section", undefined, "execution-plan");
  const metrics = element("dl", undefined, "plan-metrics");
  const addMetric = (label, value) => {
    if (value == null) return;
    const group = element("div");
    group.append(element("dt", label), element("dd", String(value)));
    metrics.append(group);
  };
  addMetric("Estimated access rows", plan.estimated_access_rows);
  addMetric("Estimated cost", plan.estimated_cost?.toFixed(2));
  addMetric("Rows scanned", plan.actual?.scanned);
  addMetric("Rows emitted", plan.actual?.emitted);
  addMetric("Elapsed (µs)", plan.actual?.elapsed_microseconds);
  addMetric("Peak bytes", plan.actual?.memory_bytes);
  const flow = element("ol", undefined, "operator-flow");
  flow.setAttribute("aria-label", "Execution order");
  const detail = element("div", undefined, "operator-details");
  detail.setAttribute("aria-live", "polite");
  plan.steps.forEach((step, index) => {
    const item = element("li");
    const button = element("button");
    button.append(element("strong", step.operation.replaceAll("_", " ")));
    if (step.relation) button.append(element("code", step.relation));
    if (step.output_rows != null) button.append(element("span", step.output_rows + " rows out"));
    button.addEventListener("click", () => {
      flow.querySelectorAll("button").forEach(other => {
        other.setAttribute("aria-pressed", String(other === button));
      });
      const properties = [["Operation", step.operation], ["Relation", step.relation],
        ["Input rows", step.input_rows], ["Output rows", step.output_rows]];
      if (index === 0) {
        properties.push(["Index", plan.index], ["Estimated table rows", plan.estimated_table_rows]);
        if (plan.range) properties.push(["Range", plan.range.column + " · " + plan.range.low + " … " + plan.range.high]);
      }
      detail.replaceChildren(table(["Property", "Value"], properties.filter(([, v]) => v != null && v !== "")));
    });
    item.append(button);
    flow.append(item);
  });
  flow.querySelector("button")?.click();
  const raw = element("details");
  raw.append(element("summary", "Plan JSON"), element("pre", JSON.stringify(plan, null, 2)));
  panel.append(metrics, flow, detail, raw);
  return panel;
}
