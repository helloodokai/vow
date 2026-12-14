#!/bin/sh
# Prepare the git history for publishing to GitHub through the connector:
# writes ../publish/vow-bundle.b64 and prints its sha256 and the head commit.
set -e
cd "$(dirname "$0")/.."
mkdir -p ../publish
git bundle create /tmp/vow.bundle main >/dev/null 2>&1
base64 -w0 /tmp/vow.bundle > ../publish/vow-bundle.b64
rm -f /tmp/vow.bundle
echo "sha256 $(sha256sum ../publish/vow-bundle.b64 | cut -d' ' -f1)"
echo "head $(git rev-parse main)"
