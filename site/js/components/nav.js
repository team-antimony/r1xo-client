/**
 * Navigation drawer toggle and IntersectionObserver scroll-spy.
 */

export function initNav() {
  const toggle = document.getElementById("nav-toggle");
  const drawer = document.getElementById("mobile-drawer");

  if (toggle && drawer) {
    const setOpen = (open) => {
      drawer.classList.toggle("open", open);
      toggle.setAttribute("aria-expanded", String(open));
    };

    toggle.addEventListener("click", () => {
      setOpen(!drawer.classList.contains("open"));
    });

    drawer.addEventListener("click", (event) => {
      if (event.target.closest("a")) setOpen(false);
    });

    document.addEventListener("keydown", (event) => {
      if (event.key === "Escape" && drawer.classList.contains("open")) {
        setOpen(false);
      }
    });
  }

  const navLinks = Array.from(document.querySelectorAll(".nav-link[data-section]"));
  const sections = navLinks
    .map((link) => document.getElementById(link.dataset.section))
    .filter(Boolean);

  if (!sections.length || typeof IntersectionObserver === "undefined") return;

  const setActive = (id) => {
    navLinks.forEach((link) => {
      link.classList.toggle("active", link.dataset.section === id);
    });
  };

  const observer = new IntersectionObserver(
    (entries) => {
      const visible = entries
        .filter((e) => e.isIntersecting)
        .sort((a, b) => b.intersectionRatio - a.intersectionRatio);
      if (visible.length) {
        setActive(visible[0].target.id);
      }
    },
    { rootMargin: "-25% 0px -55% 0px", threshold: [0.1, 0.35, 0.6] }
  );

  sections.forEach((sec) => observer.observe(sec));
}
