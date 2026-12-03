/**
 * Shared floating glass header and compact centered footer across all pages.
 * Uses canonical branding/r1xo/svg assets exclusively.
 */

import { SITE_CONFIG } from "../config.js";
import { escapeHtml } from "./ui.js";

const NAV_ITEMS = [
  { id: "home", label: "Home", href: "./index.html" },
  { id: "servers", label: "Servers", href: "./servers.html" },
  { id: "install", label: "Install", href: "./install.html" },
  { id: "docs", label: "Documentation", href: "./docs.html" },
  { id: "faq", label: "FAQ", href: "./faq.html" }
];

export function initShell(activePage = "home") {
  const headerMount = document.getElementById("site-header-mount");
  if (headerMount) {
    const linksHtml = NAV_ITEMS.map(
      (item) =>
        `<a class="nav-link ${item.id === activePage ? "active" : ""}" href="${item.href}">${escapeHtml(item.label)}</a>`
    ).join("");

    headerMount.innerHTML = `
      <div class="nav-wrap">
        <header class="site-header">
          <a class="brand-link" href="./index.html" aria-label="R1XO home">
            <img class="brand-icon" src="./assets/r1xo-icon.svg" alt="" width="28" height="28">
            <img class="brand-logo" src="./assets/r1xo-logo.svg" alt="R1XO" height="22">
          </a>

          <nav class="nav-links" aria-label="Primary">${linksHtml}</nav>

          <div class="header-actions">
            <a class="btn btn-outline btn-sm btn-desktop" href="${escapeHtml(SITE_CONFIG.urls.clientRepo)}" target="_blank" rel="noopener">GitHub</a>
            <a class="btn btn-primary btn-sm btn-desktop" href="./install.html">Install</a>
            <button
              type="button"
              class="nav-toggle"
              id="nav-toggle"
              aria-label="Toggle navigation"
              aria-expanded="false"
              aria-controls="mobile-drawer"
            >
              <svg width="20" height="20" viewBox="0 0 20 20" fill="none" aria-hidden="true">
                <path d="M3 5H17M3 10H17M3 15H17" stroke="currentColor" stroke-width="1.8" stroke-linecap="square"/>
              </svg>
            </button>
          </div>
        </header>

        <nav class="mobile-drawer" id="mobile-drawer" aria-label="Mobile navigation">
          ${linksHtml}
          <a class="nav-link" href="${escapeHtml(SITE_CONFIG.urls.clientRepo)}" target="_blank" rel="noopener">GitHub &#8599;</a>
        </nav>
      </div>
    `;
  }

  const footerMount = document.getElementById("site-footer-mount");
  if (footerMount) {
    footerMount.innerHTML = `
      <footer class="site-footer">
        <div class="container">
          <img class="footer-logo" src="./assets/r1xo-logo.svg" alt="R1XO" height="26">
          <nav class="footer-nav" aria-label="Footer">
            <a href="./servers.html">Servers</a>
            <a href="./install.html">Install</a>
            <a href="./docs.html">Documentation</a>
            <a href="./faq.html">FAQ</a>
            <a href="${escapeHtml(SITE_CONFIG.urls.clientRepo)}" target="_blank" rel="noopener">GitHub</a>
            <a href="${escapeHtml(SITE_CONFIG.urls.releases)}" target="_blank" rel="noopener">Releases</a>
            <a href="${escapeHtml(SITE_CONFIG.urls.serverRepo)}" target="_blank" rel="noopener">Server</a>
          </nav>
          <p class="footer-legal">
            r1xo is an independent open-source project (${escapeHtml(SITE_CONFIG.license)}).
            Call of Duty: Online is a trademark of Activision Publishing, Inc. and Tencent.
            No game files or assets are distributed here.
          </p>
        </div>
        <div class="footer-strip" aria-hidden="true"></div>
      </footer>
    `;
  }
}
