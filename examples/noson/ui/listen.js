// Everything heard, notes on what is playing, and settings: the parts that reach past the speakers.
// Uses app.js's helpers ($, el, current, playing, names, picture, stamp, day, act, render).

const albumOf = t => (t.album === t.source || t.album === t.title ? "" : t.album);
const trackOf = g => ({ title: g.track.title, artist: g.track.artist, album: albumOf(g.track), source: g.track.source, art: g.track.art });
const sameTrack = (a, b) => Boolean(a && b && a.title === b.title && a.artist === b.artist);
const overlays = ["library", "saved", "heard", "notes", "settings", "playlist"];

// ---------- everything heard: each group's track is logged as it starts ----------

const logged = new Map();          // group id -> what was last logged for it

function heardFrom(h) {
  for (const g of h.groups) {
    const t = g.track;
    if (!playing(g) || !t.title) continue;
    const rooms = g.rooms.map(r => r.name).join(" + ");
    const key = `${t.title}\n${t.artist}\n${rooms}`;
    if (logged.get(g.id) === key) continue;
    logged.set(g.id, key);
    vow.heard(stamp(), t.title, t.artist, albumOf(t), t.source, rooms)
      .then(isNew => { if (isNew && !$("heard").hidden) loadHeard(); })
      .catch(() => {});
  }
  followNotes();
}

let heardList = [];
let finding = 0;

async function loadHeard() {
  heardList = await vow.history($("heard-find").value.trim(), 2000).catch(() => []);
  renderHeard();
}

function renderHeard() {
  const q = $("heard-find").value.trim();
  $("heard-count").textContent = heardList.length === 1 ? "1 play" : `${heardList.length} plays`;
  if (!heardList.length) {
    $("heard-days").replaceChildren(el("p", "empty", q ? "Nothing heard matches that." : "Nothing yet. Every track that plays on any of your speakers is written down here."));
    return;
  }
  const out = [];
  let last = "";
  for (const x of heardList) {
    const d = day(x.at);
    if (d !== last) { out.push(el("h3", "day", d)); last = d; }
    const row = el("div", "song heard-row");
    row.append(el("time", "", x.at.slice(11)));
    const what = el("div", "what");
    what.append(el("b", "", x.title), el("span", "", [x.artist, x.album].filter(Boolean).join(" · ")));
    const from = el("span", "from", [x.rooms, x.source].filter(Boolean).join(" · "));
    const read = el("button", "act", "Notes");
    read.onclick = () => openNotes({ title: x.title, artist: x.artist, album: x.album, source: x.source, art: "" }, false);
    const keep = el("button", "act", "Save");
    keep.onclick = () => act(vow.save_song(stamp(), x.title, x.artist, x.album, x.source, "").then(l => { savedSongs = l; keep.textContent = "Saved"; }));
    const drop = el("button", "drop", "Remove");
    drop.onclick = () => act(vow.forget_play(x.at, x.title, x.rooms).then(loadHeard));
    row.append(what, from, read, keep, drop);
    out.push(row);
  }
  $("heard-days").replaceChildren(...out);
}

// ---------- notes: a model writes about the track while it plays ----------

const notes = {
  track: null,        // what the notes are about
  stream: 0,          // the model's reply still arriving (0: none)
  text: "",
  done: false,
  error: "",
  by: "",             // the model and provider writing them, as "gemma4 · Ollama · web search"
  thinking: false,    // a reasoning model is thinking before it writes
  paused: false,      // the person stopped the words for now; they wait, and the notes stay on this track
  following: true,    // the notes move on with the speakers (false: a track opened from what was heard)
  frames: [],         // pictures to show: the cover, then photos of the artist
  frame: 0,
};

function openNotes(track, following) {
  for (const id of overlays) $(id).hidden = id !== "notes";
  $("notes").hidden = false;
  notes.following = following;
  notes.paused = false;
  if (sameTrack(track, notes.track) && (notes.stream || notes.done)) renderNotes();
  else startNotes(track);
}

function closeNotes() {
  $("notes").hidden = true;
  stopStream();
  if (!notes.done) notes.track = null;       // half-written notes are not kept; open again to start over
}

