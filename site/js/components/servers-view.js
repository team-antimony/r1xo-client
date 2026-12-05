/**
 * Live Master Server Browser (fetches /health and /api/v1/servers from SITE_CONFIG.master.httpBase).
 */

import { SITE_CONFIG } from "../config.js";
import { escapeHtml, showToast } from "./ui.js";

const GAMETYPE_LABELS = {
  war: "Team Deathmatch",
  dm: "Free-for-All",
  dom: "Domination",
  sd: "Search & Destroy",
  conf: "Kill Confirmed",
  cha: "Charge",
  hq: "Headquarters",
  koth: "Hardpoint",
  ctf: "Capture the Flag",
  sab: "Sabotage",
  dd: "Demolition",
  zm: "Zombies",
  gun: "Gun Game",
  oic: "One in the Chamber",
  infect: "Infected"
};

const COD_COLORS = {
  "0": "#6b7280",
  "1": "#f87171",
  "2": "#4ade80",
  "3": "#facc15",
  "4": "#60a5fa",
  "5": "#22d3ee",
  "6": "#f472b6",
  "7": "#f3f5f8",
  "8": "#9ca3af",
  "9": "#94a3b8",
  ";": "#5ea0ff",
  "<": "#5ea0ff"
};

function stripCodColors(str) {
  return String(str || "").replace(/\^[0-9a-zA-Z:;<=>?]/g, "");
}

function renderCodColors(raw) {
  const str = String(raw || "");
  if (!str) return '<span class="mono" style="color: var(--text-muted);">(unnamed)</span>';
  const parts = str.split(/(\^[0-9a-zA-Z:;<=>?])/g);
  let color = null;
  let out = "";
  for (const part of parts) {
    if (part.length === 2 && part[0] === "^") {
      const code = part[1];
      color = code === "7" ? null : COD_COLORS[code] || "#5ea0ff";
      continue;
    }
    if (!part) continue;
    const safe = escapeHtml(part);
    out += color ? `<span style="color:${color}">${safe}</span>` : safe;
  }
  return out || escapeHtml(str);
}

function formatUptime(seconds) {
  const s = Math.max(0, Math.floor(Number(seconds) || 0));
  const d = Math.floor(s / 86400);
  const h = Math.floor((s % 86400) / 3600);
  const m = Math.floor((s % 3600) / 60);
  if (d > 0) return `${d}d ${h}h ${m}m`;
  if (h > 0) return `${h}h ${m}m`;
  return `${m}m ${s % 60}s`;
}

function formatGametype(gt) {
  if (!gt) return "—";
  const key = String(gt).toLowerCase();
  return GAMETYPE_LABELS[key] || gt;
}

