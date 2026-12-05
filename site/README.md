# r1xo Website (`site/`)

Static, modular multi-page website for **r1xo** (landing page, install guide, documentation hub, and FAQ).
Served directly by GitHub Pages via `.github/workflows/pages.yml` with zero build step.

## Structure

- `index.html` — Clean landing page (no technical taxonomy).
- `install.html` — Tabbed install guides (3.19 Retail, 3.3.3.3 QA, Linux/Proton, Build from Source).
- `docs.html` — Modular documentation workspace with instant `/` search and `#<module>` deep links.
- `faq.html` — Filterable FAQ.
- `css/` — Modular stylesheets (`tokens.css`, `base.css`, `layout.css`, `components.css`).
- `js/config.js` — Central version, compatibility, and repository URL config (auto-detects `<org>.github.io/<repo>` on GitHub Pages).
- `js/content/` — Data modules (`install.js`, `docs.js`, `faq.js`).
- `js/components/` — Shared shell (`shell.js`) and interactive views (`nav.js`, `install-view.js`, `docs-view.js`, `faq-view.js`, `ui.js`).
- `assets/` — Exact canonical R1XO vectors and banner copied from `branding/r1xo/`.

## Local Preview

ES modules require HTTP rather than `file://`:

```powershell
python -m http.server 8088 --directory site
```

Then open `http://127.0.0.1:8088/`.

## GitHub Pages Setup

In the repository's **Settings → Pages**, set **Source** to **GitHub Actions**.
When renaming this repository or the server repository, update the fallback defaults in `site/js/config.js` (`clientRepo`, `serverRepo`, `defaultBranch`).
