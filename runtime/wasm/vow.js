// vow.js: runs a Vow program compiled with `vowc build --web`, in a page or under node.
//
//   const app = await Vow.load("app.wasm");
//   const r = app.run({ args: ["src/main.ts"], files: { "src/main.ts": "import './a';" } });
//   r.stdout, r.stderr, r.code, r.files      // r.files: every file, including ones the program wrote
//
// Files are an in-memory folder: paths are relative to it, and the program's working folder is
// its top. Nothing is read from or written to disk, and the program has no way to the network.
(function (root) {
  "use strict";
  const enc = new TextEncoder(), dec = new TextDecoder();

  class Exit { constructor(code) { this.code = code; } }

  // "./a/../b//c" -> "b/c"; "" is the top folder
  function normal(path) {
    const out = [];
    for (const p of path.split("/")) {
      if (p === "" || p === ".") continue;
      if (p === "..") out.pop(); else out.push(p);
    }
    return out.join("/");
  }

  // C's printf for %.Nf (g = 0) and %.Ng (g = 1), exactly: digits come from the double's exact
  // decimal value and ties round to even, as C does.
  function exactDigits(v) {                    // v > 0 finite -> { ds, point }: v = 0.ds * 10^point
    const b = new DataView(new ArrayBuffer(8));
    b.setFloat64(0, v);
    const hi = b.getUint32(0), lo = b.getUint32(4);
    const ex = (hi >>> 20) & 0x7ff;
    let m = (BigInt(hi & 0xfffff) << 32n) | BigInt(lo), e = ex - 1075;
    if (ex) m |= 1n << 52n; else e = -1074;
    if (e >= 0) { const ds = (m << BigInt(e)).toString(); return { ds, point: ds.length }; }
    const ds = (m * 5n ** BigInt(-e)).toString();
    return { ds, point: ds.length + e };
  }
  function roundTo(ds, point, keep) {           // keep the first `keep` digits, ties to even
    if (keep < 0) return { ds: "0", point, zero: true };
    if (keep >= ds.length) return { ds, point };
    let head = keep ? BigInt(ds.slice(0, keep)) : 0n;
    const next = ds[keep], rest = ds.slice(keep + 1);
    if (next > "5" || (next === "5" && (/[1-9]/.test(rest) || head % 2n === 1n))) head += 1n;
    const hs = head.toString();
    return { ds: hs, point: hs.length > keep ? point + 1 : point, zero: head === 0n };
  }
  function fixed(v, digits) {
    const { ds, point } = exactDigits(v);
    const r = roundTo(ds, point, point + digits);
    let d = r.zero ? "0" : r.ds, p = r.zero ? 1 : r.point;
    if (p <= 0) { d = "0".repeat(1 - p) + d; p = 1; }
    d = d.padEnd(p + digits, "0");
    return digits > 0 ? d.slice(0, p) + "." + d.slice(p) : d.slice(0, p);
  }
  function general(v, prec) {
    const P = prec === 0 ? 1 : prec;
    const { ds, point } = exactDigits(v);
    const r = roundTo(ds, point, P);
    const X = r.point - 1;
    let s;
    if (X < P && X >= -4) s = fixed(v, P - 1 - X);
    else {
      const d = r.ds.padEnd(P, "0");
      s = d[0] + (P > 1 ? "." + d.slice(1) : "") + "e" + (X < 0 ? "-" : "+") + String(Math.abs(X)).padStart(2, "0");
    }
    const [mant, exp] = s.split("e");
    const trimmed = mant.includes(".") ? mant.replace(/0+$/, "").replace(/\.$/, "") : mant;
    return exp ? trimmed + "e" + exp : trimmed;
  }
  function formatF64(v, g, digits) {
    if (Number.isNaN(v)) return "nan";
    const sign = v < 0 || Object.is(v, -0) ? "-" : "";
    v = Math.abs(v);
    if (v === Infinity) return sign + "inf";
    if (v === 0) return sign + (g ? "0" : digits > 0 ? "0." + "0".repeat(digits) : "0");
    return sign + (g ? general(v, digits) : fixed(v, digits));
  }

  async function load(source) {
    let bytes = source;
    if (typeof source === "string") bytes = await (await fetch(source)).arrayBuffer();
    const module = await WebAssembly.compile(bytes);
    return { run: (opts) => run(module, opts || {}) };
  }

  function run(module, { args = [], files = {}, onOutput } = {}) {
    const fs = new Map();                              // path -> Uint8Array; folders -> null
    const addDirs = (p) => { for (let i = p.indexOf("/"); i >= 0; i = p.indexOf("/", i + 1)) fs.set(p.slice(0, i), null); };
    for (const [p, data] of Object.entries(files)) {
      const k = normal(p);
      addDirs(k);
      fs.set(k, typeof data === "string" ? enc.encode(data) : data);
    }
    fs.set("", null);
    const out = { 1: [], 2: [] };
    let memory, pending = new Uint8Array(0);
    const bytesAt = (p, n) => new Uint8Array(memory.buffer, p, n);
    const cstr = (p) => { const m = new Uint8Array(memory.buffer); let e = p; while (m[e]) e++; return dec.decode(m.subarray(p, e)); };
    const give = (data) => { pending = data; return data.length; };
    const exists = (k) => fs.has(k);
    const vow = {
      write(fd, p, n) {
        const text = dec.decode(bytesAt(p, n).slice());
        (out[fd] || out[2]).push(text);
        if (onOutput) onOutput(text, fd);
      },
      exit(code) { throw new Exit(code); },
      random(p, n) {
        for (let o = 0; o < n; o += 65536) crypto.getRandomValues(bytesAt(p + o, Math.min(65536, n - o)));
      },
      now_ms: () => (typeof performance !== "undefined" ? performance.now() : Date.now()),
      time: () => Math.floor(Date.now() / 1000),
      tz_offset: (secs) => -new Date(secs * 1000).getTimezoneOffset() * 60,
      fmt_f64(v, g, digits, p, cap) {
        const b = enc.encode(formatF64(v, g, digits));
        const n = Math.min(b.length, cap - 1);
        bytesAt(p, cap).set(b.subarray(0, n));
        bytesAt(p + n, 1)[0] = 0;
        return n;
      },
      parse_f64(p, usedp) {
        const s = cstr(p);
        const m = /^[ \t\n\r\f\v]*([+-]?(?:(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?|inf(?:inity)?|nan))/i.exec(s);
        new DataView(memory.buffer).setInt32(usedp, m ? enc.encode(m[0]).length : 0, true);
        if (!m) return 0;
        const t = m[1].toLowerCase().replace(/^([+-]?)inf(inity)?$/, "$1Infinity").replace(/^[+-]?nan$/, "NaN");
        return Number(t);
      },
      take(p) { bytesAt(p, pending.length).set(pending); },
      arg_count: () => args.length,
      arg: (i) => give(enc.encode(args[i])),
      fs_stat(p) { const k = normal(cstr(p)); return !exists(k) ? -1 : fs.get(k) === null ? -2 : fs.get(k).length; },
      fs_read(p) { const d = fs.get(normal(cstr(p))); return d ? give(d) : -1; },
      fs_list(p) {
        const k = normal(cstr(p));
        if (fs.get(k) !== null) return -1;
        const pre = k ? k + "/" : "", names = [];
        for (const q of fs.keys()) if (q !== k && q.startsWith(pre) && !q.slice(pre.length).includes("/")) names.push(q.slice(pre.length));
        names.sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));
        return give(enc.encode(names.join("\n")));
      },
      fs_write(p, data, n, append) {
        const k = normal(cstr(p));
        if (!k || fs.get(k) === null || fs.get(k.slice(0, k.lastIndexOf("/") < 0 ? 0 : k.lastIndexOf("/"))) !== null) return 1;
        const old = append && fs.get(k) ? fs.get(k) : new Uint8Array(0), add = bytesAt(data, n);
        const both = new Uint8Array(old.length + n);
        both.set(old); both.set(add, old.length);
        fs.set(k, both);
        return 0;
      },
      fs_mkdir(p) {
        const k = normal(cstr(p));
        if (exists(k)) return 17;
        const parent = k.lastIndexOf("/") < 0 ? "" : k.slice(0, k.lastIndexOf("/"));
        if (fs.get(parent) !== null) return 2;
        fs.set(k, null);
        return 0;
      },
      fs_remove(p) {
        const k = normal(cstr(p));
        if (!k || !exists(k)) return 1;
        if (fs.get(k) === null && [...fs.keys()].some((q) => q.startsWith(k + "/"))) return 1;
        fs.delete(k);
        return 0;
      },
      fs_real(p) { const k = normal(cstr(p)); return exists(k) ? give(enc.encode("/" + k)) : -1; },
      sin: Math.sin, cos: Math.cos, exp: Math.exp, log: Math.log, pow: Math.pow,
    };
    const inst = new WebAssembly.Instance(module, { vow });
    memory = inst.exports.memory;
    let code = 0;
    try {
      code = inst.exports.vow_start();
    } catch (e) {
      if (e instanceof Exit) code = e.code;
      else { const t = "panic: " + e.message + "\n"; out[2].push(t); if (onOutput) onOutput(t, 2); code = 101; }
    }
    const written = {};
    for (const [k, v] of fs) if (v) written[k] = v;
    return { code, stdout: out[1].join(""), stderr: out[2].join(""), files: written };
  }

  // A dropped folder or files -> { "folder/path": Uint8Array }. node_modules and .git are left out,
  // and so is any file or folder for which keep(path, isFolder) is false.
  async function readDrop(dataTransfer, keep = () => true) {
    const files = {};
    const entries = [...dataTransfer.items].map((i) => i.webkitGetAsEntry && i.webkitGetAsEntry()).filter(Boolean);
    const skip = (name) => name === "node_modules" || name === ".git";
    async function walk(entry, path) {
      if (path && !keep(path, entry.isDirectory)) return;
      if (entry.isFile) {
        const f = await new Promise((ok, no) => entry.file(ok, no));
        files[path] = new Uint8Array(await f.arrayBuffer());
      } else if (!skip(entry.name)) {
        const reader = entry.createReader();
        for (;;) {
          const batch = await new Promise((ok, no) => reader.readEntries(ok, no));
          if (!batch.length) break;
          await Promise.all(batch.map((e) => walk(e, path ? path + "/" + e.name : e.name)));
        }
      }
    }
    // one folder dropped: its contents become the working folder, as if run inside it
    if (entries.length === 1 && entries[0].isDirectory) await walk(entries[0], "");
    else await Promise.all(entries.map((e) => walk(e, e.name)));
    return files;
  }

  // An <input type="file" webkitdirectory> -> the same shape, top folder name removed
  async function readPicked(fileList, keep = () => true) {
    const files = {};
    await Promise.all([...fileList].map(async (f) => {
      const parts = (f.webkitRelativePath || f.name).split("/");
      const path = parts.length > 1 ? parts.slice(1).join("/") : parts[0];
      const dirs = path.split("/").slice(0, -1).map((_, i, a) => a.slice(0, i + 1).join("/"));
      if (parts.some((p) => p === "node_modules" || p === ".git") || dirs.some((d) => !keep(d, true)) || !keep(path, false)) return;
      files[path] = new Uint8Array(await f.arrayBuffer());
    }));
    return files;
  }

  const Vow = { load, readDrop, readPicked, formatF64 };
  if (typeof module !== "undefined" && module.exports) module.exports = Vow;
  else root.Vow = Vow;
})(typeof globalThis !== "undefined" ? globalThis : this);
