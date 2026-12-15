# Vow apps: native windows with a web UI, and the machine's devices

Status: shipped on macOS (v0.24), Windows and Linux (v0.25), iOS (v0.26, `--target ios`): `vowc build --app`, `examples/camera_app`.

## The problem

Vow is good at the part of a program that does things: files, network, databases, models, devices. It has no
answer for a desktop app that looks and feels like one. We want apps that

- run on macOS, Windows and Linux from one program,
- feel as native as possible: real menus, window chrome, dialogs, dark mode, system fonts,
- respond instantly, including with live video,
- can use the machine's own devices: camera, microphone, screen, USB, serial, Bluetooth, MIDI, GPU,
- keep Vow's promise: the review cards and `vow.policy` describe everything the app can do, UI included.

## The shape

```
+---------------------------------------------------------------+
| native window (AppKit / Win32 / GTK): menus, chrome, dialogs  |
|  +---------------------------------------------------------+  |
|  | system web view (WKWebView / WebView2 / WebKitGTK)       |  |
|  |   ui/index.html, CSS, JS, canvas, WebGPU                 |  |
|  |   no network, no files: it can only call vow.*           |  |
|  +-----------------------------+---------------------------+  |
|          vow.add(2, 3)  (async) |   ^ frames over vow://     |
|  +-----------------------------v---------------------------+  |
|  | the Vow program, compiled in: every pub fn is callable   |  |
|  | effects checked, vow.policy enforced, devices as effects |  |
|  +---------------------------------------------------------+  |
+---------------------------------------------------------------+
```

One process. The shell is native code that ships with the Vow runtime; the UI is ordinary web files in `ui/`
next to the program; the logic is Vow.

### Why a system web view, not a new UI toolkit

Models write excellent HTML, CSS, canvas and WebGPU, and that is where visual polish lives. A new toolkit would
be worse at all of it and unknown to agents. Using the web view the OS already has (as Tauri does, not a bundled
browser as Electron does) keeps apps small (a few MB) and quick to start.

What makes web UI feel "not native" is mostly what surrounds the page, so the shell does that part natively:
menus and keyboard shortcuts, window chrome and the title bar, file open and save dialogs, notifications, the
tray or menu bar icon, drag and drop, and a small default stylesheet (system font, the OS accent colour, light
and dark, translucent sidebars on macOS). Platform-native widgets inside the page (SwiftUI, WinUI) are a later,
separate option: see "Fully native front ends" below.

## The bridge

- Every `pub fn` in the entry file can be called from the page, exactly the functions `--mcp` would serve.
  `vowc` generates `vow.js` with one async function per Vow function: `await vow.add(2, 3)`. Arguments are
  checked against the parameter types before the call; `requires` lines hold on every call; a panic is that
  call's rejected promise, not the end of the app.
- Calls are messages handled off the main thread, one at a time (the Vow program is single-threaded), so a slow
  call never freezes the window. Each call's memory is freed when it returns.
- Big data does not go through JSON. The shell serves it on the app's own `vow://` scheme straight from native
  memory: camera frames today; audio buffers, images and video later. The page fetches `vow://camera/frame`
  into an `ImageBitmap` or a WebGPU texture. Later: shared memory for the largest flows.

## Trust

- The page loads from `vow://app/` with a Content Security Policy that allows only `vow:` (and `blob:`/`data:`
  for media). It cannot fetch the internet, open sockets, or read files; it cannot reach devices. Navigation to
  anything else is refused (links open in the default browser).
- Everything the app does goes through Vow functions, so `vowc review` describes the whole app, and `vow.policy`
  limits it. The web content already runs in its own OS-sandboxed process on all three systems.
- Devices are effects. A function that uses the camera says `uses Camera`; the review card says "uses the
  camera"; `vow.policy` must allow it. The OS permission prompt (macOS TCC, Windows privacy settings) still
  applies, with a usage string the build writes from the effect.

## Devices

| Effect | Means | macOS | Windows | Linux |
|---|---|---|---|---|
| `Camera` | video in | AVFoundation | Media Foundation | PipeWire / V4L2 |
| `Mic` | audio in | AVAudioEngine | WASAPI | PipeWire |
| `Screen` | screen capture | ScreenCaptureKit | Windows.Graphics.Capture | PipeWire portal |
| `Usb`, `Serial` | devices | IOKit | WinUSB, COM | libusb, termios |
| `Bluetooth` | BLE | CoreBluetooth | WinRT | BlueZ |
| `Midi` | MIDI | CoreMIDI | WinMM / MIDI 2 | ALSA |

Audio out and speakers need no effect, like printing. GPU compute goes through WebGPU in the page, or `par for`
and C libraries in Vow.

## Video

- Capture, decode, encode and processing run in Vow through the OS media frameworks (AVFoundation,
  Media Foundation, GStreamer/VA-API), so hardware acceleration comes free.
- Preview and playback: live frames go to the page over `vow://` (prototype: JPEG made on the GPU by Core
  Image, one frame per request, the request waits for the next frame so nothing is drawn twice). Next: raw
  frames into WebCodecs or WebGPU from shared memory, and the web view's own `<video>` for files.

## Fully native front ends (later)

When an app must be pixel-for-pixel native, the same bridge can generate bindings for SwiftUI (`--swift`),
Jetpack Compose or WinUI instead of `vow.js`. The Vow core stays shared; the guarantee holds if the core runs as
a sandboxed helper process and the UI process gets no permissions of its own.

## Plan

1. macOS shell and bridge, camera preview. Done (v0.24).
2. Windows (WebView2) and Linux (WebKitGTK) shells; the same `vow.js` and CSP. Done (v0.25). Windows serves the
   page from `https://app.vow.localhost/`, answering every request in-process, since WebView2's custom schemes need
   an options object; Linux uses `vow://` like the Mac.
3. Native menus, dialogs, notifications and the style kit as library functions.
4. `Mic` and `Screen`; video in and out; shared-memory frames.
5. The other devices.
6. `vowc deploy app`: signed, notarised bundles and installers.

## Risks

- WebKitGTK is slower than the others and behind on WebGPU; Linux may need a lighter path for heavy graphics.
- WKWebView only allows camera and microphone for web pages with extra work; we avoid that by keeping devices
  in Vow, which is also the trust story.
- One Vow call at a time is simple and safe but limits parallel work; long jobs should run in `par for` or be
  split into steps the page polls.
