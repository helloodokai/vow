// The canvas: it draws, moves and listens. Every idea comes from Vow (vow.seed, vow.grow, vow.fuse), written by vowc --app.
const $ = id => document.getElementById(id);
const sky = $("sky");
const ctx = sky.getContext("2d");
const layer = $("layer");
const intro = $("intro");
const planter = $("planter");
const inspector = $("inspector");

const TONES = 6;
const view = { x: 0, y: 0, k: 1 };    // the world point at the window's centre, and the zoom
let goal = null;                      // where the camera is easing to
const nodes = [];
const links = [];
let W = 0, H = 0;
let root = "";                        // the first thought: later growth stays in its context
let nextTone = 0;
let selected = null;
let gesture = null;                   // dragging a node, or panning the canvas
let target = null;                    // the node a dragged node would fuse with
let busy = 0;
let model = "";
let palette = [];
let theme = {};

// ---- coordinates and camera ------------------------------------------------------------------------------

const toScreen = (x, y) => ({ x: (x - view.x) * view.k + W / 2, y: (y - view.y) * view.k + H / 2 });
const toWorld = (sx, sy) => ({ x: (sx - W / 2) / view.k + view.x, y: (sy - H / 2) / view.k + view.y });
const clampK = k => Math.min(2.5, Math.max(.3, k));

function resize() {
  const dpr = devicePixelRatio || 1;
  W = innerWidth; H = innerHeight;
  sky.width = W * dpr; sky.height = H * dpr;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
}

function readTheme() {
  const css = getComputedStyle(document.documentElement);
  palette = Array.from({ length: TONES }, (_, i) => css.getPropertyValue(`--c${i}`).trim());
  theme = { grid: css.getPropertyValue("--grid").trim(), dark: matchMedia("(prefers-color-scheme: dark)").matches };
}

function bounds(list = nodes) {
  let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
  for (const n of list) {
    x0 = Math.min(x0, n.x - n.w / 2); x1 = Math.max(x1, n.x + n.w / 2);
    y0 = Math.min(y0, n.y - n.h / 2); y1 = Math.max(y1, n.y + n.h / 2);
  }
  return { x0, y0, x1, y1 };
}

// Ease the camera so every node fits in the free part of the window (beside the inspector, above the toolbar).
function fit(maxK = 1.15) {
  if (!nodes.length) return;
  const b = bounds();
  const side = inspector.classList.contains("on") ? 324 : 0;
  const aw = W - side, ah = H - 80;
  const k = clampK(Math.min(maxK, aw / (b.x1 - b.x0 + 140), ah / (b.y1 - b.y0 + 140)));
  goal = { k, x: (b.x0 + b.x1) / 2 + side / 2 / k, y: (b.y0 + b.y1) / 2 + 30 / k };
}

function zoomTo(k, sx = W / 2, sy = H / 2) {
  k = clampK(k);
  const p = toWorld(sx, sy);
  goal = { k, x: p.x - (sx - W / 2) / k, y: p.y - (sy - H / 2) / k };
}

// ---- nodes -----------------------------------------------------------------------------------------------

function addNode({ name, note = "", kind = "idea", tone = 0, toneB = tone, x = 0, y = 0, vx = 0, vy = 0, pending = false, from = null }) {
  const el = document.createElement("div");
  el.className = `node ${kind}`;
  el.innerHTML = '<div class="pill"><i class="dot"></i><span class="label"></span></div>';
  const n = { name, note, kind, tone, toneB, x, y, vx, vy, pending, from, el, w: 80, h: 28 };
  layer.appendChild(el);
  look(n);
  const pill = el.firstChild;
  pill.addEventListener("pointerdown", e => grab(e, n));
  pill.addEventListener("dblclick", e => { e.stopPropagation(); select(n); grow(n); });
  nodes.push(n);
  return n;
}

function look(n) {
  n.el.style.setProperty("--tone", palette[n.tone]);
  n.el.style.setProperty("--tone-b", palette[n.toneB]);
  n.el.querySelector(".label").textContent = n.pending && n.kind === "fusion" ? "Fusing…" : n.name;
  n.el.classList.toggle("pending", n.pending);
  n.w = n.el.firstChild.offsetWidth; n.h = n.el.firstChild.offsetHeight;
}

