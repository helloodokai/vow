// The page: ideas as words on a plain field. It draws, moves and listens; every idea comes from Vow
// (vow.seed, vow.grow, vow.fuse, vow.reframe). Colour appears only where the model is working.
const $ = id => document.getElementById(id);
const sky = $("sky");
const ctx = sky.getContext("2d");
const layer = $("layer");
const lensEl = $("lens");
const card = $("card");
const body = document.body;

// The lenses: a name, the words the model is given, and the caption under the lens.
const LENSES = [
  { name: "A child", prompt: "the eyes of a five-year-old child", caption: "Through a child’s eyes" },
  { name: "The year 2100", prompt: "the world of the year 2100", caption: "In the year 2100" },
  { name: "Its opposite", prompt: "its exact opposite", caption: "Turned to its opposite" },
  { name: "A poet", prompt: "a poet looking for a metaphor", caption: "As a poet sees it" },
  { name: "A skeptic", prompt: "a hard-nosed skeptic", caption: "Through a skeptic’s eyes" },
  { name: "Deep time", prompt: "geological deep time, millions of years", caption: "Across deep time" },
];

const view = { x: 0, y: 0, k: 1 };   // the world point at the window's centre, and the zoom
let goal = null;                     // where the camera is easing to
const nodes = [], links = [];
const roots = [];                    // the first idea of each cluster, by cluster number
let W = 0, H = 0, now = 0;
let selected = null, hovered = null, gesture = null, target = null;
let busy = 0, model = "", firstBloom = true;
let ink = {};

const lens = { x: 0, y: 0, cur: LENSES[0], target: null, since: 0, showing: null, result: null, inflight: false, cache: new Map() };

// ---- small helpers ---------------------------------------------------------------------------------------

const toScreen = (x, y) => ({ x: (x - view.x) * view.k + W / 2, y: (y - view.y) * view.k + H / 2 });
const toWorld = (sx, sy) => ({ x: (sx - W / 2) / view.k + view.x, y: (sy - H / 2) / view.k + view.y });
const clampK = k => Math.min(2.5, Math.max(.3, k));
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const ease = p => 1 - Math.pow(1 - clamp(p, 0, 1), 3);
const byName = name => nodes.find(m => m.name === name);
const live = () => body.classList.contains("live");

function readInk() {
  const css = getComputedStyle(document.documentElement);
  ink = { line: css.getPropertyValue("--line").trim(), strong: css.getPropertyValue("--ink-3").trim() };
}

function resize() {
  const dpr = devicePixelRatio || 1;
  W = innerWidth; H = innerHeight;
  sky.width = W * dpr; sky.height = H * dpr;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
}

function bounds(list = nodes) {
  let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
  for (const n of list) {
    x0 = Math.min(x0, n.x - n.w / 2); x1 = Math.max(x1, n.x + n.w / 2);
    y0 = Math.min(y0, n.y - n.h / 2); y1 = Math.max(y1, n.y + n.h / 2);
  }
  return { x0, y0, x1, y1 };
}

// Ease the camera so every idea fits above the dock.
// Ease the camera so every idea fits above the dock, and left of the report when it is open.
function fit(maxK = 1.1) {
  if (!nodes.length) return;
  const b = bounds(), room = W - reportWidth();
  const k = clampK(Math.min(maxK, room / (b.x1 - b.x0 + 240), (H - 120) / (b.y1 - b.y0 + 200)));
  goal = { k, x: (b.x0 + b.x1) / 2 + (W - room) / 2 / k, y: (b.y0 + b.y1) / 2 + 30 / k };
}

const reportWidth = () => $("report").classList.contains("on") ? $("report").offsetWidth + 32 : 0;

function zoomTo(k, sx = W / 2, sy = H / 2) {
  k = clampK(k);
  const p = toWorld(sx, sy);
  goal = { k, x: p.x - (sx - W / 2) / k, y: p.y - (sy - H / 2) / k };
}

// ---- ideas -----------------------------------------------------------------------------------------------

function addNode({ name, note = "", kind = "idea", cluster = 0, x = 0, y = 0, vx = 0, vy = 0, pending = false, from = [], lensName = "" }) {
  const el = document.createElement("div");
  el.className = `node ${kind}`;
  el.innerHTML = '<div class="label"></div>';
  const n = { name, note, kind, cluster, x, y, vx, vy, pending, from, lensName, el, w: 60, h: 24, born: now };
  layer.appendChild(el);
  look(n);
  const label = el.firstChild;
  label.addEventListener("pointerdown", e => grab(e, n));
  label.addEventListener("pointerenter", () => { hovered = n; });
  label.addEventListener("pointerleave", () => { if (hovered === n) hovered = null; });
  label.addEventListener("dblclick", e => { e.stopPropagation(); select(n); grow(n); });
  nodes.push(n);
  return n;
}

function look(n) {
  const label = n.el.firstChild;
  label.textContent = n.pending && n.kind === "fusion" ? "…" : n.name;
  if (n.kind === "reframe" && n.lensName) { const s = document.createElement("small"); s.textContent = n.lensName; label.prepend(s); }
  n.el.classList.toggle("pending", n.pending);
  n.w = label.offsetWidth; n.h = label.offsetHeight;
}

function link(a, b, len, kind = "") { links.push({ a, b, len, kind, born: now }); }

function remove(n) {
  if (selected === n) select(null);
  if (lens.target === n) aimLens(null);
  if (hovered === n) hovered = null;
  nodes.splice(nodes.indexOf(n), 1);
  for (let i = links.length - 1; i >= 0; i--) if (links[i].a === n || links[i].b === n) links.splice(i, 1);
  n.el.classList.add("gone");
  setTimeout(() => n.el.remove(), 320);
  if (!nodes.length) reset();
}

function nameLink(n) {
  const b = document.createElement("button");
  b.textContent = n.name;
  b.addEventListener("click", () => { select(n); centre(n); });
  return b;
}

