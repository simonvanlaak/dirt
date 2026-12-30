# @dirt/bench

Use the native Dirt runner to compare two compiler binaries against one frozen database and set of programs. A higher **DirtScore** is better. A candidate also has to pass separate correctness, memory, time and size checks.

## Run a comparison

From the repository root on x86-64 Linux, use absolute paths for the binaries and a fresh output directory for each run. The bootstrap needs Bash, coreutils, flock, SQLite and zlib. Run only trusted local compilers. The private directories isolate files and databases, not arbitrary executable code.

```bash
bundle=$(bags/bench/freeze)
base=$(realpath ./bin/dirt)
candidate=/absolute/path/to/candidate
"$bundle/run" --base-bin "$base" --cand-bin "$candidate" --profile fast --repeats 3 --out "$bundle/paired"
```

For warm comparisons, first run a separate one-repeat fast pair with the same binaries and bundle in a fresh output directory. Keep that receipt separate from scoring. Dirt caches targeted host-test executables by compiler identity and source outside the trial database. A previously used compiler can otherwise reuse an executable while a new candidate pays the compilation cost. Check the first `host` row on each side for mismatched cache state. The repository cold check still uses `--no-cache`.

Freeze once per comparison series. The command accepts an optional source database path, defaults to the compiler database, and uses `DIRT_BIN` or the repository compiler to build the tools. Keep a separate copy of the baseline compiler if the original may be replaced. The bundle contains a complete database snapshot and should remain private.

```bash
# Measure without a candidate, then compare compatible receipts offline.
"$bundle/run" --base-bin "$base" --out "$bundle/baseline"
"$bundle/run" --base-bin "$candidate" --out "$bundle/candidate"
"$bundle/run" --compare "$bundle/baseline/A.json" "$bundle/candidate/A.json"

# Exercise the native judge with controlled improvements and regressions.
python3 bags/bench/test_score.py "$bundle" "$bundle/baseline/A.json"
```

A successful single measurement exits 0. Comparisons exit 0 for **PROMOTE**, 1 for **TIE**, and 2 for **REJECT** or invalid input. Keep the prior best on a tie. Use `--max-regress-pct N` to change the default 5% limit, `--max-load N` for an integer one-minute load ceiling, and `--pin-core 2-5` for optional affinity. A per-bundle lock prevents overlapping trials. Pinning applies to the whole process tree, including swarm workers.

## Coverage

| Profile | Measured work |
| --- | --- |
| `memory` | 21 rows. Workspace setup, edits, proof checks and `proof explain`, hermetic `MemFs` test, navigation, history, an uncached repository lowering/type check (`--no-laws --no-tests`) and a recursive proof |
| `fast` | 51 rows. Standalone compilation, evaluation, 13 runtime programs, proof and mutation fixtures, `proof explain`, hermetic and host-effect tests, budget check, cold and warm checks, equivalent and falsified edits, DB reads and writes, emitted sizes |
| `full` | Fast plus cold and warm repository verification, self-compilation, emitted compiler smoke test, merge, prune, and two concurrent workloads with two writers and two readers |
| `stress` | Full plus four writers and four readers per workload, another mutation target, WASM, TypeScript and ARM64 emission |

The [plan](omni/plan.tsv) lists exact commands and success markers. The [runtime registry](omni/runtime.tsv) pins stdout, including the final newline. Each executable must match before and during timing. YAML exercises scalar and key parsing using definitions from the snapshot. The [proof fixture](omni/proofs.dirt) covers branching, arithmetic, algebraic data types, manual proofs, vector and map lengths, a refinement boundary, a hermetic `MemFs` `test`, and a host-effect `test ... needs { Clock }`. The negative edit must produce the expected counterexample and exit 6. Skipped mutations fail the required kill counts.

Full and stress require a successful uncached proof check and a confirmed cache hit before compiling the same source with `build self --no-laws`. This separates compiler and prover memory peaks. The check omits host tests, which run as explicit targeted probes. A combined cold self-build can exceed Dirt's memory limit and is a distinct workload. Cross-target checks measure emission and nonempty output. They do not execute foreign targets.

Concurrent edits, checks and targeted tests run against an isolated copy of the full snapshot. Concurrent merges run on a small database seeded with the proof fixture. This keeps the compiler's own release and test workflows outside the merge workload. The standalone [swarm runner](agent_swarm.dirt) uses scoped Async workers and checks worker completion, commands, sampler results, successful merges and orphan growth. The snapshot strips remotes and queued jobs. The shared coverage cache is excluded from orphan counts.

## Score and evidence

