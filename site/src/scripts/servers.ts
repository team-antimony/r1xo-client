/**
 * Live Master Server Browser for /servers.
 * Queries the same-origin /api/servers Worker proxy so CORS never blocks browsing.
 */

interface ServerEntry {
  hostname?: string;
  mapname?: string;
  gametype?: string;
  humans?: number;
  clients?: number;
  maxclients?: number;
  address?: string;
  gamename?: string;
  game?: string;
  mod?: boolean;
  pswrd?: boolean;
  r1_compat?: number;
}

interface MasterHealth {
  uptime_seconds?: number;
}

interface ServersResponse {
  health?: MasterHealth;
  servers?: ServerEntry[];
  error?: string;
}

const EXPECTED_COMPAT = 1;
const MASTER_UDP_ADDRESS = "master.imaginary.network:20810";

const GAMETYPE_LABELS: Record<string, string> = {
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
  infect: "Infected",
};

const COD_COLORS: Record<string, string> = {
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
  "<": "#5ea0ff",
};

function escapeHtml(value: unknown): string {
  return String(value ?? "")
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;")
    .replaceAll("'", "&#39;");
}

function stripCodColors(raw: string | undefined): string {
  return String(raw ?? "").replace(/\^[0-9a-zA-Z:;<=>?]/g, "");
}

