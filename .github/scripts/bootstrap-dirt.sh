#!/usr/bin/env bash
# Build bin/dirt for this checkout from the release pinned in .github/seed.
# Run from the repository root of a full-history clone.
#
# The release only has to compile this source. It does not check laws, budgets or
# topology, so main may use proofs and rules that are newer than the release.
# Syntax and types must still be ones the release understands.
set -euo pipefail
# Compiling the full compiler exceeds the 4 GiB default.
export DIRT_MAX_MEM_MB="${DIRT_MAX_MEM_MB:-12000}"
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
