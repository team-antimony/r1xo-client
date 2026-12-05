/**
 * FAQ accordion renderer.
 */

import { FAQ_ITEMS } from "../content/faq.js";
import { escapeHtml } from "./ui.js";

const CHEVRON_SVG = `<svg class="faq-chevron" viewBox="0 0 20 20" fill="none" aria-hidden="true"><path d="M5 7.5L10 12.5L15 7.5" stroke="currentColor" stroke-width="1.8" stroke-linecap="square"/></svg>`;

export function initFaqView() {
  const listEl = document.getElementById("faq-list");
  if (!listEl) return;

  listEl.innerHTML = FAQ_ITEMS.map(
    (item, idx) => `
      <details class="faq-item" id="faq-${escapeHtml(item.id)}" ${idx === 0 ? "open" : ""}>
        <summary>
          <span>${escapeHtml(item.q)}</span>
          ${CHEVRON_SVG}
        </summary>
        <div class="faq-answer">${item.a}</div>
      </details>
    `
  ).join("");
}
