// The page: it draws and reacts; Vow opens the camera, names and saves photos. vow.* is written by vowc --app.
const $ = id => document.getElementById(id);
const app = $("app"), view = $("view"), chip = $("chip"), strip = $("strip"), toast = $("toast");

let stopPreview = null;
let mirrored = true;

function preview() {
  if (stopPreview) stopPreview();
  stopPreview = vowCamera.preview(view, {
    mirror: mirrored,
    onFps: async fps => {
      app.className = "live";
      const feed = await vow.describe(view.width, view.height, fps);
      chip.textContent = `${feed.label} · ${fps} fps`;
    },
  });
}

async function start() {
  $("start").disabled = true;
  $("message").textContent = "Starting the camera…";
  const ok = await vow.start_camera();
  $("start").disabled = false;
  if (!ok) {
    $("message").textContent = "No camera, or access is off. Allow it in your system's privacy settings, then try again.";
    return;
  }
  $("message").textContent = "Waiting for the first frame…";
  chip.textContent = "Starting…";
  preview();
}

async function stop() {
  if (stopPreview) { stopPreview(); stopPreview = null; }
  await vow.stop_camera();
  app.className = "idle";
  $("message").textContent = "Your camera, in a window that reaches nothing else.";
}

function say(text) {
  toast.textContent = text;
  toast.classList.add("show");
  clearTimeout(say.t);
  say.t = setTimeout(() => toast.classList.remove("show"), 2200);
}

async function shoot() {
  if (!app.classList.contains("live")) return;
  const flash = $("flash");
  flash.classList.remove("go"); void flash.offsetWidth; flash.classList.add("go");
  const url = view.toDataURL("image/jpeg", 0.92);
  // the thumbnail flies from the shutter into the strip
  const b = document.createElement("button");
  const img = document.createElement("img");
  img.alt = "Photo";
  img.src = url;
  b.append(img);
  const s = $("shutter").getBoundingClientRect();
  strip.append(b);
  const t = b.getBoundingClientRect();
  b.style.setProperty("--dx", `${s.left + s.width / 2 - (t.left + t.width / 2)}px`);
  b.style.setProperty("--dy", `${s.top + s.height / 2 - (t.top + t.height / 2)}px`);
  b.classList.add("new");
  b.onclick = () => show(url);
  while (strip.children.length > 6) strip.firstChild.remove();
  const where = await vow.save_photo(url.slice(url.indexOf(",") + 1));
  say(where ? "Saved to Pictures › Vow Camera" : "Could not save the photo");
}

function show(url) { $("big").src = url; $("lightbox").classList.add("open"); }
function hide() { $("lightbox").classList.remove("open"); }

function setMirror(on) {
  mirrored = on;
  $("mirror").setAttribute("aria-pressed", String(on));
  if (stopPreview) preview();
}

$("start").onclick = start;
$("stop").onclick = stop;
$("shutter").onclick = shoot;
$("mirror").onclick = () => setMirror(!mirrored);
$("lightbox").onclick = hide;
addEventListener("keydown", e => {
  if (e.key === "Escape") hide();
  else if (e.key === "Enter" && app.classList.contains("idle")) start();
  else if (e.key === " " && !e.repeat) { e.preventDefault(); shoot(); }
  else if (e.key === "m" || e.key === "M") setMirror(!mirrored);
});