const KINDS = { seed: "Your thought", idea: "Idea", fusion: "Fusion" };
function select(n) {
  if (selected) selected.el.classList.remove("selected");
  selected = n && !n.pending ? n : null;
  if (!selected) { card.classList.remove("on"); return; }
  n.el.classList.add("selected");
  $("c-kind").textContent = n.kind === "reframe" ? n.lensName : KINDS[n.kind];
  $("c-name").textContent = n.name;
  $("c-note").textContent = n.note;
  const from = n.from.map(byName).filter(Boolean);
  $("c-from-wrap").hidden = !from.length;
  $("c-from-label").textContent = { fusion: "From", reframe: "Seen in", idea: "Grew from" }[n.kind] || "";
  const parts = [];
  from.forEach((m, i) => { if (i) parts.push(document.createTextNode(" and ")); parts.push(nameLink(m)); });
  $("c-from").replaceChildren(...parts);
  $("c-grow").disabled = n.pending;
  placeCard();
  card.classList.add("on");
}

function centre(n) { goal = { k: view.k, x: n.x, y: n.y }; }

// Children leave their parent one after another, flung outward and caught by their links.
function scatter(parent, ideas) {
  const base = Math.random() * Math.PI * 2;
  ideas.forEach((s, i) => setTimeout(() => {
    if (!nodes.includes(parent)) return;
    const a = base + i * Math.PI * 2 / ideas.length + (Math.random() - .5) * .3;
    const child = addNode({ ...s, cluster: parent.cluster, from: [parent.name], x: parent.x + Math.cos(a) * 12, y: parent.y + Math.sin(a) * 12, vx: Math.cos(a) * 14, vy: Math.sin(a) * 14 });
    link(parent, child, (parent.kind === "seed" ? 200 : 150) + Math.random() * 40);
  }, 120 * i));
  return 120 * ideas.length + 800;
}

// ---- talking to Vow --------------------------------------------------------------------------------------

async function call(fn) {
  busy++; status();
  try { return await fn(); } catch (e) { return null; }
  finally { busy--; status(); }
}

function status() {
  body.classList.toggle("busy", busy > 0);
  $("status-text").textContent = body.classList.contains("offline") ? "Model not running" : busy > 0 ? "Thinking" : `${model} · on this Mac`;
}

function toast(text, ms = 4200) {
  const t = $("toast");
  t.textContent = text;
  t.classList.add("on");
  clearTimeout(toast.t);
  toast.t = setTimeout(() => t.classList.remove("on"), ms);
}

function answered(ok) {
  body.classList.toggle("offline", !ok);
  status();
  if (!ok) toast("The model didn’t answer. Is Ollama running? See README.md.", 6000);
  return ok;
}

async function plant(thought) {
  thought = thought.trim();
  if (!thought) return null;
  let x = 0, y = 0;
  if (nodes.length) { const b = bounds(); x = b.x1 + 460; y = (b.y0 + b.y1) / 2; }
  const first = !live();
  body.classList.add("live");
  const cluster = roots.length;
  const root = addNode({ name: thought, kind: "seed", cluster, x, y, pending: true });
  roots.push(root);
  goal = { k: first ? 1 : view.k, x, y };
  const ideas = await call(() => vow.seed(thought));
  root.pending = false; look(root);
  if (!answered(ideas && ideas.length)) return root;
  setTimeout(() => {
    fit();
    if (firstBloom) {
      firstBloom = false;
      placeLens(W - 170, H - 230, false);
      body.classList.add("lens-on");
      toast("Drag one idea onto another to combine them.", 5200);
    }
  }, scatter(root, ideas));
  return root;
}

async function grow(n) {
  if (n.pending) return;
  n.pending = true; look(n);
  const root = roots[n.cluster] ? roots[n.cluster].name : n.name;
  const ideas = await call(() => vow.grow(n.name, root, nodes.map(m => m.name)));
  n.pending = false; look(n);
  if (!answered(ideas && ideas.length)) return;
  setTimeout(() => { fit(); if (selected === n) select(n); }, scatter(n, ideas));
}

async function fuse(a, b) {
  const n = addNode({ name: "", kind: "fusion", cluster: a.cluster, x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 - 60, pending: true });
  link(a, n, 150, "fused"); link(b, n, 150, "fused");
  const s = await call(() => vow.fuse(a.name, b.name));
  if (!answered(s && s.name)) { remove(n); return null; }
  Object.assign(n, { name: s.name, note: s.note, from: [a.name, b.name], pending: false });
  look(n);
  n.el.firstChild.style.animation = "none"; void n.el.offsetWidth; n.el.firstChild.style.animation = "";
  select(n);
  return n;
}

function reset() {
  for (const n of nodes) n.el.remove();
  nodes.length = links.length = roots.length = 0;
  select(null); aimLens(null);
  lens.cache.clear();
  firstBloom = true;
  goal = { x: 0, y: 0, k: 1 };
  body.classList.remove("live", "lens-on");
  $("hero-input").value = "";
  setTimeout(() => $("hero-input").focus(), 50);
}

// ---- the lens --------------------------------------------------------------------------------------------
// Drag it over an idea: after a moment the model sees that idea through the lens. Click the lens to keep it.

function placeLens(x, y, glide = true) {
  lens.x = clamp(x, 100, W - 100); lens.y = clamp(y, 110, H - 130);
  lensEl.classList.toggle("moving", !glide);
  lensEl.style.setProperty("--x", `${lens.x}px`);
  lensEl.style.setProperty("--y", `${lens.y}px`);
}

function setLens(l) {
  lens.cur = l;
  $("lens-label").textContent = l.name;
  $("lens-words").textContent = l.caption;
  for (const b of $("lenses").querySelectorAll("button")) b.classList.toggle("on", b.dataset.name === l.name);
  lens.showing = null; lens.since = now;
  lensEl.classList.remove("seeing");
}

// The idea under the middle of the lens, if any.
function underLens() {
  if (!body.classList.contains("lens-on")) return null;
  let best = null, bd = 60;
  for (const n of nodes) {
    if (n.pending) continue;
    const s = toScreen(n.x, n.y), d = Math.hypot(s.x - lens.x, s.y - lens.y);
    if (d < bd) { bd = d; best = n; }
  }
  return best;
}

function aimLens(n) {
  if (n === lens.target) return;
  if (lens.target) lens.target.el.classList.remove("under");
  lens.target = n; lens.since = now; lens.showing = null;
  lensEl.classList.remove("seeing");
  if (n) n.el.classList.add("under");
}

