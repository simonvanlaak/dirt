#!/usr/bin/env bash
# Build bin/dirt for this checkout from the release pinned in .github/seed.
# Run from the repository root of a full-history clone.
#
# The release only has to compile this source. It does not check laws, budgets or
# topology, so main may use proofs and rules that are newer than the release.
# Syntax and types must still be ones the release understands.
#
# This script performs a 3-stage bit-identical fixpoint bootstrap
# (seed -> stage1 -> stage2 == stage3) without duplicating the single-threaded
# full law proving pass. In ci.yml, .github/scripts/ci-gate.sh verifies all
# budgets, laws, and host tests once on the promoted binary; json-bag.yml
# verifies only @dirt/json's own laws and tests (compiler laws are gated by
# dirt merge and ci.yml).
set -euo pipefail
# Deep recursion in self-hosted compilation can approach the default 8 MiB stack.
ulimit -s 65536
# DIRT_MAX_MEM_MB sets RLIMIT_DATA (VmData). Stage 1 (v0.372.1 seed) and
# Stage 2/3 self-compile peak at ~2.7 GiB RSS; 8192 MiB gives headroom while
# staying below the old 12 GiB cap.
export DIRT_MAX_MEM_MB="${DIRT_MAX_MEM_MB:-8192}"
mkdir -p bin
rm -f dirt.db dirt.db-wal dirt.db-shm
unset DIRT_DB DIRT_BRANCH DIRT_HOST_TESTS
work="$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/dirt-bridge-XXXXXX")"
trap 'rm -rf "$work"' EXIT

version="$(tr -d ' \t\r\n' < VERSION)"
if [[ ! "$version" =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$ ]]; then
  echo "error: invalid VERSION '${version}'" >&2
  exit 1
fi

seed="$(bash .github/scripts/seed.sh .github/seed)"

while IFS= read -r file || [ -n "$file" ]; do
  file="${file#"${file%%[![:space:]]*}"}"
  file="${file%"${file##*[![:space:]]}"}"
  [ -z "$file" ] || { cat "src/$file"; echo; }
done < src/_manifest.txt > "$work/head.dirt"

# Stage 1: new compiler built by the SHA-256 verified pinned seed release.
"$seed" "$work/head.dirt" "$work/stage1" --no-laws --no-budgets

# Stage 1 embeds the blake3 of head.dirt as source-build|<hash>; reuse that
# hash to stamp head.dirt identically to Db.Identity.stamp(src, VERSION).
hash="$("$work/stage1" --version | sed -n 's/.*source_blake3=\([0-9a-f]\{64\}\).*/\1/p')"
if [[ ! "$hash" =~ ^[0-9a-f]{64}$ ]]; then
  echo "error: stage1 reported no valid source_blake3 hash" >&2
  exit 1
fi
sed "s/\"@DIRT_COMPILER_BUILD@\"/\"${version}|${hash}\"/" "$work/head.dirt" > "$work/stamped.dirt"
if cmp -s "$work/head.dirt" "$work/stamped.dirt" || grep -Fq '"@DIRT_COMPILER_BUILD@"' "$work/stamped.dirt"; then
  echo "error: failed to stamp @DIRT_COMPILER_BUILD@ marker" >&2
  exit 1
fi

# Stage 2: stamped compiler built by Stage 1.
"$work/stage1" "$work/stamped.dirt" "$work/stage2" --no-laws --no-budgets
# Stage 3: stamped compiler rebuilt by Stage 2; must be bit-identical to Stage 2.
"$work/stage2" "$work/stamped.dirt" "$work/stage3" --no-laws --no-budgets

if ! cmp -s "$work/stage2" "$work/stage3"; then
  echo "error: FixpointDiverged (stage2 and stage3 binaries differ)" >&2
  exit 4
fi

identity="$("$work/stage3" --version)"
if [[ "$identity" != "dirt ${version} "* || "$identity" != *"source_blake3=${hash}"* ]]; then
  echo "error: expected bootstrapped binary 'dirt ${version} ... source_blake3=${hash}', got '${identity}'" >&2
  exit 1
fi

cp -f "$work/stage3" bin/dirt.tmp
mv -f bin/dirt.tmp bin/dirt
echo "SEED PROMOTED AND VERIFIED BIT-IDENTICAL (${identity})"
