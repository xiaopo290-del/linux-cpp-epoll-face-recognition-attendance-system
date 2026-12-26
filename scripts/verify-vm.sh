#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
source scripts/env.sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
# 临时实例与平时演示的 MySQL、特征文件和账号隔离。
python3 - <<'PY'
import tempfile, subprocess, os, pathlib
root=pathlib.Path.cwd()
with tempfile.TemporaryDirectory(prefix="face-test-") as d:
    wd=pathlib.Path(d)
    for p in ('build','models','sql','samples'):
        (wd/p).symlink_to(root/p)
    import shutil
    shutil.copytree(root/'scripts',wd/'scripts')
    os.chdir(wd)
    try:
        subprocess.run(['bash','scripts/mysql.sh'],check=True)
        subprocess.run(['bash','-ec','source scripts/env.sh; timeout 150 python3 -u scripts/verify.py'],check=True)
    finally:
        if (wd/'.state/mysql.sock').exists():
            subprocess.run(['bash','scripts/mysql.sh','stop'],check=True)
PY
