#!/usr/bin/env bash
# The complete CI gate. GitHub Actions runs it, and Dirt runs it on the exact
# commit before pushing main. Add checks here, never only in a workflow.
# Run from the repository root of a full-history clone.
set -euo pipefail
# Deep recursion in self-hosted compilation can approach the default 8 MiB stack.
ulimit -s 65536
export DIRT_TEST_TIMEOUT_S="${DIRT_TEST_TIMEOUT_S:-240}"
# DIRT_MAX_MEM_MB sets RLIMIT_DATA (VmData). Full uncached proving peaks at
# ~5.5 GiB VmData (proof workers get half), and Stage 1 (v0.372.1 seed) /
# Stage 2/3 self-compile peak at ~2.7 GiB RSS; 8192 MiB gives headroom while
# staying below the old 12 GiB cap.
export DIRT_MAX_MEM_MB="${DIRT_MAX_MEM_MB:-8192}"
export GIT_AUTHOR_NAME=dirt-ci GIT_AUTHOR_EMAIL=dirt-ci@users.noreply.github.com
export GIT_COMMITTER_NAME=dirt-ci GIT_COMMITTER_EMAIL=dirt-ci@users.noreply.github.com
root=$PWD
step() { printf '\n== %s\n' "$*"; }
check_budgets() {
  local bin="$1" log="$2" line checked
  "$bin" check src/ --budgets 2>&1 | tee "$log"
  line="$(grep -E '^budgets: checked=[0-9]+ violations=0$' "$log" | tail -n 1 || true)"
  checked="$(printf '%s\n' "$line" | sed -n 's/^budgets: checked=\([0-9]*\) violations=0$/\1/p')"
  if [ -z "$checked" ] || [ "$checked" -eq 0 ]; then
    echo "error: zero-work guard failed: expected 'budgets: checked=N violations=0' (N>0), got '${line}'" >&2
    exit 1
  fi
}

manifest_n=0
if [ -f src/_manifest.txt ]; then
  manifest_n="$(grep -c '[^[:space:]]' src/_manifest.txt || true)"
fi
if [ "${manifest_n:-0}" -eq 0 ]; then
  echo "error: zero-work guard failed: src/_manifest.txt is missing or empty" >&2
  exit 1
fi

