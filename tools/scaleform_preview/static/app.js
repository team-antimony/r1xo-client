/* r1-mod Scaleform UI Prototype & Real .gfx Renderer (1920x1080) */
(() => {
  const canvas = document.getElementById("stage");
  const ctx = canvas.getContext("2d");

  const cfg = {
    screen: "home",
    theme: 6,
    grid: false,
    bounds: false,
    operator: true,
    underlay: false,
    accent: "#E8A838",
    panel: "#0E1217",
    panelHover: "#1A222C",
    panelFeatured: "#16140F",
    header: "#0B0E12",
    border: "#2A323B",
    borderFeatured: "#5C4620",
    text: "#F2F4F7",
    textFeatured: "#F5C25C",
    muted: "#8C95A3",
    pillActiveFill: "#1D2834",
    alpha: 0.86,
    alphaHover: 0.94,
    headerH: 68,
    headerAlpha: 0.86,
    headerAccentW: 4,
    footerH: 50,
    footerAlpha: 0.82,
    bladeX: 72,
    bladeY: 152,
    bladeW: 416,
    rowH: 64,
    rowGap: 10,
    borderW: 1,
    accentBarW: 3,
    accentBarHoverW: 5,
    fontExpr: "GlobalGuide.FONT_FACE_MEDIUM",
    fontCss: "'FZLanTingHei-R-GBK', 'Segoe UI', sans-serif",
    eyebrowSize: 12,
    titleSize: 28,
    rowLabelSize: 18,
    rowSubSize: 12,
    footerSize: 13,
    pillSize: 14,
    navTabs: ["HOME", "PLAY", "BARRACKS", "ARMORY"],
    footerText: "[F6] SERVER BROWSER      [F7] STATS      [F8] DEVGUI      [~] CONSOLE      [ESC] BACK",
    eyebrowText: "CALL OF DUTY: ONLINE  //  R1XO",
    titleText: "MULTIPLAYER",
    bladeRows: null,
    pills: null,
    scene: null,
    sceneSymbol: null,
    sceneVariant: 0,
    sceneDepth: 10,
    scenePlaying: false,
    sceneTime: 0,
    sceneFrameOffset: 0,
    sceneOverrides: {},
    sceneSel: null,
    sessionText: {},
    sceneError: "",
    snapPx: true,
    snapGrid: false,
    mode: "inspect",
    camera: { zoom: 1, panX: 0, panY: 0 },
    atlas: { external: {}, subImages: {} },
    projectName: null,
  };

  function fontSpec(size, weight = "") {
    return `${weight ? weight + " " : ""}${size}px ${cfg.fontCss}`;
  }

  function fontExprToCss(expr) {
    if (expr === "GlobalGuide.FONT_FACE_NUMBERS" || expr === "GlobalGuide.FONT_FACE_NUMBERS_BOLD") {
      return "'Agency FB', 'Bahnschrift Condensed', 'Arial Narrow', sans-serif";
    }
    if (expr === "GlobalGuide.FONT_FACE_BOLD") {
      return "'FZZongYi-M05S', 'Segoe UI', sans-serif";
    }
    if (expr === "GlobalGuide.FONT_FACE_MEDIUM") {
      return "'FZLanTingHei-R-GBK', 'Segoe UI', sans-serif";
    }
    return `'${expr}', 'Segoe UI', sans-serif`;
  }

  let mouse = { x: -1, y: -1 };
  let hitRegions = [];
  let hoveredRegion = null;
  let suppressHits = false;
  let challengesOpen = false;
  let activeSymbol = null;
  let activeTree = null;
  let watchSig = "";
  let viewTransform = { scale: 1, ox: 0, oy: 0 };
  let dragState = null;
  let resizeState = null;
  let spaceDown = false;
  let atlasTarget = null;
  let undoStack = [];
  let redoStack = [];
  let outlinerRows = [];
  let sessionHits = [];
  let hoveredSession = null;
  let sessionBusy = false;
  const imageCache = new Map();
  const glyphPathCache = new Map();

  const MOCK_SERVERS = [
    { name: "r1xo US-East TDM 24/7", map: "mp_nuked", mode: "war", ply: "8/12", ping: "24 ms", addr: "127.0.0.1:28962" },
    { name: "r1xo SnD Classic", map: "mp_crash_tropical", mode: "sd", ply: "6/12", ping: "31 ms", addr: "127.0.0.1:28960" },
    { name: "[PW] Private Bot Training", map: "mp_raid", mode: "dom", ply: "1/12", ping: "4 ms", addr: "127.0.0.1:28971" },
  ];
  let selectedServer = 0;

  function hexToRgba(hex, a) {
    const h = hex.replace("#", "");
    const n = parseInt(h, 16);
    return `rgba(${(n >> 16) & 255},${(n >> 8) & 255},${n & 255},${a})`;
  }

  function hexToAs3(hex) {
    return "0x" + hex.replace("#", "").toUpperCase();
  }

  function addHit(id, x, y, w, h, onClick) {
    hitRegions.push({ id, x, y, w, h, onClick });
  }

  function isHover(x, y, w, h) {
    return mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + h;
  }

  function snapValue(v) {
    if (cfg.snapGrid) return Math.round(v / 43) * 43;
    if (cfg.snapPx) return Math.round(v);
    return v;
  }

  function selectionRect() {
    if (!cfg.sceneSel) return null;
    const exact = hitRegions.find((r) => r.scenePath === cfg.sceneSel.path);
    if (exact) return exact;
    const prefix = cfg.sceneSel.path + ".";
    const kids = hitRegions.filter((r) => r.scenePath.startsWith(prefix));
    if (!kids.length) return null;
    return {
      x: Math.min(...kids.map((r) => r.x)),
      y: Math.min(...kids.map((r) => r.y)),
      w: Math.max(...kids.map((r) => r.x + r.w)) - Math.min(...kids.map((r) => r.x)),
      h: Math.max(...kids.map((r) => r.y + r.h)) - Math.min(...kids.map((r) => r.y)),
    };
  }

  function selectionCorners(rect) {
    return {
      nw: [rect.x, rect.y],
      ne: [rect.x + rect.w, rect.y],
      sw: [rect.x, rect.y + rect.h],
      se: [rect.x + rect.w, rect.y + rect.h],
    };
  }

  function cornerAt(mx, my, rect) {
    if (!rect) return null;
    for (const [name, [x, y]] of Object.entries(selectionCorners(rect))) {
      if (Math.abs(mx - x) <= 9 && Math.abs(my - y) <= 9) return name;
    }
    return null;
  }

  function drawBackdrop() {
    const g = ctx.createLinearGradient(0, 0, 1920, 1080);
    g.addColorStop(0, "#243b52");
    g.addColorStop(0.55, "#3a5672");
    g.addColorStop(1, "#2a4158");
    ctx.fillStyle = g;
    ctx.fillRect(0, 0, 1920, 1080);

    // Subtle geometric mp_ui_viewer accents
    ctx.save();
    ctx.fillStyle = "rgba(18, 28, 40, 0.28)";
    ctx.beginPath();
    ctx.moveTo(0, 1080);
    ctx.lineTo(680, 0);
    ctx.lineTo(1060, 0);
    ctx.lineTo(380, 1080);
    ctx.closePath();
    ctx.fill();
    ctx.restore();

    if (cfg.operator && cfg.screen !== "servers" && cfg.screen !== "options" && cfg.screen !== "symbol") {
      drawOperatorSilhouette();
    }
  }

  function drawOperatorSilhouette() {
    ctx.save();
    const ox = 1360, oy = 310;
    const rad = ctx.createRadialGradient(ox, oy + 260, 20, ox, oy + 260, 290);
    rad.addColorStop(0, "rgba(140, 200, 255, 0.16)");
    rad.addColorStop(1, "rgba(0, 0, 0, 0)");
    ctx.fillStyle = rad;
    ctx.fillRect(ox - 300, oy - 60, 600, 760);

    ctx.fillStyle = "rgba(14, 20, 28, 0.55)";
    ctx.strokeStyle = "rgba(232, 168, 56, 0.25)";
    ctx.lineWidth = 1.5;
    // Head
    ctx.beginPath();
    ctx.arc(ox, oy, 38, 0, Math.PI * 2);
    ctx.fill();
    ctx.stroke();
    // Torso & legs silhouette
    ctx.beginPath();
    ctx.moveTo(ox - 78, oy + 58);
    ctx.lineTo(ox + 78, oy + 58);
    ctx.lineTo(ox + 95, oy + 280);
    ctx.lineTo(ox + 58, oy + 690);
    ctx.lineTo(ox + 12, oy + 690);
    ctx.lineTo(ox, oy + 360);
    ctx.lineTo(ox - 12, oy + 690);
    ctx.lineTo(ox - 58, oy + 690);
    ctx.lineTo(ox - 95, oy + 280);
    ctx.closePath();
    ctx.fill();
    ctx.stroke();

    ctx.fillStyle = "rgba(242, 244, 247, 0.45)";
    ctx.font = "12px 'Segoe UI'";
    ctx.textAlign = "center";
    ctx.fillText("3D OPERATOR ZONE (mp_ui_viewer)", ox, oy + 712);
    ctx.restore();
  }

  function drawHeader() {
    const h = cfg.headerH;
    ctx.fillStyle = cfg.theme === 6 ? hexToRgba(cfg.header, cfg.headerAlpha) : "rgba(16, 30, 48, 0.85)";
    ctx.fillRect(0, 0, 1920, h);
    ctx.fillStyle = cfg.theme === 6 ? cfg.border : "#2b6aa8";
    ctx.fillRect(0, h, 1920, Math.max(1, cfg.borderW));
    if (cfg.theme === 6 && cfg.headerAccentW > 0) {
      ctx.fillStyle = cfg.accent;
      ctx.fillRect(0, 0, cfg.headerAccentW, h);
    }

    // Logo block
    ctx.fillStyle = "#52c0ff";
    ctx.font = fontSpec(20, "bold");
    ctx.textAlign = "left";
    ctx.fillText("CALL OF DUTY", 148, 28);
    ctx.fillStyle = "#c8e6ff";
    ctx.font = fontSpec(12);
    ctx.fillText("ONLINE  //  3.19", 156, 48);
    addHit("myCODOLogo", 136, 8, 170, 50, () => setScreen("home"));

    const nt = cfg.navTabs && cfg.navTabs.length === 4 ? cfg.navTabs : ["HOME", "PLAY", "BARRACKS", "ARMORY"];
    const tabs = cfg.theme === 6
      ? [
          { label: nt[0], screen: "home", match: () => cfg.screen === "home" },
          { label: nt[1], screen: "servers", match: () => cfg.screen === "servers" || cfg.screen === "custom" },
          { label: nt[2], screen: "home", match: () => false },
          { label: nt[3], screen: "armory", match: () => cfg.screen === "armory" || cfg.screen === "tooltip" },
        ]
      : [
          { label: "GAME LOBBY", screen: "home", match: () => cfg.screen === "home" },
          { label: "PLAY", screen: "servers", match: () => cfg.screen === "servers" || cfg.screen === "custom" },
          { label: "CAREER", screen: "home", match: () => false },
          { label: "STORE", screen: "home", match: () => false },
          { label: "INVENTORY", screen: "armory", match: () => cfg.screen === "armory" },
        ];

    let tx = 360;
    tabs.forEach((t) => {
      const w = Math.max(92, t.label.length * 14 + 34);
      const active = t.match();
      const hov = isHover(tx, 0, w, h);
      if (active) {
        ctx.fillStyle = cfg.theme === 6 ? "rgba(56, 132, 200, 0.35)" : "rgba(66, 172, 255, 0.35)";
        ctx.fillRect(tx, 0, w, h);
        ctx.fillStyle = cfg.theme === 6 ? cfg.accent : "#42c5ff";
        ctx.fillRect(tx, h - 3, w, 3);
      } else if (hov) {
        ctx.fillStyle = "rgba(255,255,255,0.06)";
        ctx.fillRect(tx, 0, w, h);
      }
      ctx.fillStyle = active || hov ? cfg.text : cfg.muted;
      ctx.font = fontSpec(18, "600");
      ctx.textAlign = "center";
      ctx.fillText(t.label, tx + w / 2, h * 0.62);
      addHit(`PrimaryNav.${t.label}`, tx, 0, w, h, () => setScreen(t.screen));
      tx += w + 8;
    });

    // Player calling card pill (top-right)
    ctx.fillStyle = "rgba(24, 30, 38, 0.9)";
    ctx.strokeStyle = cfg.accent;
    ctx.lineWidth = Math.max(1, cfg.borderW);
    ctx.fillRect(1380, 10, 360, 48);
    ctx.strokeRect(1380, 10, 360, 48);
    ctx.fillStyle = cfg.text;
    ctx.font = fontSpec(16, "600");
    ctx.textAlign = "left";
    ctx.fillText("juuzou  |  LV 70", 1400, 39);
    addHit("myPlayerCardTop", 1380, 10, 360, 48);
  }

  function drawFooter() {
    if (cfg.theme !== 6) return;
    const fy = 1080 - cfg.footerH;
    ctx.fillStyle = hexToRgba(cfg.header, cfg.footerAlpha);
    ctx.fillRect(0, fy, 1920, cfg.footerH);
    ctx.fillStyle = cfg.border;
    ctx.fillRect(0, fy, 1920, Math.max(1, cfg.borderW));
    ctx.fillStyle = cfg.accent;
    ctx.fillRect(cfg.bladeX, fy, 48, 2);
    ctx.fillStyle = cfg.muted;
    ctx.font = fontSpec(cfg.footerSize);
    ctx.textAlign = "left";
    ctx.fillText(cfg.footerText, cfg.bladeX, fy + cfg.footerH * 0.62);
    addHit("FooterPromptBar", 0, fy, 1920, cfg.footerH);
  }

  function drawHomeView() {
    if (cfg.theme !== 6) {
      // Stock layout preview
      ctx.fillStyle = "rgba(18, 42, 68, 0.85)";
      ctx.strokeStyle = "#3a8bd6";
      ctx.fillRect(56, 160, 450, 740);
      ctx.strokeRect(56, 160, 450, 740);
      ctx.fillStyle = "#f2f4f7";
      ctx.font = "18px 'Segoe UI'";
      ctx.textAlign = "left";
      ctx.fillText("Daily / Weekly / Career Challenges (Stock)", 76, 195);
      addHit("myChallengeChecklist", 56, 160, 450, 740);
      ctx.fillStyle = "rgba(40, 52, 66, 0.7)";
      ctx.fillRect(540, 290, 720, 260);
      ctx.fillText("Featured Web Ad Placeholder (Stock)", 565, 330);
      addHit("myFeaturedSlideShow", 540, 290, 720, 260);
      return;
    }

    const bx = cfg.bladeX;
    const by = cfg.bladeY;
    const bw = cfg.bladeW;
    ctx.textAlign = "left";
    ctx.fillStyle = cfg.muted;
    ctx.font = fontSpec(cfg.eyebrowSize);
    ctx.fillText(cfg.eyebrowText, bx, by + 12);
    ctx.fillStyle = cfg.text;
    ctx.font = fontSpec(cfg.titleSize, "600");
    ctx.fillText(cfg.titleText, bx, by + 20 + cfg.titleSize);
    ctx.fillStyle = cfg.accent;
    ctx.fillRect(bx, by + 64, 64, 2);
    ctx.fillStyle = cfg.border;
    ctx.fillRect(bx + 64, by + 65, bw - 64, 1);

    const defaultRows = [
      { label: "SERVER BROWSER", sub: "Community & LAN Dedicated Servers", featured: true },
      { label: "CUSTOM GAME", sub: "Private Match, Bots & Map Select", featured: false },
      { label: "CREATE A CLASS", sub: "Loadouts, Weapons, Perks & Streaks", featured: false },
      { label: "THEATER", sub: "Match Replays, Demos & Clips", featured: false },
      { label: "CHALLENGES", sub: "Toggle Daily, Weekly & Career", featured: false },
    ];
    const rows = (cfg.bladeRows && cfg.bladeRows.length > 0 ? cfg.bladeRows : defaultRows).map((r) => {
      const up = (r.label || "").toUpperCase();
      let act = () => {};
      if (up.includes("SERVER")) act = () => setScreen("servers");
      else if (up.includes("CUSTOM") || up.includes("THEATER")) act = () => setScreen("custom");
      else if (up.includes("CLASS") || up.includes("ARMORY") || up.includes("LOADOUT")) act = () => setScreen("armory");
      else if (up.includes("CHALLENGE")) act = () => { challengesOpen = !challengesOpen; };
      return { title: r.label, sub: r.sub, featured: !!r.featured, act };
    });

    rows.forEach((r, i) => {
      const ry = by + 84 + i * (cfg.rowH + cfg.rowGap);
      const hov = isHover(bx, ry, bw, cfg.rowH);
      ctx.fillStyle = hov
        ? hexToRgba(cfg.panelHover, cfg.alphaHover)
        : (r.featured ? hexToRgba(cfg.panelFeatured, cfg.alpha) : hexToRgba(cfg.panel, cfg.alpha));
      ctx.strokeStyle = hov ? cfg.accent : (r.featured ? cfg.borderFeatured : cfg.border);
      ctx.lineWidth = cfg.borderW;
      ctx.fillRect(bx, ry, bw, cfg.rowH);
      if (cfg.borderW > 0) ctx.strokeRect(bx, ry, bw, cfg.rowH);
      if ((hov || r.featured) && cfg.accentBarW > 0) {
        ctx.fillStyle = cfg.accent;
        ctx.fillRect(bx, ry, hov ? Math.max(cfg.accentBarW + 2, cfg.accentBarHoverW) : cfg.accentBarW, cfg.rowH);
      }
      ctx.fillStyle = r.featured ? cfg.textFeatured : cfg.text;
      ctx.font = fontSpec(cfg.rowLabelSize, "600");
      ctx.fillText(r.title, bx + 20, ry + Math.round(cfg.rowH * 0.44));
      ctx.fillStyle = cfg.muted;
      ctx.font = fontSpec(cfg.rowSubSize);
      ctx.fillText(r.sub, bx + 20, ry + Math.round(cfg.rowH * 0.76));
      addHit(`Blade.${r.title}`, bx, ry, bw, cfg.rowH, r.act);
    });

    if (challengesOpen) {
      const cx = 1320, cy = 132, cw = 480, ch = 680;
      ctx.fillStyle = hexToRgba(cfg.panel, 0.92);
      ctx.strokeStyle = cfg.border;
      ctx.fillRect(cx, cy, cw, ch);
      ctx.strokeRect(cx, cy, cw, ch);
      ctx.fillStyle = cfg.accent;
      ctx.fillRect(cx, cy, cw, 2);
      ctx.fillStyle = cfg.text;
      ctx.font = "600 18px 'Segoe UI'";
      ctx.fillText("DAILY & WEEKLY CHALLENGES", cx + 18, cy + 32);
      addHit("myChallengeChecklist", cx, cy, cw, ch);
    }
  }

  function drawBreadcrumb(title) {
    if (cfg.theme !== 6) return;
    const x = cfg.bladeX, y = 92;
    const bhov = isHover(x, y, 176, 38);
    ctx.fillStyle = bhov ? "#1A222C" : hexToRgba(cfg.panel, 0.92);
    ctx.strokeStyle = bhov ? cfg.accent : cfg.border;
    ctx.fillRect(x, y, 176, 38);
    ctx.strokeRect(x, y, 176, 38);
    ctx.fillStyle = cfg.text;
    ctx.font = "600 14px 'Segoe UI'";
    ctx.textAlign = "left";
    ctx.fillText("<  BACK TO MENU", x + 16, y + 24);
    addHit("Breadcrumb.Back", x, y, 176, 38, () => setScreen("home"));

    ctx.fillStyle = cfg.accent;
    ctx.fillRect(x + 194, y + 8, 3, 22);
    ctx.fillStyle = cfg.text;
    ctx.font = "600 22px 'Segoe UI'";
    ctx.fillText(title, x + 210, y + 26);

    const pills = [
      { label: "SERVER BROWSER", x: x + 600, s: "servers" },
      { label: "CUSTOM GAME", x: x + 780, s: "custom" },
      { label: "THEATER", x: x + 960, s: "theater" },
    ];
    pills.forEach((p) => {
      const isAct = cfg.screen === p.s;
      const hov = isHover(p.x, y, 168, 38);
      ctx.fillStyle = isAct ? hexToRgba(cfg.pillActiveFill, 0.96) : (hov ? hexToRgba(cfg.panelHover, 0.94) : hexToRgba(cfg.panel, 0.92));
      ctx.strokeStyle = isAct || hov ? cfg.accent : cfg.border;
      ctx.lineWidth = Math.max(1, cfg.borderW);
      ctx.fillRect(p.x, y, 168, 38);
      ctx.strokeRect(p.x, y, 168, 38);
      if (isAct || hov) {
        ctx.fillStyle = cfg.accent;
        ctx.fillRect(p.x, y + 35, 168, 3);
      }
      ctx.fillStyle = cfg.text;
      ctx.font = fontSpec(cfg.pillSize, "600");
      ctx.textAlign = "center";
      ctx.fillText(p.label, p.x + 84, y + 24);
      addHit(`SwitchPill.${p.label}`, p.x, y, 168, 38, () => setScreen(p.s === "theater" ? "custom" : p.s));
    });
  }

  function drawServerBrowser() {
    drawBreadcrumb("SERVER BROWSER");
    const px = cfg.bladeX, py = 156, pw = 1540, ph = 690;
    ctx.fillStyle = hexToRgba(cfg.panel, 0.94);
    ctx.strokeStyle = cfg.border;
    ctx.fillRect(px, py, pw, ph);
    ctx.strokeRect(px, py, pw, ph);
    ctx.fillStyle = cfg.accent;
    ctx.fillRect(px, py, pw, 2);

    ctx.textAlign = "left";
    ctx.fillStyle = cfg.text;
    ctx.font = "600 26px 'Segoe UI'";
    ctx.fillText("SERVER BROWSER", px + 24, py + 42);
    ctx.fillStyle = cfg.muted;
    ctx.font = "14px 'Segoe UI'";
    ctx.fillText("3 servers listed, 3 answered (preview)", px + 24, py + 68);

    // Column header
    ctx.fillStyle = "#161B21";
    ctx.fillRect(px + 24, py + 126, pw - 48, 32);
    ctx.fillStyle = cfg.accent;
    ctx.font = "600 14px 'Segoe UI'";
    ctx.fillText("SERVER NAME", px + 36, py + 147);
    ctx.fillText("MAP", px + 600, py + 147);
    ctx.fillText("MODE", px + 870, py + 147);
    ctx.fillText("PLAYERS", px + 1020, py + 147);
    ctx.fillText("PING", px + 1140, py + 147);
    ctx.fillText("STATUS / ADDRESS", px + 1240, py + 147);

    MOCK_SERVERS.forEach((sv, idx) => {
      const ry = py + 162 + idx * 36;
      const sel = idx === selectedServer;
      ctx.fillStyle = sel ? "#292318" : (idx % 2 === 0 ? "#13181E" : "#101419");
      ctx.fillRect(px + 24, ry, pw - 48, 34);
      if (sel) {
        ctx.fillStyle = cfg.accent;
        ctx.fillRect(px + 24, ry, 4, 34);
      }
      ctx.fillStyle = cfg.text;
      ctx.font = "15px 'Segoe UI'";
      ctx.fillText(sv.name, px + 36, ry + 22);
      ctx.fillStyle = "#B4BCC8";
      ctx.fillText(sv.map, px + 600, ry + 22);
      ctx.fillText(sv.mode, px + 870, ry + 22);
      ctx.fillStyle = cfg.text;
      ctx.fillText(sv.ply, px + 1020, ry + 22);
      ctx.fillStyle = "#46C97E";
      ctx.fillText(sv.ping, px + 1140, ry + 22);
      ctx.fillStyle = cfg.muted;
      ctx.fillText(sv.addr, px + 1240, ry + 22);
      addHit(`ServerRow.${idx}`, px + 24, ry, pw - 48, 34, () => { selectedServer = idx; });
    });

    // Join CTA
    ctx.fillStyle = "#e87818";
    ctx.fillRect(px + 1300, py + 614, 216, 46);
    ctx.fillStyle = "#ffffff";
    ctx.font = "600 16px 'Segoe UI'";
    ctx.textAlign = "center";
    ctx.fillText("JOIN SERVER", px + 1408, py + 643);
    addHit("ServerBrowser.Join", px + 1300, py + 614, 216, 46);
  }

  function drawCustomGame() {
    drawBreadcrumb("CUSTOM GAME");
    ctx.fillStyle = hexToRgba(cfg.panel, 0.9);
    ctx.strokeStyle = cfg.border;
    ctx.fillRect(120, 210, 760, 680);
    ctx.strokeRect(120, 210, 760, 680);
    ctx.fillStyle = cfg.accent;
    ctx.fillRect(120, 210, 760, 2);
    ctx.fillStyle = cfg.text;
    ctx.font = "600 20px 'Segoe UI'";
    ctx.textAlign = "left";
    ctx.fillText("CREATE ROOM  (Find Room Hidden)", 142, 248);

    const modes = ["Team Deathmatch", "Domination", "Demolition", "Free-for-all", "Search & Destroy", "Diamond Grab"];
    modes.forEach((m, i) => {
      const col = i % 2, row = Math.floor(i / 2);
      const mx = 142 + col * 356, my = 274 + row * 72;
      ctx.fillStyle = i === 0 ? "#c86812" : "#162436";
      ctx.strokeStyle = i === 0 ? cfg.accent : "#2c4c70";
      ctx.fillRect(mx, my, 340, 60);
      ctx.strokeRect(mx, my, 340, 60);
      ctx.fillStyle = cfg.text;
      ctx.font = "600 17px 'Segoe UI'";
      ctx.fillText(m, mx + 16, my + 36);
      addHit(`CreateMode.${m}`, mx, my, 340, 60);
    });

    ctx.fillStyle = hexToRgba(cfg.panel, 0.9);
    ctx.strokeStyle = cfg.border;
    ctx.fillRect(910, 210, 880, 680);
    ctx.strokeRect(910, 210, 880, 680);
    ctx.fillStyle = cfg.text;
    ctx.fillText("Map & Room Info", 936, 248);
    ctx.fillStyle = "#e87818";
    ctx.fillRect(1510, 816, 260, 56);
    ctx.fillStyle = "#fff";
    ctx.textAlign = "center";
    ctx.font = "600 20px 'Segoe UI'";
    ctx.fillText("Create Room", 1640, 851);
    addHit("CustomGame.CreateRoom", 1510, 816, 260, 56, () => setScreen("options"));
  }

  function drawArmory() {
    const subTabs = ["CREATE A CLASS", "OPERATORS", "KILLSTREAKS", "CALLING CARD"];
    let sx = 120;
    subTabs.forEach((t, i) => {
      const w = t.length * 11 + 42;
      ctx.fillStyle = i === 0 ? "rgba(66, 172, 255, 0.35)" : "rgba(18, 28, 42, 0.85)";
      ctx.fillRect(sx, 76, w, 40);
      if (i === 0) {
        ctx.fillStyle = "#42c5ff";
        ctx.fillRect(sx, 113, w, 3);
      }
      ctx.fillStyle = i === 0 ? "#fff" : "#80bfff";
      ctx.font = "600 15px 'Segoe UI'";
      ctx.textAlign = "center";
      ctx.fillText(t, sx + w / 2, 102);
      addHit(`LoadoutTab.${t}`, sx, 76, w, 40);
      sx += w + 8;
    });

    ctx.fillStyle = "rgba(18, 38, 60, 0.82)";
    ctx.strokeStyle = "#3a8bd6";
    ctx.fillRect(120, 170, 260, 390);
    ctx.strokeRect(120, 170, 260, 390);
    ctx.fillStyle = cfg.text;
    ctx.textAlign = "left";
    ctx.font = "600 16px 'Segoe UI'";
    ctx.fillText("Custom Loadout 1..5", 140, 210);
    addHit("myLoadoutFilter", 120, 170, 260, 390);

    ctx.fillStyle = "rgba(18, 38, 60, 0.78)";
    ctx.fillRect(410, 170, 860, 740);
    ctx.strokeRect(410, 170, 860, 740);
    ctx.fillStyle = cfg.text;
    ctx.fillText("Pick-10 Class Editor (9/10) — Operator Visible on Right", 434, 210);
    addHit("myLoadout", 410, 170, 860, 740);
  }

  function drawAdvancedOptions() {
    ctx.fillStyle = "rgba(0, 0, 0, 0.55)";
    ctx.fillRect(0, 0, 1920, 1080);
    const px = 517, py = 130, pw = 885, ph = 820;
    ctx.fillStyle = "#0e1620";
    ctx.strokeStyle = "#3a8bd6";
    ctx.fillRect(px, py, pw, ph);
    ctx.strokeRect(px, py, pw, ph);
    ctx.fillStyle = "#040608";
    ctx.fillRect(px + 20, py + 20, pw - 40, 56);
    ctx.fillStyle = "#fff";
    ctx.font = "bold 28px 'Segoe UI'";
    ctx.textAlign = "left";
    ctx.fillText("Advanced Options", px + 36, py + 58);

    const rows = [
      ["Time Limit", "10:00"],
      ["Score Limit", "30"],
      ["Respawn Delay", "0"],
      ["Health", "100"],
      ["Killcam", "On"],
      ["Headshots Only", "Off"],
      ["AI Toggle", "Off"],
      ["Cheats (sv_cheats)", "On  (r1_opt_cheats)", true],
      ["Bot Count", "6  (scr_codol_bots)", true],
      ["Bot Auto-Fill", "Fill to 8  (scr_codol_botfill)", true],
      ["Bot Difficulty", "Hardened  (sv_botDifficulty)", true],
      ["Legacy Weapon Feel (MW2)", "Off  (bg_legacyTimings/Anims/DoubleTap)", true],
    ];
    rows.forEach(([k, v, custom], i) => {
      const ry = py + 140 + i * 50;
      ctx.fillStyle = custom ? "#1c1810" : "#152130";
      ctx.strokeStyle = custom ? cfg.accent : "#294666";
      ctx.fillRect(px + 32, ry, pw - 64, 40);
      ctx.strokeRect(px + 32, ry, pw - 64, 40);
      ctx.fillStyle = custom ? "#F5C25C" : cfg.text;
      ctx.font = "16px 'Segoe UI'";
      ctx.fillText(k, px + 48, ry + 26);
      ctx.fillStyle = "#c8d6e5";
      ctx.fillText(v, px + 560, ry + 26);
      addHit(`AdvOpt.${k}`, px + 32, ry, pw - 64, 40);
    });
  }

  function drawWeaponTooltip() {
    const tx = 640, ty = 190, tw = 320, th = 420;
    ctx.fillStyle = "rgba(18, 22, 28, 0.94)";
    ctx.strokeStyle = "#3a4554";
    ctx.fillRect(tx, ty, tw, th);
    ctx.strokeRect(tx, ty, tw, th);
    ctx.fillStyle = "#b84dff";
    ctx.fillRect(tx, ty, tw, 30);
    ctx.fillStyle = "#080a0d";
    ctx.font = "600 14px 'Segoe UI'";
    ctx.textAlign = "right";
    ctx.fillText("EPIC Shotguns", tx + tw - 12, ty + 20);

    ctx.textAlign = "left";
    ctx.fillStyle = "#b84dff";
    ctx.font = "600 20px 'Segoe UI'";
    ctx.fillText("Winchester M1887", tx + 16, ty + 62);

    const stats = [
      ["DAMAGE", 50],
      ["RANGE", 9],
      ["ADS", 42],
      ["STABILITY", 37],
      ["HIPFIRE", 78],
      ["MOBILITY", 88],
    ];
    stats.forEach(([lbl, val], i) => {
      const sy = ty + 96 + i * 30;
      ctx.fillStyle = "#f2f4f7";
      ctx.font = "11px 'Segoe UI'";
      ctx.fillText(lbl, tx + 24, sy + 12);
      ctx.fillStyle = "#1c222a";
      ctx.fillRect(tx + 114, sy + 2, 140, 12);
      ctx.fillStyle = "#cfd6df";
      ctx.fillRect(tx + 114, sy + 2, Math.round(140 * val / 100), 12);
      ctx.textAlign = "right";
      ctx.fillStyle = "#f2f4f7";
      ctx.font = "600 14px 'Segoe UI'";
      ctx.fillText(String(val), tx + tw - 16, sy + 13);
      ctx.textAlign = "left";
    });

    ctx.fillStyle = "#b4bcc8";
    ctx.font = "10px 'Segoe UI'";
    ctx.textAlign = "center";
    ctx.fillText("Single Shot", tx + 62, ty + 312);
    ctx.fillText("FIRE RATE", tx + 162, ty + 298);
    ctx.fillText("MAG SIZE", tx + 258, ty + 298);
    ctx.fillStyle = "#fff";
    ctx.font = "bold 16px 'Segoe UI'";
    ctx.fillText("0.88", tx + 162, ty + 320);
    ctx.fillText("10", tx + 258, ty + 320);
    addHit("WeaponStatsGraph", tx, ty, tw, th);
  }

  function getAtlasImg(fileName) {
    if (!fileName) return null;
    if (imageCache.has(fileName)) return imageCache.get(fileName);
    const entry = { img: new Image(), ready: false, failed: false };
    entry.img.onload = () => { entry.ready = true; render(); };
    entry.img.onerror = () => { entry.failed = true; };
    entry.img.src = `/api/image?name=${encodeURIComponent(fileName)}`;
    imageCache.set(fileName, entry);
    return entry;
  }

  // ---------------------------------------------------------------------
  // Real .gfx scene renderer (shape paths, text, atlases, masks, timelines)
  // ---------------------------------------------------------------------
  function hexToRgb(hex) {
    const h = (hex || "#FFFFFF").replace("#", "");
    const n = parseInt(h, 16);
    return [(n >> 16) & 255, (n >> 8) & 255, n & 255];
  }

  function clamp255(v) {
    return Math.max(0, Math.min(255, Math.round(v)));
  }

  function colorStr(c, cx, alpha = 1) {
    if (!c) return "rgba(0,0,0,0)";
    let r = c[0], g = c[1], b = c[2];
    let a = (c[3] === undefined ? 255 : c[3]) / 255;
    if (cx) {
      r = r * cx[0] + cx[4];
      g = g * cx[1] + cx[5];
      b = b * cx[2] + cx[6];
      a = a * cx[3] + cx[7] / 255;
    }
    return `rgba(${clamp255(r)},${clamp255(g)},${clamp255(b)},${Math.max(0, Math.min(1, a * alpha))})`;
  }

  function cxAlpha(cx) {
    return cx ? Math.max(0, Math.min(1, cx[3] + cx[7] / 255)) : 1;
  }

  function matMul(a, b) {
    return [
      a[0] * b[0] + a[2] * b[1],
      a[1] * b[0] + a[3] * b[1],
      a[0] * b[2] + a[2] * b[3],
      a[1] * b[2] + a[3] * b[3],
      a[0] * b[4] + a[2] * b[5] + a[4],
      a[1] * b[4] + a[3] * b[5] + a[5],
    ];
  }

  function sceneFrameIndex(frameObj, clock) {
    const count = Math.max(1, (frameObj.frames || []).length);
    if (!cfg.scenePlaying) return ((cfg.sceneFrameOffset | 0) % count + count) % count;
    const fps = (cfg.scene && cfg.scene.stage && cfg.scene.stage.fps) || 30;
    return Math.floor(clock * fps) % count;
  }

  function addSubpath(path, cmds) {
    for (const c of cmds) {
      if (c[0] === 0) path.moveTo(c[1], c[2]);
      else if (c[0] === 1) path.lineTo(c[1], c[2]);
      else if (c[0] === 2) path.quadraticCurveTo(c[1], c[2], c[3], c[4]);
    }
    path.closePath();
  }

  function sceneImageById(id) {
    const images = (cfg.scene && cfg.scene.images) || {};
    if (images[id]) return images[id];
    for (const key of Object.keys(images)) {
      if ((parseInt(key, 10) & 0xFFFF) === id) return images[key];
    }
    return null;
  }

  function sceneExternalIdForLow(low) {
    const images = (cfg.scene && cfg.scene.images) || {};
    if (images[low]) return low;
    for (const key of Object.keys(images)) {
      if ((parseInt(key, 10) & 0xFFFF) === low) return parseInt(key, 10);
    }
    return low;
  }

  function atlasFileFor(externalId, lowId, fallback) {
    const ext = (cfg.atlas && cfg.atlas.external) || {};
    return ext[String(externalId)] || ext[String(lowId)] || fallback;
  }

  function atlasRectFor(subId, fallback) {
    const rects = (cfg.atlas && cfg.atlas.subImages) || {};
    return rects[String(subId)] || fallback;
  }

  function fillPaint(style, node, cx) {
    if (!style) return null;
    if (style.kind === "solid") return colorStr(style.color, cx);
    if (style.kind === "linear" || style.kind === "radial" || style.kind === "focal") {
      const stops = (style.gradient && style.gradient.stops) || [];
      const m = style.matrix || [1, 0, 0, 1, 0, 0];
      let g;
      if (style.kind === "linear") {
        g = ctx.createLinearGradient(m[4], m[5], m[4] + m[0], m[5] + m[1]);
      } else {
        const b = node.bounds || [0, 0, 100, 100];
        const r = Math.max(1, Math.hypot(b[2] - b[0], b[3] - b[1]) / 2);
        g = ctx.createRadialGradient(m[4], m[5], 0, m[4], m[5], r);
      }
      for (const s of stops) {
        g.addColorStop(Math.max(0, Math.min(1, s[0] / 255)), colorStr([s[1], s[2], s[3], s[4]], cx));
      }
      return g;
    }
    if (style.kind === "bitmap") {
      const scene = cfg.scene || {};
      let imageId = style.imageId;
      let rect = null;
      let subId = null;
      const si = scene.subImages && scene.subImages[imageId];
      if (si) {
        subId = imageId;
        rect = atlasRectFor(subId, si.rect);
        imageId = si.imageId;
      }
      const img = sceneImageById(imageId);
      const file = atlasFileFor(sceneExternalIdForLow(imageId), imageId, img && img.fileName);
      const entry = file && getAtlasImg(file);
      if (entry && entry.ready) {
        try {
          const pattern = ctx.createPattern(entry.img, style.repeat ? "repeat" : "no-repeat");
          const m = style.matrix || [1, 0, 0, 1, 0, 0];
          if (rect && pattern.setTransform && typeof DOMMatrix !== "undefined") {
            pattern.setTransform(new DOMMatrix([
              m[0], m[1], m[2], m[3],
              m[4] - (rect[0] * m[0] + rect[1] * m[2]),
              m[5] - (rect[0] * m[1] + rect[1] * m[3]),
            ]));
          }
          return pattern;
        } catch (_) {}
      }
      return "rgba(232,168,56,0.18)";
    }
    return "rgba(180,70,220,0.25)";
  }

  function recordSceneHit(pathKey, node, info) {
    if (suppressHits) return;
    if (!node || !node.bounds) return;
    const b = node.bounds;
    const m = ctx.getTransform();
    const xs = [];
    const ys = [];
    for (const [x, y] of [[b[0], b[1]], [b[2], b[1]], [b[2], b[3]], [b[0], b[3]]]) {
      xs.push(m.a * x + m.c * y + m.e);
      ys.push(m.b * x + m.d * y + m.f);
    }
    const x1 = Math.min(...xs), x2 = Math.max(...xs);
    const y1 = Math.min(...ys), y2 = Math.max(...ys);
    if (x2 - x1 < 1 || y2 - y1 < 1) return;
    hitRegions.push({
      id: `gfx ${node.type} #${info.id}${info.name ? " " + info.name : ""}`,
      x: x1, y: y1, w: x2 - x1, h: y2 - y1,
      scenePath: pathKey,
      nodeId: info.id,
      nodeType: node.type,
      nodeName: info.name || "",
      varName: node.varName || "",
      text: node.text || "",
    });
  }

  function drawShapeNode(node, cx, pathKey, name) {
    const groups = new Map();
    for (const sp of node.paths || []) {
      const key = `${sp.f0}|${sp.f1}|${sp.line}`;
      let group = groups.get(key);
      if (!group) {
        group = { f0: sp.f0, f1: sp.f1, line: sp.line, path: new Path2D() };
        groups.set(key, group);
      }
      addSubpath(group.path, sp.cmds);
    }
    const rule = node.winding ? "nonzero" : "evenodd";
    for (const group of groups.values()) {
      const fills = node.fills || [];
      for (const idx of [group.f0, group.f1]) {
        if (idx === undefined || idx < 0 || !fills[idx]) continue;
        const paint = fillPaint(fills[idx], node, cx);
        if (!paint) continue;
        ctx.fillStyle = paint;
        ctx.fill(group.path, rule);
      }
      const lines = node.lines || [];
      const line = group.line >= 0 ? lines[group.line] : null;
      if (line) {
        ctx.strokeStyle = line.fill ? fillPaint(line.fill, node, cx) : colorStr(line.color, cx);
        ctx.lineWidth = Math.max(0.5, line.width || 1);
        ctx.stroke(group.path);
      }
    }
    recordSceneHit(pathKey, node, { id: node.id, name });
  }

  function textFallbackFamily(face) {
    const f = (face || "").toLowerCase();
    if (f.includes("agency")) return "'Agency FB', 'Bahnschrift Condensed', 'Arial Narrow', sans-serif";
    if (f.includes("arial")) return "Arial, 'Segoe UI', sans-serif";
    if (f.includes("segoe")) return "'Segoe UI', sans-serif";
    if (f.includes("fzlanting") || f.includes("fzzongyi")) return `'${face}', 'Microsoft YaHei', sans-serif`;
    if (face && !face.startsWith("$")) return `'${face}', 'Microsoft YaHei', 'Segoe UI', sans-serif`;
    return "'FZLanTingHei-R-GBK', 'Microsoft YaHei', 'Segoe UI', sans-serif";
  }

  function sceneFonts() {
    const fonts = (cfg.scene && cfg.scene.fonts) || {};
    return Object.values(fonts);
  }

  function glyphPathFor(font, code) {
    const key = `${font.id}:${code}`;
    let path = glyphPathCache.get(key);
    if (path) return path;
    const glyph = font.glyphs[code];
    path = new Path2D();
    for (const sub of (glyph && glyph.paths) || []) {
      addSubpath(path, sub.cmds);
    }
    glyphPathCache.set(key, path);
    return path;
  }

  function embeddedFontFor(fonts, preferredId, code, face) {
    const f = (face || "").toLowerCase();
    const allow = !f || f.startsWith("$") || f.includes("arial");
    if (!allow) return null;
    const preferred = preferredId !== undefined && preferredId !== null
      ? fonts.find((x) => String(x.id) === String(preferredId)) : null;
    const ordered = preferred ? [preferred, ...fonts] : fonts;
    for (const font of ordered) {
      const glyph = font.glyphs && font.glyphs[code];
      if (glyph && glyph.paths && glyph.paths.length) return font;
    }
    return null;
  }

  function charMetrics(c, fonts, node) {
    const size = Math.max(1, c.size || node.fontSize || 16);
    const code = c.ch.codePointAt(0);
    const font = embeddedFontFor(fonts, node.fontId, code, c.face);
    if (font) {
      const glyph = font.glyphs[code];
      const scale = (size * 20) / font.emUnits;
      return {
        w: Math.max(0, (glyph.advance / 20) * scale) + (c.spacing || 0),
        ascent: Math.max(1, (font.ascent / 20) * scale),
        descent: Math.max(0, (font.descent / 20) * scale),
        size,
        font,
        glyph,
        scale,
        code,
        wEmbedded: true,
      };
    }
    ctx.save();
    ctx.font = `${c.bold ? "600 " : ""}${size}px ${textFallbackFamily(c.face)}`;
    const w = ctx.measureText(c.ch).width + (c.spacing || 0);
    ctx.restore();
    return { w, ascent: size * 0.82, descent: size * 0.22, size, font: null, glyph: null, scale: 1, code, wEmbedded: false };
  }

  function drawTextChar(c, m, pen, baseline, cx, colorCss) {
    if (m.font) {
      const path = glyphPathFor(m.font, m.code);
      ctx.save();
      ctx.translate(pen, baseline);
      ctx.scale(m.scale, m.scale);
      ctx.fillStyle = colorCss;
      ctx.fill(path, "evenodd");
      ctx.restore();
      return;
    }
    ctx.save();
    ctx.font = `${c.bold ? "600 " : ""}${m.size}px ${textFallbackFamily(c.face)}`;
    ctx.fillStyle = colorCss;
    ctx.textAlign = "left";
    ctx.textBaseline = "alphabetic";
    ctx.fillText(c.ch, pen, baseline);
    ctx.restore();
  }

  function textParagraphs(node) {
    if (node.textRuns && node.textRuns.length) return node.textRuns;
    return [{
      align: node.align || "left",
      runs: [{
        text: node.text || "",
        size: node.fontSize || 16,
        color: node.color || "#FFFFFF",
        face: node.fontClass || "",
        bold: false,
        spacing: 0,
      }],
    }];
  }

  function drawTextNode(node, cx, pathKey, name) {
    if (!node.bounds) return;
    const scene = cfg.scene || {};
    const fonts = sceneFonts();
    const b = node.bounds;
    const x1 = b[0], y1 = b[1], x2 = b[2];
    const maxW = Math.max(1, (x2 - x1) - (node.leftMargin || 0) - (node.rightMargin || 0));
    const nodeOverride = cfg.sceneOverrides[pathKey] || {};
    const sessionText = (cfg.session && cfg.sessionText && cfg.sessionText[pathKey] !== undefined)
      ? cfg.sessionText[pathKey] : null;
    const overrideText = sessionText !== null ? sessionText : nodeOverride.text;
    const paragraphs = overrideText !== undefined && overrideText !== ""
      ? [{
        align: node.align || "left",
        runs: [{
          text: overrideText,
          size: node.fontSize || 16,
          color: node.color || "#FFFFFF",
          face: node.fontClass || "",
          bold: false,
          spacing: 0,
        }],
      }]
      : textParagraphs(node);
    let cursorY = y1 + (node.leading || 0);

    ctx.save();
    ctx.globalAlpha *= cxAlpha(cx);
    for (const para of paragraphs) {
      const chars = [];
      for (const run of para.runs || []) {
        const text = run.text || "";
        for (let i = 0; i < text.length;) {
          const cp = text.codePointAt(i);
          const ch = String.fromCodePoint(cp);
          i += ch.length;
          if (ch === "\n") {
            chars.push({ lineBreak: true });
            continue;
          }
          chars.push({
            ch,
            size: Math.max(1, run.size || node.fontSize || 16),
            color: run.color || node.color || "#FFFFFF",
            face: run.face || node.fontClass || "",
            bold: !!run.bold,
            spacing: run.spacing || 0,
          });
        }
      }

      const lines = [];
      let line = [];
      let lineWidth = 0;
      const wrap = !!node.wordWrap;
      for (const c of chars) {
        if (c.lineBreak) {
          lines.push(line);
          line = [];
          lineWidth = 0;
          continue;
        }
        const m = charMetrics(c, fonts, node);
        if (wrap && line.length && lineWidth + m.w > maxW) {
          const lastSpace = line.map((e) => e.c.ch === " ").lastIndexOf(true);
          if (lastSpace > 0) {
            const carry = line.splice(lastSpace + 1);
            lines.push(line);
            line = carry;
            lineWidth = carry.reduce((acc, e) => acc + e.m.w, 0);
          } else {
            lines.push(line);
            line = [];
            lineWidth = 0;
          }
        }
        line.push({ c, m });
        lineWidth += m.w;
      }
      if (line.length || !lines.length) lines.push(line);

      for (const ln of lines) {
        if (!ln.length) {
          cursorY += (node.fontSize || 16) * 1.2;
          continue;
        }
        const width = ln.reduce((acc, e) => acc + e.m.w, 0);
        let maxAscent = 0;
        let maxLineH = 0;
        for (const e of ln) {
          maxAscent = Math.max(maxAscent, e.m.ascent);
          maxLineH = Math.max(maxLineH, e.m.size);
        }
        const align = para.align || node.align || "left";
        let pen = x1 + (node.leftMargin || 0);
        if (align === "center") pen += Math.max(0, (maxW - width) / 2);
        else if (align === "right") pen += Math.max(0, maxW - width);
        const baseline = cursorY + maxAscent;
        for (const e of ln) {
          const colorCss = colorStr(hexToRgb(e.c.color), cx,
            (node.colorAlpha === undefined ? 255 : node.colorAlpha) / 255);
          drawTextChar(e.c, e.m, pen, baseline, cx, colorCss);
          pen += e.m.w;
        }
        cursorY += Math.max(maxLineH * 1.2, maxAscent + (node.leading || 0));
      }
    }
    ctx.restore();
    recordSceneHit(pathKey, node, { id: node.id, name });
  }

  function drawSubImageNode(node, cx, pathKey, name) {
    const r = atlasRectFor(node.id, node.rect);
    if (!r) return;
    const w = Math.max(1, r[2] - r[0]);
    const h = Math.max(1, r[3] - r[1]);
    const low = node.imageId !== undefined ? node.imageId : node.id;
    const file = atlasFileFor(node.externalId, sceneExternalIdForLow(low),
      node.image && node.image.fileName);
    const entry = getAtlasImg(file);
    ctx.save();
    ctx.globalAlpha *= cxAlpha(cx);
    if (entry && entry.ready) {
      ctx.drawImage(entry.img, r[0], r[1], w, h, 0, 0, w, h);
    } else {
      ctx.fillStyle = "rgba(232,168,56,0.10)";
      ctx.strokeStyle = "rgba(232,168,56,0.42)";
      ctx.fillRect(0, 0, w, h);
      ctx.strokeRect(0, 0, w, h);
      if (w > 40 && h > 14) {
        ctx.fillStyle = "rgba(245,194,92,0.75)";
        ctx.font = "10px Consolas";
        ctx.fillText(file || "missing atlas", 3, 11);
      }
    }
    ctx.restore();
    const fake = { bounds: [0, 0, w, h] };
    recordSceneHit(pathKey, fake, { id: node.id, name });
  }

  function buildNodePath2D(scene, node, matrix, clock, depth, stack) {
    if (!node || depth > 16) return null;
    const path = new Path2D();
    const xf = (x, y) => [matrix[0] * x + matrix[2] * y + matrix[4], matrix[1] * x + matrix[3] * y + matrix[5]];
    if (node.type === "shape") {
      for (const sp of node.paths || []) {
        for (const c of sp.cmds) {
          if (c[0] === 0) { const p = xf(c[1], c[2]); path.moveTo(p[0], p[1]); }
          else if (c[0] === 1) { const p = xf(c[1], c[2]); path.lineTo(p[0], p[1]); }
          else if (c[0] === 2) {
            const cp = xf(c[1], c[2]);
            const ap = xf(c[3], c[4]);
            path.quadraticCurveTo(cp[0], cp[1], ap[0], ap[1]);
          }
        }
        path.closePath();
      }
      return path;
    }
    if (node.type === "subimage" && node.rect) {
      const w = Math.max(1, node.rect[2] - node.rect[0]);
      const h = Math.max(1, node.rect[3] - node.rect[1]);
      const p1 = xf(0, 0), p2 = xf(w, 0), p3 = xf(w, h), p4 = xf(0, h);
      path.moveTo(p1[0], p1[1]); path.lineTo(p2[0], p2[1]);
      path.lineTo(p3[0], p3[1]); path.lineTo(p4[0], p4[1]); path.closePath();
      return path;
    }
    if (node.type === "text" && node.bounds) {
      const b = node.bounds;
      const p1 = xf(b[0], b[1]), p2 = xf(b[2], b[1]), p3 = xf(b[2], b[3]), p4 = xf(b[0], b[3]);
      path.moveTo(p1[0], p1[1]); path.lineTo(p2[0], p2[1]);
      path.lineTo(p3[0], p3[1]); path.lineTo(p4[0], p4[1]); path.closePath();
      return path;
    }
    if (node.type === "sprite" && node.frames && node.frames.length && !stack.has(node.id)) {
      stack.add(node.id);
      const idx = sceneFrameIndex(node, clock);
      for (const pl of node.frames[idx] || []) {
        const child = scene.nodes[pl.c];
        if (!child || (pl.clip && pl.clip > pl.d)) continue;
        const sub = buildNodePath2D(scene, child, matMul(matrix, pl.m), clock, depth + 1, stack);
        if (sub) path.addPath(sub);
      }
      stack.delete(node.id);
      return path;
    }
    if (node.type === "morph" && node.bounds) {
      const b = node.bounds;
      const p1 = xf(b[0], b[1]), p2 = xf(b[2], b[1]), p3 = xf(b[2], b[3]), p4 = xf(b[0], b[3]);
      path.moveTo(p1[0], p1[1]); path.lineTo(p2[0], p2[1]);
      path.lineTo(p3[0], p3[1]); path.lineTo(p4[0], p4[1]); path.closePath();
      return path;
    }
    return null;
  }

  function applySceneOverride(matrix, override) {
    ctx.transform(matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5]);
    if (override) {
      if (override.dx) ctx.translate(override.dx, 0);
      if (override.dy) ctx.translate(0, override.dy);
      if (override.scale && override.scale !== 1) ctx.scale(override.scale, override.scale);
      if (override.alpha !== undefined && override.alpha !== 1) ctx.globalAlpha *= override.alpha;
    }
  }

  function drawNineSlice(scene, node, clock, pathKey, cx, sx, sy) {
    const b = node.localBounds;
    const g = node.scalingGrid;
    if (!b || !g || b[2] <= b[0] || b[3] <= b[1]) {
      drawSceneNode(scene, node, clock, pathKey, cx, 0);
      return;
    }
    const gx1 = Math.max(b[0], Math.min(g[0], b[2]));
    const gy1 = Math.max(b[1], Math.min(g[1], b[3]));
    const gx2 = Math.max(gx1, Math.min(g[2], b[2]));
    const gy2 = Math.max(gy1, Math.min(g[3], b[3]));
    if (gx2 - gx1 < 0.01 || gy2 - gy1 < 0.01) {
      drawSceneNode(scene, node, clock, pathKey, cx, 0);
      return;
    }
    const xs = [b[0], gx1, gx2, b[2]];
    const ys = [b[1], gy1, gy2, b[3]];
    const wc = gx2 - gx1;
    const hc = gy2 - gy1;
    const dx = [b[0], gx1, gx1 + wc * sx, gx1 + wc * sx + (b[2] - gx2)];
    const dy = [b[1], gy1, gy1 + hc * sy, gy1 + hc * sy + (b[3] - gy2)];

    ctx.save();
    ctx.globalAlpha *= cxAlpha(cx);
    for (let i = 0; i < 3; i++) {
      for (let j = 0; j < 3; j++) {
        const sw = xs[i + 1] - xs[i];
        const sh = ys[j + 1] - ys[j];
        const dw = dx[i + 1] - dx[i];
        const dh = dy[j + 1] - dy[j];
        if (sw <= 0.01 || sh <= 0.01 || dw <= 0.01 || dh <= 0.01) continue;
        const fx = dw / sw;
        const fy = dh / sh;
        ctx.save();
        const clip = new Path2D();
        clip.rect(dx[i], dy[j], dw, dh);
        ctx.clip(clip);
        ctx.transform(fx, 0, 0, fy, dx[i] - xs[i] * fx, dy[j] - ys[j] * fy);
        drawSceneFrame(scene, node, clock, pathKey);
        ctx.restore();
      }
    }
    ctx.restore();
  }

  function drawSceneNode(scene, node, clock, pathKey, cx, depth) {
    if (!node || depth > 24) return;
    if (node.type === "shape") return drawShapeNode(node, cx, pathKey, "");
    if (node.type === "text") return drawTextNode(node, cx, pathKey, "");
    if (node.type === "subimage") return drawSubImageNode(node, cx, pathKey, "");
    if (node.type === "sprite") {
      ctx.save();
      ctx.globalAlpha *= cxAlpha(cx);
      drawSceneFrame(scene, node, clock, pathKey);
      ctx.restore();
      return;
    }
    if (node.type === "morph") {
      const b = node.bounds || [0, 0, 0, 0];
      ctx.save();
      ctx.globalAlpha *= cxAlpha(cx);
      ctx.fillStyle = "rgba(180,70,220,0.18)";
      ctx.strokeStyle = "rgba(180,70,220,0.5)";
      ctx.fillRect(b[0], b[1], b[2] - b[0], b[3] - b[1]);
      ctx.strokeRect(b[0], b[1], b[2] - b[0], b[3] - b[1]);
      ctx.restore();
      recordSceneHit(pathKey, node, { id: node.id, name: "" });
    }
  }

  function drawSceneFrame(scene, frameObj, clock, pathPrefix) {
    const frames = frameObj.frames && frameObj.frames.length ? frameObj.frames : [[]];
    const idx = Math.min(frames.length - 1, sceneFrameIndex(frameObj, clock));
    const placements = (frames[idx] || []).slice().sort((a, b) => a.d - b.d);
    const clipStack = [];
    for (const pl of placements) {
      while (clipStack.length && pl.d > clipStack[clipStack.length - 1].until) clipStack.pop();
      if (pl.vis === 0) continue;
      const node = scene.nodes[pl.c];
      const pathKey = pathPrefix ? `${pathPrefix}.${pl.d}` : String(pl.d);
      if (!node) continue;
      const override = cfg.sceneOverrides[pathKey];
      if (override && override.hidden) continue;
      if (pl.clip && pl.clip > pl.d) {
        const mask = buildNodePath2D(scene, node, pl.m, clock, 0, new Set());
        if (mask) clipStack.push({ until: pl.clip, path: mask });
        continue;
      }
      ctx.save();
      // Masks are authored in the parent coordinate space: clip before the
      // placement matrix, otherwise they get transformed twice.
      for (const cs of clipStack) {
        try { ctx.clip(cs.path, "evenodd"); } catch (_) {}
      }
      applySceneOverride(pl.m, override);

      const sx = Math.hypot(pl.m[0], pl.m[1]);
      const sy = Math.hypot(pl.m[2], pl.m[3]);
      if (node.type === "sprite" && node.scalingGrid && node.localBounds
          && (Math.abs(sx - 1) > 0.02 || Math.abs(sy - 1) > 0.02)) {
        drawNineSlice(scene, node, clock, pathKey, pl.cx, sx, sy);
      } else {
        drawSceneNode(scene, node, clock, pathKey, pl.cx, 0);
      }

      if (override && override.duplicate) {
        const dup = override.duplicate;
        ctx.save();
        if (dup.dx) ctx.translate(dup.dx, 0);
        if (dup.dy) ctx.translate(0, dup.dy);
        if (dup.scale && dup.scale !== 1) ctx.scale(dup.scale, dup.scale);
        if (dup.alpha !== undefined && dup.alpha !== 1) ctx.globalAlpha *= dup.alpha;
        suppressHits = true;
        try {
          drawSceneNode(scene, node, clock, pathKey + ".dup", pl.cx, 0);
        } finally {
          suppressHits = false;
        }
        ctx.restore();
      }
      ctx.restore();
    }
  }

  function drawSceneBackground(scene) {
    const bg = scene && scene.stage && scene.stage.backgroundColor;
    if (bg && (bg[0] || bg[1] || bg[2])) {
      ctx.fillStyle = `rgb(${bg[0]},${bg[1]},${bg[2]})`;
    } else {
      const g = ctx.createLinearGradient(0, 0, 0, 1080);
      g.addColorStop(0, "#0d1117");
      g.addColorStop(1, "#05070a");
      ctx.fillStyle = g;
    }
    ctx.fillRect(0, 0, 1920, 1080);
  }

  function computeSceneFit(scene) {
    const stage = scene.stage || { width: 1920, height: 1080 };
    const sw = Math.max(1, stage.width), sh = Math.max(1, stage.height);
    let bx = 0, by = 0, bw = sw, bh = sh;
    const cb = scene.contentBounds;
    if (cb && cb[2] - cb[0] > 8 && cb[3] - cb[1] > 8
        && (cb[2] - cb[0]) * (cb[3] - cb[1]) < sw * sh * 6) {
      bx = cb[0]; by = cb[1];
      bw = cb[2] - cb[0]; bh = cb[3] - cb[1];
    }
    const pad = 28;
    const scale = Math.min((1920 - pad * 2) / bw, (1080 - pad * 2) / bh);
    return {
      scale,
      ox: (1920 - bw * scale) / 2 - bx * scale,
      oy: (1080 - bh * scale) / 2 - by * scale,
      bx, by, bw, bh,
    };
  }

  // ---- Session simulation (declarative views, server-held state) ----------
  function sessionLabel(text) {
    if (!text) return "";
    if (text[0] !== "@") return text;
    const key = text.slice(1)
      .replace(/^SF_UI_/, "")
      .replace(/^GAME_OPTION_TAB_/, "")
      .replace(/^GAME_OPTION_/, "");
    return key.replace(/_/g, " ")
      .toLowerCase().replace(/\b[a-z]/g, (c) => c.toUpperCase());
  }

  function sessionValueText(value) {
    if (value === true) return "On";
    if (value === false) return "Off";
    if (value === null || value === undefined) return "";
    return String(value);
  }

  function sceneFrameScreen() {
    const sc = cfg.scene;
    if (!sc) return null;
    const cb = (sc.contentBounds && sc.contentBounds.length === 4)
      ? sc.contentBounds
      : [0, 0, (sc.stage && sc.stage.width) || 1920, (sc.stage && sc.stage.height) || 1080];
    const vt = viewTransform;
    return {
      x: vt.ox + cb[0] * vt.scale,
      y: vt.oy + cb[1] * vt.scale,
      w: Math.max(1, (cb[2] - cb[0]) * vt.scale),
      h: Math.max(1, (cb[3] - cb[1]) * vt.scale),
    };
  }

  function sessionScreenRect(rect) {
    const f = sceneFrameScreen();
    if (!f || !rect) return null;
    return { x: f.x + rect[0] * f.w, y: f.y + rect[1] * f.h, w: rect[2] * f.w, h: rect[3] * f.h };
  }

  function unionSessionPath(path) {
    let x1 = Infinity, y1 = Infinity, x2 = -Infinity, y2 = -Infinity, found = false;
    for (const r of hitRegions) {
      if (r.scenePath === path || (r.scenePath && r.scenePath.startsWith(path + "."))) {
        found = true;
        x1 = Math.min(x1, r.x); y1 = Math.min(y1, r.y);
        x2 = Math.max(x2, r.x + r.w); y2 = Math.max(y2, r.y + r.h);
      }
    }
    return found ? { x: x1, y: y1, w: x2 - x1, h: y2 - y1 } : null;
  }

  function drawSessionOverlay() {
    sessionHits = [];
    hoveredSession = null;
    if (!cfg.session || cfg.screen !== "scene" || !cfg.scene) return;
    const frame = sceneFrameScreen();
    if (!frame) return;
    const snap = cfg.session;
    const panel = snap.overlay === "panel";
    const accent = "#f5c25c";

    if (panel) {
      ctx.save();
      ctx.fillStyle = "rgba(6,8,11,0.93)";
      ctx.fillRect(frame.x, frame.y, frame.w, frame.h);
      ctx.strokeStyle = "rgba(232,168,56,0.9)";
      ctx.lineWidth = 2;
      ctx.strokeRect(frame.x, frame.y, frame.w, frame.h);
      ctx.restore();
    }

    for (const w of snap.widgets || []) {
      const r = sessionScreenRect(w.rect);
      if (!r) continue;
      const enabled = w.enabled !== false;
      const active = !!w.active;
      const fs = Math.max(10, Math.min(18, r.h * 0.40));
      sessionHits.push({ id: w.id, x: r.x, y: r.y, w: r.w, h: r.h, label: w.label, enabled });
      ctx.save();
      ctx.globalAlpha = enabled ? 1 : 0.45;
      ctx.textBaseline = "middle";
      if (w.kind === "tab") {
        ctx.fillStyle = active ? "rgba(232,168,56,0.30)" : "rgba(20,26,33,0.95)";
        ctx.fillRect(r.x, r.y, r.w, r.h);
        ctx.strokeStyle = active ? accent : "#33404d";
        ctx.lineWidth = active ? 2 : 1;
        ctx.strokeRect(r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1);
        ctx.fillStyle = active ? accent : "#c8d2df";
        ctx.font = `600 ${fs}px 'Segoe UI'`;
        ctx.textAlign = "center";
        ctx.fillText(sessionLabel(w.label), r.x + r.w / 2, r.y + r.h / 2);
      } else if (w.kind === "row") {
        ctx.fillStyle = "rgba(20,26,33,0.92)";
        ctx.fillRect(r.x, r.y, r.w, r.h);
        ctx.strokeStyle = "#28323d";
        ctx.strokeRect(r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1);
        ctx.textAlign = "left";
        ctx.fillStyle = enabled ? "#f2f4f7" : "#8c95a3";
        ctx.font = `${fs}px 'Segoe UI'`;
        ctx.fillText(sessionLabel(w.label), r.x + 10, r.y + r.h / 2);
        ctx.textAlign = "right";
        ctx.fillStyle = accent;
        ctx.font = `600 ${fs}px Consolas`;
        ctx.fillText(sessionValueText(w.value), r.x + r.w - 10, r.y + r.h / 2);
        if (!enabled && w.reason) {
          ctx.textAlign = "left";
          ctx.fillStyle = "#8c95a3";
          ctx.font = `10px Consolas`;
          ctx.fillText(w.reason, r.x + 10, r.y + r.h - 8);
        }
      } else if (w.kind === "cell") {
        ctx.fillStyle = active ? "rgba(232,168,56,0.34)" : "rgba(17,22,29,0.95)";
        ctx.fillRect(r.x, r.y, r.w, r.h);
        ctx.strokeStyle = active ? accent : "#2a323b";
        ctx.lineWidth = active ? 2 : 1;
        ctx.strokeRect(r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1);
        ctx.fillStyle = active ? accent : "#aab4c0";
        ctx.font = `600 ${Math.max(10, Math.min(16, r.h * 0.32))}px Consolas`;
        ctx.textAlign = "center";
        ctx.fillText(w.label || "", r.x + r.w / 2, r.y + r.h / 2);
      } else if (w.kind === "label") {
        ctx.textAlign = "left";
        ctx.fillStyle = "#c8d2df";
        ctx.font = `12px Consolas`;
        const text = w.count === undefined
          ? sessionLabel(w.label)
          : `${sessionLabel(w.label)}: ${w.count}`;
        ctx.fillText(text, r.x, r.y + r.h / 2);
      } else {
        ctx.fillStyle = "rgba(29,40,52,0.95)";
        ctx.fillRect(r.x, r.y, r.w, r.h);
        ctx.strokeStyle = "#4a5b6c";
        ctx.strokeRect(r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1);
        ctx.fillStyle = "#f2f4f7";
        ctx.font = `600 ${Math.max(10, Math.min(15, r.h * 0.42))}px 'Segoe UI'`;
        ctx.textAlign = "center";
        ctx.fillText(sessionLabel(w.label), r.x + r.w / 2, r.y + r.h / 2);
      }
      ctx.restore();
    }

    for (const h of snap.hotspots || []) {
      const rect = unionSessionPath(h.path);
      if (!rect) continue;
      const enabled = h.enabled !== false;
      sessionHits.push({
        id: h.id, x: rect.x, y: rect.y, w: rect.w, h: rect.h,
        label: h.label, enabled, source: "node",
      });
      ctx.save();
      ctx.globalAlpha = enabled ? 0.9 : 0.4;
      ctx.strokeStyle = "rgba(245,194,92,0.8)";
      ctx.setLineDash([3, 3]);
      ctx.lineWidth = 1;
      ctx.strokeRect(rect.x + 0.5, rect.y + 0.5, Math.max(1, rect.w - 1), Math.max(1, rect.h - 1));
      ctx.restore();
    }
  }

  function drawSessionHover() {
    if (!hoveredSession) return;
    ctx.save();
    ctx.strokeStyle = "#ffffff";
    ctx.setLineDash([4, 3]);
    ctx.strokeRect(hoveredSession.x + 1, hoveredSession.y + 1,
      Math.max(1, hoveredSession.w - 2), Math.max(1, hoveredSession.h - 2));
    ctx.restore();
  }

  async function postJson(url, body) {
    const res = await fetch(url, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(body || {}),
    });
    try {
      return await res.json();
    } catch (_) {
      return { ok: false, error: `HTTP ${res.status}` };
    }
  }

  async function loadSessions() {
    const sel = document.getElementById("session-select");
    const status = document.getElementById("session-status");
    if (!sel) return;
    try {
      const data = await (await fetch("/api/sessions")).json();
      sel.innerHTML = "";
      for (const s of data.sessions || []) {
        sel.appendChild(new Option(s.title || s.name, s.name));
      }
      if (!data.sessions || !data.sessions.length) {
        status.textContent = (data.errors && data.errors.length)
          ? `no sessions (${data.errors.length} error${data.errors.length > 1 ? "s" : ""})`
          : "no sessions";
      } else if (data.errors && data.errors.length) {
        status.textContent = `${data.errors.length} session error${data.errors.length > 1 ? "s" : ""}`;
      } else if (!cfg.session) {
        status.textContent = "no session";
      }
    } catch (exc) {
      status.textContent = `sessions unavailable: ${exc}`;
    }
  }

  async function applySessionSnapshot(snap) {
    cfg.session = snap;
    cfg.sessionOverlay = snap.overlay || "none";
    cfg.sessionText = snap.textOverrides || {};
    sessionHits = [];
    const movieSel = document.getElementById("movie-select");
    if (movieSel.value !== snap.movie) {
      movieSel.value = snap.movie;
      await loadInfo();
      cfg.scene = null;
      cfg.sceneSel = null;
      await loadSymbols();
      renderPresets();
    }
    if (cfg.screen !== "scene") setScreen("scene");
    await loadScene(snap.symbol);
    renderSessionPanel();
    render();
  }

  async function startSession() {
    const sel = document.getElementById("session-select");
    const name = sel && sel.value;
    if (!name) return;
    const host = !!(document.getElementById("session-host") || {}).checked;
    const res = await postJson("/api/session/start", { name, state: { isHost: host } });
    if (!res.ok) {
      document.getElementById("session-status").textContent = res.error || "start failed";
      return;
    }
    cfg.sessionId = res.id;
    document.getElementById("session-status").textContent = `${name} · starting`;
    await applySessionSnapshot(res.snapshot);
  }

  async function stepSession(hotspot) {
    if (!cfg.sessionId || sessionBusy) return;
    sessionBusy = true;
    try {
      const res = await postJson("/api/session/step", { id: cfg.sessionId, hotspot });
      if (res.ok) await applySessionSnapshot(res.snapshot);
      else document.getElementById("session-status").textContent = res.error || "step failed";
    } finally {
      sessionBusy = false;
    }
  }

  async function sessionBack() {
    if (!cfg.sessionId) return;
    const res = await postJson("/api/session/back", { id: cfg.sessionId });
    if (res.ok) await applySessionSnapshot(res.snapshot);
  }

  async function resetSession() {
    if (!cfg.sessionId) return;
    const host = !!(document.getElementById("session-host") || {}).checked;
    const res = await postJson("/api/session/reset", { id: cfg.sessionId, state: { isHost: host } });
    if (res.ok) await applySessionSnapshot(res.snapshot);
  }

  async function exitSession() {
    if (cfg.sessionId) await postJson("/api/session/end", { id: cfg.sessionId });
    cfg.sessionId = null;
    cfg.session = null;
    cfg.sessionOverlay = null;
    cfg.sessionText = {};
    sessionHits = [];
    hoveredSession = null;
    document.getElementById("session-panel").classList.add("hidden");
    document.getElementById("session-status").textContent = "no session";
    render();
  }

  function renderSessionPanel() {
    const panel = document.getElementById("session-panel");
    if (!panel) return;
    if (!cfg.session) {
      panel.classList.add("hidden");
      return;
    }
    panel.classList.remove("hidden");
    const snap = cfg.session;
    document.getElementById("session-crumb").textContent =
      `${(snap.stack || []).join(" > ")}${snap.steps ? `  ·${snap.steps}` : ""}`;
    document.getElementById("session-hint").textContent = snap.hint || "";
    document.getElementById("session-state").textContent = JSON.stringify(snap.state, null, 1);
    const tr = document.getElementById("session-transcript");
    tr.textContent = (snap.transcript || []).length
      ? snap.transcript.map((e) => `${e.event} @ ${e.node}\n  ${JSON.stringify(e.data)}`).join("\n")
      : "no committed events";
    document.getElementById("session-status").textContent =
      `${snap.title || snap.session} · ${snap.nodeTitle} · ${snap.done ? "complete" : `step ${snap.steps || 0}`}`;
  }

  function drawScene() {
    const scene = cfg.scene;
    drawSceneBackground(scene);
    if (!scene) {
      viewTransform = { scale: 1, ox: 0, oy: 0 };
      ctx.fillStyle = cfg.muted;
      ctx.font = "18px 'Segoe UI'";
      ctx.textAlign = "center";
      ctx.fillText(cfg.sceneError || "Select a symbol in the Real .gfx Symbol Browser.", 960, 520);
      return;
    }
    const stage = scene.stage || { width: 1920, height: 1080 };
    const sw = Math.max(1, stage.width), sh = Math.max(1, stage.height);
    const fit = computeSceneFit(scene);
    const zoom = cfg.camera.zoom || 1;
    const scale = fit.scale * zoom;
    const ox = fit.ox + (cfg.camera.panX || 0);
    const oy = fit.oy + (cfg.camera.panY || 0);
    viewTransform = { scale, ox, oy, fit };

    ctx.save();
    ctx.translate(ox, oy);
    ctx.scale(scale, scale);
    const clock = cfg.scenePlaying ? (performance.now() / 1000) : (cfg.sceneFrameOffset / (stage.fps || 30));
    drawSceneFrame(scene, scene.root, clock, "");
    ctx.restore();

    // Selected node outline and corner handles
    if (cfg.sceneSel) {
      const hit = selectionRect();
      if (hit) {
        ctx.save();
        ctx.strokeStyle = "#f5c25c";
        ctx.setLineDash([6, 4]);
        ctx.lineWidth = 1.5;
        ctx.strokeRect(hit.x, hit.y, hit.w, hit.h);
        ctx.setLineDash([]);
        ctx.fillStyle = "#f5c25c";
        ctx.strokeStyle = "#0b0e12";
        ctx.lineWidth = 1;
        for (const [, [hx, hy]] of Object.entries(selectionCorners(hit))) {
          ctx.fillRect(hx - 4, hy - 4, 8, 8);
          ctx.strokeRect(hx - 4, hy - 4, 8, 8);
        }
        ctx.restore();
      }
    }

    if (scene.documentClass && (scene.root.frames || [[]])[0].length === 0) {
      ctx.save();
      ctx.fillStyle = "rgba(8,10,13,0.72)";
      ctx.fillRect(60, 60, 760, 110);
      ctx.fillStyle = "#f5c25c";
      ctx.font = "600 20px 'Segoe UI'";
      ctx.textAlign = "left";
      ctx.fillText(`${scene.symbol || "Document class"} is an AS3 document class`, 84, 104);
      ctx.fillStyle = "#c8d2df";
      ctx.font = "14px 'Segoe UI'";
      ctx.fillText("Its root timeline is empty; pick a view/library symbol in the list to render it.", 84, 136);
      ctx.restore();
    }

    ctx.fillStyle = "#8c95a3";
    ctx.font = "12px Consolas";
    ctx.textAlign = "left";
    const truncated = scene.truncated ? ` | TRUNCATED at depth ${cfg.sceneDepth}` : "";
    ctx.fillText(
      `${scene.path} | ${sw}x${sh} @ ${stage.fps || 0}fps | nodes ${scene.nodeCount}${truncated}`,
      14, 1070
    );
  }

  async function loadScene(symbol) {
    const movie = document.getElementById("movie-select").value;
    const variant = document.getElementById("variant-select").value || "0";
    const depth = parseInt(document.getElementById("scene-depth").value, 10) || 10;
    const nextSymbol = symbol || cfg.sceneSymbol || "root";
    const variantInt = parseInt(variant, 10) || 0;
    const changed = !cfg.scene || cfg.scene.movie !== movie
      || cfg.sceneVariant !== variantInt || cfg.sceneSymbol !== nextSymbol;
    cfg.sceneVariant = variantInt;
    cfg.sceneDepth = depth;
    cfg.sceneSymbol = nextSymbol;
    const symbolSelect = document.getElementById("symbol-select");
    if (symbolSelect) {
      if (![...symbolSelect.options].some((o) => o.value === nextSymbol)) {
        symbolSelect.appendChild(new Option(nextSymbol, nextSymbol));
      }
      symbolSelect.value = nextSymbol;
    }
    if (changed) {
      cfg.sceneFrameOffset = 0;
      const slider = document.getElementById("scene-frame");
      slider.value = "0";
      document.getElementById("val-scene-frame").textContent = "0";
      cfg.sceneSel = null;
      atlasTarget = null;
      undoStack = [];
      redoStack = [];
      updateHistoryButtons();
      const st = loadEditorState(movie, variant, nextSymbol);
      cfg.sceneOverrides = st.overrides;
      cfg.atlas = st.atlas;
      cfg.camera = Object.assign({ zoom: 1, panX: 0, panY: 0 }, st.camera || {});
    }
    const url = `/api/scene?movie=${encodeURIComponent(movie)}&variant=${encodeURIComponent(variant)}`
      + `&depth=${depth}&symbol=${encodeURIComponent(cfg.sceneSymbol)}`;
    try {
      const res = await fetch(url);
      const data = await res.json();
      if (data.error) {
        cfg.scene = null;
        cfg.sceneError = data.error;
      } else {
        cfg.scene = data;
        cfg.sceneError = "";
        if (!changed) {
          const st = loadEditorState(movie, variant, cfg.sceneSymbol);
          cfg.sceneOverrides = st.overrides;
          cfg.atlas = st.atlas;
        }
        document.getElementById("scene-frame").max = String(Math.max(1, (data.stage && data.stage.frames) || 1) + 240);
        refreshNodeInspector(true);
        renderOutliner();
        updateZoomLabel();
        updateBottomStatus();
        pollAtlases(movie, variant);
      }
    } catch (exc) {
      cfg.scene = null;
      cfg.sceneError = String(exc);
    }
    render();
  }

  function overrideStoreKey(movie, variant, symbol) {
    return `r1_gfx_ov:${movie}:${variant}:${symbol || "root"}`;
  }

  function loadOverrides(movie, variant, symbol) {
    try {
      return JSON.parse(localStorage.getItem(overrideStoreKey(movie, variant, symbol)) || "{}") || {};
    } catch (_) {
      return {};
    }
  }

  function saveOverrides() {
    const movie = document.getElementById("movie-select").value;
    const variant = document.getElementById("variant-select").value || "0";
    try {
      localStorage.setItem(overrideStoreKey(movie, variant, cfg.sceneSymbol), JSON.stringify(cfg.sceneOverrides));
    } catch (_) {}
  }

  async function pollAtlases(movie, variant) {
    try {
      const res = await fetch(`/api/atlases?movie=${encodeURIComponent(movie)}&variant=${encodeURIComponent(variant)}`);
      const data = await res.json();
      document.getElementById("atlas-status").textContent =
        `Atlases: ${data.found}/${data.total} loose textures found (${(data.images || []).length} refs)`;
    } catch (_) {}
    try {
      const res = await fetch(`/api/bindings?movie=${encodeURIComponent(movie)}&variant=${encodeURIComponent(variant)}`);
      const data = await res.json();
      document.getElementById("bindings-status").textContent =
        `Text fields: ${data.total || 0} (${data.varNameCount ?? 0} with varName)`;
    } catch (_) {}
  }

  function selectSceneNode(hit) {
    if (!hit || !hit.scenePath) return;
    cfg.sceneSel = {
      path: hit.scenePath,
      id: hit.nodeId,
      type: hit.nodeType,
      name: hit.nodeName,
      varName: hit.varName,
    };
    atlasTarget = null;
    refreshNodeInspector(true);
    syncOutlinerSelection();
    render();
  }

  function clearSelection() {
    cfg.sceneSel = null;
    atlasTarget = null;
    refreshNodeInspector(false);
    syncOutlinerSelection();
    render();
  }

  function atlasRefsFor(node) {
    if (!node) return [];
    if (node.type === "subimage") {
      return [{
        subImageId: node.id,
        externalId: node.externalId,
        fileName: node.image && node.image.fileName,
        rect: node.rect,
      }];
    }
    return node.atlasRefs || [];
  }

  function setAtlasTarget(ref) {
    atlasTarget = ref;
    const fileEl = document.getElementById("atlas-file");
    const ext = (cfg.atlas.external || {})[String(ref.externalId)];
    const rect = (cfg.atlas.subImages || {})[String(ref.subImageId)] || ref.rect;
    fileEl.value = ext || ref.fileName || "";
    if (rect) {
      document.getElementById("atlas-x1").value = rect[0];
      document.getElementById("atlas-y1").value = rect[1];
      document.getElementById("atlas-x2").value = rect[2];
      document.getElementById("atlas-y2").value = rect[3];
    }
    document.getElementById("atlas-current").textContent =
      `${ref.fileName || "(no file)"}${ref.subImageId !== null ? "  sub #" + ref.subImageId : ""}`
      + `${ref.externalId ? "  ext #" + ref.externalId : ""}`;
    document.querySelectorAll("#atlas-refs .atlas-ref").forEach((el) => {
      el.classList.toggle("active", el.dataset.key === String(ref.subImageId ?? ref.externalId));
    });
  }

  function renderAtlasSection(node) {
    const refs = atlasRefsFor(node);
    const list = document.getElementById("atlas-refs");
    list.innerHTML = "";
    if (!refs.length) {
      document.getElementById("sec-atlas").classList.add("hidden");
      return;
    }
    document.getElementById("sec-atlas").classList.remove("hidden");
    if (!atlasTarget || !refs.some((r) => String(r.subImageId ?? r.externalId) === String(atlasTarget.subImageId ?? atlasTarget.externalId))) {
      atlasTarget = refs[0];
    }
    for (const ref of refs) {
      const el = document.createElement("div");
      el.className = "atlas-ref";
      el.dataset.key = String(ref.subImageId ?? ref.externalId);
      el.innerHTML = `<span>${ref.fileName || "(no file)"}</span><span>${ref.subImageId !== null ? "sub " + ref.subImageId : ""}</span>`;
      el.onclick = () => setAtlasTarget(ref);
      list.appendChild(el);
    }
    setAtlasTarget(atlasTarget);
  }

  function refreshNodeInspector(fillInputs) {
    const el = document.getElementById("scene-node");
    const sel = cfg.sceneSel;
    const inspector = document.getElementById("inspector");
    const empty = document.getElementById("inspector-empty");
    if (!sel) {
      inspector.classList.add("hidden");
      empty.classList.remove("hidden");
      return;
    }
    inspector.classList.remove("hidden");
    empty.classList.add("hidden");
    const node = cfg.scene && cfg.scene.nodes && cfg.scene.nodes[sel.id];
    const lines = [
      `id: ${sel.id}`,
      `type: ${sel.type}`,
      `path: ${sel.path}`,
    ];
    if (sel.name) lines.push(`name: ${sel.name}`);
    if (node && node.varName) lines.push(`varName: ${node.varName}`);
    if (node && node.text) lines.push(`text: ${node.text}`);
    if (node && node.type === "sprite") lines.push(`frames: ${node.frameCount}`);
    if (node && node.type === "subimage" && node.image) lines.push(`atlas: ${node.image.fileName}`);
    if (node && node.atlasRefs && node.atlasRefs.length) lines.push(`atlas refs: ${node.atlasRefs.length}`);
    const ov = cfg.sceneOverrides[sel.path] || {};
    document.getElementById("sec-text").classList.toggle("hidden", !(node && node.type === "text"));
    renderAtlasSection(node);
    document.getElementById("sec-atlas").classList.toggle("hidden", atlasRefsFor(node).length === 0);
    if (fillInputs) {
      document.getElementById("ov-dx").value = ov.dx || 0;
      document.getElementById("ov-dy").value = ov.dy || 0;
      document.getElementById("ov-scale").value = ov.scale === undefined ? 1 : ov.scale;
      document.getElementById("ov-alpha").value = ov.alpha === undefined ? 1 : ov.alpha;
      const textEl = document.getElementById("ov-text");
      textEl.disabled = !(node && node.type === "text");
      textEl.value = ov.text !== undefined ? ov.text : ((node && node.type === "text") ? (node.text || "") : "");
      document.getElementById("btn-ov-hide").textContent = ov.hidden ? "Unhide" : "Hide";
      const dup = ov.duplicate || {};
      document.getElementById("dup-dx").value = dup.dx === undefined ? 24 : dup.dx;
      document.getElementById("dup-dy").value = dup.dy === undefined ? 24 : dup.dy;
      document.getElementById("dup-scale").value = dup.scale === undefined ? 1 : dup.scale;
      document.getElementById("dup-alpha").value = dup.alpha === undefined ? 1 : dup.alpha;
    }
    el.textContent = lines.join("\n");
  }

  function applyAtlasRect() {
    if (!atlasTarget) return;
    const x1 = parseFloat(document.getElementById("atlas-x1").value);
    const y1 = parseFloat(document.getElementById("atlas-y1").value);
    const x2 = parseFloat(document.getElementById("atlas-x2").value);
    const y2 = parseFloat(document.getElementById("atlas-y2").value);
    if (![x1, y1, x2, y2].every(Number.isFinite)) return;
    pushHistory("Atlas rect");
    if (atlasTarget.subImageId !== null && atlasTarget.subImageId !== undefined) {
      cfg.atlas.subImages[String(atlasTarget.subImageId)] = [x1, y1, x2, y2];
    }
    if (atlasTarget.externalId !== null && atlasTarget.externalId !== undefined) {
      const key = String(atlasTarget.externalId);
      const file = document.getElementById("atlas-file").value.trim();
      if (file && (file !== (atlasTarget.fileName || "") || cfg.atlas.external[key])) {
        cfg.atlas.external[key] = file;
      }
    }
    saveEditorState();
    setAtlasTarget(atlasTarget);
    render();
  }

  function clearAtlasOverride() {
    if (!atlasTarget) return;
    pushHistory("Clear atlas");
    if (atlasTarget.subImageId !== null && atlasTarget.subImageId !== undefined) {
      delete cfg.atlas.subImages[String(atlasTarget.subImageId)];
    }
    if (atlasTarget.externalId !== null && atlasTarget.externalId !== undefined) {
      delete cfg.atlas.external[String(atlasTarget.externalId)];
    }
    saveEditorState();
    setAtlasTarget(atlasTarget);
    render();
  }

  function updateSelectedOverride() {
    if (!cfg.sceneSel) return;
    pushHistory("Move");
    const ov = Object.assign({}, cfg.sceneOverrides[cfg.sceneSel.path] || {});
    ov.dx = parseFloat(document.getElementById("ov-dx").value) || 0;
    ov.dy = parseFloat(document.getElementById("ov-dy").value) || 0;
    ov.scale = parseFloat(document.getElementById("ov-scale").value) || 1;
    ov.alpha = parseFloat(document.getElementById("ov-alpha").value);
    if (isNaN(ov.alpha)) ov.alpha = 1;
    cfg.sceneOverrides[cfg.sceneSel.path] = ov;
    saveEditorState();
    render();
  }

  function updateSelectedText() {
    if (!cfg.sceneSel) return;
    pushHistory("Text");
    const ov = Object.assign({}, cfg.sceneOverrides[cfg.sceneSel.path] || {});
    const text = document.getElementById("ov-text").value;
    if (text) ov.text = text; else delete ov.text;
    cfg.sceneOverrides[cfg.sceneSel.path] = ov;
    saveEditorState();
    render();
  }

  function toggleSelectedHidden() {
    if (!cfg.sceneSel) return;
    pushHistory("Hide");
    const ov = Object.assign({}, cfg.sceneOverrides[cfg.sceneSel.path] || {});
    if (ov.hidden) delete ov.hidden; else ov.hidden = true;
    cfg.sceneOverrides[cfg.sceneSel.path] = ov;
    saveEditorState();
    refreshNodeInspector(true);
    render();
  }

  function duplicateSelectedNode() {
    if (!cfg.sceneSel) return;
    pushHistory("Duplicate");
    const ov = Object.assign({}, cfg.sceneOverrides[cfg.sceneSel.path] || {});
    if (!ov.duplicate) ov.duplicate = { dx: 24, dy: 24, scale: 1, alpha: 1 };
    cfg.sceneOverrides[cfg.sceneSel.path] = ov;
    saveEditorState();
    refreshNodeInspector(true);
    render();
  }

  function updateSelectedDuplicate() {
    if (!cfg.sceneSel) return;
    pushHistory("Duplicate transform");
    const ov = Object.assign({}, cfg.sceneOverrides[cfg.sceneSel.path] || {});
    ov.duplicate = {
      dx: parseFloat(document.getElementById("dup-dx").value) || 0,
      dy: parseFloat(document.getElementById("dup-dy").value) || 0,
      scale: parseFloat(document.getElementById("dup-scale").value) || 1,
      alpha: parseFloat(document.getElementById("dup-alpha").value),
    };
    if (isNaN(ov.duplicate.alpha)) ov.duplicate.alpha = 1;
    cfg.sceneOverrides[cfg.sceneSel.path] = ov;
    saveEditorState();
    render();
  }

  function removeSelectedDuplicate() {
    if (!cfg.sceneSel) return;
    pushHistory("Remove duplicate");
    const ov = Object.assign({}, cfg.sceneOverrides[cfg.sceneSel.path] || {});
    delete ov.duplicate;
    cfg.sceneOverrides[cfg.sceneSel.path] = ov;
    saveEditorState();
    refreshNodeInspector(true);
    render();
  }

  function resetSelectedNode() {
    if (!cfg.sceneSel) return;
    pushHistory("Reset node");
    delete cfg.sceneOverrides[cfg.sceneSel.path];
    saveEditorState();
    refreshNodeInspector(true);
    render();
  }

  function resetAllOverrides() {
    pushHistory("Reset all");
    cfg.sceneOverrides = {};
    cfg.atlas = { external: {}, subImages: {} };
    cfg.sceneSel = null;
    atlasTarget = null;
    saveEditorState();
    refreshNodeInspector(false);
    syncOutlinerSelection();
    render();
  }

  // ---------------------------------------------------------------------
  // Editor shell: history, outliner, camera, projects, atlas, bake
  // ---------------------------------------------------------------------
  function snapshotState() {
    return JSON.stringify({
      overrides: cfg.sceneOverrides,
      atlas: cfg.atlas,
      camera: cfg.camera,
    });
  }

  function updateHistoryButtons() {
    const u = document.getElementById("btn-undo");
    const r = document.getElementById("btn-redo");
    if (u) u.disabled = !undoStack.length;
    if (r) r.disabled = !redoStack.length;
  }

  function pushHistory(action) {
    undoStack.push({ action, state: snapshotState() });
    if (undoStack.length > 200) undoStack.shift();
    redoStack = [];
    updateHistoryButtons();
  }

  function restoreState(raw) {
    const st = JSON.parse(raw);
    cfg.sceneOverrides = st.overrides || {};
    cfg.atlas = st.atlas || { external: {}, subImages: {} };
    cfg.camera = Object.assign({ zoom: 1, panX: 0, panY: 0 }, st.camera || {});
    saveEditorState();
    refreshNodeInspector(true);
    syncOutlinerSelection();
    updateZoomLabel();
    render();
  }

  function undo() {
    const entry = undoStack.pop();
    if (!entry) return;
    redoStack.push({ action: entry.action, state: snapshotState() });
    restoreState(entry.state);
    setStatus(`Undo: ${entry.action}`);
    updateHistoryButtons();
  }

  function redo() {
    const entry = redoStack.pop();
    if (!entry) return;
    undoStack.push({ action: entry.action, state: snapshotState() });
    restoreState(entry.state);
    setStatus(`Redo: ${entry.action}`);
    updateHistoryButtons();
  }

  function saveEditorState() {
    const movie = document.getElementById("movie-select").value;
    const variant = document.getElementById("variant-select").value || "0";
    try {
      localStorage.setItem(overrideStoreKey(movie, variant, cfg.sceneSymbol), JSON.stringify({
        overrides: cfg.sceneOverrides,
        atlas: cfg.atlas,
        camera: cfg.camera,
      }));
    } catch (_) {}
  }

  function loadEditorState(movie, variant, symbol) {
    try {
      const raw = localStorage.getItem(overrideStoreKey(movie, variant, symbol));
      const st = JSON.parse(raw || "{}") || {};
      return {
        overrides: st.overrides || st || {},
        atlas: st.atlas || { external: {}, subImages: {} },
        camera: Object.assign({ zoom: 1, panX: 0, panY: 0 }, st.camera || {}),
      };
    } catch (_) {
      return { overrides: {}, atlas: { external: {}, subImages: {} }, camera: { zoom: 1, panX: 0, panY: 0 } };
    }
  }

  function updateZoomLabel() {
    const el = document.getElementById("zoom-label");
    if (el) el.textContent = `${Math.round((cfg.camera.zoom || 1) * 100)}%`;
  }

  function fitView() {
    cfg.camera = { zoom: 1, panX: 0, panY: 0 };
    updateZoomLabel();
    render();
  }

  function zoomSceneAt(mx, my, factor) {
    if (!cfg.scene) return;
    const fit = computeSceneFit(cfg.scene);
    const oldZoom = cfg.camera.zoom || 1;
    const oldScale = fit.scale * oldZoom;
    const stageX = (mx - (fit.ox + cfg.camera.panX)) / oldScale;
    const stageY = (my - (fit.oy + cfg.camera.panY)) / oldScale;
    const newZoom = Math.max(0.25, Math.min(8, oldZoom * factor));
    const newScale = fit.scale * newZoom;
    cfg.camera.zoom = newZoom;
    cfg.camera.panX = mx - stageX * newScale - fit.ox;
    cfg.camera.panY = my - stageY * newScale - fit.oy;
    updateZoomLabel();
    render();
  }

  let statusTimer = 0;

  function paintBottomStatus() {
    const movie = document.getElementById("movie-select").value;
    const variant = document.getElementById("variant-select").value || "0";
    const nodes = cfg.scene ? cfg.scene.nodeCount : 0;
    const el = document.getElementById("bottom-status");
    if (el) {
      el.textContent = `${movie}.gfx · v${variant} · ${cfg.sceneSymbol || "—"} · ${nodes} nodes · ${Math.round((cfg.camera.zoom || 1) * 100)}%`;
    }
    const deploy = document.getElementById("deploy-status");
    if (deploy) {
      const file = `${movie}.gfx`;
      deploy.textContent = `deploy: mods\\<client_mod>\\ui\\scaleform\\default\\${file}  |  <dll dir>\\ui_319\\scaleform\\default\\${file}`;
    }
  }

  function updateBottomStatus() {
    paintBottomStatus();
  }

  function setStatus(text) {
    const el = document.getElementById("bottom-status");
    if (el) el.textContent = text;
    clearTimeout(statusTimer);
    statusTimer = setTimeout(paintBottomStatus, 3500);
  }

  function setMode(mode) {
    cfg.mode = mode === "edit" ? "edit" : "inspect";
    document.querySelectorAll("#mode-switch button").forEach((b) => {
      b.classList.toggle("active", b.dataset.mode === cfg.mode);
    });
    canvas.classList.toggle("edit", cfg.mode === "edit");
    setStatus(cfg.mode === "edit" ? "Edit mode: drag nodes, D duplicate, H hide, Del remove" : "Inspect mode");
  }

  function outlinerLabel(node, pl) {
    if (pl.n) return pl.n;
    if (node.type === "text") return node.text ? `"${node.text}"` : `text #${node.id}`;
    if (node.type === "subimage") return (node.image && node.image.fileName) || `subimage #${node.id}`;
    if (node.type === "sprite") return `sprite #${node.id}`;
    return `${node.type} #${node.id}`;
  }

  function buildOutlinerRows() {
    const scene = cfg.scene;
    const rows = [];
    if (!scene) return rows;
    const visit = (frameObj, prefix, depth, guard) => {
      if (depth > 14) return;
      const frames = frameObj.frames || [];
      const placements = (frames[0] || []).slice().sort((a, b) => a.d - b.d);
      for (const pl of placements) {
        const node = scene.nodes[pl.c];
        if (!node) continue;
        const path = prefix ? `${prefix}.${pl.d}` : String(pl.d);
        const key = `${path}:${pl.c}`;
        if (guard.has(key)) continue;
        guard.add(key);
        rows.push({
          path, id: pl.c, type: node.type, name: pl.n || "",
          label: outlinerLabel(node, pl), depth, node,
          hidden: !!(cfg.sceneOverrides[path] && cfg.sceneOverrides[path].hidden),
        });
        if (node.type === "sprite") visit(node, path, depth + 1, guard);
      }
    };
    visit(scene.root, "", 0, new Set());
    return rows;
  }

  function renderOutliner() {
    const host = document.getElementById("outliner");
    if (!host) return;
    outlinerRows = buildOutlinerRows();
    const filter = (document.getElementById("outliner-filter").value || "").toLowerCase();
    host.innerHTML = "";
    let shown = 0;
    for (const row of outlinerRows) {
      if (filter && !(`${row.label} ${row.path} ${row.type}`.toLowerCase().includes(filter))) continue;
      const el = document.createElement("div");
      el.className = "out-row" + (row.hidden ? " out-hidden" : "");
      el.dataset.path = row.path;
      el.style.paddingLeft = `${6 + row.depth * 10}px`;
      if (cfg.sceneSel && cfg.sceneSel.path === row.path) el.classList.add("active");
      el.innerHTML = `<span class="out-type">${row.type}</span><span class="out-name">${row.label}</span>`;
      el.onclick = () => selectSceneNode({
        scenePath: row.path, nodeId: row.id, nodeType: row.type, nodeName: row.name,
      });
      host.appendChild(el);
      shown++;
    }
    if (!shown) host.innerHTML = `<div class="empty">${cfg.scene ? "No matching nodes" : "Load a symbol to see its tree"}</div>`;
  }

  function syncOutlinerSelection() {
    document.querySelectorAll("#outliner .out-row").forEach((el) => {
      el.classList.toggle("active", !!(cfg.sceneSel && el.dataset.path === cfg.sceneSel.path));
    });
  }

  const SESSION_PRESETS = [
    { movie: "codo", symbol: "homeView", label: "Home" },
    { movie: "codo", symbol: "gameLobbyView", label: "Lobby" },
    { movie: "codo", symbol: "matchSelectView", label: "Match select" },
    { movie: "codo", symbol: "createRoomOptionsView", label: "Room options" },
    { movie: "codo", symbol: "loadoutView", label: "Create a class" },
    { movie: "codo", symbol: "persistentView", label: "Shell" },
    { movie: "codo", symbol: "marketplaceView", label: "Store" },
    { movie: "codo", symbol: "careerBattleExperienceView", label: "Career" },
    { movie: "codo", symbol: "fsgOptionsView", label: "Options" },
    { movie: "codo", symbol: "chatView", label: "Chat" },
    { movie: "codoingame", symbol: "hudSpy", label: "HUD Spy" },
    { movie: "codoingame", symbol: "hudDMZ", label: "HUD DMZ" },
    { movie: "codoingame", symbol: "hudZombieArena", label: "HUD ZA" },
    { movie: "codoingame", symbol: "fsg.pausemenu.fsgPauseMenuView", label: "Pause" },
    { movie: "codoingame", symbol: "hudAARScoreboardView", label: "Scoreboard" },
    { movie: "codoingame", symbol: "hudServerMessageView", label: "HUD msg" },
  ];

  async function openPreset(movie, symbol) {
    const sel = document.getElementById("movie-select");
    if (sel.value !== movie) {
      sel.value = movie;
      await loadInfo();
      cfg.scene = null;
      cfg.sceneSel = null;
      cfg.sceneOverrides = {};
      cfg.atlas = { external: {}, subImages: {} };
      cfg.camera = { zoom: 1, panX: 0, panY: 0 };
    }
    activeSymbol = symbol;
    await loadSymbols();
    await loadScene(symbol);
    renderOutliner();
    renderPresets();
  }

  function renderPresets() {
    const host = document.getElementById("preset-list");
    if (!host) return;
    const current = document.getElementById("movie-select").value;
    host.innerHTML = "";
    for (const p of SESSION_PRESETS) {
      const b = document.createElement("button");
      b.textContent = p.movie === current ? p.label
        : `${p.movie === "codoingame" ? "HUD" : "Menu"} · ${p.label}`;
      b.title = `${p.movie}: ${p.symbol}`;
      b.classList.toggle("active", p.movie === current && p.symbol === cfg.sceneSymbol);
      b.onclick = () => openPreset(p.movie, p.symbol);
      host.appendChild(b);
    }
  }

  function collectLayout(name) {
    return {
      name: name || cfg.projectName || `${document.getElementById("movie-select").value}_${cfg.sceneSymbol || "layout"}`,
      movie: document.getElementById("movie-select").value,
      variant: parseInt(document.getElementById("variant-select").value || "0", 10) || 0,
      symbol: cfg.sceneSymbol,
      overrides: cfg.sceneOverrides,
      atlas: cfg.atlas,
      camera: cfg.camera,
    };
  }

  async function refreshProjectList() {
    const sel = document.getElementById("project-list");
    if (!sel) return;
    try {
      const res = await fetch("/api/layouts");
      const data = await res.json();
      sel.innerHTML = "";
      for (const name of data.layouts || []) {
        sel.appendChild(new Option(name, name));
      }
      if (cfg.projectName && [...sel.options].some((o) => o.value === cfg.projectName)) sel.value = cfg.projectName;
    } catch (_) {}
  }

  function openProjectDialog() {
    const dlg = document.getElementById("project-dialog");
    document.getElementById("project-name").value = cfg.projectName || collectLayout().name;
    refreshProjectList();
    dlg.showModal();
  }

  async function saveProject() {
    const name = (document.getElementById("project-name").value || "").trim();
    if (!name) { setStatus("Layout name required"); return; }
    const layout = collectLayout(name);
    try {
      const res = await fetch("/api/layouts", {
        method: "POST", headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ name, layout }),
      });
      const data = await res.json();
      if (!data.ok) { setStatus(`Save failed: ${data.error}`); return; }
      cfg.projectName = name;
      await refreshProjectList();
      setStatus(`Saved layout: ${name}`);
    } catch (exc) {
      setStatus(`Save failed: ${exc}`);
    }
  }

  async function loadProjectByName(name) {
    if (!name) return;
    try {
      const res = await fetch(`/api/layouts/${encodeURIComponent(name)}`);
      const data = await res.json();
      if (data.error) { setStatus(`Load failed: ${data.error}`); return; }
      document.getElementById("movie-select").value = data.movie || "codoingame";
      await loadInfo();
      document.getElementById("variant-select").value = String(data.variant || 0);
      await loadSymbols();
      await loadScene(data.symbol);
      cfg.sceneOverrides = data.overrides || {};
      cfg.atlas = data.atlas || { external: {}, subImages: {} };
      cfg.camera = Object.assign({ zoom: 1, panX: 0, panY: 0 }, data.camera || {});
      cfg.projectName = name;
      undoStack = [];
      redoStack = [];
      updateHistoryButtons();
      saveEditorState();
      updateZoomLabel();
      refreshNodeInspector(true);
      renderOutliner();
      render();
      setStatus(`Loaded layout: ${name}`);
      document.getElementById("project-dialog").close();
    } catch (exc) {
      setStatus(`Load failed: ${exc}`);
    }
  }

  async function deleteProjectByName(name) {
    if (!name) return;
    try {
      await fetch(`/api/layouts/${encodeURIComponent(name)}`, { method: "DELETE" });
      if (cfg.projectName === name) cfg.projectName = null;
      await refreshProjectList();
      setStatus(`Deleted layout: ${name}`);
    } catch (_) {}
  }

  let atlasAssets = [];
  async function loadAssets() {
    if (atlasAssets.length) return;
    try {
      const res = await fetch("/api/assets");
      const data = await res.json();
      atlasAssets = data.assets || [];
    } catch (_) {
      atlasAssets = [];
    }
  }

  function renderAssetGrid() {
    const host = document.getElementById("atlas-grid");
    if (!host) return;
    const q = (document.getElementById("atlas-search").value || "").toLowerCase();
    host.innerHTML = "";
    for (const asset of atlasAssets) {
      if (q && !`${asset.name} ${asset.file}`.toLowerCase().includes(q)) continue;
      const el = document.createElement("div");
      el.className = "asset";
      const img = document.createElement("img");
      img.loading = "lazy";
      img.src = `/api/image?name=${encodeURIComponent(asset.file)}`;
      img.alt = asset.name;
      const span = document.createElement("span");
      span.textContent = asset.file;
      el.appendChild(img);
      el.appendChild(span);
      el.onclick = () => pickAtlasAsset(asset);
      host.appendChild(el);
    }
    if (!host.children.length) host.innerHTML = `<div class="empty">No loose atlas files indexed (start with --images-dir / R1_UI_IMAGES).</div>`;
  }

  async function openAtlasDrawer() {
    if (!atlasTarget) { setStatus("Select a subimage or bitmap node first"); return; }
    await loadAssets();
    renderAssetGrid();
    document.getElementById("atlas-drawer").classList.remove("hidden");
  }

  function pickAtlasAsset(asset) {
    if (!atlasTarget) return;
    pushHistory("Atlas file");
    if (atlasTarget.externalId) {
      cfg.atlas.external[String(atlasTarget.externalId)] = asset.file;
    }
    document.getElementById("atlas-file").value = asset.file;
    saveEditorState();
    render();
    document.getElementById("atlas-drawer").classList.add("hidden");
  }

  let pendingBakePayload = null;
  function collectBakePayload() {
    return {
      movie: document.getElementById("movie-select").value,
      variant: document.getElementById("variant-select").value || "0",
      symbol: cfg.sceneSymbol,
      overrides: cfg.sceneOverrides,
      atlas: cfg.atlas,
    };
  }

  async function openBakeDialog() {
    if (!cfg.sceneSymbol) { setStatus("Select a symbol first"); return; }
    const dlg = document.getElementById("bake-dialog");
    const summary = document.getElementById("bake-summary");
    summary.textContent = "Preparing bake plan…";
    dlg.showModal();
    pendingBakePayload = collectBakePayload();
    try {
      const res = await fetch("/api/bake", {
        method: "POST", headers: { "Content-Type": "application/json" },
        body: JSON.stringify(Object.assign({ dryRun: true }, pendingBakePayload)),
      });
      const data = await res.json();
      if (!data.ok) { summary.textContent = `Bake failed: ${data.error || "unknown error"}`; return; }
      summary.textContent = [
        `movie:   ${pendingBakePayload.movie}.gfx (variant ${pendingBakePayload.variant})`,
        `symbol:  ${pendingBakePayload.symbol}`,
        `edits:   ${data.patchedPlacements || 0} placements, ${data.insertedPlacements || 0} inserts, ${data.removedPlacements || 0} removals`,
        `content: ${(data.patchedText || []).length} text fields, ${(data.patchedAtlas || []).length} atlas refs`,
        `output:  ${data.output}`,
        `deploy:  ${(data.deployPaths || []).join("  |  ")}`,
        data.skipped && data.skipped.length ? `skipped: ${data.skipped.join(", ")}` : "",
      ].filter(Boolean).join("\n");
    } catch (exc) {
      summary.textContent = `Bake failed: ${exc}`;
    }
  }

  async function confirmBake() {
    if (!pendingBakePayload) return;
    const summary = document.getElementById("bake-summary");
    summary.textContent += "\n\nWriting…";
    try {
      const res = await fetch("/api/bake", {
        method: "POST", headers: { "Content-Type": "application/json" },
        body: JSON.stringify(pendingBakePayload),
      });
      const data = await res.json();
      document.getElementById("bake-dialog").close();
      if (!data.ok) { setStatus(`Bake failed: ${data.error}`); return; }
      setStatus(`Baked ${data.insertedPlacements || 0} inserts, ${data.patchedPlacements || 0} edits -> ${data.output}`);
      document.getElementById("as3-out").value = JSON.stringify(data, null, 2);
    } catch (exc) {
      setStatus(`Bake failed: ${exc}`);
    }
  }

  function drawGfxNode(node, depth, label) {
    if (!node) return;
    if (node.type === "shape" && node.bounds) {
      const [x1, y1, x2, y2] = node.bounds;
      ctx.fillStyle = "rgba(70, 150, 220, 0.14)";
      ctx.strokeStyle = "rgba(110, 190, 255, 0.55)";
      ctx.lineWidth = 1;
      ctx.fillRect(x1, y1, x2 - x1, y2 - y1);
      ctx.strokeRect(x1, y1, x2 - x1, y2 - y1);
    } else if (node.type === "subimage" && node.rect) {
      const [x1, y1, x2, y2] = node.rect;
      const w = Math.max(2, x2 - x1), h = Math.max(2, y2 - y1);
      const entry = getAtlasImg(node.fileName);
      if (entry && entry.ready) {
        ctx.drawImage(entry.img, x1, y1, w, h, 0, 0, w, h);
      } else {
        ctx.fillStyle = "rgba(232, 168, 56, 0.12)";
        ctx.strokeStyle = "rgba(232, 168, 56, 0.5)";
        ctx.fillRect(0, 0, w, h);
        ctx.strokeRect(0, 0, w, h);
      }
    } else if (node.type === "text" && node.bounds) {
      const [x1, y1, x2, y2] = node.bounds;
      ctx.strokeStyle = "rgba(80, 220, 140, 0.45)";
      ctx.strokeRect(x1, y1, x2 - x1, y2 - y1);
      ctx.fillStyle = node.color || "#F2F4F7";
      ctx.font = `${Math.max(10, node.fontSize || 14)}px 'Segoe UI'`;
      ctx.textAlign = node.align === "center" ? "center" : (node.align === "right" ? "right" : "left");
      const tx = node.align === "center" ? (x1 + x2) / 2 : (node.align === "right" ? x2 : x1 + 2);
      ctx.fillText(node.text || label || `[TextField #${node.id}]`, tx, y1 + (node.fontSize || 14) + 2);
    } else if (node.type === "sprite" && node.children) {
      node.children.forEach((ch) => {
        ctx.save();
        const [a, b, c, d, tx, ty] = ch.matrix || [1, 0, 0, 1, 0, 0];
        ctx.transform(a, b, c, d, tx, ty);
        if (ch.cxform && ch.cxform[3] < 1) {
          ctx.globalAlpha *= Math.max(0, ch.cxform[3]);
        }
        drawGfxNode(ch.node, depth + 1, ch.name);
        if (ch.name && depth <= 1) {
          ctx.fillStyle = "#f5c25c";
          ctx.font = "11px Consolas";
          ctx.textAlign = "left";
          ctx.fillText(ch.name, 2, -2);
        }
        ctx.restore();
      });
    }
  }

  function drawGrid43() {
    ctx.save();
    ctx.strokeStyle = "rgba(255, 255, 255, 0.14)";
    ctx.lineWidth = 1;
    for (let x = 0; x <= 1920; x += 43) {
      ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, 1080); ctx.stroke();
    }
    for (let y = 0; y <= 1080; y += 43) {
      ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(1920, y); ctx.stroke();
    }
    ctx.restore();
  }

  function drawBoundsOverlay() {
    ctx.save();
    ctx.strokeStyle = "#46c97e";
    ctx.lineWidth = 1;
    ctx.font = "11px Consolas";
    ctx.textAlign = "left";
    hitRegions.forEach((r) => {
      ctx.strokeRect(r.x, r.y, r.w, r.h);
      ctx.fillStyle = "rgba(10, 14, 18, 0.85)";
      const lbl = `${r.id} (${Math.round(r.x)},${Math.round(r.y)} ${Math.round(r.w)}x${Math.round(r.h)})`;
      ctx.fillRect(r.x, Math.max(0, r.y - 14), lbl.length * 6.5 + 8, 14);
      ctx.fillStyle = "#46c97e";
      ctx.fillText(lbl, r.x + 4, Math.max(11, r.y - 3));
    });
    ctx.restore();
  }

  function render() {
    hitRegions = [];

    if (cfg.screen === "scene") {
      drawScene();
      drawSessionOverlay();
      if (cfg.grid) drawGrid43();
      if (cfg.bounds) drawBoundsOverlay();
      hoveredRegion = null;
      for (let i = hitRegions.length - 1; i >= 0; i--) {
        const r = hitRegions[i];
        if (isHover(r.x, r.y, r.w, r.h)) {
          hoveredRegion = r;
          break;
        }
      }
      hoveredSession = null;
      if (cfg.session) {
        for (let i = sessionHits.length - 1; i >= 0; i--) {
          const r = sessionHits[i];
          if (isHover(r.x, r.y, r.w, r.h)) {
            hoveredSession = r;
            break;
          }
        }
      }
      if (hoveredSession && hoveredSession.enabled) drawSessionHover();
      const infoEl = document.getElementById("hover-info");
      if (hoveredSession) {
        infoEl.textContent = `${sessionLabel(hoveredSession.label)}${hoveredSession.enabled ? "" : " (disabled)"}`;
      } else if (hoveredRegion) {
        infoEl.textContent = `${hoveredRegion.id} — x=${Math.round(hoveredRegion.x)}, y=${Math.round(hoveredRegion.y)}, w=${Math.round(hoveredRegion.w)}, h=${Math.round(hoveredRegion.h)}`;
      } else {
        infoEl.textContent = cfg.session
          ? "Click a highlighted control to step the simulation."
          : "Hover a real .gfx node to inspect it; click to select.";
      }
      canvas.style.cursor = (cfg.session && hoveredSession && hoveredSession.enabled) ? "pointer" : "";
      return;
    }

    drawBackdrop();

    if ((cfg.underlay || cfg.screen === "symbol") && activeTree) {
      ctx.save();
      if (cfg.screen === "symbol") {
        ctx.translate(180, 140);
      } else {
        ctx.globalAlpha = 0.55;
      }
      drawGfxNode(activeTree, 0, activeSymbol || "");
      ctx.restore();
    }

    if (cfg.screen !== "symbol") {
      drawHeader();
      if (cfg.screen === "home") drawHomeView();
      else if (cfg.screen === "servers") drawServerBrowser();
      else if (cfg.screen === "custom") drawCustomGame();
      else if (cfg.screen === "armory") drawArmory();
      else if (cfg.screen === "options") drawAdvancedOptions();
      else if (cfg.screen === "tooltip") drawWeaponTooltip();
      drawFooter();
    } else if (!activeTree) {
      ctx.fillStyle = cfg.muted;
      ctx.font = "18px 'Segoe UI'";
      ctx.textAlign = "center";
      ctx.fillText("Select any symbol in the right-hand 'Real .gfx Symbol Browser' to render its timeline tree.", 960, 540);
    }

    if (cfg.grid) drawGrid43();
    if (cfg.bounds) drawBoundsOverlay();

    hoveredRegion = null;
    for (let i = hitRegions.length - 1; i >= 0; i--) {
      const r = hitRegions[i];
      if (isHover(r.x, r.y, r.w, r.h)) {
        hoveredRegion = r;
        break;
      }
    }
    const infoEl = document.getElementById("hover-info");
    infoEl.textContent = hoveredRegion
      ? `${hoveredRegion.id} — x=${Math.round(hoveredRegion.x)}, y=${Math.round(hoveredRegion.y)}, w=${Math.round(hoveredRegion.w)}, h=${Math.round(hoveredRegion.h)}`
      : "Hover any element to inspect bounds";
  }

  function defaultSceneSymbol(movie) {
    return movie === "codoingame" ? "hudSpy" : "gameLobbyView";
  }

  function setScreen(s) {
    cfg.screen = s;
    document.getElementById("screen-select").value = s;
    if (s === "scene") {
      loadScene(activeSymbol || cfg.sceneSymbol || defaultSceneSymbol(document.getElementById("movie-select").value));
    } else {
      render();
    }
  }

  function exportAs3() {
    const out = [
      `// Theme & layout metrics exported from Scaleform UI Previewer`,
      `private static const ACCENT_COLOR:uint = ${hexToAs3(cfg.accent)};`,
      `private static const PANEL_FILL:uint = ${hexToAs3(cfg.panel)};`,
      `private static const HEADER_FILL:uint = ${hexToAs3(cfg.header)};`,
      `private static const BORDER_COLOR:uint = ${hexToAs3(cfg.border)};`,
      `private static const TEXT_CRISP:uint = ${hexToAs3(cfg.text)};`,
      `private static const TEXT_MUTED:uint = ${hexToAs3(cfg.muted)};`,
      `// Header: y=0, h=${cfg.headerH} | Footer: y=${1080 - cfg.footerH}, h=${cfg.footerH}`,
      `// Blade: x=${cfg.bladeX}, y=${cfg.bladeY}, w=${cfg.bladeW}, rowH=${cfg.rowH}, gap=${cfg.rowGap}, alpha=${cfg.alpha}`,
    ].join("\n");
    const ta = document.getElementById("as3-out");
    ta.value = out;
    ta.select();
    try { navigator.clipboard.writeText(out); } catch (_) {}
  }

  function refreshVariantOptions(info) {
    const movie = document.getElementById("movie-select").value;
    const sel = document.getElementById("variant-select");
    const variants = (info.movies && info.movies[movie] && info.movies[movie].variants) || [];
    const prev = sel.value;
    sel.innerHTML = "";
    if (!variants.length) {
      sel.appendChild(new Option("(no .gfx found)", "0"));
      return;
    }
    variants.forEach((v) => {
      const file = (v.path || "").split(/[\\/]/).pop();
      sel.appendChild(new Option(`${v.label}: ${file}`, String(v.index)));
    });
    if ([...sel.options].some((o) => o.value === prev)) sel.value = prev;
  }

  async function loadInfo() {
    const res = await fetch("/api/info");
    const data = await res.json();
    watchSig = data.watchSig || "";
    const key = document.getElementById("movie-select").value || "codo";
    const movie = data.movies && data.movies[key];
    const count = (movie && movie.counts) || {};
    const metaEl = document.getElementById("gfx-meta");
    metaEl.textContent = count.symbols
      ? `${key}.gfx: ${count.symbols} symbols | ${count.subImages} sub-images | ${count.externalImages} texture refs`
      : "No .gfx loaded";
    metaEl.title = metaEl.textContent;
    refreshVariantOptions(data);
    const hud = (data.movies && data.movies.codoingame && data.movies.codoingame.counts) || {};
    if (hud.symbols) {
      document.getElementById("bindings-status").textContent =
        `HUD: codoingame.gfx ${hud.symbols} symbols, ${hud.shapesWithGeometry || 0} vector shapes`;
    }
  }

  async function loadSymbols() {
    const movie = document.getElementById("movie-select").value;
    const variant = document.getElementById("variant-select").value || "0";
    const q = document.getElementById("symbol-search").value;
    const res = await fetch(`/api/symbols?movie=${encodeURIComponent(movie)}&variant=${encodeURIComponent(variant)}&q=${encodeURIComponent(q)}`);
    const data = await res.json();
    const list = document.getElementById("symbol-list");
    list.innerHTML = "";
    (data.symbols || []).forEach((s) => {
      const div = document.createElement("div");
      div.className = "sym-item" + (s.name === activeSymbol ? " active" : "");
      div.innerHTML = `<span>${s.name}</span><span class="sym-cnt">${s.type}:${s.children}${s.frames > 1 ? " f" + s.frames : ""}</span>`;
      div.onclick = () => selectSymbol(movie, s.name);
      list.appendChild(div);
    });
    const sel = document.getElementById("symbol-select");
    if (sel) {
      const current = activeSymbol || cfg.sceneSymbol || "";
      sel.innerHTML = "";
      for (const s of data.symbols || []) sel.appendChild(new Option(s.name, s.name));
      if (current && ![...sel.options].some((o) => o.value === current)) {
        sel.appendChild(new Option(current, current));
      }
      sel.value = current;
    }
  }

  async function selectSymbol(movie, name) {
    activeSymbol = name;
    if (cfg.screen === "scene") {
      await loadScene(name);
      await loadSymbols();
      return;
    }
    const variant = document.getElementById("variant-select").value || "0";
    const res = await fetch(`/api/sprite?movie=${encodeURIComponent(movie)}&variant=${encodeURIComponent(variant)}&symbol=${encodeURIComponent(name)}`);
    const data = await res.json();
    activeTree = data.tree || null;
    document.getElementById("as3-out").value = JSON.stringify({ symbol: name, cid: data.cid, children: activeTree && activeTree.children ? activeTree.children.length : 0 }, null, 2);
    if (!cfg.underlay) setScreen("symbol");
    else render();
    loadSymbols();
  }

  function syncControlsFromCfg() {
    const colorMap = [
      ["col-accent", "accent"],
      ["col-panel", "panel"],
      ["col-header", "header"],
      ["col-border", "border"],
      ["col-text", "text"],
      ["col-muted", "muted"],
    ];
    colorMap.forEach(([id, key]) => {
      const el = document.getElementById(id);
      if (el && cfg[key]) el.value = cfg[key].toLowerCase();
    });
    const sliderMap = [
      ["sl-alpha", "alpha", "val-alpha"],
      ["sl-headerH", "headerH", "val-headerH"],
      ["sl-footerH", "footerH", "val-footerH"],
      ["sl-bladeX", "bladeX", "val-bladeX"],
      ["sl-bladeY", "bladeY", "val-bladeY"],
      ["sl-bladeW", "bladeW", "val-bladeW"],
      ["sl-rowH", "rowH", "val-rowH"],
      ["sl-rowGap", "rowGap", "val-rowGap"],
      ["sl-titleSize", "titleSize", "val-titleSize"],
      ["sl-rowLabelSize", "rowLabelSize", "val-rowLabelSize"],
      ["sl-rowSubSize", "rowSubSize", "val-rowSubSize"],
      ["sl-footerSize", "footerSize", "val-footerSize"],
      ["sl-borderW", "borderW", "val-borderW"],
      ["sl-accentBarW", "accentBarW", "val-accentBarW"],
    ];
    sliderMap.forEach(([id, key, valId]) => {
      const el = document.getElementById(id);
      const valEl = document.getElementById(valId);
      if (el && cfg[key] !== undefined) el.value = String(cfg[key]);
      if (valEl && cfg[key] !== undefined) valEl.textContent = String(cfg[key]);
    });
  }

  async function loadThemeState() {
    try {
      const res = await fetch("/api/theme-state");
      const st = await res.json();
      if (!st || !st.synced) return;
      const p = st.palette || {};
      const l = st.layout || {};
      const t = st.typography || {};
      const c = st.content || {};
      Object.assign(cfg, {
        accent: p.accent || cfg.accent,
        panel: p.panel || cfg.panel,
        panelHover: p.panelHover || cfg.panelHover,
        panelFeatured: p.panelFeatured || cfg.panelFeatured,
        header: p.header || cfg.header,
        border: p.border || cfg.border,
        borderFeatured: p.borderFeatured || cfg.borderFeatured,
        text: p.text || cfg.text,
        textFeatured: p.textFeatured || cfg.textFeatured,
        muted: p.muted || cfg.muted,
        pillActiveFill: p.pillActiveFill || cfg.pillActiveFill,
        alpha: l.alpha !== undefined ? l.alpha : cfg.alpha,
        alphaHover: l.alphaHover !== undefined ? l.alphaHover : cfg.alphaHover,
        headerH: l.headerH !== undefined ? l.headerH : cfg.headerH,
        headerAlpha: l.headerAlpha !== undefined ? l.headerAlpha : cfg.headerAlpha,
        headerAccentW: l.headerAccentW !== undefined ? l.headerAccentW : cfg.headerAccentW,
        footerH: l.footerH !== undefined ? l.footerH : cfg.footerH,
        footerAlpha: l.footerAlpha !== undefined ? l.footerAlpha : cfg.footerAlpha,
        bladeX: l.bladeX !== undefined ? l.bladeX : cfg.bladeX,
        bladeY: l.bladeY !== undefined ? l.bladeY : cfg.bladeY,
        bladeW: l.bladeW !== undefined ? l.bladeW : cfg.bladeW,
        rowH: l.rowH !== undefined ? l.rowH : cfg.rowH,
        rowGap: l.rowGap !== undefined ? l.rowGap : cfg.rowGap,
        borderW: l.borderW !== undefined ? l.borderW : cfg.borderW,
        accentBarW: l.accentBarW !== undefined ? l.accentBarW : cfg.accentBarW,
        accentBarHoverW: l.accentBarHoverW !== undefined ? l.accentBarHoverW : cfg.accentBarHoverW,
        fontCss: t.fontCss || cfg.fontCss,
        eyebrowSize: t.eyebrowSize || cfg.eyebrowSize,
        titleSize: t.titleSize || cfg.titleSize,
        rowLabelSize: t.rowLabelSize || cfg.rowLabelSize,
        rowSubSize: t.rowSubSize || cfg.rowSubSize,
        footerSize: t.footerSize || cfg.footerSize,
        pillSize: t.pillSize || cfg.pillSize,
        navTabs: c.navTabs || cfg.navTabs,
        footerText: c.footerText || cfg.footerText,
        eyebrowText: c.eyebrowText || cfg.eyebrowText,
        titleText: c.titleText || cfg.titleText,
        bladeRows: c.bladeRows || cfg.bladeRows,
        pills: c.pills || cfg.pills,
      });
      syncControlsFromCfg();
      document.getElementById("watch-status").textContent = `AS3 live-synced (${(st.sources || []).length} files)`;
    } catch (_) {}
  }

  async function pollWatch() {
    try {
      const res = await fetch("/api/watch");
      const data = await res.json();
      if (watchSig && data.watchSig && data.watchSig !== watchSig) {
        watchSig = data.watchSig;
        document.getElementById("watch-status").textContent = "AS3 change detected — syncing...";
        await fetch("/api/reload", { method: "POST" });
        await loadInfo();
        await loadThemeState();
        if (activeSymbol) await selectSymbol(document.getElementById("movie-select").value, activeSymbol);
        else render();
      }
    } catch (_) {}
  }

  // ---------------------------------------------------------------------
  // Event wiring
  // ---------------------------------------------------------------------
  function canvasPoint(e) {
    const r = canvas.getBoundingClientRect();
    return {
      x: ((e.clientX - r.left) / r.width) * 1920,
      y: ((e.clientY - r.top) / r.height) * 1080,
    };
  }

  function nudgeSelected(dx, dy) {
    if (!cfg.sceneSel) return;
    pushHistory("Nudge");
    const ov = Object.assign({}, cfg.sceneOverrides[cfg.sceneSel.path] || {});
    ov.dx = (ov.dx || 0) + dx;
    ov.dy = (ov.dy || 0) + dy;
    cfg.sceneOverrides[cfg.sceneSel.path] = ov;
    saveEditorState();
    refreshNodeInspector(true);
    render();
  }

  let panStart = null;
  let lastDragMoved = false;

  canvas.addEventListener("mousemove", (e) => {
    const p = canvasPoint(e);
    mouse.x = p.x;
    mouse.y = p.y;
    document.getElementById("cursor-coords").textContent = `Stage: ${Math.round(mouse.x)}, ${Math.round(mouse.y)}`;
    if (panStart) {
      const r = canvas.getBoundingClientRect();
      cfg.camera.panX = panStart.panX + ((e.clientX - panStart.x) / r.width) * 1920;
      cfg.camera.panY = panStart.panY + ((e.clientY - panStart.y) / r.height) * 1080;
      render();
      return;
    }
    if (resizeState) {
      const r = resizeState;
      if (Math.abs(mouse.x - r.startX) + Math.abs(mouse.y - r.startY) > 1) {
        r.moved = true;
        lastDragMoved = true;
      }
      const ax = r.corner.includes("w") ? r.rect.x + r.rect.w : r.rect.x;
      const ay = r.corner.includes("n") ? r.rect.y + r.rect.h : r.rect.y;
      const newW = Math.max(1, Math.abs(mouse.x - ax));
      const newH = Math.max(1, Math.abs(mouse.y - ay));
      const ratio = Math.max(0.05, Math.hypot(newW, newH) / Math.max(1, Math.hypot(r.rect.w, r.rect.h)));
      if (r.moved && !r.pushed) {
        pushHistory("Resize");
        r.pushed = true;
      }
      if (r.moved) {
        const scale = Math.max(0.05, Math.min(20, r.baseScale * ratio));
        const ov = Object.assign({}, r.base, { scale: Math.round(scale * 1000) / 1000 });
        cfg.sceneOverrides[r.path] = ov;
        document.getElementById("ov-scale").value = ov.scale;
        render();
      }
      return;
    }
    if (dragState) {
      const scale = viewTransform.scale || 1;
      const dx = (mouse.x - dragState.startX) / scale;
      const dy = (mouse.y - dragState.startY) / scale;
      if (Math.abs(dx) + Math.abs(dy) > 0.5) {
        dragState.moved = true;
        lastDragMoved = true;
      }
      const ov = Object.assign({}, dragState.base, {
        dx: snapValue((dragState.base.dx || 0) + dx),
        dy: snapValue((dragState.base.dy || 0) + dy),
      });
      cfg.sceneOverrides[dragState.path] = ov;
      document.getElementById("ov-dx").value = Math.round(ov.dx * 10) / 10;
      document.getElementById("ov-dy").value = Math.round(ov.dy * 10) / 10;
      render();
      return;
    }
    if (cfg.screen === "scene" && cfg.mode === "edit" && cfg.sceneSel) {
      const c = cornerAt(mouse.x, mouse.y, selectionRect());
      canvas.style.cursor = c ? (/[ns]/.test(c) === /[ew]/.test(c) ? "nwse-resize" : "nesw-resize") : "";
    } else {
      canvas.style.cursor = "";
    }
    render();
  });

  canvas.addEventListener("mousedown", (e) => {
    const r = canvas.getBoundingClientRect();
    if (e.button === 1 || spaceDown || e.altKey) {
      e.preventDefault();
      panStart = { x: e.clientX, y: e.clientY, panX: cfg.camera.panX, panY: cfg.camera.panY };
      document.getElementById("canvas-holder").classList.add("panning");
      return;
    }
    if (cfg.screen === "scene" && cfg.mode === "edit" && cfg.sceneSel) {
      const rect = selectionRect();
      const corner = cornerAt(mouse.x, mouse.y, rect);
      if (corner) {
        const ov = cfg.sceneOverrides[cfg.sceneSel.path] || {};
        resizeState = {
          corner, rect, path: cfg.sceneSel.path,
          base: Object.assign({}, ov),
          baseScale: ov.scale === undefined ? 1 : ov.scale,
          startX: mouse.x, startY: mouse.y,
          moved: false, pushed: false,
        };
        return;
      }
    }
    if (cfg.screen === "scene" && cfg.mode === "edit" && hoveredRegion && hoveredRegion.scenePath) {
      pushHistory("Move");
      dragState = {
        path: hoveredRegion.scenePath,
        startX: mouse.x,
        startY: mouse.y,
        base: Object.assign({}, cfg.sceneOverrides[hoveredRegion.scenePath] || {}),
        moved: false,
      };
      selectSceneNode(hoveredRegion);
    }
  });

  window.addEventListener("mouseup", () => {
    if (panStart) {
      panStart = null;
      document.getElementById("canvas-holder").classList.remove("panning");
    }
    if (resizeState) {
      if (resizeState.moved) {
        saveEditorState();
        updateBottomStatus();
      }
      resizeState = null;
    }
    if (dragState) {
      if (dragState.moved) {
        saveEditorState();
        updateBottomStatus();
      }
      dragState = null;
    }
  });

  canvas.addEventListener("wheel", (e) => {
    if (cfg.screen !== "scene" || !cfg.scene) return;
    e.preventDefault();
    const p = canvasPoint(e);
    zoomSceneAt(p.x, p.y, e.deltaY < 0 ? 1.12 : 1 / 1.12);
  }, { passive: false });

  canvas.addEventListener("click", () => {
    if (lastDragMoved) { lastDragMoved = false; return; }
    if (cfg.screen === "scene") {
      if (cfg.session && hoveredSession) {
        if (hoveredSession.enabled) stepSession(hoveredSession.id);
        return;
      }
      if (hoveredRegion) selectSceneNode(hoveredRegion);
      else clearSelection();
      return;
    }
    if (hoveredRegion && hoveredRegion.onClick) {
      hoveredRegion.onClick();
      render();
    }
  });

  window.addEventListener("keydown", (e) => {
    const tag = (e.target && e.target.tagName) || "";
    if (/INPUT|SELECT|TEXTAREA/.test(tag)) return;
    if (e.code === "Space") { spaceDown = true; return; }
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "z") {
      e.preventDefault();
      undo();
      return;
    }
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "y") {
      e.preventDefault();
      redo();
      return;
    }
    if (e.key === "Escape") {
      const drawer = document.getElementById("atlas-drawer");
      if (!drawer.classList.contains("hidden")) drawer.classList.add("hidden");
      else clearSelection();
      return;
    }
    if (e.key === "v" || e.key === "V") return setMode("inspect");
    if (e.key === "e" || e.key === "E") return setMode(cfg.mode === "edit" ? "inspect" : "edit");
    if (e.key === "d" || e.key === "D") return duplicateSelectedNode();
    if (e.key === "h" || e.key === "H") return toggleSelectedHidden();
    if (e.key === "f" || e.key === "F") return fitView();
    if (e.key === "Delete" || e.key === "Backspace") {
      if (cfg.sceneSel) {
        pushHistory("Remove");
        const ov = Object.assign({}, cfg.sceneOverrides[cfg.sceneSel.path] || {});
        ov.hidden = true;
        cfg.sceneOverrides[cfg.sceneSel.path] = ov;
        saveEditorState();
        refreshNodeInspector(true);
        render();
      }
      return;
    }
    const step = e.shiftKey ? 10 : 1;
    if (e.key === "ArrowLeft") { e.preventDefault(); nudgeSelected(-step, 0); }
    else if (e.key === "ArrowRight") { e.preventDefault(); nudgeSelected(step, 0); }
    else if (e.key === "ArrowUp") { e.preventDefault(); nudgeSelected(0, -step); }
    else if (e.key === "ArrowDown") { e.preventDefault(); nudgeSelected(0, step); }
  });
  window.addEventListener("keyup", (e) => {
    if (e.code === "Space") spaceDown = false;
  });

  // Mode / docks / tabs
  document.querySelectorAll("#mode-switch button").forEach((b) => {
    b.onclick = () => setMode(b.dataset.mode);
  });
  document.getElementById("btn-fit").onclick = fitView;
  document.getElementById("btn-undo").onclick = undo;
  document.getElementById("btn-redo").onclick = redo;
  document.getElementById("btn-save-project").onclick = openProjectDialog;
  document.getElementById("btn-bake").onclick = openBakeDialog;
  document.getElementById("btn-session-start").onclick = startSession;
  document.getElementById("btn-session-exit").onclick = exitSession;
  document.getElementById("btn-session-back").onclick = sessionBack;
  document.getElementById("btn-session-reset").onclick = resetSession;
  document.getElementById("btn-menu").onclick = () => {
    const panel = document.getElementById("legacy-panel");
    panel.open = true;
    panel.scrollIntoView({ behavior: "smooth", block: "start" });
  };
  document.getElementById("dock-left-collapse").onclick = () => {
    document.getElementById("dock-left").classList.toggle("collapsed");
    document.querySelector(".workspace").classList.toggle("left-collapsed");
  };
  document.getElementById("dock-right-collapse").onclick = () => {
    document.getElementById("dock-right").classList.toggle("collapsed");
    document.querySelector(".workspace").classList.toggle("right-collapsed");
  };
  document.querySelectorAll("#explorer-tabs button").forEach((b) => {
    b.onclick = () => {
      document.querySelectorAll("#explorer-tabs button").forEach((x) => x.classList.toggle("active", x === b));
      document.getElementById("tab-symbols").classList.toggle("hidden", b.dataset.tab !== "symbols");
      document.getElementById("tab-outliner").classList.toggle("hidden", b.dataset.tab !== "outliner");
    };
  });
  document.getElementById("outliner-filter").oninput = renderOutliner;
  document.getElementById("btn-assets").onclick = async () => {
    let current = "";
    try {
      const info = await (await fetch("/api/info")).json();
      current = (info.imagesDirs || []).join(";");
    } catch (_) {}
    const input = prompt("Texture folders (launcher .iwi/.png/.tga directories, separated by ;)",
      current || "");
    if (input === null) return;
    const dirs = input.split(";").map((d) => d.trim()).filter(Boolean);
    const res = await fetch("/api/assets/scan", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ dirs }),
    });
    const data = await res.json();
    atlasAssets = [];
    document.getElementById("atlas-status").textContent =
      `Atlases: ${data.imageCount || 0} loose textures indexed`;
    pollAtlases(document.getElementById("movie-select").value,
      document.getElementById("variant-select").value || "0");
    render();
  };

  // Inspector actions
  ["ov-dx", "ov-dy", "ov-scale", "ov-alpha"].forEach((id) => {
    document.getElementById(id).oninput = updateSelectedOverride;
  });
  document.getElementById("ov-text").oninput = updateSelectedText;
  document.getElementById("btn-ov-hide").onclick = toggleSelectedHidden;
  ["dup-dx", "dup-dy", "dup-scale", "dup-alpha"].forEach((id) => {
    document.getElementById(id).oninput = updateSelectedDuplicate;
  });
  document.getElementById("btn-ov-dup").onclick = duplicateSelectedNode;
  document.getElementById("btn-dup-remove").onclick = removeSelectedDuplicate;
  document.getElementById("btn-ov-reset").onclick = resetSelectedNode;
  document.getElementById("btn-reset-all").onclick = resetAllOverrides;
  document.getElementById("btn-ov-export").onclick = () => {
    const out = JSON.stringify(collectLayout(), null, 2);
    document.getElementById("as3-out").value = out;
    try { navigator.clipboard.writeText(out); } catch (_) {}
  };

  // Atlas
  document.getElementById("btn-atlas-swap").onclick = openAtlasDrawer;
  document.getElementById("btn-atlas-apply").onclick = applyAtlasRect;
  document.getElementById("btn-atlas-clear").onclick = clearAtlasOverride;
  document.getElementById("atlas-close").onclick = () => document.getElementById("atlas-drawer").classList.add("hidden");
  document.getElementById("atlas-search").oninput = renderAssetGrid;

  // Bake dialog
  document.getElementById("bake-cancel").onclick = (e) => {
    e.preventDefault();
    document.getElementById("bake-dialog").close();
  };
  document.getElementById("bake-confirm").onclick = (e) => {
    e.preventDefault();
    confirmBake();
  };

  // Project dialog
  document.getElementById("project-save").onclick = (e) => { e.preventDefault(); saveProject(); };
  document.getElementById("project-load").onclick = (e) => {
    e.preventDefault();
    loadProjectByName(document.getElementById("project-list").value);
  };
  document.getElementById("project-delete").onclick = (e) => {
    e.preventDefault();
    deleteProjectByName(document.getElementById("project-list").value);
  };
  document.getElementById("project-close").onclick = (e) => {
    e.preventDefault();
    document.getElementById("project-dialog").close();
  };

  // Legacy prototype / theme controls
  document.getElementById("screen-select").onchange = (e) => setScreen(e.target.value);
  document.getElementById("theme-select").onchange = (e) => { cfg.theme = parseInt(e.target.value, 10); render(); };
  document.getElementById("btn-export").onclick = exportAs3;
  document.getElementById("btn-apply-as3").onclick = async () => {
    const res = await fetch("/api/apply-theme", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        accent: cfg.accent, panel: cfg.panel, header: cfg.header, border: cfg.border,
        text: cfg.text, muted: cfg.muted, alpha: cfg.alpha, headerH: cfg.headerH,
        footerH: cfg.footerH, bladeX: cfg.bladeX, bladeY: cfg.bladeY, bladeW: cfg.bladeW,
        rowH: cfg.rowH, rowGap: cfg.rowGap, borderW: cfg.borderW, accentBarW: cfg.accentBarW,
        titleSize: cfg.titleSize, rowLabelSize: cfg.rowLabelSize, rowSubSize: cfg.rowSubSize,
        footerSize: cfg.footerSize, fontExpr: cfg.fontExpr,
      }),
    });
    const data = await res.json();
    watchSig = data.watchSig || watchSig;
    document.getElementById("watch-status").textContent = data.updated && data.updated.length
      ? `Applied to ${data.updated.join(", ")}`
      : "AS3 already up to date";
    document.getElementById("as3-out").value = JSON.stringify(data.updated || [], null, 2);
  };
  document.getElementById("btn-reload").onclick = async () => {
    await fetch("/api/reload", { method: "POST" });
    await loadInfo();
    await loadThemeState();
    await loadSymbols();
    if (cfg.sceneSymbol) await loadScene(cfg.sceneSymbol);
    renderOutliner();
    render();
  };
  document.getElementById("btn-build").onclick = async () => {
    const log = document.getElementById("build-log");
    log.classList.remove("hidden");
    log.textContent = "Running build_ui.py --deploy ...";
    const res = await fetch("/api/build", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ deploy: true }) });
    const data = await res.json();
    log.textContent = `[rc=${data.rc}]\n${data.output}`;
    await loadInfo();
    render();
  };

  [["opt-grid", "grid"], ["opt-bounds", "bounds"], ["opt-operator", "operator"], ["opt-underlay", "underlay"],
   ["opt-snap-px", "snapPx"], ["opt-snap-grid", "snapGrid"]].forEach(([id, key]) => {
    const el = document.getElementById(id);
    if (el) el.onchange = (e) => { cfg[key] = e.target.checked; render(); };
  });
  [["col-accent", "accent"], ["col-panel", "panel"], ["col-header", "header"], ["col-border", "border"], ["col-text", "text"], ["col-muted", "muted"]].forEach(([id, key]) => {
    const el = document.getElementById(id);
    if (el) el.oninput = (e) => { cfg[key] = e.target.value; render(); };
  });
  [["sl-alpha", "alpha", "val-alpha", true], ["sl-headerH", "headerH", "val-headerH", false],
   ["sl-footerH", "footerH", "val-footerH", false], ["sl-bladeX", "bladeX", "val-bladeX", false],
   ["sl-bladeY", "bladeY", "val-bladeY", false], ["sl-bladeW", "bladeW", "val-bladeW", false],
   ["sl-rowH", "rowH", "val-rowH", false], ["sl-rowGap", "rowGap", "val-rowGap", false],
   ["sl-titleSize", "titleSize", "val-titleSize", false], ["sl-rowLabelSize", "rowLabelSize", "val-rowLabelSize", false],
   ["sl-rowSubSize", "rowSubSize", "val-rowSubSize", false], ["sl-footerSize", "footerSize", "val-footerSize", false],
   ["sl-borderW", "borderW", "val-borderW", true], ["sl-accentBarW", "accentBarW", "val-accentBarW", false]
  ].forEach(([id, key, valId, isFloat]) => {
    const el = document.getElementById(id);
    if (!el) return;
    el.oninput = (e) => {
      cfg[key] = isFloat ? parseFloat(e.target.value) : parseInt(e.target.value, 10);
      const valEl = document.getElementById(valId);
      if (valEl) valEl.textContent = e.target.value;
      render();
    };
  });
  document.getElementById("sel-font").onchange = (e) => {
    cfg.fontExpr = e.target.value;
    cfg.fontCss = fontExprToCss(cfg.fontExpr);
    render();
  };

  document.getElementById("movie-select").onchange = async () => {
    activeSymbol = null;
    await loadInfo();
    await loadSymbols();
    renderPresets();
    cfg.scene = null;
    cfg.sceneSel = null;
    cfg.sceneOverrides = {};
    cfg.atlas = { external: {}, subImages: {} };
    cfg.projectName = null;
    if (cfg.screen === "scene") await loadScene(activeSymbol || defaultSceneSymbol(document.getElementById("movie-select").value));
    else render();
  };
  document.getElementById("variant-select").onchange = async () => {
    await loadSymbols();
    cfg.scene = null;
    cfg.sceneSel = null;
    cfg.sceneOverrides = {};
    cfg.atlas = { external: {}, subImages: {} };
    if (cfg.screen === "scene") await loadScene(activeSymbol || cfg.sceneSymbol);
  };
  document.getElementById("scene-depth").onchange = () => {
    if (cfg.screen === "scene" && cfg.sceneSymbol) loadScene(cfg.sceneSymbol);
  };
  document.getElementById("scene-play").onchange = (e) => {
    cfg.scenePlaying = e.target.checked;
    render();
  };
  document.getElementById("scene-frame").oninput = (e) => {
    cfg.sceneFrameOffset = parseInt(e.target.value, 10) || 0;
    cfg.scenePlaying = false;
    document.getElementById("scene-play").checked = false;
    document.getElementById("val-scene-frame").textContent = e.target.value;
    render();
  };
  document.getElementById("symbol-search").oninput = loadSymbols;
  document.getElementById("symbol-select").onchange = (e) => {
    if (e.target.value) selectSymbol(document.getElementById("movie-select").value, e.target.value);
  };

  let sceneAnimAt = 0;
  function sceneTick(ts) {
    if (cfg.screen === "scene" && cfg.scene && cfg.scenePlaying) {
      if (!sceneAnimAt || ts - sceneAnimAt > 30) {
        sceneAnimAt = ts;
        render();
      }
    }
    requestAnimationFrame(sceneTick);
  }
  requestAnimationFrame(sceneTick);

  setMode("inspect");
  updateHistoryButtons();
  (async () => {
    await loadInfo();
    await loadThemeState();
    await loadSymbols();
    renderPresets();
    await loadSessions();
    const params = new URLSearchParams(window.location.search);
    const movieParam = params.get("movie");
    const symbolParam = params.get("symbol");
    const layoutParam = params.get("layout");
    const screenParam = params.get("screen");
    const themeParam = params.get("theme");
    if (themeParam) {
      let theme = null;
      if (themeParam.trim().startsWith("{")) {
        try { theme = JSON.parse(themeParam); } catch (_) {}
      } else {
        try {
          const res = await fetch("/api/theme?name=" + encodeURIComponent(themeParam));
          if (res.ok) {
            const data = await res.json();
            theme = data.values || data;
          }
        } catch (_) {}
      }
      if (theme) {
        for (const key of Object.keys(theme || {})) {
          if (Object.prototype.hasOwnProperty.call(cfg, key) && key !== "scene") {
            cfg[key] = theme[key];
          }
        }
        if (cfg.fontExpr) cfg.fontCss = fontExprToCss(cfg.fontExpr);
      }
    }
    if (movieParam) {
      document.getElementById("movie-select").value = movieParam;
      await loadInfo();
      await loadSymbols();
      renderPresets();
    }
    if (params.get("variant")) {
      document.getElementById("variant-select").value = params.get("variant");
    }
    if (symbolParam) cfg.sceneSymbol = symbolParam;
    if (screenParam && screenParam !== "scene") {
      setScreen(screenParam);
    } else if (layoutParam) {
      cfg.screen = "scene";
      document.getElementById("screen-select").value = "scene";
      await loadProjectByName(layoutParam);
    } else {
      setScreen("scene");
    }
    renderOutliner();
  })();
  setInterval(pollWatch, 1200);
})();