function stopStream() {
  if (notes.stream) vow.stream_stop(notes.stream).catch(() => {});
  notes.stream = 0;
}

async function startNotes(track) {
  stopStream();
  Object.assign(notes, { track, text: "", done: false, error: "", by: "", thinking: false, frames: [], frame: 0 });
  renderNotes();
  showPictures(track);
  let s;
  try { s = await vow.notes_start(track.title, track.artist, track.album, track.source); }
  catch (e) { s = { stream: 0, cached: "", error: String(e.message || e), by: "" }; }
  if (!sameTrack(track, notes.track)) { if (s.stream) vow.stream_stop(s.stream).catch(() => {}); return; }   // moved on meanwhile
  notes.by = s.by;
  if (s.cached) { notes.text = s.cached; notes.done = true; }
  else if (s.error) { notes.error = s.error; notes.done = true; }
  else notes.stream = s.stream;
  renderNotes();
}

async function moreNotes() {
  const t = notes.track;
  if (!t || notes.stream || !notes.text) return;
  notes.done = false;
  notes.text += "\n\n";
  renderNotes();
  try {
    const s = await vow.notes_more(t.title, t.artist, t.album, t.source, notes.text.trim());
    if (s.error) throw new Error(s.error);
    notes.stream = s.stream;
    if (s.by && s.by !== notes.by) notes.by = notes.by ? `${notes.by}, then ${s.by}` : s.by;
  }
  catch (e) { notes.error = String(e.message || e); notes.done = true; renderNotes(); }
}

let reading = false;
async function pollNotes() {
  if (reading || !notes.stream || notes.paused || $("notes").hidden) return;
  reading = true;
  const id = notes.stream;
  try {
    const p = await vow.stream_poll(id);
    if (id !== notes.stream) return;
    notes.text += p.text;
    if (p.thinking !== notes.thinking) { notes.thinking = p.thinking; renderNotes(); }
    if (p.done) {
      notes.stream = 0;
      notes.done = true;
      if (p.error) notes.error = p.error;
      else if (notes.text.trim()) vow.keep_notes(notes.track.title, notes.track.artist, notes.by, notes.text.trim()).catch(() => {});
    }
    if (p.text || p.done) renderNotes();
  } catch (e) {
    notes.stream = 0; notes.done = true; notes.error = String(e.message || e);
    renderNotes();
  } finally {
    reading = false;
  }
}

// with the notes open and following, a new track on the speakers starts new notes
function followNotes() {
  if ($("notes").hidden || !notes.following || notes.paused) return;
  const g = current();
  if (g && g.track.title && !sameTrack(trackOf(g), notes.track)) startNotes(trackOf(g));
}

function pauseNotes() {
  notes.paused = !notes.paused;
  renderNotes();
  if (!notes.paused) followNotes();
}

const WHY = {
  connect: "Choose who writes the notes in Settings, and they will be written for each track as it plays.",
  model: "Choose a model in Settings, and notes will be written for each track as it plays.",
};

function renderNotes() {
  const t = notes.track;
  if (!t) return;
  $("notes-kicker").textContent = notes.following ? "Now playing" : "From what you heard";
  $("notes-title").textContent = t.title;
  $("notes-by").textContent = [t.artist, t.album].filter(Boolean).join(" · ");
  $("notes-writer").hidden = !notes.by;
  $("notes-writer").textContent = notes.by ? `Written by ${notes.by}` : "";
  const prose = $("prose");
  const writing = Boolean(notes.stream) && !notes.paused;
  prose.replaceChildren(prose_(notes.text, writing));
  if (notes.error) {
    const p = el("p", "aside", WHY[notes.error] || `The notes stopped: ${notes.error}`);
    if (WHY[notes.error]) { const b = el("button", "pill", "Open Settings"); b.onclick = openSettings; p.append(" ", b); }
    prose.append(p);
  } else if (!notes.text && !notes.done) prose.append(el("p", "aside waiting", notes.paused ? "Paused." : notes.thinking ? "Thinking it over..." : "Listening, reading up..."));
  $("notes-status").textContent = notes.paused ? "Paused" : notes.thinking ? "Thinking" : notes.stream ? "Writing" : "";
  $("notes-pause").hidden = notes.done && !notes.stream;
  $("notes-pause").textContent = notes.paused ? "Continue" : "Pause";
  $("notes-more").hidden = !(notes.done && !notes.error && notes.text);
  $("notes-follow").hidden = notes.following;
  if (writing) {                                   // follow the words: the text box, or on a phone the whole page
    const box = prose.scrollHeight > prose.clientHeight + 1 ? prose : $("notes");
    box.scrollTop = box.scrollHeight;
  }
}