const lensKey = n => `${n.name}|${lens.cur.prompt}`;

function tickLens() {
  aimLens(underLens());
  const n = lens.target;
  if (!n || lens.showing === n || now - lens.since < 260) return;
  const seen = lens.cache.get(lensKey(n));
  if (seen) { showSeen(n, seen); return; }
  if (lens.inflight) return;
  lens.inflight = true;
  const asked = lensKey(n), cur = lens.cur;
  lensEl.classList.add("looking");
  n.el.classList.add("working");
  call(() => vow.reframe(n.name, cur.prompt)).then(r => {
    lens.inflight = false;
    lensEl.classList.remove("looking");
    n.el.classList.remove("working");
    if (!answered(r && r.name)) return;
    lens.cache.set(asked, r);
    if (lens.target === n && lensKey(n) === asked) showSeen(n, r);
  });
}

function showSeen(n, r) {
  lens.showing = n; lens.result = r;
  $("lens-name").textContent = r.name;
  $("lens-note").textContent = r.note;
  lensEl.classList.add("seeing", "used");
}

// Keep what the lens saw: a new idea beside the one it looked at.
function keepSeen() {
  const n = lens.showing, r = lens.result;
  if (!n || !r || !nodes.includes(n)) return;
  const c = clusterCentre(n.cluster);
  let dx = n.x - c.x, dy = n.y - c.y, d = Math.hypot(dx, dy);
  if (d < 1) { dx = 0; dy = 1; d = 1; }
  const m = addNode({ name: r.name, note: r.note, kind: "reframe", cluster: n.cluster, from: [n.name], lensName: lens.cur.name,
    x: n.x + dx / d * 30, y: n.y + dy / d * 30, vx: dx / d * 12, vy: dy / d * 12 });
  link(n, m, 150, "seen");
  lensEl.classList.remove("kept"); void lensEl.offsetWidth; lensEl.classList.add("kept");
  lens.cache.delete(lensKey(n));
  aimLens(null);
}

function clusterCentre(cluster) {
  let x = 0, y = 0, c = 0;
  for (const n of nodes) if (n.cluster === cluster) { x += n.x; y += n.y; c++; }
  return c ? { x: x / c, y: y / c } : { x: 0, y: 0 };
}

function buildLensMenu() {
  const menu = $("lenses");
  LENSES.forEach((l, i) => {
    const b = document.createElement("button");
    b.dataset.name = l.name;
    b.innerHTML = "<span></span><kbd></kbd>";
    b.firstChild.textContent = l.name;
    b.lastChild.textContent = String(i + 1);
    b.addEventListener("click", () => { setLens(l); openMenu(false); });
    menu.appendChild(b);
  });
  const own = document.createElement("form");
  own.className = "own";
  own.innerHTML = '<input placeholder="Your own lens…" spellcheck="false">';
  own.addEventListener("submit", e => {
    e.preventDefault();
    const words = own.firstChild.value.trim();
    if (!words) return;
    setLens({ name: words, prompt: words, caption: words });
    own.firstChild.value = "";
    openMenu(false);
  });
  menu.appendChild(own);
}
function openMenu(on = !$("lenses").classList.contains("on")) {
  $("lenses").classList.toggle("on", on);
  $("lens-pick").setAttribute("aria-expanded", String(on));
  if (on) { pop("exports", "export", false); pop("settings", "gear", false); }
  else { openExports(false); openSettings(false); }
}
// Shows or hides one of the dock's pop-ups; opening one closes the others.
function pop(id, button, on) {
  $(id).classList.toggle("on", on);
  $(button).setAttribute("aria-expanded", String(on));
}
function openExports(on = !$("exports").classList.contains("on")) {
  pop("exports", "export", on);
  if (on) { pop("lenses", "lens-pick", false); pop("settings", "gear", false); }
}

// ---- pointer ---------------------------------------------------------------------------------------------

function grab(e, n) {
  e.preventDefault(); e.stopPropagation();
  openMenu(false);
  gesture = { kind: "node", n, sx: e.clientX, sy: e.clientY, moved: false };
}

lensEl.addEventListener("pointerdown", e => {
  e.preventDefault(); e.stopPropagation();
  openMenu(false);
  gesture = { kind: "lens", sx: e.clientX, sy: e.clientY, lx: lens.x, ly: lens.y, moved: false };
  lensEl.classList.add("held");
});

sky.addEventListener("pointerdown", e => {
  openMenu(false);
  document.activeElement.blur();
  gesture = { kind: "sky", sx: e.clientX, sy: e.clientY, vx: view.x, vy: view.y, moved: false };
});

addEventListener("pointermove", e => {
  if (!gesture) return;
  const dx = e.clientX - gesture.sx, dy = e.clientY - gesture.sy;
  if (!gesture.moved && Math.hypot(dx, dy) > 4) { gesture.moved = true; goal = null; }
  if (!gesture.moved) return;
  if (gesture.kind === "sky") {
    body.classList.add("panning");
    view.x = gesture.vx - dx / view.k; view.y = gesture.vy - dy / view.k;
  } else if (gesture.kind === "lens") {
    placeLens(gesture.lx + dx, gesture.ly + dy, false);
  } else {
    const n = gesture.n, w = toWorld(e.clientX, e.clientY);
    n.x = w.x; n.y = w.y; n.vx = n.vy = 0;
    aim(n, w);
  }
});

// The idea a dragged idea would combine with: the one whose words it is over.
function aim(n, w) {
  const best = nodes.find(m => m !== n && !m.pending && Math.abs(w.x - m.x) < m.w / 2 + 10 && Math.abs(w.y - m.y) < m.h / 2 + 10) || null;
  if (best === target) return;
  if (target) target.el.classList.remove("target");
  target = best;
  if (target) target.el.classList.add("target");
}

