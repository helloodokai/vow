#!/bin/sh
# Install Vow: puts the `vowc` command on your PATH. Safe to run again.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
xattr -dr com.apple.quarantine "$HERE" 2>/dev/null || true
if ! xcode-select -p >/dev/null 2>&1; then
  echo "Apple's command line tools are needed (they include clang and python3)."
  echo "A window will open; click Install, then run ./install.sh again."
  xcode-select --install || true
  exit 1
fi
BIN="$HOME/.local/bin"
mkdir -p "$BIN"
ln -sf "$HERE/bin/vowc" "$BIN/vowc"
case ":$PATH:" in
  *":$BIN:"*) ;;
  *) RC="$HOME/.zshrc"; [ -n "$BASH_VERSION" ] && RC="$HOME/.bash_profile"
     echo 'export PATH="$HOME/.local/bin:$PATH"' >> "$RC"
     echo "Added ~.local/bin to your PATH in $RC (open a new terminal window)." ;;
esac
echo "Checking the install..."
"$BIN/vowc" new /tmp/vow_install_check >/dev/null
"$BIN/vowc" run /tmp/vow_install_check/main.vow -- Mac
"$BIN/vowc" test /tmp/vow_install_check/main.vow
rm -rf /tmp/vow_install_check
echo
echo "Vow is installed. Try:   vowc new myapp && cd myapp && vowc run main.vow"
echo "Then open the folder in Claude Code and ask it to build something."
