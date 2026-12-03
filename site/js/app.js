/**
 * r1xo site entry point shared across index.html, install.html, docs.html, and faq.html.
 */

import { SITE_CONFIG } from "./config.js";
import { initShell } from "./components/shell.js";
import { initNav } from "./components/nav.js";
import { initInstallView } from "./components/install-view.js";
import { initDocsView } from "./components/docs-view.js";
import { initFaqView } from "./components/faq-view.js";
import { initServersView } from "./components/servers-view.js";
import { bindCopyButtons } from "./components/ui.js";

function hydrateConfigBindings() {
  const textMap = {
    version: SITE_CONFIG.version,
    channel: SITE_CONFIG.channel,
    compat: `r1_compat ${SITE_CONFIG.compat}`,
    license: SITE_CONFIG.license
  };

  document.querySelectorAll("[data-cfg-text]").forEach((el) => {
    const key = el.dataset.cfgText;
    if (key in textMap) el.textContent = textMap[key];
  });

  const hrefMap = {
    clientRepo: SITE_CONFIG.urls.clientRepo,
    releases: SITE_CONFIG.urls.releases,
    issues: SITE_CONFIG.urls.issues,
    serverRepo: SITE_CONFIG.urls.serverRepo,
    docClient: SITE_CONFIG.urls.docFile("docs/CLIENT.md"),
    docCompat: SITE_CONFIG.urls.docFile("docs/COMPATIBILITY.md"),
    docArch: SITE_CONFIG.urls.docFile("docs/ARCHITECTURE.md"),
    changelog: SITE_CONFIG.urls.docFile("CHANGELOG.md")
  };

  document.querySelectorAll("[data-cfg-href]").forEach((el) => {
    const key = el.dataset.cfgHref;
    if (key in hrefMap) el.setAttribute("href", hrefMap[key]);
  });
}

document.addEventListener("DOMContentLoaded", () => {
  const page = document.body.dataset.page || "home";
  initShell(page);
  hydrateConfigBindings();
  initNav();
  initInstallView();
  initDocsView();
  initFaqView();
  initServersView();
  bindCopyButtons(document);
});
