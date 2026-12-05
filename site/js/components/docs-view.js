/**
 * Modular Documentation viewer with:
 * - Quick-glance takeaway strips & progressive-disclosure "Under the hood" drawers
 * - Instant client-side search (including deep context) via `/`
 * - Deep-linking (#<module-id>) and Prev / Next section navigation
 */

import { DOC_MODULES } from "../content/docs.js";
import { SITE_CONFIG } from "../config.js";
import { escapeHtml, renderCodeBlock } from "./ui.js";

function stripTags(html) {
  return String(html).replace(/<[^>]+>/g, " ").replace(/\s+/g, " ").trim();
}

export function initDocsView() {
  const navEl = document.getElementById("docs-nav");
  const contentEl = document.getElementById("docs-content");
  const searchEl = document.getElementById("docs-search");
  const extLinksEl = document.getElementById("docs-ext-links");
  if (!navEl || !contentEl) return;

  let activeId = DOC_MODULES[0].id;
  let query = "";

  if (extLinksEl) {
    const repoDocs = [
      { label: "CLIENT.md", path: "docs/CLIENT.md" },
      { label: "COMPATIBILITY.md", path: "docs/COMPATIBILITY.md" },
      { label: "ARCHITECTURE.md", path: "docs/ARCHITECTURE.md" },
      { label: "CHANGELOG.md", path: "CHANGELOG.md" }
    ];
    extLinksEl.innerHTML = `
      <div class="sidebar-links-label">Full Repo Docs</div>
      ${repoDocs
        .map(
          (d) => `
          <a class="sidebar-ext-link" href="${escapeHtml(SITE_CONFIG.urls.docFile(d.path))}" target="_blank" rel="noopener">
            <span>${escapeHtml(d.label)}</span>
            <span aria-hidden="true">&#8599;</span>
          </a>
        `
        )
        .join("")}
    `;
  }

  const renderSidebar = () => {
    navEl.innerHTML = DOC_MODULES.map((mod) => {
      const isActive = !query && mod.id === activeId;
      return `
        <li>
          <button
            type="button"
            class="doc-nav-btn ${isActive ? "active" : ""}"
            data-doc-id="${escapeHtml(mod.id)}"
            aria-current="${isActive ? "page" : "false"}"
          >
            <span>${escapeHtml(mod.title)}</span>
          </button>
        </li>
      `;
    }).join("");
  };

  const renderModule = (mod) => {
    const idx = DOC_MODULES.findIndex((m) => m.id === mod.id);
    const prev = idx > 0 ? DOC_MODULES[idx - 1] : null;
    const next = idx < DOC_MODULES.length - 1 ? DOC_MODULES[idx + 1] : null;

    const quickHtml =
      mod.quick && mod.quick.length
        ? `
        <div class="quick-strip" aria-label="Quick takeaways">
          ${mod.quick
            .map(
              (item) => `
              <span class="quick-chip">
                <code>${escapeHtml(item.key)}</code>
                <span>${escapeHtml(item.label)}</span>
              </span>
            `
            )
            .join("")}
        </div>
      `
        : "";

    const blocksHtml = mod.blocks
      .map((block) => {
        let inner = "";
        if (block.table) {
          const headCells = block.table.headers
            .map((h) => `<th>${h}</th>`)
            .join("");
          const bodyRows = block.table.rows
            .map(
              (row) => `<tr>${row.map((cell) => `<td>${cell}</td>`).join("")}</tr>`
            )
            .join("");
          inner += `
            <div class="table-wrap">
              <table class="ref-table">
                <thead><tr>${headCells}</tr></thead>
                <tbody>${bodyRows}</tbody>
              </table>
            </div>
          `;
        }
        if (block.code) {
          inner += renderCodeBlock(block.code);
        }
        if (block.note) {
          inner += `<p style="margin-top: 0.75rem; font-size: 0.9rem; color: var(--text-dim);">${block.note}</p>`;
        }
        return `
          <div class="doc-block">
            <h4>${escapeHtml(block.heading)}</h4>
            ${inner}
          </div>
        `;
      })
      .join("");

    const contextHtml = mod.context
      ? `
        <details class="context-drawer">
          <summary>
            <span>${escapeHtml(mod.context.title)}</span>
            <span class="drawer-caret" aria-hidden="true">&#9656;</span>
          </summary>
          <div class="context-drawer-body">${mod.context.body}</div>
        </details>
      `
      : "";

    const pagerHtml = `
      <nav class="doc-pager" aria-label="Documentation pagination">
        ${
          prev
            ? `<button type="button" class="doc-pager-btn prev" data-jump-doc="${escapeHtml(prev.id)}">
                <span class="doc-pager-label">&larr; Previous</span>
                <span class="doc-pager-title">${escapeHtml(prev.title)}</span>
              </button>`
            : ""
        }
        ${
          next
            ? `<button type="button" class="doc-pager-btn next" data-jump-doc="${escapeHtml(next.id)}">
                <span class="doc-pager-label">Next &rarr;</span>
                <span class="doc-pager-title">${escapeHtml(next.title)}</span>
              </button>`
            : ""
        }
      </nav>
    `;

    contentEl.innerHTML = `
      <div class="doc-header">
        <h3>${escapeHtml(mod.title)}</h3>
        <span class="badge badge-blue">${escapeHtml(mod.badge)}</span>
      </div>
      <p class="doc-lead">${mod.lead}</p>
      ${quickHtml}
      ${blocksHtml}
      ${contextHtml}
      ${pagerHtml}
    `;
  };

  const renderSearch = (rawQuery) => {
    const q = rawQuery.trim().toLowerCase();
    const hits = [];

    DOC_MODULES.forEach((mod) => {
      mod.blocks.forEach((block) => {
        if (block.table) {
          block.table.rows.forEach((row) => {
            const plain = row.map(stripTags).join(" ").toLowerCase();
            if (plain.includes(q) || mod.title.toLowerCase().includes(q)) {
              hits.push({
                modId: mod.id,
                modTitle: mod.title,
                keyHtml: row[0],
                valHtml: row.slice(1).join(" — ")
              });
            }
          });
        } else if (block.code || block.note) {
          const plain = `${block.heading} ${block.code ? block.code.content : ""} ${stripTags(block.note || "")}`.toLowerCase();
          if (plain.includes(q)) {
            hits.push({
              modId: mod.id,
              modTitle: mod.title,
              keyHtml: `<code>${escapeHtml(block.heading)}</code>`,
              valHtml: block.note || "Configuration / CLI snippet"
            });
          }
        }
      });

      if (mod.context) {
        const ctxPlain = `${mod.context.title} ${stripTags(mod.context.body)}`.toLowerCase();
        if (ctxPlain.includes(q)) {
          hits.push({
            modId: mod.id,
            modTitle: mod.title,
            keyHtml: `<code>${escapeHtml(mod.context.title)}</code>`,
            valHtml: "Open this section's <em>Under the hood</em> drawer for full context."
          });
        }
      }
    });

    const body = hits.length
      ? hits
          .map(
            (h) => `
          <div class="search-hit">
            <div class="search-hit-head">
              <div>${h.keyHtml}</div>
              <button type="button" class="btn btn-ghost" data-jump-doc="${escapeHtml(h.modId)}">
                ${escapeHtml(h.modTitle)} &rarr;
              </button>
            </div>
            <div style="font-size: 0.89rem; color: var(--text-dim);">${h.valHtml}</div>
          </div>
        `
          )
          .join("")
      : `<div class="callout"><div class="callout-title">No matches</div>No entries matched <code>${escapeHtml(rawQuery)}</code>. Try a prefix like <code>cx_</code>, <code>bg_</code>, <code>r1_</code>, or a port number.</div>`;

    contentEl.innerHTML = `
      <div class="search-results-banner">
        <span>${hits.length} result${hits.length === 1 ? "" : "s"} for "${escapeHtml(rawQuery)}"</span>
        <button type="button" class="copy-btn" id="clear-doc-search">Clear</button>
      </div>
      ${body}
    `;
  };

  const render = () => {
    renderSidebar();
    if (query.trim()) {
      renderSearch(query);
    } else {
      const mod = DOC_MODULES.find((m) => m.id === activeId) || DOC_MODULES[0];
      renderModule(mod);
    }
  };

  const selectDoc = (id, updateHash = false, scrollTop = false) => {
    if (!DOC_MODULES.some((m) => m.id === id)) return;
    activeId = id;
    query = "";
    if (searchEl) searchEl.value = "";
    if (updateHash) {
      history.replaceState(null, "", `#${id}`);
    }
    render();
    if (scrollTop) {
      contentEl.scrollIntoView({ behavior: "smooth", block: "start" });
    }
  };

  navEl.addEventListener("click", (event) => {
    const btn = event.target.closest("[data-doc-id]");
    if (!btn) return;
    selectDoc(btn.dataset.docId, true, false);
  });

  contentEl.addEventListener("click", (event) => {
    const jump = event.target.closest("[data-jump-doc]");
    if (jump) {
      selectDoc(jump.dataset.jumpDoc, true, true);
      return;
    }
    if (event.target.closest("#clear-doc-search")) {
      query = "";
      if (searchEl) searchEl.value = "";
      render();
    }
  });

  if (searchEl) {
    searchEl.addEventListener("input", () => {
      query = searchEl.value;
      render();
    });

    document.addEventListener("keydown", (event) => {
      const tag = document.activeElement && document.activeElement.tagName;
      if (event.key === "/" && tag !== "INPUT" && tag !== "TEXTAREA") {
        event.preventDefault();
        searchEl.focus();
        searchEl.scrollIntoView({ behavior: "smooth", block: "center" });
      }
    });
  }

  const syncFromHash = () => {
    const raw = window.location.hash.replace(/^#/, "").replace(/^docs\//i, "");
    if (raw && DOC_MODULES.some((m) => m.id === raw)) {
      selectDoc(raw, false, false);
    }
  };

  window.addEventListener("hashchange", syncFromHash);
  syncFromHash();
  render();
}