function remove(n) {
  if (selected === n) select(null);
  nodes.splice(nodes.indexOf(n), 1);
  for (let i = links.length - 1; i >= 0; i--) if (links[i].a === n || links[i].b === n) links.splice(i, 1);
  n.el.classList.add("gone");
  setTimeout(() => n.el.remove(), 260);
  if (!nodes.length) reset();
}

const neighbours = n => links.filter(l => l.a === n || l.b === n).map(l => (l.a === n ? l.b : l.a)).filter(m => !m.pending);
const byName = name => nodes.find(m => m.name === name);

function chip(n) {
  const b = document.createElement("button");
  b.innerHTML = '<i class="dot"></i><span></span>';
  b.style.setProperty("--tone", palette[n.tone]);
  b.lastChild.textContent = n.name;
  b.addEventListener("click", () => { select(n); centre(n); });
  return b;
}

function select(n) {
  if (selected) selected.el.classList.remove("selected");
  selected = n && !n.pending ? n : null;
  if (!selected) { inspector.classList.remove("on"); return; }
  n.el.classList.add("selected");
  inspector.style.setProperty("--tone", palette[n.tone]);
  $("i-kind").textContent = { seed: "Starting thought", idea: "Idea", fusion: "Fusion" }[n.kind];
  $("i-name").textContent = n.name;
  $("i-note").textContent = n.note;
  const from = n.from ? n.from.map(byName).filter(Boolean) : [];
  $("i-from-wrap").hidden = !from.length;
  $("i-from").replaceChildren(...from.map(chip));
  const near = neighbours(n).filter(m => !from.includes(m));
  $("i-near-wrap").hidden = !near.length;
  $("i-near").replaceChildren(...near.map(chip));
  $("i-grow").disabled = n.pending;
  inspector.classList.add("on");
}

function centre(n) {
  const side = inspector.classList.contains("on") ? 324 : 0;
  goal = { k: view.k, x: n.x + side / 2 / view.k, y: n.y };
}

// Children leave their parent one after another, flung outward and caught by their links.
function scatter(parent, stars) {
  const base = Math.random() * Math.PI * 2;
  stars.forEach((s, i) => setTimeout(() => {
    if (!nodes.includes(parent)) return;
    const a = base + i * Math.PI * 2 / stars.length + (Math.random() - .5) * .35;
    const child = addNode({ ...s, tone: parent.tone, x: parent.x + Math.cos(a) * 10, y: parent.y + Math.sin(a) * 10, vx: Math.cos(a) * 14, vy: Math.sin(a) * 14 });
    links.push({ a: parent, b: child, len: (parent.kind === "seed" ? 175 : 140) + Math.random() * 40 });
  }, 85 * i));
  return 85 * stars.length + 700;
}

// ---- talking to Vow --------------------------------------------------------------------------------------

async function call(fn) {
  busy++; status();
  try { return await fn(); } catch (e) { return null; }
  finally { busy--; status(); }
}

function status() {
  document.body.classList.toggle("busy", busy > 0);
  $("status-text").textContent = busy > 0 ? "Thinking…" : `${model} · local`;
}

function toast(text) {
  const t = $("toast");
  t.innerHTML = '<svg><use href="#i-fuse"/></svg><span></span>';
  t.lastChild.textContent = text;
  t.classList.add("on");
  clearTimeout(toast.t);
  toast.t = setTimeout(() => t.classList.remove("on"), 4200);
}

function answered(ok) {
  document.body.classList.toggle("offline", !ok);
  if (!ok) toast("The model didn’t answer. Is it running? See README.md.");
  return ok;
}

async function plant(thought, x, y) {
  thought = thought.trim();
  if (!thought) return null;
  if (!root) root = thought;
  if (x === undefined) {
    if (nodes.length) { const b = bounds(); x = b.x1 + 360; y = (b.y0 + b.y1) / 2; } else { x = 0; y = 0; }
  }
  const first = !document.body.classList.contains("live");
  intro.classList.add("away");
  document.body.classList.add("live");
  const seed = addNode({ name: thought, kind: "seed", tone: nextTone++ % TONES, x, y, pending: true });
  goal = { k: first ? 1 : view.k, x, y };
  const stars = await call(() => vow.seed(thought));
  seed.pending = false; look(seed);
  if (!answered(stars && stars.length)) return seed;
  setTimeout(() => fit(), scatter(seed, stars));
  if (first) setTimeout(() => toast("Drag one idea onto another to fuse them."), 2600);
  return seed;
}

