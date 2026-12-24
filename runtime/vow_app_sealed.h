/* The sealed frame, vow://app/_vow/sealed: the one place an app's page may run a page the app did not write (what a
   model made, what someone pasted). The app frames it and posts it the page's HTML, once. Any script runs in it, and it
   is walled in by its own policy: an origin of its own, no network, no app files, no page functions, no windows, no
   forms, and it cannot go anywhere else. `sandbox` is in the header, so it holds however the frame is written.
   No CSP covers WebRTC, so an app whose page uses WebRTC has no sealed frame: the address answers 403 and says why. */
#ifndef VOW_APP_SEALED_H
#define VOW_APP_SEALED_H
#define VOW_APP_SEALED_PATH "/_vow/sealed"
#define VOW_APP_SEALED_CSP \
    "sandbox allow-scripts; default-src 'none'; script-src 'unsafe-inline' 'unsafe-eval' blob:; style-src 'unsafe-inline'; " \
    "img-src data: blob:; media-src data: blob:; font-src data: blob:; connect-src data: blob:; worker-src blob:; " \
    "frame-src 'none'; child-src blob:; object-src 'none'; base-uri 'none'; form-action 'none'"
#define VOW_APP_SEALED_NONE "This app's page uses WebRTC, which could carry a sealed page's data anywhere, so it has no sealed frame."
static const char vow_app_sealed_page[] =
    "<!doctype html><meta charset=\"utf-8\"><script>addEventListener('message', function once(e) {\n"
    "  if (e.source !== parent || typeof e.data !== 'string') return;\n"
    "  removeEventListener('message', once);\n"
    "  document.open(); document.write(e.data); document.close();\n"
    "});</script>";
#endif
