#!/bin/bash
set -euo pipefail
umask 077
root=${1:-lfw}
pairs=${2:-results/pairs.txt}
take=${3:-300}
out=${4:-.state/results}
mkdir -p "$out"
if [[ -e "$out/results.csv" ]]; then echo 'Choose a new output directory' >&2;exit 2;fi
cache=$(mktemp -d)
trap 'python3 -c "import shutil,sys;shutil.rmtree(sys.argv[1])" "$cache"' EXIT
pids=()
for i in 0 1 2 3; do
  build/lfw_eval "$root" "$pairs" "$i" 4 "$take" "$cache" > "$out/$i.csv" &
  pids+=("$!")
done
failed=0
for p in "${pids[@]}"; do wait "$p" || failed=1; done
((failed==0)) || exit 1
{ echo 'pair_id,fold,same,euclidean128,cosine128,match_distance,match_cosine,status,faces_a,faces_b'; cat "$out"/[0123].csv | sort -t, -k1,1n; } > "$out/results.csv"
test "$(wc -l < "$out/results.csv")" -eq "$((20*take+1))"
echo "unique cached images: $(find "$cache" -type f | wc -l)"
echo "LFW finished $((20*take))"