async function grow(n) {
  if (n.pending) return;
  n.pending = true; look(n);
  const stars = await call(() => vow.grow(n.name, root || n.name, nodes.map(m => m.name)));
  n.pending = false; look(n);
  if (!answered(stars && stars.length)) return;
  setTimeout(() => { fit(); if (selected === n) select(n); }, scatter(n, stars));
}

async function fuse(a, b) {
  for (const m of [a, b]) { m.el.classList.remove("flash"); void m.el.offsetWidth; m.el.classList.add("flash"); }
  const n = addNode({ name: "", kind: "fusion", tone: a.tone, toneB: b.tone, x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 - 40, pending: true });
  links.push({ a, b: n, len: 130, fused: true }, { a: b, b: n, len: 130, fused: true });
  const s = await call(() => vow.fuse(a.name, b.name));
  if (!answered(s && s.name)) { remove(n); return null; }
  Object.assign(n, { name: s.name, note: s.note, from: [a.name, b.name], pending: false });
  look(n);
  n.el.classList.add("bloom");
  select(n);
  return n;
}

function reset() {
  for (const n of nodes) n.el.remove();
  nodes.length = 0; links.length = 0;
  root = ""; nextTone = 0; select(null);
  goal = { x: 0, y: 0, k: 1 };
  document.body.classList.remove("live");
  intro.classList.remove("away");
  $("intro-input").value = "";
  $("intro-input").focus();
}

// ---- pointer ---------------------------------------------------------------------------------------------

function grab(e, n) {
  e.preventDefault(); e.stopPropagation();
  closePlanter();
  gesture = { kind: "node", n, sx: e.clientX, sy: e.clientY, moved: false };
}

sky.addEventListener("pointerdown", e => {
  closePlanter();
  gesture = { kind: "sky", sx: e.clientX, sy: e.clientY, vx: view.x, vy: view.y, moved: false };
});

addEventListener("pointermove", e => {
  if (!gesture) return;
  const dx = e.clientX - gesture.sx, dy = e.clientY - gesture.sy;
  if (!gesture.moved && Math.hypot(dx, dy) > 4) {
    gesture.moved = true; goal = null;
    if (gesture.kind === "node") gesture.n.el.classList.add("dragging");
  }
  if (!gesture.moved) return;
  if (gesture.kind === "sky") {
    document.body.classList.add("panning");
    view.x = gesture.vx - dx / view.k; view.y = gesture.vy - dy / view.k;
    return;
  }
  const n = gesture.n, w = toWorld(e.clientX, e.clientY);
  n.x = w.x; n.y = w.y; n.vx = n.vy = 0;
  aim(n, w);
});

// The node under the pointer that a dragged node would fuse with, if any.
function aim(n, w) {
  const best = nodes.find(m => m !== n && !m.pending && Math.abs(w.x - m.x) < m.w / 2 + 14 && Math.abs(w.y - m.y) < m.h / 2 + 14) || null;
  if (best === target) return;
  if (target) target.el.classList.remove("target");
  target = best;
  if (target) target.el.classList.add("target");
}

addEventListener("pointerup", e => {
  if (!gesture) return;
  const g = gesture; gesture = null;
  document.body.classList.remove("panning");
  if (g.kind === "node") {
    g.n.el.classList.remove("dragging");
    if (g.moved) aim(g.n, toWorld(e.clientX, e.clientY));
    if (target) {
      const t = target; target = null;
      t.el.classList.remove("target");
      if (!g.n.pending) {
        const a = Math.atan2(g.n.y - t.y, g.n.x - t.x);   // push the pair apart: the new idea is born between them
        g.n.vx = Math.cos(a) * 16; g.n.vy = Math.sin(a) * 16;
        fuse(g.n, t);
      }
    } else if (!g.moved) select(selected === g.n ? null : g.n);
    return;
  }
  if (!g.moved) {
    if (selected) { select(null); return; }
    if (document.body.classList.contains("live")) openPlanter(e.clientX, e.clientY);
  }
});

