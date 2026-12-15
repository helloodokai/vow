// The page draws and reacts; Vow finds the speakers and talks to them. vow.* is written by vowc --app.
const $ = id => document.getElementById(id);

let speaker = "";          // any one speaker; it knows about all the others
let home = null;           // the last vow.state(): groups, rooms, tracks
let focus = "";            // the group on screen, by coordinator id
let favorites = null;
let savedSongs = [];       // the saved songs list, oldest first, as Vow keeps it
let failures = 0;
let polling = false;
let drag = null;           // a room being dragged: for its volume, or to another group
let clock = { at: 0, pos: 0 };     // where the track was at the last poll, so time moves between polls
const holds = new Map();           // what the person is changing right now: the speakers' value waits
const art = new Map();             // url -> data: URL, or a promise of one
const tones = new Map();           // data: URL -> its palette: base, deep and accent colours

// ---------- helpers ----------

const hold = (key, ms = 2500) => holds.set(key, Date.now() + ms);
const held = key => (holds.get(key) || 0) > Date.now();
const playing = g => g.state === "PLAYING" || g.state === "TRANSITIONING";
const live = g => g.track.duration === 0;
const current = () => home && home.groups.find(g => g.id === focus);
const groupOf = roomId => home.groups.find(g => g.rooms.some(r => r.id === roomId));
const names = g => g.rooms.map(r => r.name).join(" · ");

function hms(s) {
  s = Math.max(0, Math.floor(s));
  const h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60, sec = String(s % 60).padStart(2, "0");
  return h ? `${h}:${String(m).padStart(2, "0")}:${sec}` : `${m}:${sec}`;
}

function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}

function fill(range) { range.style.setProperty("--fill", `${(Number(range.value) / (Number(range.max) || 1)) * 100}%`); }

// Album art comes through Vow (the page has no network): fetched once per URL. Gives the data: URL, or "" for now.
function picture(url) {
  if (!url) return "";
  const got = art.get(url);
  if (typeof got === "string") return got;
  if (!got) art.set(url, vow.art(url).catch(() => "").then(d => { art.set(url, d); render(); return d; }));
  return "";
}

// The colours of a picture: the ground it most covers (made dark enough for white type), a second
// ground for depth, and its most vivid colour as the accent. The page is painted from these.
const BLANK = { base: [28, 28, 30], deep: [12, 12, 14], accent: [235, 235, 240] };
const hue = ([r, g, b]) => {
  const max = Math.max(r, g, b), min = Math.min(r, g, b), d = max - min || 1;
  const h = max === r ? (g - b) / d : max === g ? 2 + (b - r) / d : 4 + (r - g) / d;
  return (h * 60 + 360) % 360;
};
const sat = ([r, g, b]) => { const max = Math.max(r, g, b); return max ? (max - Math.min(r, g, b)) / max : 0; };
const lum = ([r, g, b]) => 0.299 * r + 0.587 * g + 0.114 * b;
const toLum = (c, target) => { const k = target / Math.max(lum(c), 1); return c.map(v => Math.round(Math.min(255, v * k))); };
const css = c => `rgb(${c.join(" ")})`;

function palette(data) {
  if (!data) return BLANK;
  if (tones.has(data)) return tones.get(data);
  tones.set(data, BLANK);
  const img = new Image();
  img.onload = () => {
    const c = document.createElement("canvas");
    c.width = c.height = 24;
    const x = c.getContext("2d");
    x.drawImage(img, 0, 0, 24, 24);
    const px = x.getImageData(0, 0, 24, 24).data;
    const buckets = new Map();
    for (let i = 0; i < px.length; i += 4) {
      const key = (px[i] >> 5) * 64 + (px[i + 1] >> 5) * 8 + (px[i + 2] >> 5);
      const b = buckets.get(key) || { n: 0, c: [0, 0, 0] };
      b.n++; b.c[0] += px[i]; b.c[1] += px[i + 1]; b.c[2] += px[i + 2];
      buckets.set(key, b);
    }
    const cols = [...buckets.values()].map(b => ({ n: b.n, c: b.c.map(v => v / b.n) }));
    const ground = cols.reduce((a, b) => (b.n * (1 + sat(b.c)) > a.n * (1 + sat(a.c)) ? b : a));
    const far = cols.filter(b => Math.abs(hue(b.c) - hue(ground.c)) > 30 || Math.abs(lum(b.c) - lum(ground.c)) > 60);
    const second = far.length ? far.reduce((a, b) => (b.n > a.n ? b : a)) : ground;
    const lit = cols.filter(b => lum(b.c) > 50 && b.n > 2);
    const vivid = lit.length ? lit.reduce((a, b) => (sat(b.c) * Math.sqrt(b.n) > sat(a.c) * Math.sqrt(a.n) ? b : a)) : ground;
    tones.set(data, {
      base: toLum(ground.c, Math.min(58, lum(ground.c))),
      deep: toLum(second.c, Math.min(26, lum(second.c))),
      accent: sat(vivid.c) > 0.2 ? toLum(vivid.c, 175) : [235, 235, 240],
    });
    render();
  };
  img.src = data;
  return tones.get(data);
}