if [ "${DIRT_GATE_MODE:-full}" = "fast" ] && [ "${DIRT_CLEAN_ROOM:-0}" != "1" ] && [ -z "${GITHUB_ACTIONS:-}" ]; then
  step "Fast mirror gate (verified trunk parity + receipt + budgets)"
  if [ -z "${DIRT_GATE_BIN:-}" ] || [ ! -x "$DIRT_GATE_BIN" ] || [ ! -s "$DIRT_GATE_BIN" ]; then
    echo "error: fast mirror gate requires executable DIRT_GATE_BIN" >&2
    exit 1
  fi
  if [ -z "${DIRT_GATE_DB:-}" ] || [ ! -f "$DIRT_GATE_DB" ]; then
    echo "error: fast mirror gate requires readable DIRT_GATE_DB" >&2
    exit 1
  fi
  version="$(tr -d ' \t\r\n' < VERSION)"
  identity="$("$DIRT_GATE_BIN" --version)"
  echo "$identity"
  if [[ ! "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ || -z "$identity" ]]; then
    echo "error: invalid VERSION '$version' or DIRT_GATE_BIN identity '$identity'" >&2
    exit 1
  fi
  work="$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/dirt-gate-fast-XXXXXX")"
  trap 'rm -rf "$work"' EXIT
  (cd src && find . -type f -name '*.dirt' | sed 's|^\./||' | LC_ALL=C sort) > "$work/tree_files.txt"
  LC_ALL=C sort src/_manifest.txt | sed '/^[[:space:]]*$/d' > "$work/manifest_files.txt"
  diff -u "$work/manifest_files.txt" "$work/tree_files.txt"
  check_budgets "$DIRT_GATE_BIN" "$work/budgets.log"
  if [ -f .github/seed ] && [ -f .github/scripts/seed.sh ]; then
    seed="$(bash .github/scripts/seed.sh .github/seed)"
    while read -r file || [ -n "$file" ]; do
      [ -z "$file" ] || { cat "src/$file"; echo; }
    done < src/_manifest.txt > "$work/head.dirt"
    "$seed" "$work/head.dirt" "$work/stage1" --no-laws --no-budgets
  fi
  "$DIRT_GATE_BIN" guide skill --install "$work/SKILL.md"
  if [ ! -s "$work/SKILL.md" ]; then
    echo "error: zero-work guard failed: generated SKILL.md is empty" >&2
    exit 1
  fi
  diff -u .agents/skills/dirt/SKILL.md "$work/SKILL.md"
  "$DIRT_GATE_BIN" merge "$DIRT_GATE_DB" --verify-mirror-fast "$PWD/src/" 2>&1 | tee "$work/fast.log"
  grep -Eq '^mirror_fast_gate: ok ' "$work/fast.log" || {
    echo "error: zero-work guard failed: missing mirror_fast_gate ok line" >&2
    exit 1
  }
  exit 0
fi

if [ ! -x bin/dirt ]; then
  step "Bootstrap from the pinned release and verify the 3-stage fixpoint"
  bash .github/scripts/bootstrap-dirt.sh
fi
if [ ! -s bin/dirt ]; then
  echo "error: zero-work guard failed: bin/dirt is missing or empty" >&2
  exit 1
fi
export PATH="$root/bin:$PATH" DIRT_BRANCH_BIN="$root/bin/dirt"
step "Compiler version matches VERSION"
version="$(tr -d ' \t\r\n' < VERSION)"
identity="$(./bin/dirt --version)"
echo "$identity"
if [[ ! "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ || "$identity" != "dirt $version "* ]]; then
  echo "error: expected bin/dirt '$version', got '$identity'" >&2
  exit 1
fi

work="$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/dirt-gate-XXXXXX")"
trap 'rm -rf "$work"' EXIT

step "Structural and dependency budgets (Axiom 5)"
check_budgets dirt "$work/budgets.log"

step "Published bags in clean consumers"
shopt -s nullglob
bags_checked=0
for bag in bags/*/*.bag; do
  [ -f "$bag" ] || continue
  spec="$(sed -n 's/^PKG://p' "$bag" | head -n 1)"
  if [ -z "$spec" ]; then
    echo "error: zero-work guard failed: missing PKG header in $bag" >&2
    exit 1
  fi
  db="$work/$(basename "$bag").db"
  dirt init "$db"
  dirt branch create "$db" consumer
  DIRT_BAGS_DIR="$root/bags" dirt bag add "$db" consumer "$spec"
  imported_n="$(dirt find "$db" consumer --names --full | grep -c '[^[:space:]]' || true)"
  if [ "$imported_n" -eq 0 ]; then
    echo "error: zero-work guard failed: $spec imported 0 definitions" >&2
    exit 1
  fi
  dirt check "$db" consumer
  bags_checked=$((bags_checked + 1))
done
shopt -u nullglob
if [ "$bags_checked" -eq 0 ]; then
  echo "error: zero-work guard failed: 0 published bags checked" >&2
  exit 1
fi

step "@dirt/json from source"
bash .github/scripts/build-json-bag.sh "$work/dist"

step "@dirt/jwt and @dirt/aws-sigv4 against OpenSSL"
bash .github/scripts/check-signing-bags.sh

step "CLI, guide and generated skill"
dirt guide --verify 2>&1 | tee "$work/guide.log"
guide_passes="$(grep -c '^guide_verify_pass: ' "$work/guide.log" || true)"
if [ "${guide_passes:-0}" -eq 0 ] || grep -q '^guide_verify_fail: ' "$work/guide.log"; then
  echo "error: zero-work guard failed: expected >=1 guide_verify_pass and 0 failures (got ${guide_passes:-0})" >&2
  exit 1
fi
grep -Eq '^guide_verify: [0-9]+/[0-9]+ examples compiled, proved, and executed ok' "$work/guide.log" || {
  echo "error: zero-work guard failed: missing guide_verify summary line" >&2
  exit 1
}
dirt guide skill --install "$work/SKILL.md"
if [ ! -s "$work/SKILL.md" ]; then
  echo "error: zero-work guard failed: generated SKILL.md is empty" >&2
  exit 1
fi
diff -u .agents/skills/dirt/SKILL.md "$work/SKILL.md"

step "Types, laws and every host test"
dirt status
check_flags=(--no-tests)
if [ "${DIRT_CLEAN_ROOM:-0}" = "1" ]; then
  check_flags+=(--no-cache)
elif [ -n "${GH_TOKEN:-}" ]; then
  dirt db cache pull || true
fi
dirt check "${check_flags[@]}" 2>&1 | tee "$work/check.log"
grep -Fxq 'check: ok' "$work/check.log" || {
  echo "error: zero-work guard failed: missing 'check: ok' in dirt check output" >&2
  exit 1
}
law_line="$(grep -E '^laws: [0-9]+/[0-9]+ passed' "$work/check.log" | tail -n 1 || true)"
if [ -n "$law_line" ]; then
  law_passed="$(printf '%s\n' "$law_line" | sed -n 's/^laws: \([0-9]*\)\/\([0-9]*\) passed.*/\1/p')"
  law_total="$(printf '%s\n' "$law_line" | sed -n 's/^laws: \([0-9]*\)\/\([0-9]*\) passed.*/\2/p')"
  if [ "${DIRT_CLEAN_ROOM:-0}" = "1" ] && printf '%s\n' "$law_line" | grep -Eq 'cached|reused'; then
    echo "error: clean-room guard failed: cached/reused laws in '$law_line'" >&2
    exit 1
  fi
elif [ "${DIRT_CLEAN_ROOM:-0}" != "1" ]; then
  law_line="$(grep -E '^laws proved earlier for identical inputs: [0-9]+/[0-9]+ reused' "$work/check.log" | tail -n 1 || true)"
  law_passed="$(printf '%s\n' "$law_line" | sed -n 's/^laws proved earlier for identical inputs: \([0-9]*\)\/\([0-9]*\) reused.*/\1/p')"
  law_total="$(printf '%s\n' "$law_line" | sed -n 's/^laws proved earlier for identical inputs: \([0-9]*\)\/\([0-9]*\) reused.*/\2/p')"
else
  law_passed=""
  law_total=""
fi
if [ -z "$law_total" ] || [ "$law_total" -eq 0 ] || [ "$law_passed" != "$law_total" ]; then
  echo "error: zero-work guard failed: expected laws N/N passed (N>0), got '${law_line}'" >&2
  exit 1
fi
dirt test --no-cache 2>&1 | tee "$work/tests.log"
planned="$(sed -n 's|^host_tests: running \([0-9]*\)/\([0-9]*\).*|\1|p' "$work/tests.log" | tail -n 1)"
total_tests="$(sed -n 's|^host_tests: running \([0-9]*\)/\([0-9]*\).*|\2|p' "$work/tests.log" | tail -n 1)"
if [ -z "$planned" ] || [ -z "$total_tests" ] || [ "$planned" -eq 0 ] || [ "$planned" != "$total_tests" ]; then
  echo "error: zero-work guard failed: expected all host tests to run (N/N, N>0), got '${planned}/${total_tests}'" >&2
  exit 1
fi
grep -Fxq "host_tests: ${planned}/${planned} passed" "$work/tests.log" || {
  echo "error: zero-work guard failed: missing 'host_tests: ${planned}/${planned} passed'" >&2
  exit 1
}