sky.addEventListener("wheel", e => {
  e.preventDefault();
  goal = null;
  if (e.ctrlKey || e.metaKey) {                       // pinch, or ⌘-scroll: zoom around the pointer
    const before = toWorld(e.clientX, e.clientY);
    view.k = clampK(view.k * Math.exp(-e.deltaY * .01));
    const after = toWorld(e.clientX, e.clientY);
    view.x += before.x - after.x; view.y += before.y - after.y;
  } else {                                            // two-finger scroll pans, as in other canvas apps
    view.x += e.deltaX / view.k; view.y += e.deltaY / view.k;
  }
}, { passive: false });

// A field to type a new thought. Opened on the canvas it plants there; from the toolbar, beside the map.
function openPlanter(sx, sy, beside = false) {
  planter.hidden = false;
  planter.style.left = sx + "px"; planter.style.top = sy + "px";
  planter.dataset.at = beside ? "" : JSON.stringify(toWorld(sx, sy));
  $("planter-input").value = "";
  $("planter-input").focus();
}
function closePlanter() { planter.hidden = true; }

$("intro-form").addEventListener("submit", e => { e.preventDefault(); plant($("intro-input").value); });
for (const b of $("starters").children) b.addEventListener("click", () => plant(b.textContent));
planter.addEventListener("submit", e => {
  e.preventDefault();
  const at = planter.dataset.at ? JSON.parse(planter.dataset.at) : {};
  closePlanter();
  plant($("planter-input").value, at.x, at.y);
});
$("planter-input").addEventListener("blur", () => setTimeout(closePlanter, 100));
$("planter-input").addEventListener("keydown", e => { if (e.key === "Escape") closePlanter(); });

$("close").addEventListener("click", () => select(null));
$("i-grow").addEventListener("click", () => selected && grow(selected));
$("i-remove").addEventListener("click", () => selected && remove(selected));
$("t-plant").addEventListener("click", () => openPlanter(W / 2 - (inspector.classList.contains("on") ? 162 : 0), H / 2, true));
$("t-in").addEventListener("click", () => zoomTo((goal || view).k * 1.25));
$("t-out").addEventListener("click", () => zoomTo((goal || view).k / 1.25));
$("t-zoom").addEventListener("click", () => zoomTo(1));
$("t-fit").addEventListener("click", () => fit(1.6));
$("t-clear").addEventListener("click", reset);

addEventListener("keydown", e => {
  const typing = document.activeElement.tagName === "INPUT";
  const cmd = e.metaKey || e.ctrlKey;
  if (cmd && e.key === "k") { e.preventDefault(); reset(); return; }
  if (cmd && e.key === "0") { e.preventDefault(); zoomTo(1); return; }
  if (cmd && e.key === "1") { e.preventDefault(); fit(1.6); return; }
  if (cmd && (e.key === "=" || e.key === "+")) { e.preventDefault(); zoomTo(view.k * 1.25); return; }
  if (cmd && e.key === "-") { e.preventDefault(); zoomTo(view.k / 1.25); return; }
  if (typing) return;
  if (e.key === "Escape") select(null);
  if (e.key === "n" && document.body.classList.contains("live")) { e.preventDefault(); $("t-plant").click(); }
  if ((e.key === "Backspace" || e.key === "Delete") && selected) remove(selected);
  if (e.key === "Enter" && selected) grow(selected);
});

// ---- the world turns -------------------------------------------------------------------------------------

