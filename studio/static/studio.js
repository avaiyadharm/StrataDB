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
const queryForm = byId("query-form");
queryForm.addEventListener("submit", async event => {
  event.preventDefault();
  const status = byId("query-status");
  const target = byId("results");
  if (!sql.value.trim()) { sql.focus(); return; }
  const buttons = queryForm.querySelectorAll("button");
  buttons.forEach(button => { button.disabled = true; });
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
      status.textContent = data.truncated ? `First ${data.rows.length} rows` : `${data.rows.length} rows`;
    }
  } catch (error) {
    status.textContent = "Query failed";
    signal(target, error.message, true);
  } finally {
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
    if (indexes.rows.length) target.append(table(indexes.columns, indexes.rows));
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

async function cluster() {
  const target = byId("nodes");
  const choices = byId("replica-port");
  const selected = choices.value;
  signal(target, "Contacting replicas…");
  try {
    const data = await api("/api/cluster");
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
        box.append(metrics);
        const option = element("option", `Node ${status.replica.node_id}`);
        option.value = node.port;
        choices.append(option);
      } else {
        box.append(element("h2", `Port ${node.port}`), element("p", "Unavailable", "error"));
      }
      target.append(box);
    }
    if ([...choices.options].some(option => option.value === selected)) choices.value = selected;
  } catch (error) { signal(target, error.message, true); }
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

const views = {query: ["Query"], catalog: ["Catalog", catalog], cluster: ["Replicas", cluster]};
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
api("/api/telemetry").then(() => {
  byId("connection").textContent = "SQL server connected";
}).catch(() => { byId("connection").textContent = "SQL server unavailable"; });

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
