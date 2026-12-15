/* A playlist of 20 from the song playing, written by the model chosen in Settings, as it arrives. */

const list = {
  track: null,     // the song it starts from
  stream: 0,       // the model's answer still arriving (0: none)
  text: "",        // the answer so far, one "Title | Artist" per line
  lines: 0,        // complete lines read into songs so far
  songs: [],       // [{title, artist}], the song playing first
  done: false,
  error: "",
  by: "",
};

const LIST_WHY = {
  connect: "Choose a model in Settings, and it will make playlists from what is playing.",
  model: "Choose a model in Settings, and it will make playlists from what is playing.",
};

// Opening shows the last playlist made, if any; a new one is only made when asked for (it costs a model call)
function openPlaylist() {
  for (const id of overlays) $(id).hidden = id !== "playlist";
  renderPlaylist();
}

function playingTrack() {
  const g = current();
  return g && g.track.title ? trackOf(g) : null;
}

function stopPlaylist() {
  if (list.stream) vow.stream_stop(list.stream).catch(() => {});
  list.stream = 0;
}

async function startPlaylist(t) {
  stopPlaylist();
  Object.assign(list, { track: t, text: "", lines: 0, songs: [{ title: t.title, artist: t.artist }], done: false, error: "", by: "" });
  $("playlist-said").hidden = true;
  renderPlaylist();
  try {
    const s = await vow.playlist_start(t.title, t.artist, t.album === t.source ? "" : t.album);
    if (!sameTrack(t, list.track)) { if (s.stream) vow.stream_stop(s.stream).catch(() => {}); return; }
    if (s.error) { list.error = LIST_WHY[s.error] || s.error; list.done = true; }
    else { list.stream = s.stream; list.by = s.by; }
  } catch (e) { list.error = String(e.message || e); list.done = true; }
  renderPlaylist();
}

let listReading = false;
async function pollPlaylist() {
  if (listReading || !list.stream || $("playlist").hidden) return;
  listReading = true;
  const id = list.stream;
  try {
    const p = await vow.stream_poll(id);
    if (id !== list.stream) return;
    list.text += p.text;
    if (p.done) { list.stream = 0; list.done = true; if (p.error) list.error = p.error; }
    const whole = p.done ? list.text : list.text.slice(0, list.text.lastIndexOf("\n") + 1);
    const lines = whole.split("\n").length;
    if (lines !== list.lines || p.done) {              // read the songs once a line is complete
      list.lines = lines;
      list.songs = await vow.playlist_songs(list.track.title, list.track.artist, whole);
    }
    if (p.text || p.done) renderPlaylist();
  } catch (e) {
    list.stream = 0; list.done = true; list.error = String(e.message || e);
    renderPlaylist();
  } finally {
    listReading = false;
  }
}

function findLink(service, s) {
  const q = encodeURIComponent(`${s.title} ${s.artist}`.trim());
  return service === "spotify" ? `https://open.spotify.com/search/${q}` : `https://music.apple.com/search?term=${q}`;
}

function renderPlaylist() {
  if ($("playlist").hidden) return;
  const now = playingTrack();
  const n = list.songs.length;
  $("playlist-again").textContent = list.track ? "New list from this song" : "Make playlist";
  $("playlist-again").disabled = !now || Boolean(list.stream);
  if (!list.track) {
    $("playlist-count").textContent = "";
    $("playlist-writer").hidden = true;
    for (const id of ["playlist-csv", "playlist-txt"]) $(id).disabled = true;
    $("playlist-list").replaceChildren(el("li", "empty", now
      ? `Make a playlist of 20 songs that starts with “${now.title}”, chosen by the model in Settings.`
      : "Play something, then make a playlist of 20 songs that starts with it."));
    return;
  }
  $("playlist-count").textContent = list.stream ? `${n} of 20…` : n === 1 ? "1 song" : `${n} songs`;
  $("playlist-writer").hidden = !list.by;
  $("playlist-writer").textContent = list.by ? `Chosen by ${list.by}` : "";
  for (const id of ["playlist-csv", "playlist-txt"]) $(id).disabled = !list.done || n < 2;
  const rows = list.songs.map((s, i) => {
    const row = el("li", "song track");
    row.append(el("span", "n", String(i + 1)));
    const what = el("div", "what");
    what.append(el("b", "", s.title), el("span", "", s.artist));
    row.append(what);
    for (const [service, name] of [["spotify", "Spotify"], ["apple", "Apple Music"]]) {
      const b = el("button", "act", name);
      b.onclick = () => vow.open_link(findLink(service, s)).catch(() => {});
      row.append(b);
    }
    return row;
  });
  if (list.stream) rows.push(el("li", "empty", "Choosing…"));
  if (list.error) rows.push(el("li", "empty", list.error));
  $("playlist-list").replaceChildren(...rows);
}

async function exportPlaylist(format) {
  const path = await vow.export_playlist(format, list.track.title, list.track.artist, list.text).catch(() => "");
  $("playlist-said").hidden = false;
  $("playlist-said").textContent = path ? `Exported to ${path}` : "Could not write the file";
}

$("playlist-open").onclick = openPlaylist;
$("playlist-close").onclick = () => { $("playlist").hidden = true; if (list.stream) { stopPlaylist(); list.track = null; } };
$("playlist-again").onclick = () => { const t = playingTrack(); if (t) startPlaylist(t); };
$("playlist-csv").onclick = () => exportPlaylist("csv");
$("playlist-txt").onclick = () => exportPlaylist("txt");
setInterval(pollPlaylist, 200);