function step() {
  // A held node floats over the others: it pushes nothing away, so the one you aim at stays put.
  const held = gesture && gesture.kind === "node" && gesture.moved ? gesture.n : null;
  for (let i = 0; i < nodes.length; i++) {
    const a = nodes[i];
    if (a === held) continue;
    for (let j = i + 1; j < nodes.length; j++) {
      const b = nodes[j];
      if (b === held) continue;
      let dx = b.x - a.x, dy = b.y - a.y;
      if ((Math.abs(dx) > 600 || Math.abs(dy) > 600) && !(a.kind === "seed" && b.kind === "seed")) continue;
      if (dx === 0 && dy === 0) { dx = Math.random() - .5; dy = Math.random() - .5; }
      // Labels are wide: keep their boxes apart, then add a soft push for breathing room.
      const ox = (a.w + b.w) / 2 + 18 - Math.abs(dx), oy = (a.h + b.h) / 2 + 14 - Math.abs(dy);
      if (ox > 0 && oy > 0) {
        if (ox / (a.w + b.w) < oy / (a.h + b.h)) { const p = Math.sign(dx) * ox * .12; a.vx -= p; b.vx += p; }
        else { const p = Math.sign(dy) * oy * .12; a.vy -= p; b.vy += p; }
      }
      // Starting thoughts push each other much harder, so clusters sit side by side instead of tangling.
      const d2 = dx * dx + dy * dy, d = Math.sqrt(d2), f = Math.min(3, (a.kind === "seed" && b.kind === "seed" ? 60000 : 3200) / d2);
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
    view.x += (goal.x - view.x) * .12; view.y += (goal.y - view.y) * .12; view.k += (goal.k - view.k) * .12;
    if (Math.abs(goal.k - view.k) < .001 && Math.hypot(goal.x - view.x, goal.y - view.y) < .3) goal = null;
  }
}

function draw(t) {
  ctx.clearRect(0, 0, W, H);
  // A dot grid that moves with the canvas.
  let gap = 24 * view.k;
  while (gap < 12) gap *= 2;
  const o = toScreen(0, 0);
  ctx.fillStyle = theme.grid;
  const r = Math.min(1.2, Math.max(.7, view.k));
  for (let x = ((o.x % gap) + gap) % gap; x < W; x += gap)
    for (let y = ((o.y % gap) + gap) % gap; y < H; y += gap) ctx.fillRect(x - r / 2, y - r / 2, r, r);

  ctx.lineCap = "round";
  for (const l of links) {
    const a = toScreen(l.a.x, l.a.y), b = toScreen(l.b.x, l.b.y);
    // A gentle curve, bent the same way for every link, reads calmer than straight spokes.
    const mx = (a.x + b.x) / 2, my = (a.y + b.y) / 2, bend = .12;
    const cx = mx - (b.y - a.y) * bend, cy = my + (b.x - a.x) * bend;
    const g = ctx.createLinearGradient(a.x, a.y, b.x, b.y);
    g.addColorStop(0, palette[l.a.tone]); g.addColorStop(1, palette[l.b.kind === "fusion" ? l.b.toneB : l.b.tone]);
    ctx.strokeStyle = g;
    ctx.globalAlpha = l.fused ? .85 : (theme.dark ? .5 : .45);
    ctx.lineWidth = (l.fused ? 1.5 : 1.25) * Math.min(1.3, Math.max(.8, view.k));
    ctx.setLineDash(l.fused ? [1, 5] : []);
    ctx.lineDashOffset = l.fused ? -t * .02 : 0;
    ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.quadraticCurveTo(cx, cy, b.x, b.y); ctx.stroke();
  }
  ctx.setLineDash([]);
  ctx.globalAlpha = 1;
  if (target && gesture) {
    const a = toScreen(gesture.n.x, gesture.n.y), b = toScreen(target.x, target.y);
    const g = ctx.createLinearGradient(a.x, a.y, b.x, b.y);
    g.addColorStop(0, palette[gesture.n.tone]); g.addColorStop(1, palette[target.tone]);
    ctx.strokeStyle = g; ctx.lineWidth = 2; ctx.globalAlpha = .6 + .3 * Math.sin(t * .01);
    ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
    ctx.globalAlpha = 1;
  }
}

function place() {
  const scale = Math.min(1.25, Math.max(.7, view.k));
  for (const n of nodes) {
    const s = toScreen(n.x, n.y);
    n.el.style.transform = `translate3d(${s.x.toFixed(1)}px, ${s.y.toFixed(1)}px, 0) scale(${scale.toFixed(3)})`;
  }
  const pct = `${Math.round(view.k * 100)}%`;
  if ($("t-zoom").textContent !== pct) $("t-zoom").textContent = pct;
}

function frame(t) { step(); draw(t); place(); requestAnimationFrame(frame); }

addEventListener("resize", resize);
matchMedia("(prefers-color-scheme: dark)").addEventListener("change", () => { readTheme(); for (const n of nodes) look(n); });
readTheme(); resize();
requestAnimationFrame(frame);
call(() => vow.model_name()).then(m => { model = m || "no model"; status(); });
