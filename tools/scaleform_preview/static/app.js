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
  let challengesOpen = false;
  let activeSymbol = null;
  let activeTree = null;
  let watchSig = "";
  const imageCache = new Map();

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
    const px = 517, py = 120, pw = 885, ph = 820;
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

  function setScreen(s) {
    cfg.screen = s;
    document.getElementById("screen-select").value = s;
    render();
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

  async function loadInfo() {
    const res = await fetch("/api/info");
    const data = await res.json();
    watchSig = data.watchSig || "";
    const codo = data.movies && data.movies.codo && data.movies.codo.counts;
    document.getElementById("gfx-meta").textContent = codo
      ? `codo.gfx: ${codo.symbols} symbols | ${codo.subImages} sub-images | ${codo.externalImages} atlases`
      : "No .gfx loaded";
  }

  async function loadSymbols() {
    const movie = document.getElementById("movie-select").value;
    const q = document.getElementById("symbol-search").value;
    const res = await fetch(`/api/symbols?movie=${encodeURIComponent(movie)}&q=${encodeURIComponent(q)}`);
    const data = await res.json();
    const list = document.getElementById("symbol-list");
    list.innerHTML = "";
    (data.symbols || []).forEach((s) => {
      const div = document.createElement("div");
      div.className = "sym-item" + (s.name === activeSymbol ? " active" : "");
      div.innerHTML = `<span>${s.name}</span><span class="sym-cnt">${s.type}:${s.children}</span>`;
      div.onclick = () => selectSymbol(movie, s.name);
      list.appendChild(div);
    });
  }

  async function selectSymbol(movie, name) {
    activeSymbol = name;
    const res = await fetch(`/api/sprite?movie=${encodeURIComponent(movie)}&symbol=${encodeURIComponent(name)}`);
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

  // Event wiring
  canvas.addEventListener("mousemove", (e) => {
    const r = canvas.getBoundingClientRect();
    mouse.x = ((e.clientX - r.left) / r.width) * 1920;
    mouse.y = ((e.clientY - r.top) / r.height) * 1080;
    document.getElementById("cursor-coords").textContent = `Stage: ${Math.round(mouse.x)}, ${Math.round(mouse.y)}`;
    render();
  });
  canvas.addEventListener("click", () => {
    if (hoveredRegion && hoveredRegion.onClick) {
      hoveredRegion.onClick();
      render();
    }
  });

  document.getElementById("screen-select").onchange = (e) => setScreen(e.target.value);
  document.getElementById("theme-select").onchange = (e) => { cfg.theme = parseInt(e.target.value, 10); render(); };
  document.getElementById("btn-export").onclick = exportAs3;
  document.getElementById("btn-apply-as3").onclick = async () => {
    const res = await fetch("/api/apply-theme", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        accent: cfg.accent,
        panel: cfg.panel,
        header: cfg.header,
        border: cfg.border,
        text: cfg.text,
        muted: cfg.muted,
        alpha: cfg.alpha,
        headerH: cfg.headerH,
        footerH: cfg.footerH,
        bladeX: cfg.bladeX,
        bladeY: cfg.bladeY,
        bladeW: cfg.bladeW,
        rowH: cfg.rowH,
        rowGap: cfg.rowGap,
        borderW: cfg.borderW,
        accentBarW: cfg.accentBarW,
        titleSize: cfg.titleSize,
        rowLabelSize: cfg.rowLabelSize,
        rowSubSize: cfg.rowSubSize,
        footerSize: cfg.footerSize,
        fontExpr: cfg.fontExpr,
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

  [
    ["opt-grid", "grid"],
    ["opt-bounds", "bounds"],
    ["opt-operator", "operator"],
    ["opt-underlay", "underlay"],
  ].forEach(([id, key]) => {
    document.getElementById(id).onchange = (e) => { cfg[key] = e.target.checked; render(); };
  });

  [
    ["col-accent", "accent"],
    ["col-panel", "panel"],
    ["col-header", "header"],
    ["col-border", "border"],
    ["col-text", "text"],
    ["col-muted", "muted"],
  ].forEach(([id, key]) => {
    document.getElementById(id).oninput = (e) => { cfg[key] = e.target.value; render(); };
  });

  [
    ["sl-alpha", "alpha", "val-alpha", true],
    ["sl-headerH", "headerH", "val-headerH", false],
    ["sl-footerH", "footerH", "val-footerH", false],
    ["sl-bladeX", "bladeX", "val-bladeX", false],
    ["sl-bladeY", "bladeY", "val-bladeY", false],
    ["sl-bladeW", "bladeW", "val-bladeW", false],
    ["sl-rowH", "rowH", "val-rowH", false],
    ["sl-rowGap", "rowGap", "val-rowGap", false],
    ["sl-titleSize", "titleSize", "val-titleSize", false],
    ["sl-rowLabelSize", "rowLabelSize", "val-rowLabelSize", false],
    ["sl-rowSubSize", "rowSubSize", "val-rowSubSize", false],
    ["sl-footerSize", "footerSize", "val-footerSize", false],
    ["sl-borderW", "borderW", "val-borderW", true],
    ["sl-accentBarW", "accentBarW", "val-accentBarW", false],
  ].forEach(([id, key, valId, isFloat]) => {
    document.getElementById(id).oninput = (e) => {
      cfg[key] = isFloat ? parseFloat(e.target.value) : parseInt(e.target.value, 10);
      document.getElementById(valId).textContent = e.target.value;
      render();
    };
  });

  document.getElementById("sel-font").onchange = (e) => {
    cfg.fontExpr = e.target.value;
    cfg.fontCss = fontExprToCss(cfg.fontExpr);
    render();
  };

  document.getElementById("movie-select").onchange = loadSymbols;
  document.getElementById("symbol-search").oninput = loadSymbols;

  loadInfo().then(loadThemeState).then(loadSymbols).then(render);
  setInterval(pollWatch, 1200);
})();
