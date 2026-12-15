#!/bin/sh
# Airlock runs from its own folder, so notes/, log/ and ui/ are where the policy says they are.
cd "$(dirname "$0")" || exit 1
exec ./airlock "$@"