// One call at a time per control: the newest value waits while the last is on its way.
function throttle(send) {
  let busy = false, next = null;
  return async function go(...args) {
    if (busy) { next = args; return; }
    busy = true;
    try { await send(...args); } catch (e) { console.warn(e); }
    busy = false;
    if (next) { const a = next; next = null; go(...a); }
  };
}
const sendRoom = throttle((host, v) => vow.set_volume(host, v));
const sendGroup = throttle((host, v) => vow.set_group_volume(host, v));

async function act(promise) {
  try { await promise; } catch (e) { console.warn(e); }
  refresh();
}

// ---------- drawing ----------

function render() {
  if (!home) return;
  if (!current()) focus = (home.groups.find(playing) || home.groups[0] || { id: "" }).id;
  renderNow();
  if (!drag) renderHouse();
  if (!$("library").hidden) renderLibrary();
  if (!$("saved").hidden) renderSaved();
}

function renderNow() {
  const g = current();
  if (!g) return;
  const t = g.track;
  const data = picture(t.art);
  const p = palette(data);
  const root = document.documentElement.style;
  root.setProperty("--base", css(p.base)); root.setProperty("--deep", css(p.deep)); root.setProperty("--accent", css(p.accent));
  if ($("art").dataset.src !== data) {               // a new cover settles in rather than snapping
    $("art").dataset.src = data;
    for (const id of ["art", "reflection"]) {
      $(id).style.backgroundImage = data ? `url("${data}")` : "";
      $(id).classList.toggle("none", !data);
      $(id).classList.remove("arrive"); void $(id).offsetWidth; $(id).classList.add("arrive");
    }
  }
  $("art").classList.toggle("paused", !playing(g));
  $("where").textContent = names(g);
  $("title").textContent = t.title || "Nothing playing";
  $("artist").textContent = t.artist;
  $("album").textContent = t.album !== t.title ? t.album : "";
  const kept = t.title && savedSongs.some(x => x.title === t.title && x.artist === t.artist);
  $("keep").hidden = !t.title;
  $("notes-open").hidden = !t.title;
  $("playlist-open").hidden = !t.title;
  $("keep").classList.toggle("kept", Boolean(kept));
  $("keep").textContent = kept ? "Saved" : "Save song";

  const on = playing(g);
  $("toggle").querySelector("use").setAttribute("href", on ? "#i-pause" : "#i-play");
  $("toggle").classList.toggle("paused", !on);
  $("toggle").setAttribute("aria-label", on ? "Pause" : "Play");
  for (const id of ["prev", "next", "shuffle", "repeat"]) $(id).disabled = live(g);
  $("shuffle").setAttribute("aria-pressed", String(g.shuffle));
  $("repeat").setAttribute("aria-pressed", String(g.repeat !== "none"));
  $("repeat").textContent = g.repeat === "one" ? "Repeat one" : "Repeat";
  $("time").classList.toggle("live", live(g));
  tick();
  if (!held("gvol")) { $("gvol").value = g.volume; $("gvoln").textContent = g.volume; fill($("gvol")); }
}

function tick() {
  const g = current();
  if (!g) return;
  if (live(g)) { $("pos").textContent = playing(g) ? "Live" : "Paused"; return; }
  const pos = Math.min(g.track.duration, clock.pos + (playing(g) ? (Date.now() - clock.at) / 1000 : 0));
  $("done").style.width = `${(pos / g.track.duration) * 100}%`;
  $("pos").textContent = hms(pos);
  $("left").textContent = "-" + hms(g.track.duration - pos);
}