addEventListener("pointerup", e => {
  if (!gesture) return;
  const g = gesture; gesture = null;
  body.classList.remove("panning");
  lensEl.classList.remove("held");
  if (g.kind === "lens") { if (!g.moved) keepSeen(); return; }
  if (g.kind === "node") {
    if (g.moved) aim(g.n, toWorld(e.clientX, e.clientY));
    if (target) {
      const t = target; target = null;
      t.el.classList.remove("target");
      if (!g.n.pending) {
        const a = Math.atan2(g.n.y - t.y, g.n.x - t.x);   // push the pair apart: the new idea appears between them
        g.n.vx = Math.cos(a) * 18; g.n.vy = Math.sin(a) * 18;
        fuse(g.n, t);
      }
    } else if (!g.moved) select(selected === g.n ? null : g.n);
    return;
  }
  if (!g.moved && selected) select(null);
});

sky.addEventListener("wheel", e => {
  e.preventDefault();
  goal = null;
  if (e.ctrlKey || e.metaKey) {                       // pinch, or ⌘-scroll: zoom around the pointer
    const before = toWorld(e.clientX, e.clientY);
    view.k = clampK(view.k * Math.exp(-e.deltaY * .01));
    const after = toWorld(e.clientX, e.clientY);
    view.x += before.x - after.x; view.y += before.y - after.y;
  } else {
    view.x += e.deltaX / view.k; view.y += e.deltaY / view.k;
  }
}, { passive: false });

$("hero-form").addEventListener("submit", e => { e.preventDefault(); plant($("hero-input").value); });
for (const b of $("starters").querySelectorAll("button")) b.addEventListener("click", () => plant(b.textContent));
$("dock-form").addEventListener("submit", e => {
  e.preventDefault();
  plant($("dock-input").value);
  $("dock-input").value = "";
  $("dock-input").blur();
});
$("lens-pick").addEventListener("click", () => openMenu());
$("fit").addEventListener("click", () => fit(1.6));
$("export").addEventListener("click", () => openExports());
for (const b of $("exports").querySelectorAll("button")) b.addEventListener("click", () => { openExports(false); exportAs(b.dataset.kind); });
$("c-grow").addEventListener("click", () => selected && grow(selected));
$("c-remove").addEventListener("click", () => selected && remove(selected));
$("c-look").addEventListener("click", lookAtSelected);

function lookAtSelected() {
  if (!selected) return;
  const n = selected, s = toScreen(n.x, n.y);
  select(null);
  placeLens(s.x, s.y, true);
  aimLens(n);
}

addEventListener("keydown", e => {
  const typing = document.activeElement.tagName === "INPUT";
  const cmd = e.metaKey || e.ctrlKey;
  if (cmd && e.key === "k") { e.preventDefault(); reset(); return; }
  if (cmd && e.key === "0") { e.preventDefault(); zoomTo(1); return; }
  if (cmd && e.key === "1") { e.preventDefault(); fit(1.6); return; }
  if (cmd && e.key === "e" && live()) { e.preventDefault(); openExports(); return; }
  if (cmd && (e.key === "=" || e.key === "+")) { e.preventDefault(); zoomTo(view.k * 1.25); return; }
  if (cmd && e.key === "-") { e.preventDefault(); zoomTo(view.k / 1.25); return; }
  if (typing) { if (e.key === "Escape") document.activeElement.blur(); return; }
  if (!live()) return;
  if (e.key === "Escape") { select(null); openMenu(false); showReport(false); }
  if (e.key === "r" && !cmd) { e.preventDefault(); openReport(); }
  if (e.key === "n") { e.preventDefault(); $("dock-input").focus(); }
  if (e.key === "l" && selected) lookAtSelected();
  if (e.key === " " && lens.showing) { e.preventDefault(); keepSeen(); }
  if (e.key >= "1" && e.key <= String(LENSES.length)) setLens(LENSES[Number(e.key) - 1]);
  if ((e.key === "Backspace" || e.key === "Delete") && selected) remove(selected);
  if (e.key === "Enter" && selected) grow(selected);
});

// ---- export --------------------------------------------------------------------------------------------
// The map leaves the app as a picture, a vector drawing, a film of it growing, or an outline. The page draws
// each one; Vow decides where the file goes (vow.save_export). Nothing here touches the disk.

// What is on the map now, in the order it grew, with each idea's box measured in export type.
function scene() {
  const list = nodes.filter(n => !n.pending);
  const m = document.createElement("canvas").getContext("2d");
  const items = list.map(n => {
    const f = fonts(n.kind);
    m.font = f.main;
    const w = m.measureText(n.name).width;
    const h = f.size * 1.2 + (n.kind === "reframe" ? 14 : 0);
    return { n, x: n.x, y: n.y, w, h, f };
  });
  const at = new Map(items.map((it, i) => [it.n, i]));
  const lines = links.filter(l => at.has(l.a) && at.has(l.b)).map(l => {
    const [i, j] = [at.get(l.a), at.get(l.b)].sort((p, q) => p - q);
    return { from: items[i], to: items[j], appears: j, seen: l.kind === "seen" };
  });
  let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
  for (const it of items) {
    x0 = Math.min(x0, it.x - it.w / 2); x1 = Math.max(x1, it.x + it.w / 2);
    y0 = Math.min(y0, it.y - it.h / 2); y1 = Math.max(y1, it.y + it.h / 2);
  }
  const pad = 90;
  return { items, lines, x0: x0 - pad, y0: y0 - pad, w: x1 - x0 + 2 * pad, h: y1 - y0 + 2 * pad };
}

function fonts(kind) {
  const sans = '-apple-system, "SF Pro Text", system-ui, sans-serif', serif = 'ui-serif, "New York", Georgia, serif';
  if (kind === "seed") return { main: `500 30px ${serif}`, size: 30, strong: true };
  if (kind === "fusion") return { main: `600 15px ${sans}`, size: 15, strong: true };
  if (kind === "reframe") return { main: `italic 17px ${serif}`, size: 17, strong: true, kicker: `500 9.5px ${sans}` };
  return { main: `14px ${sans}`, size: 14, strong: false };
}

function palette() {
  const css = getComputedStyle(document.documentElement), v = k => css.getPropertyValue(k).trim();
  return { bg: v("--bg"), ink: v("--ink"), ink2: v("--ink-2"), ink3: v("--ink-3"), line: v("--line-2") };
}

const SPECTRUM = ["#ff9f0a", "#ff375f", "#bf5af2", "#0a84ff", "#64d2ff", "#ffd60a"];

