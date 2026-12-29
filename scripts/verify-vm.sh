#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
source scripts/env.sh
mode=${1:-build}
case $mode in
  build) opts=() ;;
  asan) opts=(-DFACE_ASAN=ON) ;;
  tsan) opts=(-DFACE_TSAN=ON) ;;
  *) echo 'usage: verify-vm.sh [build|asan|tsan]' >&2;exit 2 ;;
esac
export VERIFY_BUILD=$mode
cmake -S . -B "$mode" -DCMAKE_BUILD_TYPE=Release -DFACE_ASAN=OFF -DFACE_TSAN=OFF "${opts[@]}"
cmake --build "$mode" -j2
"$mode/test_io"
# Isolate the temporary test MySQL instance, features, and accounts from the local demo state.
python3 - <<'PY'
import tempfile, subprocess, os, pathlib
root=pathlib.Path.cwd()
with tempfile.TemporaryDirectory(prefix="face-test-") as d:
    wd=pathlib.Path(d)
    for p in ('build','models','sql','samples'):
        (wd/p).symlink_to(root/(os.environ['VERIFY_BUILD'] if p=='build' else p))
    import shutil
    shutil.copytree(root/'scripts',wd/'scripts')
    os.chdir(wd)
    try:
        subprocess.run(['bash','scripts/mysql.sh'],check=True)
        # Exercise credential recovery on the disposable instance only.
        os.environ['FACE_TEST_ROOT']=str(wd.resolve())
        Path = pathlib.Path
        Path('.state/pass').rename('.state/first-pass')
        subprocess.run(['bash','scripts/mysql.sh'],check=True)
        assert Path('.state/pass').read_bytes()!=Path('.state/first-pass').read_bytes()
        cmd='source scripts/env.sh; timeout 420 python3 -u scripts/verify.py'
        subprocess.run(['bash','-ec',cmd],check=True)
    finally:
        os.chdir(root)
        if (wd/'.state/mysql.sock').exists():
            subprocess.run(['bash','scripts/mysql.sh','stop'],cwd=wd,check=True)
PY