function roomTile(r, g) {
  const tile = el("div", "room" + (r.muted ? " muted" : ""));
  tile.dataset.room = r.id;
  tile.style.setProperty("--vol", `${r.volume}%`);
  if (r.id === g.id && g.track.art && g.id !== focus) {
    const data = picture(g.track.art);
    if (data) { const a = el("i", "now-art"); a.style.backgroundImage = `url("${data}")`; tile.append(a); }
  }
  tile.append(el("div", "name", r.name));
  const row = el("div", "row");
  row.append(el("span", "vol", String(r.volume)));
  const mute = el("button", "mute", r.muted ? "Muted" : "Mute");
  mute.onpointerdown = e => e.stopPropagation();
  mute.onclick = () => { r.muted = !r.muted; renderHouse(); act(vow.set_mute(r.host, r.muted)); };
  row.append(mute);
  tile.append(row);
  tile.onpointerdown = e => startDrag(e, tile, r, g);
  return tile;
}

function renderHouse() {
  $("groups").replaceChildren(...home.groups.map(g => {
    const box = el("div", "group" + (g.id === focus ? " focus" : ""));
    box.dataset.group = g.id;
    g.rooms.forEach(r => box.append(roomTile(r, g)));
    return box;
  }));
}

function renderLibrary() {
  const g = current();
  $("library-target").textContent = g ? `Plays on ${names(g)}` : "";
  if (favorites === null) { $("tiles").replaceChildren(el("p", "empty", "Loading")); return; }
  if (!favorites.length) { $("tiles").replaceChildren(el("p", "empty", "No favourites yet. Add some in the Sonos app.")); return; }
  $("tiles").replaceChildren(...favorites.map(f => {
    const b = el("button", "tile");
    const c = el("div", "cover");
    const data = picture(f.art);
    if (data) c.style.backgroundImage = `url("${data}")`; else c.classList.add("none");
    b.append(c, el("div", "name", f.title));
    b.onclick = () => { const g = current(); $("library").hidden = true; act(vow.play_favorite(g.host, g.id, f.index)); };
    return b;
  }));
}

// ---------- saved songs: a dated list, newest first on screen ----------

