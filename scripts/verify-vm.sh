#!/usr/bin/env bash
set -Eeuo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; BUILD="$ROOT/build"
cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD" -j"$(nproc)"
"$BUILD/face_server" 9090 >"$BUILD/server.log" 2>&1 & PID=$!; trap 'kill "$PID" 2>/dev/null || true' EXIT
for i in {1..30}; do if "$BUILD/face_client" 127.0.0.1 9090; then echo 'protocol smoke test passed'; exit 0; fi; sleep .2; done
cat "$BUILD/server.log"; exit 1
