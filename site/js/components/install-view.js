/**
 * Tabbed Install Guide renderer with progressive-disclosure context drawer.
 */

import { INSTALL_TABS } from "../content/install.js";
import { escapeHtml, renderCodeBlock } from "./ui.js";

export function initInstallView() {
  const tabBar = document.getElementById("install-tabs");
  const panel = document.getElementById("install-panel");
  if (!tabBar || !panel) return;

  let activeId = INSTALL_TABS[0].id;

  const renderTabs = () => {
    tabBar.innerHTML = INSTALL_TABS.map((tab) => {
      const selected = tab.id === activeId;
      return `
        <button
          type="button"
          role="tab"
          class="tab-btn"
          id="tab-${escapeHtml(tab.id)}"
          aria-selected="${selected}"
          aria-controls="install-panel"
          data-tab="${escapeHtml(tab.id)}"
        >
          <span>${escapeHtml(tab.label)}</span>
          <span class="badge ${selected ? "badge-blue" : "badge-neutral"}">${escapeHtml(tab.badge)}</span>
        </button>
      `;
    }).join("");
  };

  const renderPanel = () => {
    const tab = INSTALL_TABS.find((t) => t.id === activeId) || INSTALL_TABS[0];
    panel.setAttribute("aria-labelledby", `tab-${tab.id}`);

    const calloutHtml = tab.callout
      ? `
        <div class="callout ${tab.callout.tone === "amber" ? "callout-amber" : ""}" style="margin-bottom: 1.35rem;">
          <div class="callout-title">${escapeHtml(tab.callout.title)}</div>
          <div>${tab.callout.body}</div>
        </div>
      `
      : "";

    const stepsHtml = tab.steps
      .map(
        (step, idx) => `
          <li class="step-item">
            <span class="step-num">${String(idx + 1).padStart(2, "0")}</span>
            <div class="step-body">
              <h4>${escapeHtml(step.title)}</h4>
              <p>${step.body}</p>
              ${renderCodeBlock(step.code)}
            </div>
          </li>
        `
      )
      .join("");

    const contextHtml = tab.context
      ? `
        <details class="context-drawer">
          <summary>
            <span>${escapeHtml(tab.context.title)}</span>
            <span class="drawer-caret" aria-hidden="true">&#9656;</span>
          </summary>
          <div class="context-drawer-body">${tab.context.body}</div>
        </details>
      `
      : "";

    panel.innerHTML = `
      <div class="install-summary">
        <p>${escapeHtml(tab.summary)}</p>
        <span class="badge badge-blue">${escapeHtml(tab.label)}</span>
      </div>
      ${calloutHtml}
      <ol class="step-list">${stepsHtml}</ol>
      ${contextHtml}
    `;
  };

  tabBar.addEventListener("click", (event) => {
    const btn = event.target.closest("[data-tab]");
    if (!btn) return;
    activeId = btn.dataset.tab;
    renderTabs();
    renderPanel();
  });

  renderTabs();
  renderPanel();
}