// Where a line from a to b leaves a's box, with a little air.
function trim(a, b) {
  const dx = b.x - a.x, dy = b.y - a.y, d = Math.hypot(dx, dy) || 1, ux = dx / d, uy = dy / d;
  const k = it => Math.min(Math.abs(ux) > 1e-6 ? (it.w / 2 + 10) / Math.abs(ux) : Infinity, Math.abs(uy) > 1e-6 ? (it.h / 2 + 8) / Math.abs(uy) : Infinity);
  const ta = k(a), tb = k(b);
  if (d < ta + tb + 4) return null;
  return { x0: a.x + ux * ta, y0: a.y + uy * ta, x1: b.x - ux * tb, y1: b.y - uy * tb };
}

// Draws the scene with ideas appearing one after another: `t` seconds in, one every `gap` seconds.
// A large `t` draws the finished map. Each new idea arrives with the model's colours behind it for a moment.
function paint(ctx, sc, p, t, gap) {
  ctx.fillStyle = p.bg; ctx.fillRect(sc.x0, sc.y0, sc.w, sc.h);
  const since = i => t - i * gap;
  ctx.lineCap = "round"; ctx.lineWidth = 1; ctx.strokeStyle = p.line;
  for (const l of sc.lines) {
    const k = ease(since(l.appears) / .7);
    const s = k > 0 && trim(l.from, l.to);
    if (!s) continue;
    ctx.setLineDash(l.seen ? [2, 4] : []);
    ctx.beginPath(); ctx.moveTo(s.x0, s.y0); ctx.lineTo(s.x0 + (s.x1 - s.x0) * k, s.y0 + (s.y1 - s.y0) * k); ctx.stroke();
  }
  ctx.setLineDash([]);
  sc.items.forEach((it, i) => {
    const age = since(i);
    if (age <= 0) return;
    const glow = 1 - clamp(age / 1.4, 0, 1);
    if (glow > 0) halo(ctx, it, glow, age);
    const k = ease(age / .6);
    ctx.globalAlpha = k;
    ctx.textAlign = "center"; ctx.textBaseline = "middle";
    const y = it.y + (1 - k) * 6;
    if (it.f.kicker) {
      ctx.font = it.f.kicker; ctx.fillStyle = p.ink3;
      ctx.fillText((it.n.lensName || "").toUpperCase(), it.x, y - it.h / 2 + 5);
    }
    ctx.font = it.f.main; ctx.fillStyle = it.f.strong ? p.ink : p.ink2;
    ctx.fillText(it.n.name, it.x, it.f.kicker ? y + 7 : y);
    ctx.globalAlpha = 1;
  });
}

// A soft, turning wash of the spectrum behind a word.
function halo(ctx, it, k, age) {
  const r = Math.max(it.w, 40) * .55 + 24;
  SPECTRUM.slice(0, 4).forEach((c, j) => {
    const a = age * 2.4 + j * Math.PI / 2;
    const cx = it.x + Math.cos(a) * it.w * .28, cy = it.y + Math.sin(a) * 8;
    const g = ctx.createRadialGradient(cx, cy, 0, cx, cy, r);
    g.addColorStop(0, c + "55"); g.addColorStop(1, c + "00");
    ctx.globalAlpha = k; ctx.fillStyle = g;
    ctx.fillRect(cx - r, cy - r, 2 * r, 2 * r);
  });
  ctx.globalAlpha = 1;
}

// A canvas showing the scene at `scale`, fitted inside `box` (or its own size) with the background around it.
function stage(sc, scale, box) {
  const c = document.createElement("canvas");
  const W = box ? box.w : Math.round(sc.w * scale), H = box ? box.h : Math.round(sc.h * scale);
  c.width = W; c.height = H;
  const ctx = c.getContext("2d");
  const k = box ? Math.min(W / sc.w, H / sc.h) : scale;
  const draw = (t, gap) => {
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.fillStyle = palette().bg; ctx.fillRect(0, 0, W, H);
    ctx.setTransform(k, 0, 0, k, (W - sc.w * k) / 2 - sc.x0 * k, (H - sc.h * k) / 2 - sc.y0 * k);
    paint(ctx, sc, palette(), t, gap);
  };
  return { canvas: c, draw };
}