export function initServersView() {
  const root = document.getElementById("servers-app");
  if (!root) return;

  const master = SITE_CONFIG.master;
  const state = {
    loading: true,
    error: null,
    health: null,
    servers: [],
    lastUpdated: null,
    query: "",
    hideEmpty: false,
    hideFull: false,
    hidePassword: false,
    sortKey: "humans",
    sortDir: "desc",
    autoRefresh: true
  };

  let refreshTimer = null;

  const statusPill = document.getElementById("master-status-pill");
  const statServers = document.getElementById("stat-servers");
  const statPlayers = document.getElementById("stat-players");
  const statUptime = document.getElementById("stat-uptime");
  const statUpdated = document.getElementById("stat-updated");
  const tableMount = document.getElementById("servers-table-mount");
  const searchInput = document.getElementById("servers-search");
  const refreshBtn = document.getElementById("servers-refresh");
  const autoCheckbox = document.getElementById("servers-auto");

  const updateSummary = () => {
    if (statusPill) {
      if (state.loading && !state.health) {
        statusPill.className = "badge badge-neutral";
        statusPill.textContent = "Connecting…";
      } else if (state.error) {
        statusPill.className = "badge badge-amber";
        statusPill.textContent = state.error.cors ? "CORS Blocked" : "Offline";
      } else {
        statusPill.className = "badge badge-emerald";
        statusPill.textContent = "Online";
      }
    }

    if (statServers) {
      statServers.textContent = state.error ? "—" : String(state.servers.length);
    }

    if (statPlayers) {
      const totalHumans = state.servers.reduce((acc, sv) => acc + (Number(sv.humans) || 0), 0);
      statPlayers.textContent = state.error ? "—" : String(totalHumans);
    }

    if (statUptime) {
      statUptime.textContent =
        state.health && state.health.uptime_seconds != null
          ? formatUptime(state.health.uptime_seconds)
          : "—";
    }

    if (statUpdated) {
      statUpdated.textContent = state.lastUpdated
        ? state.lastUpdated.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit", second: "2-digit" })
        : "—";
    }
  };

  const getFilteredServers = () => {
    const q = state.query.trim().toLowerCase();
    const list = state.servers.filter((sv) => {
      const humans = Number(sv.humans) || 0;
      const max = Number(sv.maxclients) || 0;
      if (state.hideEmpty && humans <= 0) return false;
      if (state.hideFull && max > 0 && humans >= max) return false;
      if (state.hidePassword && sv.pswrd) return false;
      if (q) {
        const hay = [
          stripCodColors(sv.hostname),
          sv.mapname,
          sv.gametype,
          formatGametype(sv.gametype),
          sv.address,
          sv.gamename,
          sv.game
        ]
          .join(" ")
          .toLowerCase();
        if (!hay.includes(q)) return false;
      }
      return true;
    });

    const dir = state.sortDir === "asc" ? 1 : -1;
    list.sort((a, b) => {
      if (state.sortKey === "humans") {
        return ((Number(a.humans) || 0) - (Number(b.humans) || 0)) * dir;
      }
      if (state.sortKey === "hostname") {
        return stripCodColors(a.hostname).localeCompare(stripCodColors(b.hostname)) * dir;
      }
      const av = String(a[state.sortKey] || "");
      const bv = String(b[state.sortKey] || "");
      return av.localeCompare(bv) * dir;
    });
    return list;
  };

  const renderTable = () => {
    if (!tableMount) return;

    if (state.loading && !state.lastUpdated) {
      tableMount.innerHTML = `
        <div class="server-empty">
          <p class="mono" style="color: var(--text-dim);">Querying ${escapeHtml(master.httpBase)}…</p>
        </div>
      `;
      return;
    }

    if (state.error) {
      tableMount.innerHTML = `
        <div class="callout callout-amber">
          <div class="callout-title">${state.error.cors ? "Browser cross-origin access (CORS) not enabled on master" : "Could not reach master HTTP API"}</div>
          <p style="margin-bottom: 0.65rem;">
            ${
              state.error.cors
                ? `Your browser blocked the cross-origin fetch to <code>${escapeHtml(master.httpBase)}/api/v1/servers</code>. The UDP master works in-game regardless — to enable live web browsing from GitHub Pages, add <code>Access-Control-Allow-Origin: *</code> in Caddy or deploy the updated <code>master.py</code>.`
                : `Failed to fetch <code>${escapeHtml(master.httpBase)}/api/v1/servers</code> (${escapeHtml(state.error.message)}).`
            }
          </p>
          <div style="display: flex; flex-wrap: wrap; gap: 0.6rem;">
            <a class="btn btn-outline btn-sm" href="${escapeHtml(master.httpBase)}/api/v1/servers" target="_blank" rel="noopener">Open /api/v1/servers &#8599;</a>
            <a class="btn btn-outline btn-sm" href="${escapeHtml(master.httpBase)}/health" target="_blank" rel="noopener">Open /health &#8599;</a>
          </div>
        </div>
      `;
      return;
    }

    const rows = getFilteredServers();
    if (!rows.length) {
      const msg =
        state.servers.length === 0
          ? "No dedicated servers are currently heartbeating to this master."
          : "No servers match your current filters.";
      tableMount.innerHTML = `
        <div class="server-empty">
          <p style="color: var(--text-strong); font-weight: 600; margin-bottom: 0.35rem;">${escapeHtml(msg)}</p>
          <p style="font-size: 0.9rem; color: var(--text-dim);">
            ${
              state.servers.length === 0
                ? `Master is online and ready — point a dedicated server with <code>+set sv_master1 ${escapeHtml(master.udpAddress)}</code> to appear here.`
                : "Try clearing the search box or unchecking Hide empty / Hide full."
            }
          </p>
        </div>
      `;
      return;
    }

    const sortArrow = (key) => {
      if (state.sortKey !== key) return "";
      return state.sortDir === "asc" ? " ▲" : " ▼";
    };

    const bodyHtml = rows
      .map((sv) => {
        const humans = Number(sv.humans) || 0;
        const clients = Number(sv.clients) || 0;
        const max = Number(sv.maxclients) || 0;
        const bots = Math.max(0, clients - humans);
        const compatMismatch =
          sv.r1_compat != null && Number(sv.r1_compat) !== SITE_CONFIG.compat;
        const connectCmd = `connect ${sv.address}`;

        const tags = [];
        if (sv.pswrd) tags.push('<span class="badge badge-amber">Locked</span>');
        if (sv.mod && sv.game) tags.push(`<span class="badge badge-blue">${escapeHtml(sv.game)}</span>`);
        if (compatMismatch) {
          tags.push(`<span class="badge badge-amber">compat ${escapeHtml(sv.r1_compat)}</span>`);
        }

        return `
          <tr>
            <td>
              <div class="sv-name">${renderCodColors(sv.hostname)}</div>
              ${tags.length ? `<div class="sv-tags">${tags.join("")}</div>` : ""}
            </td>
            <td><code class="sv-map">${escapeHtml(sv.mapname || "—")}</code></td>
            <td>${escapeHtml(formatGametype(sv.gametype))}</td>
            <td class="mono">
              <strong>${humans}</strong>/${max || "?"}${bots > 0 ? ` <span style="color: var(--text-dim);">(+${bots}b)</span>` : ""}
            </td>
            <td class="mono" style="color: var(--text-dim);">${escapeHtml(sv.address)}</td>
            <td style="text-align: right;">
              <button type="button" class="copy-btn" data-copy-connect="${escapeHtml(connectCmd)}">
                Copy connect
              </button>
            </td>
          </tr>
        `;
      })
      .join("");

    tableMount.innerHTML = `
      <div class="table-wrap">
        <table class="ref-table server-table">
          <thead>
            <tr>
              <th><button type="button" class="sort-btn" data-sort="hostname">Server${sortArrow("hostname")}</button></th>
              <th><button type="button" class="sort-btn" data-sort="mapname">Map${sortArrow("mapname")}</button></th>
              <th><button type="button" class="sort-btn" data-sort="gametype">Mode${sortArrow("gametype")}</button></th>
              <th><button type="button" class="sort-btn" data-sort="humans">Players${sortArrow("humans")}</button></th>
              <th>Address</th>
              <th style="text-align: right;">Join</th>
            </tr>
          </thead>
          <tbody>${bodyHtml}</tbody>
        </table>
      </div>
    `;
  };

  const fetchAll = async () => {
    state.loading = true;
    if (refreshBtn) refreshBtn.disabled = true;
    updateSummary();

    try {
      const [healthRes, serversRes] = await Promise.all([
        fetch(`${master.httpBase}/health`, { cache: "no-store" }),
        fetch(`${master.httpBase}/api/v1/servers`, { cache: "no-store" })
      ]);

      if (!healthRes.ok || !serversRes.ok) {
        throw new Error(`HTTP ${healthRes.status} / ${serversRes.status}`);
      }

      const [healthJson, serversJson] = await Promise.all([
        healthRes.json(),
        serversRes.json()
      ]);

      state.health = healthJson;
      state.servers = Array.isArray(serversJson.servers) ? serversJson.servers : [];
      state.error = null;
      state.lastUpdated = new Date();
    } catch (err) {
      const isTypeError = err instanceof TypeError;
      state.error = {
        cors: isTypeError,
        message: err && err.message ? err.message : "Network error"
      };
    } finally {
      state.loading = false;
      if (refreshBtn) refreshBtn.disabled = false;
      updateSummary();
      renderTable();
    }
  };

  const resetTimer = () => {
    clearInterval(refreshTimer);
    if (state.autoRefresh) {
      refreshTimer = setInterval(fetchAll, 30000);
    }
  };

  if (searchInput) {
    searchInput.addEventListener("input", () => {
      state.query = searchInput.value;
      renderTable();
    });
  }

  root.addEventListener("change", (event) => {
    const id = event.target.id;
    if (id === "filter-hide-empty") {
      state.hideEmpty = event.target.checked;
      renderTable();
    } else if (id === "filter-hide-full") {
      state.hideFull = event.target.checked;
      renderTable();
    } else if (id === "filter-hide-pw") {
      state.hidePassword = event.target.checked;
      renderTable();
    } else if (id === "servers-auto") {
      state.autoRefresh = event.target.checked;
      resetTimer();
    }
  });

  root.addEventListener("click", async (event) => {
    const sortBtn = event.target.closest("[data-sort]");
    if (sortBtn) {
      const key = sortBtn.dataset.sort;
      if (state.sortKey === key) {
        state.sortDir = state.sortDir === "asc" ? "desc" : "asc";
      } else {
        state.sortKey = key;
        state.sortDir = key === "humans" ? "desc" : "asc";
      }
      renderTable();
      return;
    }

    const copyConnect = event.target.closest("[data-copy-connect]");
    if (copyConnect) {
      const cmd = copyConnect.dataset.copyConnect;
      try {
        await navigator.clipboard.writeText(cmd);
      } catch {
        const ta = document.createElement("textarea");
        ta.value = cmd;
        ta.style.position = "fixed";
        ta.style.opacity = "0";
        document.body.appendChild(ta);
        ta.select();
        document.execCommand("copy");
        ta.remove();
      }
      showToast(`Copied: ${cmd}`);
    }
  });

  if (refreshBtn) {
    refreshBtn.addEventListener("click", fetchAll);
  }
  if (autoCheckbox) {
    autoCheckbox.checked = state.autoRefresh;
  }

  fetchAll();
  resetTimer();
}
