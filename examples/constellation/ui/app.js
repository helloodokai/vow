// The sky: it draws, moves and listens. Every idea comes from Vow (vow.seed, vow.grow, vow.fuse, vow.reframe).
const $ = id => document.getElementById(id);
const sky = $("sky");
const ctx = sky.getContext("2d");
const layer = $("layer");
const lensEl = $("lens");
const card = $("card");
const body = document.body;

// Each thought gets a colour; everything that grows from it shares it.
const TONES = ["#8f7cff", "#4fd1ff", "#ff7ab6", "#ffb35c", "#6ee7a8", "#c38bff"];
// The lenses: a way of seeing, the words the model is given, and a colour for what it sees.
const LENSES = [
  { name: "A child", prompt: "the eyes of a five-year-old child", ring: "through the eyes of a child", color: "#ffd166" },
  { name: "The year 2100", prompt: "the world of the year 2100", ring: "as it will be in 2100", color: "#5ee0ff" },
  { name: "Its opposite", prompt: "its exact opposite", ring: "turned into its opposite", color: "#ff6b8b" },
  { name: "A poet", prompt: "a poet looking for a metaphor", ring: "as a poet sees it", color: "#c38bff" },
  { name: "A skeptic", prompt: "a hard-nosed skeptic", ring: "through a skeptic's eyes", color: "#9be27a" },
  { name: "Deep time", prompt: "geological deep time, millions of years", ring: "across millions of years", color: "#ffb35c" },
];
const SIZE = {   // the star's core and glow radius, in pixels at 100%
  seed: { core: 4.6, glow: 52 }, idea: { core: 2.4, glow: 19 }, fusion: { core: 3.8, glow: 38 }, reframe: { core: 3, glow: 26 },
};

const view = { x: 0, y: 0, k: 1 };   // the world point at the window's centre, and the zoom
let goal = null;                     // where the camera is easing to
const nodes = [], links = [], bursts = [], sparks = [];
const seeds = [];                    // the first star of each cluster, by cluster number
let W = 0, H = 0, now = 0;
let selected = null, gesture = null, target = null;
let busy = 0, model = "", firstBloom = true;
const dust = [];

const lens = { x: 0, y: 0, cur: LENSES[0], target: null, since: 0, showing: null, result: null, inflight: false, cache: new Map() };

// ---- small helpers ---------------------------------------------------------------------------------------

const toScreen = (x, y) => ({ x: (x - view.x) * view.k + W / 2, y: (y - view.y) * view.k + H / 2 });
const toWorld = (sx, sy) => ({ x: (sx - W / 2) / view.k + view.x, y: (sy - H / 2) / view.k + view.y });
const clampK = k => Math.min(2.5, Math.max(.3, k));
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const ease = p => 1 - Math.pow(1 - clamp(p, 0, 1), 3);
const rgba = (hex, a) => `rgba(${parseInt(hex.slice(1, 3), 16)},${parseInt(hex.slice(3, 5), 16)},${parseInt(hex.slice(5, 7), 16)},${a})`;
const byName = name => nodes.find(m => m.name === name);
const live = () => body.classList.contains("live");

function resize() {
  const dpr = devicePixelRatio || 1;
  W = innerWidth; H = innerHeight;
  sky.width = W * dpr; sky.height = H * dpr;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  if (!dust.length) for (let i = 0; i < 420; i++) {
    dust.push({ x: Math.random(), y: Math.random(), depth: [.04, .12, .28][i % 3], r: .4 + Math.random() * (i % 3 === 2 ? 1.1 : .7), a: .15 + Math.random() * .55, ph: Math.random() * 6.3 });
  }
}

function bounds(list = nodes) {
  let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
  for (const n of list) {
    x0 = Math.min(x0, n.x - n.w / 2); x1 = Math.max(x1, n.x + n.w / 2);
    y0 = Math.min(y0, n.y - 30); y1 = Math.max(y1, n.y + 40);
  }
  return { x0, y0, x1, y1 };
}

// Ease the camera so every star fits above the dock.
function fit(maxK = 1.15) {
  if (!nodes.length) return;
  const b = bounds();
  const k = clampK(Math.min(maxK, W / (b.x1 - b.x0 + 220), (H - 110) / (b.y1 - b.y0 + 160)));
  goal = { k, x: (b.x0 + b.x1) / 2, y: (b.y0 + b.y1) / 2 + 30 / k };
}