function renderCodColors(raw: string | undefined): string {
  const str = String(raw ?? "");
  if (!str) {
    return '<span class="mono" style="color: var(--text-muted);">(unnamed)</span>';
  }
  const parts = str.split(/(\^[0-9a-zA-Z:;<=>?])/g);
  let color: string | null = null;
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

function formatUptime(seconds: number): string {
  const s = Math.max(0, Math.floor(Number(seconds) || 0));
  const d = Math.floor(s / 86400);
  const h = Math.floor((s % 86400) / 3600);
  const m = Math.floor((s % 3600) / 60);
  if (d > 0) return `${d}d ${h}h ${m}m`;
  if (h > 0) return `${h}h ${m}m`;
  return `${m}m ${s % 60}s`;
}

function formatGametype(gt: string | undefined): string {
  if (!gt) return "—";
  return GAMETYPE_LABELS[gt.toLowerCase()] || gt;
}

export function initServersView(): void {
  const root = document.getElementById("servers-app");
  if (!root) return;

  const state: {
    loading: boolean;
    error: string | null;
    health: MasterHealth | null;
    servers: ServerEntry[];
    lastUpdated: Date | null;
    query: string;
    hideEmpty: boolean;
    hideFull: boolean;
    hidePassword: boolean;
    sortKey: "humans" | "hostname" | "mapname" | "gametype";
    sortDir: "asc" | "desc";
    autoRefresh: boolean;
  } = {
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
    autoRefresh: true,
  };

  let refreshTimer: number | undefined;

  const statusPill = document.getElementById("master-status-pill");
  const statServers = document.getElementById("stat-servers");
  const statPlayers = document.getElementById("stat-players");
  const statUptime = document.getElementById("stat-uptime");
  const statUpdated = document.getElementById("stat-updated");
  const tableMount = document.getElementById("servers-table-mount");
  const searchInput = document.getElementById(
    "servers-search",
  ) as HTMLInputElement | null;
  const refreshBtn = document.getElementById(
    "servers-refresh",
  ) as HTMLButtonElement | null;
  const autoCheckbox = document.getElementById(
    "servers-auto",
  ) as HTMLInputElement | null;

  const updateSummary = () => {
    if (statusPill) {
      if (state.loading && !state.health) {
        statusPill.className = "badge badge-neutral";
        statusPill.textContent = "Connecting…";
      } else if (state.error) {
        statusPill.className = "badge badge-amber";
        statusPill.textContent = "Offline";
      } else {
        statusPill.className = "badge badge-emerald";
        statusPill.textContent = "Online";
      }
    }

    if (statServers) {
      statServers.textContent = state.error
        ? "—"
        : String(state.servers.length);
    }

    if (statPlayers) {
      const totalHumans = state.servers.reduce(
        (acc, sv) => acc + (Number(sv.humans) || 0),
        0,
      );
      statPlayers.textContent = state.error ? "—" : String(totalHumans);
    }

    if (statUptime) {
      statUptime.textContent =
        state.health?.uptime_seconds != null
          ? formatUptime(state.health.uptime_seconds)
          : "—";
    }

    if (statUpdated) {
      statUpdated.textContent = state.lastUpdated
        ? state.lastUpdated.toLocaleTimeString([], {
            hour: "2-digit",
            minute: "2-digit",
            second: "2-digit",
          })
        : "—";
    }
  };

  const getFilteredServers = (): ServerEntry[] => {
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
          sv.game,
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
        return (
          stripCodColors(a.hostname).localeCompare(stripCodColors(b.hostname)) *
          dir
        );
      }
      const av = String(a[state.sortKey] ?? "");
      const bv = String(b[state.sortKey] ?? "");
      return av.localeCompare(bv) * dir;
    });
    return list;
  };

  const renderTable = () => {
    if (!tableMount) return;

    if (state.loading && !state.lastUpdated) {
      tableMount.innerHTML = `
        <div class="server-empty">
          <p class="mono" style="color: var(--text-dim);">Querying master server…</p>
        </div>
      `;
      return;
    }

    if (state.error) {
      tableMount.innerHTML = `
        <div class="callout callout-amber">
          <div class="callout-title">Could not reach master server</div>
          <p>${escapeHtml(state.error)}</p>
        </div>
      `;
      return;
    }

    const rows = getFilteredServers();
    if (rows.length === 0) {
      const isEmptyMaster = state.servers.length === 0;
      const msg = isEmptyMaster
        ? "No dedicated servers are currently heartbeating to this master."
        : "No servers match your current filters.";
      const note = isEmptyMaster
        ? `Master is online — start a server with <code>+set sv_master1 ${escapeHtml(MASTER_UDP_ADDRESS)}</code> to appear here.`
        : "Try clearing the search box or unchecking Hide empty / Hide full.";

      tableMount.innerHTML = `
        <div class="server-empty">
          <div class="empty-body">
            <p class="empty-title">${escapeHtml(msg)}</p>
            <p class="empty-note">${note}</p>
          </div>
        </div>
      `;
      return;
    }

    const sortArrow = (key: typeof state.sortKey) => {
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
          sv.r1_compat != null && Number(sv.r1_compat) !== EXPECTED_COMPAT;
        const address = sv.address || "";
        const connectCmd = `connect ${address}`;

        const tags: string[] = [];
        if (sv.pswrd) tags.push('<span class="badge badge-amber">Locked</span>');
        if (sv.mod && sv.game) {
          tags.push(`<span class="badge badge-blue">${escapeHtml(sv.game)}</span>`);
        }
        if (compatMismatch) {
          tags.push(
            `<span class="badge badge-amber">compat ${escapeHtml(sv.r1_compat)}</span>`,
          );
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
            <td class="mono" style="color: var(--text-dim);">${escapeHtml(address)}</td>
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
      <div class="table-wrap" tabindex="0" role="region" aria-label="Live server list">
        <table class="ref-table server-table">
          <thead>
            <tr>
              <th scope="col"><button type="button" class="sort-btn" data-sort="hostname">Server${sortArrow("hostname")}</button></th>
              <th scope="col"><button type="button" class="sort-btn" data-sort="mapname">Map${sortArrow("mapname")}</button></th>
              <th scope="col"><button type="button" class="sort-btn" data-sort="gametype">Mode${sortArrow("gametype")}</button></th>
              <th scope="col"><button type="button" class="sort-btn" data-sort="humans">Players${sortArrow("humans")}</button></th>
              <th scope="col">Address</th>
              <th scope="col" style="text-align: right;">Join</th>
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
    renderTable();

    try {
      const response = await fetch("/api/servers", { cache: "no-store" });
      const data = (await response.json().catch(() => ({}))) as ServersResponse;
      if (!response.ok) {
        throw new Error(data.error || `HTTP ${response.status}`);
      }
      state.health = data.health ?? null;
      state.servers = Array.isArray(data.servers) ? data.servers : [];
      state.error = null;
      state.lastUpdated = new Date();
    } catch (error) {
      state.error =
        error instanceof Error ? error.message : "Network error";
    } finally {
      state.loading = false;
      if (refreshBtn) refreshBtn.disabled = false;
      updateSummary();
      renderTable();
    }
  };

  const resetTimer = () => {
    if (refreshTimer !== undefined) {
      window.clearInterval(refreshTimer);
      refreshTimer = undefined;
    }
    if (state.autoRefresh) {
      refreshTimer = window.setInterval(() => {
        void fetchAll();
      }, 30_000);
    }
  };

  searchInput?.addEventListener("input", () => {
    state.query = searchInput.value;
    renderTable();
  });

  root.addEventListener("change", (event) => {
    const target = event.target as HTMLInputElement | null;
    if (!target) return;
    if (target.id === "filter-hide-empty") {
      state.hideEmpty = target.checked;
      renderTable();
    } else if (target.id === "filter-hide-full") {
      state.hideFull = target.checked;
      renderTable();
    } else if (target.id === "filter-hide-pw") {
      state.hidePassword = target.checked;
      renderTable();
    } else if (target.id === "servers-auto") {
      state.autoRefresh = target.checked;
      resetTimer();
    }
  });

  root.addEventListener("click", async (event) => {
    const target = event.target as HTMLElement | null;
    const sortBtn = target?.closest<HTMLButtonElement>("[data-sort]");
    if (sortBtn) {
      const key = sortBtn.dataset.sort as typeof state.sortKey | undefined;
      if (key) {
        if (state.sortKey === key) {
          state.sortDir = state.sortDir === "asc" ? "desc" : "asc";
        } else {
          state.sortKey = key;
          state.sortDir = key === "humans" ? "desc" : "asc";
        }
        renderTable();
      }
      return;
    }

    const copyBtn = target?.closest<HTMLButtonElement>("[data-copy-connect]");
    if (copyBtn) {
      const cmd = copyBtn.dataset.copyConnect ?? "";
      if (!cmd) return;
      try {
        await navigator.clipboard.writeText(cmd);
        const orig = copyBtn.textContent;
        copyBtn.textContent = "Copied";
        window.setTimeout(() => {
          copyBtn.textContent = orig;
        }, 1500);
      } catch {
        // Clipboard unavailable in restricted WebViews; leave button label unchanged.
      }
    }
  });

  refreshBtn?.addEventListener("click", () => {
    void fetchAll();
  });

  if (autoCheckbox) {
    autoCheckbox.checked = state.autoRefresh;
  }

  void fetchAll();
  resetTimer();
}

initServersView();
