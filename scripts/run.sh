#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
umask 077
if [[ ${1:-} == server ]]; then
    shift
    bash scripts/mysql.sh
    source scripts/env.sh
    exec build/face_server "${FACE_PORT:-9090}" "$@"
fi
source scripts/env.sh
exec build/face_client "$@"
