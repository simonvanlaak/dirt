#!/usr/bin/env bash
# Build bin/dirt for this checkout from the release pinned in .github/seed.
# Run from the repository root of a full-history clone.
#
# The release only has to compile this source. It does not check laws, budgets or
# topology, so main may use proofs and rules that are newer than the release.
# Syntax and types must still be ones the release understands.
set -euo pipefail
# DIRT_MAX_MEM_MB sets RLIMIT_DATA (VmData). Stage 1 (v0.357.0 seed) peaks at
# ~6.33 GiB RSS and full uncached proving peaks at ~5.5 GiB VmData (workers get
# half); 8192 MiB covers both cleanly while staying well below the old 12 GiB cap.
export DIRT_MAX_MEM_MB="${DIRT_MAX_MEM_MB:-8192}"
mkdir -p bin
rm -f dirt.db dirt.db-wal dirt.db-shm
unset DIRT_DB DIRT_BRANCH
work="$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/dirt-bridge-XXXXXX")"
trap 'rm -rf "$work"' EXIT

seed="$(bash .github/scripts/seed.sh .github/seed)"

while read -r file || [ -n "$file" ]; do
  [ -z "$file" ] || { cat "src/$file"; echo; }
done < src/_manifest.txt > "$work/head.dirt"
# Stage 1 is the new compiler built by the old one. Stage 2 is the new compiler
# built by itself, so it is the same binary that ends up in bin/dirt.
"$seed" "$work/head.dirt" "$work/stage1" --no-laws --no-budgets
"$work/stage1" "$work/head.dirt" "$work/stage2" --no-laws --no-budgets

# Stage 2 checks laws, budgets and topology, rebuilds itself and installs
# bin/dirt only if two rebuilds in a row are identical.
"$work/stage2" build --promote
