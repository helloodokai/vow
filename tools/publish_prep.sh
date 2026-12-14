#!/bin/sh
# Write the git history as ../vow-history.b64 (a path the web publisher can see)
# and print the three lines GitHub's import job needs: url placeholder, sha256, head.
set -e
cd "$(dirname "$0")/.."
git bundle create /tmp/vow.bundle main >/dev/null 2>&1
base64 -w0 /tmp/vow.bundle > ../vow-history.b64
rm -f /tmp/vow.bundle
echo "sha256 $(sha256sum ../vow-history.b64 | cut -d' ' -f1)"
echo "head $(git rev-parse main)"
