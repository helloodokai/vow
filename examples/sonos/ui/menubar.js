// The menu bar popover: what each group is playing, play or pause, and its volume. The full window does the rest.
const $ = id => document.getElementById(id);
let speaker = "";
const art = new Map();             // url -> data: URL, or a promise of one
const sliding = new Map();         // group id -> when the person last moved its volume

function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}

function fill(range) { range.style.setProperty("--fill", `${range.value}%`); }

function picture(url) {
  if (!url) return "";
  const got = art.get(url);
  if (typeof got === "string") return got;
  if (!got) art.set(url, vow.art(url).catch(() => "").then(d => { art.set(url, d); refresh(); return d; }));
  return "";
}

function row(g) {
  const playing = g.state === "PLAYING" || g.state === "TRANSITIONING";
  const box = el("div", "group");
  const cover = el("div", "cover" + (playing ? "" : " paused"));
  const data = picture(g.track.art);
  if (data) cover.style.backgroundImage = `url("${data}")`; else cover.classList.add("none");
  const text = el("div", "text");
  const what = [g.track.title || g.track.source, g.track.artist].filter(Boolean).join(" · ");
  text.append(el("p", "rooms", g.rooms.map(r => r.name).join(" + ")), el("p", "track", what || "Nothing playing"));
  const play = el("button", "play");
  play.setAttribute("aria-label", playing ? "Pause" : "Play");
  play.innerHTML = `<svg><use href="#i-${playing ? "pause" : "play"}"/></svg>`;
  play.onclick = () => (playing ? vow.pause(g.host) : vow.play(g.host)).finally(refresh);
  const vol = el("input");
  Object.assign(vol, { type: "range", min: 0, max: 100, value: g.volume });
  vol.setAttribute("aria-label", "Volume");
  fill(vol);
  vol.oninput = () => { fill(vol); sliding.set(g.id, Date.now()); vow.set_group_volume(g.host, Number(vol.value)); };
  box.dataset.id = g.id;
  box.append(cover, text, play, vol);
  return box;
}

async function refresh() {
  if (!speaker) return;
  const h = await vow.state(speaker).catch(() => null);
  if (!h || h.error) return;
  const busy = [...sliding].filter(([, t]) => Date.now() - t < 2500).map(([id]) => id);
  if (busy.length) return;                       // redraw once the person lets go of a slider
  $("groups").replaceChildren(...h.groups.map(row));
}

async function connect() {
  try { speaker = localStorage.getItem("speaker") || ""; } catch (_) {}   // the window may have found one already
  if (!speaker) speaker = await vow.discover().catch(() => "");
  if (!speaker) { $("groups").replaceChildren(el("p", "note", "No speakers found on this network")); return; }
  refresh();
  setInterval(() => { if (!document.hidden) refresh(); }, 3000);
}

$("open").onclick = () => vowWindow.show();
connect();