The runner alternates A/B then B/A across repeats. Each trial starts from a fresh SQLite backup. A fresh native meter collects wall time, CPU, peak RSS and page faults via `Sys.exec_metrics`. The output directory holds individual stdout and stderr logs, A/B JSON receipts, emitted binaries and private trial databases. One extra untimed pass per side writes `stats_cli.out`, `stats_proof.out` and, on larger profiles, `stats_check.out`. Read phase metrics in `data.details`. Some standalone build commands return them as JSON text in `data.items[].text`. Phase peak RSS is a running high-water mark. The two swarm JSON files also retain reader latency, aggregate RSS, WAL and merge counters.

### Agent memory

Run the same comparison with `--profile memory --repeats 5`. **MemoryScore** starts at 1000 and gives equal weight to tooling and verification. Each group uses the geometric mean of per-command median peak RSS ratios. A score of 1250 means the weighted peak RSS fell by 20%. Faster commands cannot offset higher memory consumption. Both groups retain their wall-time regression gates, and each command retains its RSS gate. Inspect `A.json` and `B.json` for the individual peaks in KiB.

To test a local benchmark branch before publishing, run `bundle=$(DIRT_BENCH_BRANCH=<branch> bags/bench/freeze)` from the repository root. This builds a private copy of the runner from the bags database and leaves the packaged runner unchanged.

The `recursive` row compiles the compiler’s `Ir.Coro.attribute` law with its dependencies as a small standalone recursive-proof probe (around 10 MiB RSS today). The repository type check (`repo_types`) isolates lowering with `--no-cache --no-laws --no-tests --memory-mb 12288`. Because `MemoryScore` weights all 8 verifier rows equally in log space, a 20% drop in `repo_types` alone moves `MemoryScore` by ~14 points (a tie); inspect `repo_types` and `repo_cold` KiB directly in `A.json` and `B.json` alongside `MemoryScore` when targeting repo-scale peak memory. The small proof fixture separately measures cold, warm, `proof explain`, hermetic `MemFs`, incremental and failing verification. Use `full` for repository proof verification and self-compilation. Run `python3 bags/bench/test_score.py "$bundle" "$bundle/paired/A.json"` against a measured memory receipt to test the judge.

### DirtScore

The score is 1000 times the weighted geometric mean of baseline-to-candidate ratios. It uses medians per row and dimension, averaged in fixed-point log space. Compiler, verifier, runtime, tooling, footprint and swarm weights are 22, 24, 20, 10, 8 and 16 percent. Fast renormalizes the first five. The first four split weight equally between wall time and RSS. Footprint uses emitted bytes. Swarm uses 25% makespan, 25% aggregate RSS, 20% reader p95, 20% maximum single-process RSS and 10% WAL. The RSS floor is 1024 KiB because Linux can report zero for tiny executables. The WAL floor is 1 KiB.

- Reject failed commands, mismatched output, missing samples, incompatible inputs, or single-process peak RSS at or above the cap (`3,584,000 KiB` for small-DB/tooling/standalone rows, `repo_warm`, and swarm workers; `12,582,912 KiB` for repo-scale rows `repo_types`, `repo_cold`, `self`, and `stats_check`). Tool failures leave logs and no promotable receipt.
- Reject a regression above the limit on any pillar dimension or any individual memory, size, reader p95 or WAL row. Reject scores at or below 985.
- Promote at 1015 or more only for distinct compiler hashes with at least three repeats, at least two-thirds of pairs at 1015 or more and no pair at or below 985. Otherwise tie. One repeat is useful for smoke testing.

## Package maintenance

The harness and judge are definitions in the first-party bags database. Inspect them via `DIRT_DB="$PWD/bags/dirt.db" ./bin/dirt -b main find --ns Bench`. After a verified merge, regenerate the artifact with `(cd bags && ../bin/dirt -b main bag publish @dirt/bench Bench bench/dirt_bench.bag)`. The [freeze script](freeze) imports the local bag into a disposable database, verifies its content hash through `bag add`, and compiles a tiny entry point. The package also uses Args and Sys, which this version of Dirt omits from the generated NEEDS summary. The adjacent standalone programs, launch scripts and rival implementations travel with the repository.

## Rival comparisons

The Python runner keeps the eight original cross-language comparisons separate from DirtScore. Its historical `z3_check_*` JSON keys are retained for compatibility. Current Dirt uses the native verifier.

```bash
python3 bags/bench/run.py
python3 bags/bench/run.py --runs 10 --warmup 2 --suite sum_tco,array_push,json_roundtrip
python3 bags/bench/run.py --no-rivals --no-toolchain
```

## Historical measurements before native code generation

These numbers describe an earlier compiler and verifier. Re-run the suite for current results. Measured on Linux `x86_64` with `python3 bags/bench/run.py --runs 5 --warmup 1` using `./bin/dirt`, `clang -O2`, `node`, and `python3`.

