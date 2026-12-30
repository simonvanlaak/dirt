#!/usr/bin/env bash
# The complete CI gate. GitHub Actions runs it, and Dirt runs it on the exact
# commit before pushing main. Add checks here, never only in a workflow.
# Run from the repository root of a full-history clone.
set -euo pipefail
export DIRT_TEST_TIMEOUT_S="${DIRT_TEST_TIMEOUT_S:-240}"
# Full compiler verification and host tests exceed the 4 GiB default.
export DIRT_MAX_MEM_MB="${DIRT_MAX_MEM_MB:-12000}"
export GIT_AUTHOR_NAME=dirt-ci GIT_AUTHOR_EMAIL=dirt-ci@users.noreply.github.com
export GIT_COMMITTER_NAME=dirt-ci GIT_COMMITTER_EMAIL=dirt-ci@users.noreply.github.com
root=$PWD
step() { printf '\n== %s\n' "$*"; }

manifest_n=0
if [ -f src/_manifest.txt ]; then
  manifest_n="$(grep -c '[^[:space:]]' src/_manifest.txt || true)"
fi
if [ "${manifest_n:-0}" -eq 0 ]; then
  echo "error: zero-work guard failed: src/_manifest.txt is missing or empty" >&2
  exit 1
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
dirt check src/ --budgets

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
rc=0
dirt test --no-cache 2>&1 | tee "$work/tests.log" || rc="${PIPESTATUS[0]}"
planned="$(sed -n 's|^host_tests: running \([0-9]*\)/\([0-9]*\).*|\1|p' "$work/tests.log" | tail -n 1)"
total_tests="$(sed -n 's|^host_tests: running \([0-9]*\)/\([0-9]*\).*|\2|p' "$work/tests.log" | tail -n 1)"
if [ "$rc" -ne 0 ] && [ -z "$planned" ]; then
  exit "$rc"
fi
if [ -z "$planned" ] || [ -z "$total_tests" ] || [ "$planned" -eq 0 ] || [ "$planned" != "$total_tests" ]; then
  echo "error: zero-work guard failed: expected all host tests to run (N/N, N>0), got '${planned}/${total_tests}' (rc=${rc})" >&2
  exit 1
fi
if [ "$rc" -eq 0 ]; then
  grep -Fxq "host_tests: ${planned}/${planned} passed" "$work/tests.log" || {
    echo "error: zero-work guard failed: missing 'host_tests: ${planned}/${planned} passed'" >&2
    exit 1
  }
else
  # Some tests use fixed /tmp paths, so another Dirt run on this host can break
  # them. Run a few failures again, one at a time. A real failure fails twice.
  # Only a complete run counts: every planned test reported and every failure named.
  if grep -q '(fork failed)' "$work/tests.log"; then exit 1; fi
  sed -n 's/^host_test_fail: \([^ ]*\) .*/\1/p' "$work/tests.log" | sort -u > "$work/failed"
  count="$(wc -l < "$work/failed")"
  if [ "$count" -eq 0 ] || [ "$count" -gt 5 ]; then exit 1; fi
  grep -Fxq "host_tests: $((planned - count))/$planned passed" "$work/tests.log" || exit 1
  step "Retry $count failed host tests one at a time"
  while IFS= read -r name; do
    dirt test --no-cache --only "$name" </dev/null 2>&1 | tee "$work/retry.log"
    grep -Fxq 'host_tests: 1/1 passed' "$work/retry.log"
  done < "$work/failed"
fi
