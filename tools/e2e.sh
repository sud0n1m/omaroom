#!/usr/bin/env bash
# Keep one implementation for live, offline and CTest invocations.
set -euo pipefail
exec python3 "$(dirname -- "${BASH_SOURCE[0]}")/e2e.py" "$@"