function stamp() {
  const d = new Date(), two = n => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())} ${two(d.getHours())}:${two(d.getMinutes())}`;
}

function day(saved) {
  const d = new Date(saved.slice(0, 10) + "T12:00:00");
  if (isNaN(d)) return saved.slice(0, 10);
  const today = stamp().slice(0, 10);
  if (saved.slice(0, 10) === today) return "Today";
  return d.toLocaleDateString(undefined, { weekday: "long", day: "numeric", month: "long", year: "numeric" });
}

function renderSaved() {
  $("saved-count").textContent = savedSongs.length === 1 ? "1 song" : `${savedSongs.length} songs`;
  for (const id of ["export-csv", "export-txt"]) $(id).disabled = !savedSongs.length;
  if (!savedSongs.length) {
    $("days").replaceChildren(el("p", "empty", "Nothing saved yet. Press Save song while something you like is playing."));
    return;
  }
  const out = [];
  let last = "";
  savedSongs.map((x, i) => ({ x, i })).reverse().forEach(({ x, i }) => {
    const d = day(x.saved);
    if (d !== last) { out.push(el("h3", "day", d)); last = d; }
    const row = el("div", "song with-cover");
    row.append(el("time", "", x.saved.slice(11)), coverOf(x));
    const what = el("div", "what");
    what.append(el("b", "", x.title), el("span", "", [x.artist, x.album].filter(Boolean).join(" · ")));
    const where = el("span", "from", x.source);
    const read = el("button", "act", "Notes");
    read.onclick = () => openNotes({ title: x.title, artist: x.artist, album: x.album, source: x.source, art: "" }, false);
    const drop = el("button", "drop", "Remove");
    drop.onclick = () => act(vow.remove_song(i).then(l => { savedSongs = l; render(); }));
    row.append(what, where, read, drop);
    out.push(row);
  });
  $("days").replaceChildren(...out);
}

function keepSong() {
  const g = current();
  if (!g || !g.track.title) return;
  const t = g.track;
  $("keep").classList.add("kept"); $("keep").textContent = "Saved";
  const art = picture(t.art);
  covers.delete(`${t.title}\n${t.artist}`);
  act(vow.save_song(stamp(), t.title, t.artist, t.album === t.source ? "" : t.album, t.source, art.startsWith("data:image/") ? art : "")
    .then(l => { savedSongs = l; render(); }));
}

// A saved song's album art, kept with it; read once per song
const covers = new Map();
function coverOf(x) {
  const key = `${x.title}\n${x.artist}`;
  const box = el("i", "cover");
  const show = d => { if (d) box.style.backgroundImage = `url("${d}")`; };
  const got = covers.get(key);
  if (typeof got === "string") show(got);
  else (got || covers.set(key, vow.cover(x.title, x.artist).catch(() => "").then(d => { covers.set(key, d); return d; })).get(key)).then(show);
  return box;
}

async function exportSongs(format) {
  const path = await vow.export_songs(format).catch(e => "");
  $("exported").hidden = false;
  $("exported").textContent = path ? `Exported to ${path}` : "Could not write the file";
}

// ---------- rooms: tap to show, drag up or down for volume, drag sideways to regroup ----------

function startDrag(e, tile, room, group) {
  e.preventDefault();
  tile.setPointerCapture(e.pointerId);
  drag = { tile, room, group, x: e.clientX, y: e.clientY, vol: room.volume, mode: "" };
  tile.onpointermove = moveDrag;
  tile.onpointerup = tile.onpointercancel = endDrag;
}

function moveDrag(e) {
  const d = drag;
  if (!d) return;
  const dx = e.clientX - d.x, dy = e.clientY - d.y;
  if (!d.mode && Math.hypot(dx, dy) > 5) {
    d.mode = Math.abs(dy) > Math.abs(dx) ? "level" : "move";
    if (d.mode === "level") d.tile.classList.add("dragging-level");
    else {
      d.tile.classList.add("lifted");
      document.querySelector(".house").classList.add("dragging");
      document.querySelector(".house").classList.toggle("leaving", d.group.rooms.length > 1);
    }
  }
  if (d.mode === "level") {
    const v = Math.max(0, Math.min(100, Math.round(d.vol - dy / 1.6)));
    d.room.volume = v;
    d.tile.style.setProperty("--vol", `${v}%`);
    d.tile.querySelector(".vol").textContent = v;
    sendRoom(d.room.host, v);
  }
  if (d.mode === "move") {
    d.tile.style.transform = `translate(${dx}px, ${dy}px) rotate(${Math.max(-4, Math.min(4, dx / 40))}deg)`;
    const under = document.elementFromPoint(e.clientX, e.clientY);
    const box = under && under.closest(".group");
    const alone = under && under.closest(".alone");
    document.querySelectorAll(".group.target, .alone.target").forEach(n => n.classList.remove("target"));
    d.target = null;
    if (box && box.dataset.group !== d.group.id) { box.classList.add("target"); d.target = box.dataset.group; }
    if (alone && d.group.rooms.length > 1) { alone.classList.add("target"); d.target = "alone"; }
  }
}

function endDrag() {
  const d = drag;
  drag = null;
  if (!d) return;
  document.querySelector(".house").classList.remove("dragging", "leaving");
  if (!d.mode) { focus = d.group.id; render(); return; }
  if (d.mode === "level") { hold(`room:${d.room.id}`); renderHouse(); return; }
  const target = d.target;
  renderHouse();
  if (target === "alone") act(vow.leave(d.room.host));
  else if (target) { focus = target; act(vow.join(d.room.host, target)); }
}

// ---------- talking to the house ----------

async function refresh() {
  if (polling || !speaker || drag) return;
  polling = true;
  try {
    const h = await vow.state(speaker);
    if (h.error || !h.groups.length) throw new Error(h.error || "no groups");
    failures = 0;
    // a room the person just set keeps their value until the speakers have caught up
    for (const g of h.groups) for (const r of g.rooms) {
      const old = home && groupOf(r.id) && groupOf(r.id).rooms.find(x => x.id === r.id);
      if (old && held(`room:${r.id}`)) r.volume = old.volume;
    }
    home = h;
    const g = current();
    if (g) clock = { at: Date.now(), pos: g.track.position };
    render();
    heardFrom(h);
  } catch (e) {
    failures += 1;
    if (failures >= 3) { failures = 0; speaker = ""; connect(); }
  } finally {
    polling = false;
  }
}

function remember(host) { try { localStorage.setItem("speaker", host); } catch (_) {} }
function remembered() { try { return localStorage.getItem("speaker") || ""; } catch (_) { return ""; } }

async function tryHost(host) {
  if (!host) return null;
  try {
    const h = await vow.state(host);
    return h.error || !h.groups.length ? null : h;
  } catch (_) { return null; }
}

async function connect() {
  $("stage").hidden = true;
  $("splash").hidden = false;
  $("splash").classList.remove("idle");
  $("splash-text").textContent = "Finding speakers";
  $("retry").hidden = true;
  let host = remembered();
  let h = await tryHost(host);
  if (!h) {
    host = await vow.discover().catch(() => "");
    h = await tryHost(host);
  }
  if (!h) {
    $("splash").classList.add("idle");
    $("splash-text").textContent = "No Sonos speakers on this network";
    $("retry").hidden = false;
    return;
  }
  speaker = host;
  remember(host);
  home = h;
  $("splash").hidden = true;
  $("stage").hidden = false;
  const g = current() || h.groups.find(playing) || h.groups[0];
  focus = g.id;
  clock = { at: Date.now(), pos: g.track.position };
  render();
  heardFrom(h);
  vow.favorites(host).then(f => { favorites = f; render(); }).catch(() => { favorites = []; });
}

// ---------- controls ----------

function toggle() {
  const g = current();
  if (!g) return;
  const start = !playing(g);
  clock = { at: Date.now(), pos: clock.pos + (playing(g) ? (Date.now() - clock.at) / 1000 : 0) };
  g.state = start ? "PLAYING" : "PAUSED_PLAYBACK";       // show it now; the next poll confirms
  render();
  act(start ? vow.play(g.host) : vow.pause(g.host));
}

function groupVolume(v) {
  const g = current();
  if (!g) return;
  v = Math.max(0, Math.min(100, v));
  hold("gvol");
  $("gvol").value = v; $("gvoln").textContent = v; fill($("gvol"));
  sendGroup(g.host, v);
}

$("toggle").onclick = toggle;
$("next").onclick = () => act(vow.next(current().host));
$("prev").onclick = () => act(vow.previous(current().host));
$("shuffle").onclick = () => { const g = current(); act(vow.set_play_mode(g.host, !g.shuffle, g.repeat)); };
$("repeat").onclick = () => {
  const g = current();
  act(vow.set_play_mode(g.host, g.shuffle, { none: "all", all: "one", one: "none" }[g.repeat]));
};
$("gvol").oninput = () => groupVolume(Number($("gvol").value));
$("time").onclick = e => {
  const g = current();
  if (!g || live(g)) return;
  const box = $("line").getBoundingClientRect();
  const s = Math.round(((e.clientX - box.left) / box.width) * g.track.duration);
  clock = { at: Date.now(), pos: s };
  tick();
  act(vow.seek(g.host, s));
};
$("library-open").onclick = () => { for (const id of overlays) $(id).hidden = id !== "library"; renderLibrary(); };
$("library-close").onclick = () => { $("library").hidden = true; };
$("retry").onclick = connect;
$("keep").onclick = keepSong;
$("saved-open").onclick = () => { for (const id of overlays) $(id).hidden = id !== "saved"; $("exported").hidden = true; renderSaved(); };
$("saved-close").onclick = () => { $("saved").hidden = true; };
$("export-csv").onclick = () => exportSongs("csv");
$("export-txt").onclick = () => exportSongs("txt");
vow.songs().then(l => { savedSongs = l; render(); }).catch(() => {});

document.addEventListener("keydown", e => {
  if (!home || e.metaKey || e.ctrlKey) return;
  if (e.key === "Escape") { if (!$("notes").hidden) closeNotes(); for (const id of overlays) $(id).hidden = true; }
  const a = document.activeElement;
  if (a && (a.type === "range" || ["INPUT", "SELECT", "TEXTAREA"].includes(a.tagName))) return;
  if (e.key === " ") { e.preventDefault(); toggle(); }
  if (e.key === "ArrowUp") { e.preventDefault(); groupVolume(Number($("gvol").value) + 2); }
  if (e.key === "ArrowDown") { e.preventDefault(); groupVolume(Number($("gvol").value) - 2); }
});

setInterval(refresh, 2500);
setInterval(tick, 500);
addEventListener("DOMContentLoaded", connect);   // after listen.js and playlist.js have loaded
