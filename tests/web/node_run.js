// node node_run.js DIR [ARGS...]: run DIR/app.wasm (from vowc build --web) with DIR/../files as its folder
// when that exists; print what it printed and exit with its code, as the native program would.
const fs = require("fs"), path = require("path");
const [dir, ...args] = process.argv.slice(2);
const Vow = require(path.resolve(dir, "vow.js"));
function read(root, rel = "", out = {}) {
  for (const name of fs.readdirSync(path.join(root, rel))) {
    const p = rel ? rel + "/" + name : name;
    if (name === "node_modules" || name === ".git") continue;
    if (fs.statSync(path.join(root, p)).isDirectory()) read(root, p, out);
    else out[p] = fs.readFileSync(path.join(root, p));
  }
  return out;
}
const folder = process.env.VOW_FILES;
Vow.load(fs.readFileSync(path.join(dir, "app.wasm"))).then((app) => {
  const r = app.run({ args: ["app", ...args], files: folder ? read(folder) : {} });
  process.stdout.write(r.stdout);
  process.stderr.write(r.stderr);
  process.exitCode = r.code;
});