function zoomTo(k, sx = W / 2, sy = H / 2) {
  k = clampK(k);
  const p = toWorld(sx, sy);
  goal = { k, x: p.x - (sx - W / 2) / k, y: p.y - (sy - H / 2) / k };
}

// ---- stars -----------------------------------------------------------------------------------------------

function addNode({ name, note = "", kind = "idea", tone, toneB = tone, cluster = 0, x = 0, y = 0, vx = 0, vy = 0, pending = false, from = [], lensName = "" }) {
  const el = document.createElement("div");
  el.className = `node ${kind}`;
  el.innerHTML = '<div class="hit"></div><div class="label"></div>';
  const n = { name, note, kind, tone, toneB, cluster, x, y, vx, vy, pending, from, lensName, el, w: 60, h: 46, born: now, phase: Math.random() * 6.3 };
  layer.appendChild(el);
  look(n);
  for (const part of el.children) part.addEventListener("pointerdown", e => grab(e, n));
  el.lastChild.addEventListener("dblclick", e => { e.stopPropagation(); select(n); grow(n); });
  nodes.push(n);
  return n;
}

function look(n) {
  n.el.style.setProperty("--tone", n.tone);
  n.el.style.setProperty("--tone-b", n.toneB);
  const label = n.el.lastChild;
  label.textContent = n.pending && n.kind === "fusion" ? "Fusing…" : n.name;
  if (n.kind === "reframe" && n.lensName) { const em = document.createElement("em"); em.textContent = n.lensName; label.appendChild(em); }
  n.el.classList.toggle("pending", n.pending);
  n.w = Math.max(48, label.offsetWidth);
}

function link(a, b, len, kind = "") { links.push({ a, b, len, kind, born: now }); }

function remove(n) {
  if (selected === n) select(null);
  if (lens.target === n) aimLens(null);
  nodes.splice(nodes.indexOf(n), 1);
  for (let i = links.length - 1; i >= 0; i--) if (links[i].a === n || links[i].b === n) links.splice(i, 1);
  n.el.classList.add("gone");
  n.gone = now;
  sparks.push({ x: n.x, y: n.y, color: n.tone, born: now, big: false, fade: true });
  setTimeout(() => n.el.remove(), 320);
  if (!nodes.length) reset();
}

function chip(n) {
  const b = document.createElement("button");
  b.innerHTML = "<i></i><span></span>";
  b.style.setProperty("--tone", n.tone);
  b.lastChild.textContent = n.name;
  b.addEventListener("click", () => { select(n); centre(n); });
  return b;
}

const KINDS = { seed: "Your thought", idea: "Idea", fusion: "Fusion" };
function select(n) {
  if (selected) selected.el.classList.remove("selected");
  selected = n && !n.pending ? n : null;
  if (!selected) { card.classList.remove("on"); return; }
  n.el.classList.add("selected");
  card.style.setProperty("--tone", n.tone);
  $("c-kind").textContent = n.kind === "reframe" ? `Seen as ${n.lensName.toLowerCase()} would` : KINDS[n.kind];
  $("c-name").textContent = n.name;
  $("c-note").textContent = n.note;
  const from = n.from.map(byName).filter(Boolean);
  $("c-from-wrap").hidden = !from.length;
  $("c-from-label").textContent = { fusion: "Fused from", reframe: "Seen in", idea: "Grew from" }[n.kind] || "";
  $("c-from").replaceChildren(...from.map(chip));
  $("c-grow").disabled = n.pending;
  placeCard();
  card.classList.add("on");
}

function centre(n) { goal = { k: view.k, x: n.x, y: n.y }; }

// Children leave their parent one after another, flung outward and caught by their links.
function scatter(parent, stars) {
  const base = Math.random() * Math.PI * 2;
  stars.forEach((s, i) => setTimeout(() => {
    if (!nodes.includes(parent)) return;
    const a = base + i * Math.PI * 2 / stars.length + (Math.random() - .5) * .35;
    const child = addNode({ ...s, tone: parent.tone, cluster: parent.cluster, from: [parent.name], x: parent.x + Math.cos(a) * 12, y: parent.y + Math.sin(a) * 12, vx: Math.cos(a) * 15, vy: Math.sin(a) * 15 });
    link(parent, child, (parent.kind === "seed" ? 190 : 140) + Math.random() * 45);
  }, 110 * i));
  return 110 * stars.length + 800;
}

