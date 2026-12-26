# 只对当前 shell 生效
if [[ -d "$PWD/.deps/usr" ]]; then
  export FACE_PREFIX="$PWD/.deps"
  u="$FACE_PREFIX/usr"
  lib="$u/lib/x86_64-linux-gnu"
  export PATH="$u/bin:$u/sbin:$PATH"
  export LD_LIBRARY_PATH="$u/lib:$lib:$lib/blas:$lib/lapack:$lib/pulseaudio:$FACE_PREFIX/lib/x86_64-linux-gnu"
  export LIBRARY_PATH="$lib:$lib/blas:$lib/lapack:$u/lib/gcc/x86_64-linux-gnu/11:/usr/lib/gcc/x86_64-linux-gnu/11"
  export COMPILER_PATH="$u/lib/gcc/x86_64-linux-gnu/11:/usr/lib/gcc/x86_64-linux-gnu/11"
  export CPLUS_INCLUDE_PATH="$u/include/c++/11:$u/include/x86_64-linux-gnu/c++/11:$u/include/c++/11/backward:$u/include"
  export CXX="$u/bin/g++-11"
fi
export FACE_SOCKET="$PWD/.state/mysql.sock"
export FACE_DB=face_lab
export FACE_USER=face_app
export OPENBLAS_NUM_THREADS=1
if test -f .state/pass; then export FACE_PASS="$(cat .state/pass)"; fi
