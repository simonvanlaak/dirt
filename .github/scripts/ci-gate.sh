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

if [ ! -x bin/dirt ]; then
  step "Bootstrap from the pinned release and verify the 3-stage fixpoint"
  bash .github/scripts/bootstrap-dirt.sh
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
for bag in bags/*/*.bag; do
  spec="$(sed -n 's/^PKG://p' "$bag" | head -n 1)"
  db="$work/$(basename "$bag").db"
  dirt init "$db"
  dirt branch create "$db" consumer
  DIRT_BAGS_DIR="$root/bags" dirt bag add "$db" consumer "$spec"
  dirt check "$db" consumer
done

step "@dirt/json from source"
bash .github/scripts/build-json-bag.sh "$work/dist"

step "CLI, guide and generated skill"
dirt guide --verify
dirt guide skill --install "$work/SKILL.md"
diff -u .agents/skills/dirt/SKILL.md "$work/SKILL.md"

step "Types, laws and every host test"
dirt status
if [ -n "${GH_TOKEN:-}" ]; then dirt db cache pull || true; fi
dirt check --no-tests
rc=0
dirt test --no-cache 2>&1 | tee "$work/tests.log" || rc="${PIPESTATUS[0]}"
if [ "$rc" -ne 0 ]; then
  # Some tests use fixed /tmp paths, so another Dirt run on this host can break
  # them. Run a few failures again, one at a time. A real failure fails twice.
  # Only a complete run counts: every planned test reported and every failure named.
  if grep -q '(fork failed)' "$work/tests.log"; then exit 1; fi
  sed -n 's/^host_test_fail: \([^ ]*\) .*/\1/p' "$work/tests.log" | sort -u > "$work/failed"
  count="$(wc -l < "$work/failed")"
  planned="$(sed -n 's|^host_tests: running \([0-9]*\)/.*|\1|p' "$work/tests.log")"
  if [ "$count" -eq 0 ] || [ "$count" -gt 5 ] || [ -z "$planned" ]; then exit 1; fi
  grep -Fxq "host_tests: $((planned - count))/$planned passed" "$work/tests.log" || exit 1
  step "Retry $count failed host tests one at a time"
  while IFS= read -r name; do
    dirt test --no-cache --only "$name" </dev/null 2>&1 | tee "$work/retry.log"
    grep -Fxq 'host_tests: 1/1 passed' "$work/retry.log"
  done < "$work/failed"
fi