// ---- talking to Vow --------------------------------------------------------------------------------------

async function call(fn) {
  busy++; status();
  try { return await fn(); } catch (e) { return null; }
  finally { busy--; status(); }
}

function status() {
  body.classList.toggle("busy", busy > 0);
  $("status-text").textContent = body.classList.contains("offline") ? "Model not running" : busy > 0 ? "Thinking…" : `${model} · on this Mac`;
}

function toast(text, ms = 4200) {
  const t = $("toast");
  t.innerHTML = '<svg><use href="#i-spark"/></svg><span></span>';
  t.lastChild.textContent = text;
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
  if (nodes.length) { const b = bounds(); x = b.x1 + 440; y = (b.y0 + b.y1) / 2; }
  const first = !live();
  body.classList.add("live");
  const cluster = seeds.length;
  const seed = addNode({ name: thought, kind: "seed", tone: TONES[cluster % TONES.length], cluster, x, y, pending: true });
  seeds.push(seed);
  sparks.push({ x, y, color: seed.tone, born: now, big: true });
  goal = { k: first ? 1 : view.k, x, y };
  const stars = await call(() => vow.seed(thought));
  seed.pending = false; look(seed);
  if (!answered(stars && stars.length)) return seed;
  setTimeout(() => {
    fit();
    if (firstBloom) {
      firstBloom = false;
      placeLens(W - 190, H - 250, false);
      body.classList.add("lens-on");
      toast("Drag one star onto another to fuse them.", 5200);
    }
  }, scatter(seed, stars));
  return seed;
}

async function grow(n) {
  if (n.pending) return;
  n.pending = true; look(n);
  const root = seeds[n.cluster] ? seeds[n.cluster].name : n.name;
  const stars = await call(() => vow.grow(n.name, root, nodes.map(m => m.name)));
  n.pending = false; look(n);
  if (!answered(stars && stars.length)) return;
  setTimeout(() => { fit(); if (selected === n) select(n); }, scatter(n, stars));
}

async function fuse(a, b) {
  const n = addNode({ name: "", kind: "fusion", tone: a.tone, toneB: b.tone, cluster: a.cluster, x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 - 60, pending: true });
  link(a, n, 140, "fused"); link(b, n, 140, "fused");
  const s = await call(() => vow.fuse(a.name, b.name));
  if (!answered(s && s.name)) { remove(n); return null; }
  Object.assign(n, { name: s.name, note: s.note, from: [a.name, b.name], pending: false, born: now });
  look(n);
  sparks.push({ x: n.x, y: n.y, color: a.tone, colorB: b.tone, born: now, big: true });
  select(n);
  return n;
}

function reset() {
  for (const n of nodes) n.el.remove();
  nodes.length = links.length = seeds.length = sparks.length = 0;
  select(null); aimLens(null);
  lens.cache.clear();
  firstBloom = true;
  goal = { x: 0, y: 0, k: 1 };
  body.classList.remove("live", "lens-on");
  $("hero-input").value = "";
  setTimeout(() => $("hero-input").focus(), 50);
}

// ---- the lens --------------------------------------------------------------------------------------------
// Drag it over a star: after a moment the model sees that star through the lens. Click the lens to keep what it saw.

function placeLens(x, y, glide = true) {
  lens.x = clamp(x, 110, W - 110); lens.y = clamp(y, 110 + parseFloat(getComputedStyle(body).getPropertyValue("--top") || 0), H - 110);
  lensEl.classList.toggle("moving", !glide);
  lensEl.style.setProperty("--x", `${lens.x}px`);
  lensEl.style.setProperty("--y", `${lens.y}px`);
}

function setLens(l) {
  lens.cur = l;
  document.documentElement.style.setProperty("--lens", l.color);
  $("lens-label").textContent = l.name;
  const words = $("lens-words");
  const one = `${l.ring}  ✦  `;
  words.textContent = one.repeat(Math.max(1, Math.round(66 / one.length)));
  words.setAttribute("textLength", String(Math.round(2 * Math.PI * 97) - 6));
  words.setAttribute("lengthAdjust", "spacing");
  for (const b of $("lenses").querySelectorAll("button")) b.classList.toggle("on", b.dataset.name === l.name);
  lens.showing = null; lens.since = now;
  lensEl.classList.remove("seeing", "used");
}