function svgOf(sc) {
  const p = palette(), esc = s => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/"/g, "&quot;");
  const out = [`<svg xmlns="http://www.w3.org/2000/svg" viewBox="${sc.x0} ${sc.y0} ${sc.w} ${sc.h}" width="${Math.round(sc.w)}" height="${Math.round(sc.h)}">`,
    `<rect x="${sc.x0}" y="${sc.y0}" width="${sc.w}" height="${sc.h}" fill="${p.bg}"/>`];
  for (const l of sc.lines) {
    const s = trim(l.from, l.to);
    if (s) out.push(`<line x1="${s.x0.toFixed(1)}" y1="${s.y0.toFixed(1)}" x2="${s.x1.toFixed(1)}" y2="${s.y1.toFixed(1)}" stroke="${p.line}" stroke-linecap="round"${l.seen ? ' stroke-dasharray="2 4"' : ""}/>`);
  }
  for (const it of sc.items) {
    const fill = it.f.strong ? p.ink : p.ink2, font = it.f.main.replace(/"/g, "'");
    if (it.f.kicker) out.push(`<text x="${it.x.toFixed(1)}" y="${(it.y - it.h / 2 + 5).toFixed(1)}" text-anchor="middle" dominant-baseline="middle" style="font: ${it.f.kicker.replace(/"/g, "'")}" fill="${p.ink3}">${esc((it.n.lensName || "").toUpperCase())}</text>`);
    out.push(`<text x="${it.x.toFixed(1)}" y="${(it.y + (it.f.kicker ? 7 : 0)).toFixed(1)}" text-anchor="middle" dominant-baseline="middle" style="font: ${font}" fill="${fill}">${esc(it.n.name)}</text>`);
  }
  out.push("</svg>");
  return out.join("\n");
}

// The map as Vow's export nodes: each idea with the place of the one it came from.
function outlineNodes(sc) {
  const index = new Map(sc.items.map((it, i) => [it.n.name, i]));
  return sc.items.map((it, i) => {
    const n = it.n, p = n.from.length ? index.get(n.from[0]) : undefined;
    return { name: n.name, note: n.note || "", kind: n.kind, parent: p === undefined || p >= i ? -1 : p,
      other: n.kind === "fusion" ? n.from[1] || "" : "", lens: n.lensName || "" };
  });
}

const base64Text = s => { let b = ""; for (const c of new TextEncoder().encode(s)) b += String.fromCharCode(c); return btoa(b); };
const base64Blob = blob => new Promise(ok => { const r = new FileReader(); r.onload = () => ok(String(r.result).split(",")[1] || ""); r.readAsDataURL(blob); });

// Films the map growing, idea by idea, then holds the finished map for a moment.
async function film(sc, onProgress) {
  const st = stage(sc, 1, { w: 1920, h: 1080 });
  const gap = Math.min(.45, 12 / Math.max(1, sc.items.length));
  const length = sc.items.length * gap + 1.4 + 2;
  const type = ["video/mp4;codecs=avc1", "video/mp4"].find(t => MediaRecorder.isTypeSupported(t)) || "";
  const rec = new MediaRecorder(st.canvas.captureStream(30), { mimeType: type, videoBitsPerSecond: 10e6 });
  const parts = [];
  rec.ondataavailable = e => { if (e.data.size) parts.push(e.data); };
  const done = new Promise(ok => { rec.onstop = ok; });
  st.draw(0, gap);
  rec.start();
  const start = performance.now();
  await new Promise(ok => {
    const tick = () => {
      const t = (performance.now() - start) / 1000 - .4;
      st.draw(t, gap);
      onProgress(clamp(t / length, 0, 1));
      if (t < length) setTimeout(tick, 1000 / 30); else ok();
    };
    tick();
  });
  rec.stop();
  await done;
  return new Blob(parts, { type: "video/mp4" });
}

let exporting = false;
async function exportAs(kind) {
  if (exporting || !nodes.some(n => !n.pending)) return;
  exporting = true;
  for (const b of $("exports").querySelectorAll("button")) b.disabled = true;
  try {
    const sc = scene(), name = roots.length ? roots[0].name : "prism";
    let data = "";
    if (kind === "png") data = (() => { const st = stage(sc, Math.min(3, 8000 / Math.max(sc.w, sc.h))); st.draw(1e9, 1); return st.canvas.toDataURL("image/png").split(",")[1]; })();
    if (kind === "svg") data = base64Text(svgOf(sc));
    if (kind === "md") data = base64Text(await vow.outline(outlineNodes(sc)));
    if (kind === "mp4") data = await base64Blob(await film(sc, p => toast(`Filming the map… ${Math.round(p * 100)}%`, 2000)));
    const path = data ? await vow.save_export(name, kind, data) : "";
    toast(path ? `Saved to ${path.replace(/^.*\/Downloads\//, "Downloads/")}` : "Couldn’t save the export.", 5200);
  } catch (e) {
    toast("Couldn’t save the export.", 5200);
  } finally {
    exporting = false;
    for (const b of $("exports").querySelectorAll("button")) b.disabled = false;
  }
}

// ---- research -------------------------------------------------------------------------------------------
// A written report on the map, researched on the web. Vow does the asking (vow.research); the settings say
// who writes it, and so exactly where the map's words may go: Vow sends them only to the saved endpoint.

const WAYS = {
  local: { model: "", env: "OLLAMA_API_KEY" },
  anthropic: { model: "claude-opus-5-5", env: "ANTHROPIC_API_KEY", base: "https://api.anthropic.com" },
  openai: { model: "gpt-6.2-sol", env: "OPENAI_API_KEY", base: "https://api.openai.com/v1" },
};
const stored = (k, d) => { try { return JSON.parse(localStorage.getItem(k)) ?? d; } catch (e) { return d; } };
// `setup` is what Vow says about each way: where its key comes from and its endpoint. Keys stay in Vow.
const research = { way: stored("prism.way", "local"), models: stored("prism.models", {}), setup: null, error: "", report: null, working: false };
if (!WAYS[research.way]) research.way = "local";

const modelFor = way => way === "local" ? model : (research.models[way] || "").trim() || WAYS[way].model;
const hostOf = url => { try { return new URL(url).hostname; } catch (e) { return url; } };
const access = way => research.setup ? research.setup[way] : null;
const whereText = way => way === "local" ? "Your words stay on this Mac."
  : `Your words go to ${hostOf((access(way) && access(way).endpoint) || WAYS[way].base)} and nowhere else.`;

async function loadSetup() {
  research.setup = await call(() => vow.research_setup());
  renderSettings();
}

function openSettings(on = !$("settings").classList.contains("on")) {
  pop("settings", "gear", on);
  if (!on) return;
  pop("lenses", "lens-pick", false); pop("exports", "export", false);
  research.error = "";
  renderSettings();
  loadSetup();
}

// What the key line says for a way, given where its key comes from.
function keyText(way, a) {
  if (way === "local") return a.key === "none" ? "No Ollama key, so no web: the model writes from what it knows."
    : "Only the search queries go out, to ollama.com.";
  if (a.key === "saved") return "Key saved in Prism.";
  if (a.key === "environment") return `Using ${WAYS[way].env} from the environment.`;
  return a.endpoint ? "No key: fine if your endpoint needs none." : "Add a key to use this.";
}

function renderSettings() {
  const way = research.way, w = WAYS[way], a = access(way), input = $("model-input");
  for (const b of $("settings").querySelectorAll("button[data-way]")) b.classList.toggle("on", b.dataset.way === way);
  input.readOnly = way === "local";
  input.value = modelFor(way);
  input.placeholder = w.model;
  $("endpoint-row").hidden = way === "local";
  $("endpoint-input").value = a ? a.endpoint : "";
  $("endpoint-input").placeholder = w.base || "";
  $("key-input").value = "";
  $("key-input").placeholder = !a ? "" : a.key === "saved" ? "Saved. Type to replace"
    : a.key === "environment" ? `From ${w.env}` : way === "local" ? "Ollama key, for web search" : "Paste a key";
  $("key-forget").hidden = !a || a.key !== "saved";
  const head = document.createElement("b"), key = document.createElement("span");
  head.textContent = whereText(way);
  key.className = "key" + (research.error ? " error" : a && a.key === "none" ? " missing" : "");
  key.textContent = research.error || (a ? keyText(way, a) : "Checking keys…");
  $("where").replaceChildren(head, key);
}

// Hands the typed key and endpoint to Vow, which saves them in Library; the page keeps neither.
async function saveWay(forget = false) {
  const way = research.way, key = $("key-input").value, endpoint = way === "local" ? "" : $("endpoint-input").value;
  const a = access(way);
  if (!forget && !key.trim() && a && endpoint.trim() === a.endpoint) return;
  $("key-input").value = "";
  research.error = await call(() => vow.save_research(way, key, endpoint, forget)) || "";
  await loadSetup();
}

for (const b of $("settings").querySelectorAll("button[data-way]")) b.addEventListener("click", () => {
  research.way = b.dataset.way;
  research.error = "";
  localStorage.setItem("prism.way", JSON.stringify(research.way));
  renderSettings();
});
$("model-input").addEventListener("input", e => {
  if (research.way === "local") return;
  research.models[research.way] = e.target.value;
  localStorage.setItem("prism.models", JSON.stringify(research.models));
});
for (const id of ["key-input", "endpoint-input"]) {
  $(id).addEventListener("keydown", e => { if (e.key === "Enter") { e.preventDefault(); saveWay(); } });
  $(id).addEventListener("change", () => saveWay());
}
$("model-input").addEventListener("keydown", e => { if (e.key === "Enter") { e.preventDefault(); openSettings(false); } });
$("key-forget").addEventListener("click", () => saveWay(true));

function showReport(on) {
  if ($("report").classList.contains("on") === on) return;
  $("report").classList.toggle("on", on);
  $("report").setAttribute("aria-hidden", String(!on));
  fit();
  if (on && lens.x > W - reportWidth() - 100) placeLens(W - reportWidth() - 120, lens.y);
}

// The Report button: shows the last report, or researches one if there is none yet.
function openReport() {
  if (research.report || research.working) showReport(!$("report").classList.contains("on") || research.working);
  else startReport();
}

async function startReport() {
  if (research.working || !nodes.some(n => !n.pending)) return;
  research.working = true;
  const way = research.way, ideas = nodes.filter(n => !n.pending).length;
  const waiting = document.createElement("div");
  waiting.className = "waiting";
  waiting.innerHTML = "<b></b><span></span><i class=shimmer></i><i class=shimmer></i><i class=shimmer></i>";
  waiting.firstChild.textContent = `Researching ${ideas} ideas…`;
  waiting.children[1].textContent = `${whereText(way)} This can take a minute or two; growing and the lens wait until it is done.`;
  $("r-body").replaceChildren(waiting);
  $("r-how").textContent = "";
  $("report").classList.add("working");
  body.classList.add("researching");
  $("r-save").disabled = $("r-again").disabled = true;
  showReport(true);
  try {
    const map = await call(() => vow.outline(outlineNodes(scene())));
    const r = map && await call(() => vow.research(way, modelFor(way), map));
    research.report = r && r.ok ? r : null;
    if (research.report) {
      $("r-body").replaceChildren(...markdown(r.text));
      $("r-body").scrollTop = 0;
      $("r-how").textContent = r.how;
    } else {
      const p = document.createElement("p");
      p.className = "failed";
      p.textContent = r ? r.text : "The report could not be written.";
      $("r-body").replaceChildren(p);
    }
  } finally {
    research.working = false;
    $("report").classList.remove("working");
    body.classList.remove("researching");
    $("r-save").disabled = !research.report;
    $("r-again").disabled = false;
  }
}

$("report-btn").addEventListener("click", openReport);
$("gear").addEventListener("click", () => openSettings());
$("r-close").addEventListener("click", () => showReport(false));
$("r-again").addEventListener("click", startReport);
$("r-save").addEventListener("click", async () => {
  if (!research.report) return;
  const name = (roots.length ? roots[0].name : "prism") + " report";
  const path = await call(() => vow.save_export(name, "md", base64Text(research.report.text)));
  toast(path ? `Saved to ${path.replace(/^.*\/Downloads\//, "Downloads/")}` : "Couldn’t save the report.", 5200);
});

// Markdown as page elements, built with textContent so nothing in a report can become markup or script.
// Headings, paragraphs, lists, bold, italics, links (shown, not followed) and [n] source marks.
function markdown(text) {
  const out = [];
  let list = null;
  const flush = () => { list = null; };
  for (const raw of text.split("\n")) {
    const line = raw.trimEnd();
    let m;
    if (!line.trim()) { flush(); continue; }
    if ((m = line.match(/^(#{1,3})\s+(.*)$/))) { flush(); out.push(block(`h${m[1].length}`, m[2])); continue; }
    if ((m = line.match(/^\s*(?:[-*]|(\d+)\.)\s+(.*)$/))) {
      const tag = m[1] ? "ol" : "ul";
      if (!list || list.tagName.toLowerCase() !== tag) { list = document.createElement(tag); out.push(list); }
      list.appendChild(block("li", m[2]));
      continue;
    }
    flush();
    const last = out[out.length - 1];
    if (last && last.tagName === "P" && !raw.startsWith(" ")) { last.append(" ", ...inline(line)); continue; }
    out.push(block("p", line));
  }
  return out;
}

function block(tag, text) {
  const el = document.createElement(tag);
  el.append(...inline(text));
  return el;
}

function inline(text) {
  const parts = [], re = /\*\*(.+?)\*\*|\*(.+?)\*|\[([^\]]+)\]\((https?:\/\/[^\s)]+)\)|\[(\d+(?:,\s*\d+)*)\]/g;
  let at = 0, m;
  while ((m = re.exec(text))) {
    if (m.index > at) parts.push(document.createTextNode(text.slice(at, m.index)));
    let el;
    if (m[1] !== undefined) { el = document.createElement("strong"); el.textContent = m[1]; }
    else if (m[2] !== undefined) { el = document.createElement("em"); el.textContent = m[2]; }
    else if (m[3] !== undefined) { el = document.createElement("a"); el.textContent = m[3]; el.title = m[4]; }
    else { el = document.createElement("sup"); el.textContent = m[5]; }
    parts.push(el);
    at = re.lastIndex;
  }
  if (at < text.length) parts.push(document.createTextNode(text.slice(at)));
  return parts;
}

// ---- the world turns -------------------------------------------------------------------------------------

function step() {
  // A held idea floats over the others: it pushes nothing away, so the one you aim at stays put.
  const held = gesture && gesture.kind === "node" && gesture.moved ? gesture.n : null;
  for (let i = 0; i < nodes.length; i++) {
    const a = nodes[i];
    if (a === held) continue;
    for (let j = i + 1; j < nodes.length; j++) {
      const b = nodes[j];
      if (b === held) continue;
      let dx = b.x - a.x, dy = b.y - a.y;
      const rootsPair = a.kind === "seed" && b.kind === "seed";
      if ((Math.abs(dx) > 600 || Math.abs(dy) > 600) && !rootsPair) continue;
      if (dx === 0 && dy === 0) { dx = Math.random() - .5; dy = Math.random() - .5; }
      // Words are wide: keep their boxes apart, then add a soft push for breathing room.
      const ox = (a.w + b.w) / 2 + 26 - Math.abs(dx), oy = (a.h + b.h) / 2 + 16 - Math.abs(dy);
      if (ox > 0 && oy > 0) {
        if (ox / (a.w + b.w) < oy / (a.h + b.h)) { const p = Math.sign(dx) * ox * .12; a.vx -= p; b.vx += p; }
        else { const p = Math.sign(dy) * oy * .12; a.vy -= p; b.vy += p; }
      }
      // Clusters push each other much harder, so they sit side by side instead of tangling.
      const d2 = dx * dx + dy * dy, d = Math.sqrt(d2);
      const f = Math.min(3, (rootsPair ? 90000 : a.cluster !== b.cluster ? 9000 : 3600) / d2);
      a.vx -= dx / d * f; a.vy -= dy / d * f;
      b.vx += dx / d * f; b.vy += dy / d * f;
    }
  }
  for (const l of links) {
    const dx = l.b.x - l.a.x, dy = l.b.y - l.a.y, d = Math.hypot(dx, dy) || 1;
    const f = (d - l.len) * .012;
    l.a.vx += dx / d * f; l.a.vy += dy / d * f;
    l.b.vx -= dx / d * f; l.b.vy -= dy / d * f;
  }
  for (const n of nodes) {
    if (n === held) continue;
    n.vx *= .82; n.vy *= .82;
    n.x += n.vx; n.y += n.vy;
  }
  if (goal) {
    view.x += (goal.x - view.x) * .1; view.y += (goal.y - view.y) * .1; view.k += (goal.k - view.k) * .1;
    if (Math.abs(goal.k - view.k) < .001 && Math.hypot(goal.x - view.x, goal.y - view.y) < .3) goal = null;
  }
}

// How far along the line from a label's centre its box ends, plus a little air.
function edge(n, ux, uy) {
  const hw = n.w / 2 * view.k + 8, hh = n.h / 2 * view.k + 6;
  return Math.min(Math.abs(ux) > 1e-6 ? hw / Math.abs(ux) : Infinity, Math.abs(uy) > 1e-6 ? hh / Math.abs(uy) : Infinity);
}

// Hairlines between related ideas: quiet until you point at one end.
function draw() {
  ctx.clearRect(0, 0, W, H);
  const focus = gesture && gesture.n ? gesture.n : hovered || selected;
  ctx.lineCap = "round";
  for (const l of links) {
    if ((l.a.pending || l.b.pending) && l.kind !== "fused") continue;
    const a = toScreen(l.a.x, l.a.y), b = toScreen(l.b.x, l.b.y);
    const dx = b.x - a.x, dy = b.y - a.y, d = Math.hypot(dx, dy);
    if (d < 1) continue;
    const ux = dx / d, uy = dy / d, ta = edge(l.a, ux, uy), tb = edge(l.b, ux, uy);
    if (d < ta + tb + 4) continue;
    const p = ease((now - l.born) / 900);
    const x0 = a.x + ux * ta, y0 = a.y + uy * ta;
    const x1 = x0 + (b.x - ux * tb - x0) * p, y1 = y0 + (b.y - uy * tb - y0) * p;
    const lit = focus && (l.a === focus || l.b === focus);
    ctx.strokeStyle = lit ? ink.strong : ink.line;
    ctx.lineWidth = 1;
    ctx.setLineDash(l.kind === "seen" ? [2, 4] : []);
    ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1); ctx.stroke();
  }
  ctx.setLineDash([]);
}

function place() {
  const z = clamp(view.k, .7, 1.25);
  for (const n of nodes) {
    const s = toScreen(n.x, n.y);
    n.el.style.transform = `translate3d(${s.x.toFixed(1)}px, ${s.y.toFixed(1)}px, 0) scale(${z.toFixed(3)})`;
  }
  if (selected) placeCard();
}

// The card sits beside its idea, on whichever side has room.
function placeCard() {
  const s = toScreen(selected.x, selected.y), w = 272, h = card.offsetHeight || 170;
  const gap = selected.w / 2 * clamp(view.k, .7, 1.25) + 18;
  const right = s.x + gap + w < W - 14;
  const x = right ? s.x + gap : s.x - gap - w;
  const y = clamp(s.y - 30, 56, H - h - 90);
  card.style.setProperty("--x", `${x.toFixed(1)}px`);
  card.style.setProperty("--y", `${y.toFixed(1)}px`);
  card.style.setProperty("--ox", right ? "0%" : "100%");
}

function frame(t) { now = t; step(); tickLens(); draw(); place(); requestAnimationFrame(frame); }

addEventListener("resize", () => { resize(); if (live()) placeLens(lens.x, lens.y, false); });
matchMedia("(prefers-color-scheme: dark)").addEventListener("change", readInk);
buildLensMenu();
setLens(LENSES[0]);
readInk();
resize();
requestAnimationFrame(frame);
call(() => vow.model_name()).then(m => { model = m || "no model"; status(); });
