#!/bin/sh
# Install Vow on macOS or Linux: puts the `vowc` command on your PATH. Safe to run again.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
OS="$(uname -s)"

need_mac_tools() {
  echo "Apple's command line tools are needed (they include clang and python3)."
  echo "A window will open; click Install, then run ./install.sh again."
  xcode-select --install || true
  exit 1
}

need_linux_pkgs() {
  echo "Vow needs a C compiler, python3 and the SQLite headers. Install them with:"
  if command -v apt-get >/dev/null 2>&1; then
    echo "  sudo apt-get install -y build-essential python3 libsqlite3-dev curl"
  elif command -v dnf >/dev/null 2>&1; then
    echo "  sudo dnf install -y gcc make python3 sqlite-devel curl"
  elif command -v apk >/dev/null 2>&1; then
    echo "  sudo apk add build-base python3 sqlite-dev curl"
  else
    echo "  a C compiler (gcc or clang), python3, SQLite development headers, curl"
  fi
  echo "Then run ./install.sh again."
  exit 1
}

case "$OS" in
  Darwin)
    xattr -dr com.apple.quarantine "$HERE" 2>/dev/null || true
    xcode-select -p >/dev/null 2>&1 || need_mac_tools ;;
  Linux)
    command -v python3 >/dev/null 2>&1 || need_linux_pkgs
    { command -v cc >/dev/null 2>&1 || command -v gcc >/dev/null 2>&1 || command -v clang >/dev/null 2>&1; } || need_linux_pkgs
    if ! echo '#include <sqlite3.h>' | cc -E - >/dev/null 2>&1; then
      echo "Note: SQLite headers not found; programs using db_* will not build until you install them."
      need_linux_pkgs
    fi ;;
  *) echo "Vow supports macOS and Linux; this is $OS." >&2; exit 1 ;;
esac

chmod +x "$HERE/bin/vowc" "$HERE"/*.sh "$HERE"/tools/*.sh 2>/dev/null || true
BIN="$HOME/.local/bin"
mkdir -p "$BIN"
ln -sf "$HERE/bin/vowc" "$BIN/vowc"
case ":$PATH:" in
  *":$BIN:"*) ;;
  *) RC="$HOME/.profile"
     [ "$OS" = Darwin ] && RC="$HOME/.zshrc"
     case "$SHELL" in */bash) RC="$HOME/.bashrc"; [ "$OS" = Darwin ] && RC="$HOME/.bash_profile" ;; esac
     grep -qs '.local/bin' "$RC" || echo 'export PATH="$HOME/.local/bin:$PATH"' >> "$RC"
     echo "Added ~/.local/bin to your PATH in $RC (open a new terminal, or run: export PATH=\"\$HOME/.local/bin:\$PATH\")." ;;
esac
echo "Checking the install..."
T="${TMPDIR:-/tmp}/vow_install_check_$$"
"$BIN/vowc" new "$T" >/dev/null
"$BIN/vowc" run "$T/main.vow" -- "$OS"
"$BIN/vowc" test "$T/main.vow"
rm -rf "$T"
echo
echo "Vow is installed. Try:   vowc new myapp && cd myapp && vowc run main.vow"
echo "Then open the folder in Claude Code (or any coding agent) and ask it to build something."
