/**
 * Shared UI helpers: escaping, copyable code blocks, and toast notifications.
 */

let toastTimer = null;

export function escapeHtml(str) {
  return String(str)
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;");
}

export function showToast(message) {
  const el = document.getElementById("site-toast");
  if (!el) return;
  el.textContent = message;
  el.classList.add("show");
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => el.classList.remove("show"), 1800);
}

export function renderCodeBlock(code) {
  if (!code) return "";
  const label = escapeHtml(code.label || "Command");
  const content = escapeHtml(code.content || "");
  return `
    <div class="code-block">
      <div class="code-head">
        <span>${label}</span>
        <button type="button" class="copy-btn" data-copy>Copy</button>
      </div>
      <pre><code>${content}</code></pre>
    </div>
  `;
}

export function bindCopyButtons(root = document) {
  root.addEventListener("click", async (event) => {
    const btn = event.target.closest("[data-copy]");
    if (!btn) return;
    const block = btn.closest(".code-block");
    const codeEl = block && block.querySelector("pre code");
    if (!codeEl) return;

    const text = codeEl.textContent || "";
    try {
      await navigator.clipboard.writeText(text);
    } catch {
      const ta = document.createElement("textarea");
      ta.value = text;
      ta.style.position = "fixed";
      ta.style.opacity = "0";
      document.body.appendChild(ta);
      ta.select();
      document.execCommand("copy");
      ta.remove();
    }

    btn.textContent = "Copied";
    btn.classList.add("copied");
    showToast("Copied to clipboard");
    setTimeout(() => {
      btn.textContent = "Copy";
      btn.classList.remove("copied");
    }, 1500);
  });
}