// The star under the middle of the lens, if any.
function underLens() {
  if (!body.classList.contains("lens-on")) return null;
  let best = null, bd = 64;
  for (const n of nodes) {
    if (n.pending || n.gone) continue;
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
  n.attention = true;
  lensEl.classList.add("looking");
  call(() => vow.reframe(n.name, cur.prompt)).then(r => {
    lens.inflight = false; n.attention = false;
    lensEl.classList.remove("looking");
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

// Keep what the lens saw: a new star beside the one it looked at, tied to it by a dotted line.
function keepSeen() {
  const n = lens.showing, r = lens.result;
  if (!n || !r || !nodes.includes(n)) return;
  const c = clusterCentre(n.cluster);
  let dx = n.x - c.x, dy = n.y - c.y, d = Math.hypot(dx, dy);
  if (d < 1) { dx = 0; dy = 1; d = 1; }
  const m = addNode({ name: r.name, note: r.note, kind: "reframe", tone: lens.cur.color, cluster: n.cluster, from: [n.name], lensName: lens.cur.name,
    x: n.x + dx / d * 30, y: n.y + dy / d * 30, vx: dx / d * 12, vy: dy / d * 12 });
  link(n, m, 135, "seen");
  sparks.push({ x: m.x, y: m.y, color: lens.cur.color, born: now, big: false });
  lensEl.classList.remove("kept"); void lensEl.offsetWidth; lensEl.classList.add("kept");
  lens.cache.delete(lensKey(n));
  aimLens(null);
}

function clusterCentre(cluster) {
  let x = 0, y = 0, c = 0;
  for (const n of nodes) if (n.cluster === cluster) { x += n.x; y += n.y; c++; }
  return c ? { x: x / c, y: y / c, c } : { x: 0, y: 0, c: 0 };
}

function buildLensMenu() {
  const menu = $("lenses");
  LENSES.forEach((l, i) => {
    const b = document.createElement("button");
    b.dataset.name = l.name;
    b.innerHTML = '<span class="swatch"></span><span></span><kbd></kbd>';
    b.firstChild.style.setProperty("--lens", l.color);
    b.children[1].textContent = l.name;
    b.lastChild.textContent = String(i + 1);
    b.addEventListener("click", () => { setLens(l); openMenu(false); });
    menu.appendChild(b);
  });
  const own = document.createElement("form");
  own.className = "own";
  own.innerHTML = '<span class="swatch" style="--lens:#7cf0d0"></span><input placeholder="Your own lens…" spellcheck="false">';
  own.addEventListener("submit", e => {
    e.preventDefault();
    const words = own.lastChild.value.trim();
    if (!words) return;
    setLens({ name: words, prompt: words, ring: words, color: "#7cf0d0" });
    own.lastChild.value = "";
    openMenu(false);
  });
  menu.appendChild(own);
}
function openMenu(on = !$("lenses").classList.contains("on")) {
  $("lenses").classList.toggle("on", on);
  $("lens-pick").setAttribute("aria-expanded", String(on));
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

// The star a dragged star would fuse with, if any.
function aim(n, w) {
  const best = nodes.find(m => m !== n && !m.pending && Math.hypot(w.x - m.x, w.y - m.y) < Math.max(34, SIZE[m.kind].glow * .7) / view.k) || null;
  target = best;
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
      if (!g.n.pending) {
        const a = Math.atan2(g.n.y - t.y, g.n.x - t.x);   // push the pair apart: the new idea is born between them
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
for (const b of $("starters").children) b.addEventListener("click", () => plant(b.textContent));
$("dock-form").addEventListener("submit", e => {
  e.preventDefault();
  plant($("dock-input").value);
  $("dock-input").value = "";
  $("dock-input").blur();
});
$("lens-pick").addEventListener("click", () => openMenu());
$("fit").addEventListener("click", () => fit(1.6));
$("c-grow").addEventListener("click", () => selected && grow(selected));
$("c-remove").addEventListener("click", () => selected && remove(selected));
$("c-look").addEventListener("click", lookAtSelected);

function lookAtSelected() {
  if (!selected) return;
  const s = toScreen(selected.x, selected.y);
  const n = selected;
  select(null);
  placeLens(s.x, s.y, true);
  lens.since = now;
  aimLens(n);
}

addEventListener("keydown", e => {
  const typing = document.activeElement.tagName === "INPUT";
  const cmd = e.metaKey || e.ctrlKey;
  if (cmd && e.key === "k") { e.preventDefault(); reset(); return; }
  if (cmd && e.key === "0") { e.preventDefault(); zoomTo(1); return; }
  if (cmd && e.key === "1") { e.preventDefault(); fit(1.6); return; }
  if (cmd && (e.key === "=" || e.key === "+")) { e.preventDefault(); zoomTo(view.k * 1.25); return; }
  if (cmd && e.key === "-") { e.preventDefault(); zoomTo(view.k / 1.25); return; }
  if (typing) { if (e.key === "Escape") document.activeElement.blur(); return; }
  if (!live()) return;
  if (e.key === "Escape") { select(null); openMenu(false); }
  if (e.key === "n") { e.preventDefault(); $("dock-input").focus(); }
  if (e.key === "l" && selected) lookAtSelected();
  if (e.key === " " && lens.showing) { e.preventDefault(); keepSeen(); }
  if (e.key >= "1" && e.key <= String(LENSES.length)) setLens(LENSES[Number(e.key) - 1]);
  if ((e.key === "Backspace" || e.key === "Delete") && selected) remove(selected);
  if (e.key === "Enter" && selected) grow(selected);
});

// ---- the world turns -------------------------------------------------------------------------------------

function step() {
  // A held star floats over the others: it pushes nothing away, so the one you aim at stays put.
  const held = gesture && gesture.kind === "node" && gesture.moved ? gesture.n : null;
  for (let i = 0; i < nodes.length; i++) {
    const a = nodes[i];
    if (a === held) continue;
    for (let j = i + 1; j < nodes.length; j++) {
      const b = nodes[j];
      if (b === held) continue;
      let dx = b.x - a.x, dy = b.y - a.y;
      const seedsPair = a.kind === "seed" && b.kind === "seed";
      if ((Math.abs(dx) > 600 || Math.abs(dy) > 600) && !seedsPair) continue;
      if (dx === 0 && dy === 0) { dx = Math.random() - .5; dy = Math.random() - .5; }
      // Labels are wide: keep their boxes apart, then add a soft push for breathing room.
      const ox = (a.w + b.w) / 2 + 22 - Math.abs(dx), oy = (a.h + b.h) / 2 + 10 - Math.abs(dy);
      if (ox > 0 && oy > 0) {
        if (ox / (a.w + b.w) < oy / (a.h + b.h)) { const p = Math.sign(dx) * ox * .12; a.vx -= p; b.vx += p; }
        else { const p = Math.sign(dy) * oy * .12; a.vy -= p; b.vy += p; }
      }
      // Clusters push each other much harder, so they sit side by side instead of tangling.
      const d2 = dx * dx + dy * dy, d = Math.sqrt(d2);
      const f = Math.min(3, (seedsPair ? 90000 : a.cluster !== b.cluster ? 9000 : 3600) / d2);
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

function drawDust(t) {
  for (const p of dust) {
    const x = ((p.x * W - view.x * p.depth * view.k) % W + W) % W;
    const y = ((p.y * H - view.y * p.depth * view.k) % H + H) % H;
    ctx.globalAlpha = p.a * (.65 + .35 * Math.sin(t * .0012 + p.ph));
    ctx.beginPath(); ctx.arc(x, y, p.r, 0, 6.283); ctx.fill();
  }
  ctx.globalAlpha = 1;
}

function drawNebulae() {
  for (const seed of seeds) {
    if (!nodes.includes(seed)) continue;
    const c = clusterCentre(seed.cluster);
    let spread = 0;
    for (const n of nodes) if (n.cluster === seed.cluster) spread = Math.max(spread, Math.hypot(n.x - c.x, n.y - c.y));
    const s = toScreen(c.x, c.y), r = (spread + 170) * view.k;
    const g = ctx.createRadialGradient(s.x, s.y, 0, s.x, s.y, r);
    g.addColorStop(0, rgba(seed.tone, .16)); g.addColorStop(.55, rgba(seed.tone, .06)); g.addColorStop(1, rgba(seed.tone, 0));
    ctx.fillStyle = g;
    ctx.fillRect(s.x - r, s.y - r, r * 2, r * 2);
  }
}

function drawLinks() {
  ctx.lineCap = "round";
  for (const l of links) {
    if (l.a.pending && l.kind !== "fused" || l.b.pending && l.kind !== "fused") continue;
    const a = toScreen(l.a.x, l.a.y), b = toScreen(l.b.x, l.b.y);
    const dx = b.x - a.x, dy = b.y - a.y, d = Math.hypot(dx, dy);
    const ta = (SIZE[l.a.kind].core + 7) * view.k, tb = (SIZE[l.b.kind].core + 7) * view.k;
    if (d < ta + tb + 2) continue;
    const ux = dx / d, uy = dy / d, p = ease((now - l.born) / 900);
    const x0 = a.x + ux * ta, y0 = a.y + uy * ta;
    const x1 = x0 + (b.x - ux * tb - x0) * p, y1 = y0 + (b.y - uy * tb - y0) * p;
    const alpha = l.kind === "fused" ? .75 : l.kind === "seen" ? .7 : .34;
    const g = ctx.createLinearGradient(x0, y0, x1, y1);
    g.addColorStop(0, rgba(l.kind === "seen" ? l.b.tone : l.a.tone, alpha));
    g.addColorStop(1, rgba(l.b.tone, alpha));
    ctx.strokeStyle = g;
    ctx.lineWidth = (l.kind ? 1.4 : 1) * clamp(view.k, .8, 1.3);
    ctx.setLineDash(l.kind === "seen" ? [2, 5] : l.kind === "fused" && l.b.pending ? [1, 6] : []);
    ctx.lineDashOffset = -now * .03;
    ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1); ctx.stroke();
  }
  ctx.setLineDash([]);
}

function drawStar(n) {
  const s = toScreen(n.x, n.y), z = clamp(view.k, .6, 1.4), size = SIZE[n.kind];
  if (s.x < -120 || s.y < -120 || s.x > W + 120 || s.y > H + 120) return;
  const age = (now - n.born) / 700, grow = n.gone ? 1 - (now - n.gone) / 300 : ease(age);
  if (grow <= 0) return;
  const tw = .82 + .18 * Math.sin(now * .0021 + n.phase);
  const flare = n.gone ? 0 : Math.max(0, 1 - age) * 1.6;
  const glowR = size.glow * z * grow * (1 + flare) * (n.pending ? .85 + .15 * Math.sin(now * .006) : 1);
  const tone = n.tone;
  // the glow
  let g = ctx.createRadialGradient(s.x, s.y, 0, s.x, s.y, glowR);
  g.addColorStop(0, `rgba(255,255,255,${.9 * tw})`);
  g.addColorStop(.18, rgba(tone, .55 * tw));
  g.addColorStop(.5, rgba(n.kind === "fusion" ? n.toneB : tone, .14 * tw));
  g.addColorStop(1, rgba(tone, 0));
  ctx.fillStyle = g;
  ctx.beginPath(); ctx.arc(s.x, s.y, glowR, 0, 6.283); ctx.fill();
  // rays on the brighter stars
  if (n.kind !== "idea") {
    const len = glowR * (n.kind === "seed" ? 1.05 : .9) * (.85 + .15 * tw);
    for (let i = 0; i < (n.kind === "fusion" ? 8 : 4); i++) {
      const a = i * Math.PI / (n.kind === "fusion" ? 4 : 2) + (n.kind === "reframe" ? Math.PI / 4 : 0), l = i % 2 && n.kind === "fusion" ? len * .55 : len;
      const ex = s.x + Math.cos(a) * l, ey = s.y + Math.sin(a) * l;
      const rg = ctx.createLinearGradient(s.x, s.y, ex, ey);
      rg.addColorStop(0, "rgba(255,255,255,.85)"); rg.addColorStop(1, "rgba(255,255,255,0)");
      ctx.strokeStyle = rg; ctx.lineWidth = 1.2 * z;
      ctx.beginPath(); ctx.moveTo(s.x, s.y); ctx.lineTo(ex, ey); ctx.stroke();
    }
  }
  // the core
  ctx.fillStyle = "#fff";
  ctx.beginPath(); ctx.arc(s.x, s.y, size.core * z * grow * (.9 + .1 * tw), 0, 6.283); ctx.fill();
  // where the model is working: sparks circling the star
  if (n.pending || n.attention) {
    const r = (size.core * 2 + 16) * z;
    for (let i = 0; i < 3; i++) {
      const a = now * .005 + i * 2.094;
      ctx.fillStyle = rgba(i === 1 && n.attention ? lens.cur.color : tone, .95);
      ctx.beginPath(); ctx.arc(s.x + Math.cos(a) * r, s.y + Math.sin(a) * r * .9, 1.8 * z, 0, 6.283); ctx.fill();
    }
  }
}

function drawSparks() {
  for (let i = sparks.length - 1; i >= 0; i--) {
    const k = sparks[i], p = (now - k.born) / (k.big ? 1100 : 700);
    if (p >= 1) { sparks.splice(i, 1); continue; }
    const s = toScreen(k.x, k.y), r = (k.big ? 150 : 70) * ease(p) * view.k;
    ctx.strokeStyle = rgba(k.color, (1 - p) * .8);
    ctx.lineWidth = (k.big ? 2.5 : 1.5) * (1 - p) + .5;
    ctx.beginPath(); ctx.arc(s.x, s.y, r, 0, 6.283); ctx.stroke();
    if (k.big) {
      if (!k.bits) k.bits = Array.from({ length: 36 }, () => ({ a: Math.random() * 6.283, v: .4 + Math.random() * .8, c: Math.random() < .5 ? k.color : k.colorB || "#ffffff" }));
      for (const b of k.bits) {
        const d = r * b.v * 1.2;
        ctx.fillStyle = rgba(b.c, (1 - p));
        ctx.beginPath(); ctx.arc(s.x + Math.cos(b.a) * d, s.y + Math.sin(b.a) * d, 1.6 * (1 - p) + .4, 0, 6.283); ctx.fill();
      }
    }
  }
}

function drawSelection() {
  const marks = [];
  if (selected) marks.push([selected, "#ffffff", .55]);
  if (target && gesture && gesture.n) marks.push([target, target.tone, .9]);
  for (const [n, color, a] of marks) {
    const s = toScreen(n.x, n.y), r = (SIZE[n.kind].core + 13) * clamp(view.k, .6, 1.4);
    ctx.strokeStyle = rgba(color, a); ctx.lineWidth = 1.2;
    ctx.setLineDash([3, 5]); ctx.lineDashOffset = -now * .02;
    ctx.beginPath(); ctx.arc(s.x, s.y, r, 0, 6.283); ctx.stroke();
    ctx.setLineDash([]);
  }
  if (target && gesture && gesture.n) {   // a beam between the dragged star and the one it would fuse with
    const a = toScreen(gesture.n.x, gesture.n.y), b = toScreen(target.x, target.y);
    const g = ctx.createLinearGradient(a.x, a.y, b.x, b.y);
    g.addColorStop(0, rgba(gesture.n.tone, .9)); g.addColorStop(1, rgba(target.tone, .9));
    ctx.strokeStyle = g; ctx.lineWidth = 2 + Math.sin(now * .012);
    ctx.shadowColor = target.tone; ctx.shadowBlur = 14;
    ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
    ctx.shadowBlur = 0;
  }
}

function draw() {
  ctx.clearRect(0, 0, W, H);
  ctx.fillStyle = "#fff";
  drawDust(now);
  ctx.globalCompositeOperation = "lighter";
  drawNebulae();
  drawLinks();
  for (const n of nodes) drawStar(n);
  for (const n of nodes) if (n.gone) drawStar(n);
  drawSparks();
  ctx.globalCompositeOperation = "source-over";
  drawSelection();
}

function place() {
  const z = clamp(view.k, .78, 1.2);
  for (const n of nodes) {
    const s = toScreen(n.x, n.y);
    n.el.style.transform = `translate3d(${s.x.toFixed(1)}px, ${s.y.toFixed(1)}px, 0) scale(${z.toFixed(3)})`;
  }
  if (selected) placeCard();
}

// The card sits beside its star, on whichever side has room.
function placeCard() {
  const s = toScreen(selected.x, selected.y), w = 290, h = card.offsetHeight || 190;
  const right = s.x + 34 + w < W - 14;
  const x = right ? s.x + 34 : s.x - 34 - w;
  const y = clamp(s.y - 46, 64, H - h - 96);
  card.style.setProperty("--x", `${x.toFixed(1)}px`);
  card.style.setProperty("--y", `${y.toFixed(1)}px`);
  card.style.setProperty("--ox", right ? "0%" : "100%");
}

function frame(t) { now = t; step(); tickLens(); draw(); place(); requestAnimationFrame(frame); }

addEventListener("resize", () => { resize(); if (live()) placeLens(lens.x, lens.y, false); });
buildLensMenu();
setLens(LENSES[0]);
resize();
requestAnimationFrame(frame);
call(() => vow.model_name()).then(m => { model = m || "no model"; status(); });
