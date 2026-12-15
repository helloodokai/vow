// The page: it draws and reacts; Vow opens the camera and works things out. vow.* is written by vowc --app.
const view = document.getElementById("view");
const empty = document.getElementById("empty");
const message = document.getElementById("message");
const toggle = document.getElementById("toggle");
const mirror = document.getElementById("mirror");
const status = document.getElementById("status");

let stopPreview = null;

async function showStatus(fps) {
  const feed = await vow.describe(view.width, view.height, fps);
  status.textContent = `${feed.label} · ${fps} fps · ${feed.megapixels.toFixed(1)} MP${feed.smooth ? "" : " · choppy"}`;
}

function preview() {
  if (stopPreview) stopPreview();
  stopPreview = vowCamera.preview(view, {
    mirror: mirror.checked,
    onFps: fps => {
      view.classList.add("live");
      empty.classList.add("hidden");
      showStatus(fps);
    },
  });
}

async function start() {
  toggle.disabled = true;
  message.textContent = "Starting the camera…";
  const ok = await vow.start_camera();
  toggle.disabled = false;
  if (!ok) {
    message.textContent = "No camera, or access is off. Turn it on in System Settings › Privacy & Security › Camera.";
    return;
  }
  toggle.textContent = "Stop camera";
  toggle.className = "stop";
  status.textContent = "Waiting for the first frame…";
  preview();
}

async function stop() {
  if (stopPreview) { stopPreview(); stopPreview = null; }
  await vow.stop_camera();
  view.classList.remove("live");
  empty.classList.remove("hidden");
  message.textContent = "The camera is off.";
  toggle.textContent = "Start camera";
  toggle.className = "primary";
  status.textContent = "Off";
}

toggle.addEventListener("click", () => (stopPreview ? stop() : start()));
mirror.addEventListener("change", () => { if (stopPreview) preview(); });