### Runtime Benchmarks

| Benchmark | Category | Workload | Compile | Binary Size | Min | p50 | p95 | Parity / Rivals (p50) |
|---|---|---|---:|---:|---:|---:|---:|---|
| `sum_tco` | compute | 25M tail-recursive LCG iterations | 135.6 ms | 17.6 KB | 61.78 ms | **62.83 ms** | 65.10 ms | 2.94x slower vs `C -O2` (21.4 ms) |
| `fib` | compute | recursive `fib(35)` (~29.9M calls) | 127.4 ms | 17.6 KB | 64.25 ms | **68.72 ms** | 80.76 ms | 3.85x slower vs `C -O2` (18.0 ms), **1.39x faster** vs `Node.js` (95.2 ms) |
| `array_push` | collections | 2M `Vec::push` + 2M Perceus `Vec::set` + sum | 153.7 ms | 22.2 KB | 34.45 ms | **36.03 ms** | 39.88 ms | 4.35x slower vs `C -O2` (8.4 ms), **2.40x faster** vs `Node.js` (86.6 ms), **11.94x faster** vs `Python 3` (430.2 ms) |
| `map_lookup` | collections | 10k `Map<String, u64>` inserts + 500k lookups w/ Arena | 147.6 ms | 22.5 KB | 101.54 ms | **109.05 ms** | 154.37 ms | `sha256:50ced1b57b22` |
| `json_roundtrip` | codec | 50k struct `to_json`/`from_json` w/ O(1) Arena | 176.9 ms | 26.7 KB | 46.47 ms | **61.14 ms** | 76.05 ms | **1.00x** (parity) vs `Node.js` (61.4 ms), **2.87x faster** vs `Python 3` (175.6 ms) |
| `blake3_bench` | crypto | 2.5k x 4 KB BLAKE3 (10 MB) + 500 x 4 KB HMAC-SHA256 (2 MB) | 144.2 ms | 41.3 KB | 199.89 ms | **209.91 ms** | 222.63 ms | `sha256:090303f9a982` |
| `effect_pure` | effects | 25M pure step iterations (baseline) | 118.5 ms | 17.7 KB | 78.11 ms | **80.33 ms** | 92.28 ms | `sha256:06f91bd3b50b` |
| `effect_dispatch` | effects | 25M static `effect`/`provide` dispatch iterations | 225.9 ms | 136.2 KB | 77.65 ms | **81.54 ms** | 86.42 ms | **1.02x** vs `effect_pure` (byte-identical parity) |

### Toolchain & Z3 Verification Microbenchmarks

| Benchmark | Workload | Min | p50 | p95 |
|---|---|---:|---:|---:|
| `dirt_eval` | `dirt run -e '1.wrap_add(2).wrap_mul(7)'` | 5.9 ms | **6.6 ms** | 7.7 ms |
| `compile_standalone` | `dirt bags/bench/sum_tco.dirt <tmp.bin>` | 41.6 ms | **44.4 ms** | 171.1 ms |
| `z3_check_cold` | cold `dirt check` (4 Z3 laws, isolated temp DB) | 514.1 ms | **667.8 ms** | 945.8 ms |
| `z3_check_cached` | cached `dirt check` (4 BLAKE3 verdict hits) | 44.1 ms | **47.1 ms** | 50.3 ms |

- **Z3 BLAKE3 verdict cache speedup:** **14.17x** (`667.8 ms` cold -> `47.1 ms` cached).

## Key Takeaways & Signals

1. **Zero-cost static effect dispatch:** `effect_dispatch` runs within **1.02x** of `effect_pure` across 25M iterations with identical output, confirming static `provide` dispatch adds negligible runtime overhead.
2. **Perceus in-place reuse & O(1) Arena:** `array_push` verifies `>= 3,999,990` in-place reuses via `MemStats::reuse_count()` (**2.40x faster than Node.js**, **11.94x faster than Python 3**); `json_roundtrip` verifies zero arena string leaks via `MemStats::str_count()` while matching V8's `JSON.stringify`/`JSON.parse` (`61.1 ms` vs `61.4 ms`) and beating Python's `json` by **2.87x**.
3. **High-ROI optimization opportunities surfaced:**
   - Pure compute (`sum_tco`, `fib`) is ~2.9–3.9x behind `clang -O2`, pointing to C optimization level / inlining flags in `compile_c` as an immediate win.
   - `effect_dispatch` emits a `136.2 KB` binary vs `17.7 KB` for `effect_pure`, highlighting dead-runtime stripping for effect-using standalone binaries.
