# Verification trial

We compared Dirt 0.350.0 and 0.355.0 on the same six tickets for `tab`, a small shared-expense ledger. The trial was too small to show that either compiler leads to better code.

## Method

Each compiler got every ticket twice, for 24 runs in total. Four tickets covered weighted splits, monthly archives, removal permissions and decimal parsing. The refactors asked agents to centralize currency formatting and file loading without changing behavior.

Every run used a fresh project and a standalone Opus 5.6 agent at low effort. Projects used control level `yolo` and had no reviewer. All 0.350.0 runs came first, so order may have affected the results. Hidden checks ran the compiled ledger against temporary files and compared exit codes, output and file contents. We grouped related failures by behavior. The harness and raw logs were temporary.

## Results

| Measure | 0.350.0 | 0.355.0 |
| --- | --- | --- |
| Runs merged | 12 of 12 | 12 of 12 |
| Runs with a bug found by hidden checks | 1 | 1 |
| Bug categories in that run | 3 | 1 |
| Failed calls on edits that passed hidden checks | 19 | 26 |
| Of those, calls on the two refactoring tickets | 8 | 2 |
| New laws | 22 | 15 |
| New tests | 18 | 23 |
| Input tokens including cache writes | 347,955 | 356,831 |
| Cache read tokens | 3,474,273 | 3,698,853 |
| Output tokens | 72,485 | 74,746 |
| Median peak memory | 233 MiB | 236 MiB |
| Highest peak memory | 244 MiB | 1,331 MiB |

We counted failed `check`, `build`, `test` and `merge` calls on changed code that passed the hidden checks. One patch can count several times. The 26 include one invalid `merge --dry-run` flag and three calls with a failing test. The other 22, and all 19 on 0.350.0, involved laws or proofs.

The original count of 11 on 0.350.0 missed eight calls on weighted splits. The harness reused a failed build after an agent fixed a type error in a law because the cache key excluded laws. We rebuilt each saved failure independently with its original compiler and `--no-laws` to run the hidden checks. This corrected the count on 0.350.0 and confirmed the count on 0.355.0.

Peak memory measures the largest single process seen by the wrapper around `dirt`. It excludes detached merge workers. The highest value came from one failed weighted-split check.

Both buggy runs were for the archive ticket. On 0.355.0, a failed replacement left the tab under a `.closing` name instead of its own. The checks do not show permanent data loss.

No agent added `@dirt/verify` to its project.

## Replaying the 0.355.0 proof failures

The 22 proof failures on 0.355.0 came from 12 distinct versions of the ledger. We reran those calls with the same code, laws and proofs. Both 0.350.0 and 0.357.0 rejected all 22 with the same law names and error categories. The higher count alone doesn't establish a prover regression.

With Dirt 0.357.2, 17 calls passed across nine versions of the ledger. Two calls still failed on a loop over a vector and two on decimal parsing with `String.parse_u64`. In the fifth, the prover couldn't verify two manual proof attempts. These replays measure what the compiler can prove on saved edits. They can't predict how often agents will retry a task.

## Ideas we did not adopt

**Behavior diff.** The `dirt diff --behavior` prototype ran compiled old and new code on sample inputs. It showed differences in 4 of 9 variants with planted bugs. The correct permissions change also produced differences, so a reviewer still had to judge intent. Neither buggy archive run had a single comparable function. New functions, effects and type changes put them outside the prototype's scope. Some comparisons took about 17 seconds.

**Changed-block probes.** These list untested blocks in changed functions, including blocks the change did not touch. They would have warned on 9 of 11 clean runs per compiler. They missed the failures on 0.350.0 but did highlight an untested error path in the buggy 0.355.0 run.

## Decision

Keep native law checks mandatory. Drop the behavior diff and leave changed-block probes out of the default checks. Two runs per ticket, one app and one model cannot support broader claims about quality, cost or speed.