// Markdown, as models write it, made into nodes (never HTML): ## headings, paragraphs, lists, **bold**,
// *italic* and [sources](url), which show where a fact came from and open in the browser.
function prose_(text, writing) {
  const out = document.createDocumentFragment();
  const blocks = text.replace(/\r/g, "").split(/\n{2,}/).filter(b => b.trim());
  blocks.forEach((b, i) => {
    let node;
    const lines = b.trim().split("\n");
    if (/^#{1,4}\s/.test(lines[0])) {
      out.append(inline(el("h3"), lines[0].replace(/^#+\s*/, "")));
      if (lines.length === 1) return;
      lines.shift();
    }
    if (lines.every(l => /^\s*[-*]\s/.test(l))) {
      node = el("ul");
      for (const l of lines) node.append(inline(el("li"), l.replace(/^\s*[-*]\s+/, "")));
    } else node = inline(el("p"), lines.join(" "));
    if (writing && i === blocks.length - 1) node.append(el("i", "caret"));
    out.append(node);
  });
  return out;
}

const host = url => { try { return new URL(url).hostname.replace(/^www\./, ""); } catch (_) { return ""; } };

function inline(node, s) {
  const re = /\(\[([^\]]+)\]\(([^)\s]+)\)\)|\[([^\]]+)\]\(([^)\s]+)\)|\*\*([^*]+)\*\*|\*([^*\s][^*]*)\*/g;
  let at = 0, m;
  while ((m = re.exec(s))) {
    if (m.index > at) node.append(s.slice(at, m.index));
    if (m[1] || m[3]) {
      const url = (m[2] || m[4]).replace(/[?&]utm_source=openai$/, "");
      const a = el("button", m[1] ? "source" : "link", m[1] ? host(url) || m[1] : m[3]);
      a.title = url;
      a.onclick = () => vow.open_link(url).catch(() => {});
      node.append(a);
    } else if (m[5]) node.append(el("strong", "", m[5]));
    else node.append(el("em", "", m[6]));
    at = re.lastIndex;
  }
  if (at < s.length) node.append(s.slice(at));
  return node;
}

// the cover first, then Wikipedia's photos of the artist, one after another
async function showPictures(track) {
  const cover = track.art ? picture(track.art) : "";
  notes.frames = cover ? [{ src: cover, caption: track.album || track.title, credit: "" }] : [];
  notes.frame = 0;
  showFrame();
  if (!track.artist) return;
  const pics = await vow.pictures(track.artist).catch(() => []);
  if (!sameTrack(track, notes.track)) return;
  notes.frames = notes.frames.concat(pics);
  if (!cover && pics.length) showFrame();
}

let front = "photo-a";
function showFrame() {
  const f = notes.frames[notes.frame];
  $("plate").classList.toggle("none", !f);
  $("notes-backdrop").style.backgroundImage = notes.frames[0] ? `url("${notes.frames[0].src}")` : "";
  if (!f) { $("photo-caption").textContent = ""; $("photo-credit").textContent = ""; return; }
  const back = front === "photo-a" ? "photo-b" : "photo-a";
  $(back).style.backgroundImage = `url("${f.src}")`;
  $(back).classList.add("on"); $(front).classList.remove("on");
  front = back;
  $("photo-caption").textContent = f.caption;
  $("photo-credit").textContent = f.credit;
}

setInterval(() => {
  if ($("notes").hidden || notes.frames.length < 2 || document.hidden) return;
  notes.frame = (notes.frame + 1) % notes.frames.length;
  showFrame();
}, 9000);
setInterval(pollNotes, 200);

// ---------- settings: who writes the notes, and everything kept on this computer ----------

