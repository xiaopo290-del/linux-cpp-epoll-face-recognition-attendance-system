# Resolve the installation relative to this script, even in an isolated test root.
face_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)
if [[ -d "$face_root/.deps/usr" ]]; then
  export FACE_PREFIX="$face_root/.deps"
  u="$FACE_PREFIX/usr"
  arch=$(gcc -dumpmachine)
  lib="$u/lib/$arch"
  cxx=$(find "$u/bin" -maxdepth 1 -name 'g++-[0-9]*' | sort -V | tail -n1)
  export CXX="${cxx:-g++}"
  major=$("$CXX" -dumpversion | cut -d. -f1)
  gccdirs="$u/lib/gcc/$arch/$major:/usr/lib/gcc/$arch/$major"
  export PATH="$u/bin:$u/sbin:$PATH"
  export LD_LIBRARY_PATH="$u/lib:$lib:$lib/blas:$lib/lapack:$lib/pulseaudio:$FACE_PREFIX/lib/$arch"
  export LIBRARY_PATH="$lib:$lib/blas:$lib/lapack:$gccdirs"
  export COMPILER_PATH="$gccdirs"
  export CPLUS_INCLUDE_PATH="$u/include/c++/$major:$u/include/$arch/c++/$major:$u/include/c++/$major/backward:$u/include"
fi
export FACE_MODELS="$face_root/models"
export FACE_SOCKET="$face_root/.state/mysql.sock"
export FACE_DB=face_lab FACE_USER=face_app OPENBLAS_NUM_THREADS=1
if test -f "$face_root/.state/pass"; then export FACE_PASS="$(cat "$face_root/.state/pass")"; fi