let ai = null;            // the settings as Vow keeps them
let showing = "openai";   // the provider on screen, saved once it has a model

async function openSettings() {
  for (const id of overlays) $(id).hidden = id !== "settings";
  if (notes.stream) { stopStream(); notes.track = null; }
  say("");
  const [s, k] = await Promise.all([vow.ai_settings(), vow.kept()]);
  ai = s;
  for (const w of ["saved", "heard", "notes", "pictures"]) $(`n-${w}`).textContent = k[w];
  $("ai-address").value = s.address || "";
  showProvider(s.provider);
  $("version").textContent = await vow.current_version();
}

// ---------- updates and support ----------

const SPONSOR = "https://github.com/sponsors/helloodokai", KOFI = "https://ko-fi.com/helloodokai";

function updateSaid(text) { $("update-said").hidden = !text; $("update-said").textContent = text; }

$("update-check").onclick = async () => {
  const b = $("update-check");
  if (b.dataset.latest) {   // second press: install it
    b.disabled = true;
    updateSaid(await vow.install_update()
      ? "Updating in the background. On a Mac, Noson closes and opens again when it's done; elsewhere, start Noson again in a minute."
      : "Could not start the update. Run the install line from the website instead.");
    return;
  }
  b.disabled = true; updateSaid("Checking…");
  const u = await vow.check_update().catch(() => ({ error: "Could not reach GitHub" }));
  b.disabled = false;
  if (u.error) { updateSaid(u.error); return; }
  if (!u.newer) { updateSaid(`You have the latest version (${u.current}).`); return; }
  b.dataset.latest = u.latest; b.textContent = `Update to ${u.latest}`;
  updateSaid(`Noson ${u.latest} is out. Your saved songs, notes and settings stay as they are.`);
};

$("sponsor").onclick = () => vow.open_link(SPONSOR);
$("kofi").onclick = () => vow.open_link(KOFI);

function say(text) { $("ai-said").hidden = !text; $("ai-said").textContent = text; }

const KEY_HINT = { openai: "OpenAI API key (sk-...)", anthropic: "Anthropic API key (sk-ant-...)" };

async function showProvider(provider) {
  showing = provider;
  for (const b of document.querySelectorAll("#ai-provider button")) b.setAttribute("aria-checked", String(b.dataset.provider === provider));
  const ollama = provider === "ollama";
  for (const id of ["ai-key-row", "ai-keyed", "ai-models"]) $(id).hidden = true;
  $("ai-address-row").hidden = !ollama;
  $("ai-key").placeholder = KEY_HINT[provider] || "";
  say("");
  if (ollama && !$("ai-address").value.trim()) $("ai-address").value = "http://127.0.0.1:11434";   /* Ollama's own */
  loadModels();
}

function listModels(provider) {
  const none = e => ({ models: [], suggested: "", error: String(e.message || e) });
  if (provider === "openai") return vow.openai_models().catch(none);
  if (provider === "anthropic") return vow.anthropic_models().catch(none);
  return vow.ollama_models($("ai-address").value.trim()).catch(none);
}

async function loadModels() {
  const provider = showing;
  say("");
  const c = await listModels(provider);
  if (provider !== showing) return;
  if (provider !== "ollama") { $("ai-key-row").hidden = c.error !== "no key"; $("ai-keyed").hidden = c.error === "no key"; }
  if (!c.models.length) {
    say(provider === "ollama" ? `Ollama did not answer at that address${c.error ? ` (${c.error})` : ""}. Is it running?`
                              : c.error === "no key" ? "" : `${provider === "openai" ? "OpenAI" : "Anthropic"} did not list any models: ${c.error || "check the key"}.`);
    return;
  }
  const same = ai && ai.provider === provider;
  const chosen = same && c.models.includes(ai.model) ? ai.model : c.suggested;
  $("ai-model").replaceChildren(...c.models.map(m => { const o = el("option", "", m); o.value = m; return o; }));
  $("ai-model").value = chosen;
  $("ai-search").checked = same ? ai.search : true;
  $("ai-think").checked = same ? ai.think : false;
  $("ai-models").hidden = false;
  showSearchKey();
  if (!same || chosen !== ai.model) await saveChoice();
}

// Ollama searches with its own key, asked for only while search is on
async function showSearchKey() {
  const want = showing === "ollama" && $("ai-search").checked;
  const ready = want && await vow.ollama_search_ready().catch(() => false);
  $("ai-ollama-note").hidden = !want || ready;
  $("ai-search-key").hidden = !want || ready;
  $("ai-search-keyed").hidden = !ready;
}

async function saveChoice() {
  const address = showing === "ollama" ? $("ai-address").value.trim() : "";
  ai = await vow.choose(showing, address, $("ai-model").value, $("ai-search").checked, $("ai-think").checked).catch(e => { say(String(e.message || e)); return ai; });
}

const NO_KEYCHAIN = "This computer's keychain would not keep the key. On Linux, install secret-tool (libsecret-tools), or set the key in the environment before starting the app.";

for (const b of document.querySelectorAll("#ai-provider button")) b.onclick = () => showProvider(b.dataset.provider);
$("ai-connect").onclick = async () => {
  const key = $("ai-key").value.trim();
  if (!key) return;
  $("ai-key").value = "";
  const ok = await vow.connect(showing, key).catch(() => false);
  if (!ok) { say(NO_KEYCHAIN); return; }
  showProvider(showing);
};
$("ai-key").onkeydown = e => { if (e.key === "Enter") $("ai-connect").click(); };
$("ai-disconnect").onclick = async () => { await vow.disconnect(showing).catch(() => {}); showProvider(showing); };
$("ai-look").onclick = () => {
  const a = $("ai-address").value.trim();
  if (!/^https?:\/\/[^\s"@\\]+$/.test(a)) { say("Give Ollama's address, such as http://127.0.0.1:11434"); return; }
  loadModels();
};
$("ai-address").onkeydown = e => { if (e.key === "Enter") $("ai-look").click(); };
$("ai-model").onchange = saveChoice;
$("ai-think").onchange = saveChoice;
$("ai-search").onchange = () => { saveChoice(); showSearchKey(); };
$("ai-ollama-connect").onclick = async () => {
  const key = $("ai-ollama-key").value.trim();
  if (!key) return;
  $("ai-ollama-key").value = "";
  if (!await vow.connect("ollama", key).catch(() => false)) { say(NO_KEYCHAIN); return; }
  showSearchKey();
};
$("ai-ollama-key").onkeydown = e => { if (e.key === "Enter") $("ai-ollama-connect").click(); };
$("ai-ollama-forget").onclick = async () => { await vow.disconnect("ollama").catch(() => {}); showSearchKey(); };

// Clearing asks twice: the first press says what it will do, the second does it.
for (const b of document.querySelectorAll("[data-clear]")) {
  const label = b.textContent;
  b.onclick = async () => {
    if (!b.classList.contains("sure")) {
      b.classList.add("sure"); b.textContent = "Press again to clear";
      setTimeout(() => { b.classList.remove("sure"); b.textContent = label; }, 3000);
      return;
    }
    b.classList.remove("sure"); b.textContent = label;
    const what = b.dataset.clear;
    await vow.clear(what).catch(() => {});
    if (what === "saved" || what === "all") savedSongs = [];
    if (what === "heard" || what === "all") logged.clear();
    if (what === "notes" || what === "all") notes.track = null;
    openSettings();
    render();
  };
}

// ---------- wiring ----------

$("heard-open").onclick = () => { for (const id of overlays) $(id).hidden = id !== "heard"; loadHeard(); };
$("heard-close").onclick = () => { $("heard").hidden = true; };
$("heard-find").oninput = () => { clearTimeout(finding); finding = setTimeout(loadHeard, 200); };
$("notes-open").onclick = () => { const g = current(); if (g && g.track.title) openNotes(trackOf(g), true); };
$("notes-close").onclick = closeNotes;
$("notes-pause").onclick = pauseNotes;
$("notes-more").onclick = moreNotes;
$("notes-follow").onclick = () => { const g = current(); if (g && g.track.title) openNotes(trackOf(g), true); };
$("settings-open").onclick = openSettings;
$("settings-close").onclick = () => { $("settings").hidden = true; };
