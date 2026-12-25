# Dirt Benchmark Suite (`bench/`)

High-ROI runtime, memory-reuse, codec, crypto, effect-dispatch, and toolchain/Z3 verification benchmarks for Dirt.

Inspired by [`anomalyco/blood/tree/dev/bench`](https://github.com/anomalyco/blood/tree/dev/bench):
- **Declarative registry (`bench/manifest.json`)**: schema-versioned list of benchmarks, categories, workloads, parity peers, and rival implementations (`C -O2`, `Node.js`, `Python 3`).
- **Strict stdout parity verification**: every benchmark prints a deterministic checksum to stdout; `bench/run.py` refuses to accept a rival timing unless stdout matches Dirt byte-for-byte (and verifies `effect_dispatch` matches `effect_pure`).
- **Isolated builds**: all Dirt and C binaries are compiled into a fresh `tempfile.TemporaryDirectory`, never leaving stale binaries in `bench/`.
- **Zero-comment `.dirt` sources**: every `bench/*.dirt` file obeys Dirt's zero-comment rule, compiles standalone via `dirt <file.dirt> <out.bin>`, and validates runtime invariants (`MemStats::reuse_count()` for Perceus in-place reuse, `MemStats::str_count()` for O(1) Arena reclamation).
- **Isolated toolchain & Z3 microbenchmarks**: measures `dirt eval`, standalone native compile latency, and cold vs BLAKE3-cached `dirt check` on a temporary SQLite DB in `/tmp` (never touching `dirt.db`).

## Quick Start

```bash
# Run the full suite (runtime + rivals + toolchain/Z3)
python3 bench/run.py

# Customize warmup/runs or filter to specific benchmarks
python3 bench/run.py --runs 10 --warmup 2 --suite sum_tco,array_push,json_roundtrip

# Skip rivals or toolchain microbenchmarks
python3 bench/run.py --no-rivals --no-toolchain

# Emit machine-readable schema-1 JSON report
python3 bench/run.py --json /tmp/dirt-bench.json
```

## Baseline Results

Measured on Linux `x86_64` with `python3 bench/run.py --runs 5 --warmup 1` using `./bin/dirt`, `clang -O2`, `node`, and `python3`.

### Runtime Benchmarks

| Benchmark | Category | Workload | Compile | Binary Size | Min | p50 | p95 | Parity / Rivals (p50) |
|---|---|---|---:|---:|---:|---:|---:|---|
| `sum_tco` | compute | 25M tail-recursive LCG iterations | 135.6 ms | 17.6 KB | 61.78 ms | **62.83 ms** | 65.10 ms | 2.94x slower vs `C -O2` (21.4 ms) |
| `fib` | compute | recursive `fib(35)` (~29.9M calls) | 127.4 ms | 17.6 KB | 64.25 ms | **68.72 ms** | 80.76 ms | 3.85x slower vs `C -O2` (18.0 ms), **1.39x faster** vs `Node.js` (95.2 ms) |
| `array_push` | collections | 2M `Array::push` + 2M Perceus `Array::set` + sum | 153.7 ms | 22.2 KB | 34.45 ms | **36.03 ms** | 39.88 ms | 4.35x slower vs `C -O2` (8.4 ms), **2.40x faster** vs `Node.js` (86.6 ms), **11.94x faster** vs `Python 3` (430.2 ms) |
| `map_lookup` | collections | 10k `Map<String, U64>` inserts + 500k lookups w/ Arena | 147.6 ms | 22.5 KB | 101.54 ms | **109.05 ms** | 154.37 ms | `sha256:50ced1b57b22` |
| `json_roundtrip` | codec | 50k struct `to_json`/`from_json` w/ O(1) Arena | 176.9 ms | 26.7 KB | 46.47 ms | **61.14 ms** | 76.05 ms | **1.00x** (parity) vs `Node.js` (61.4 ms), **2.87x faster** vs `Python 3` (175.6 ms) |
| `blake3_bench` | crypto | 2.5k x 4 KB BLAKE3 (10 MB) + 500 x 4 KB HMAC-SHA256 (2 MB) | 144.2 ms | 41.3 KB | 199.89 ms | **209.91 ms** | 222.63 ms | `sha256:090303f9a982` |
| `effect_pure` | effects | 25M pure step iterations (baseline) | 118.5 ms | 17.7 KB | 78.11 ms | **80.33 ms** | 92.28 ms | `sha256:06f91bd3b50b` |
| `effect_dispatch` | effects | 25M static `effect`/`provide` dispatch iterations | 225.9 ms | 136.2 KB | 77.65 ms | **81.54 ms** | 86.42 ms | **1.02x** vs `effect_pure` (byte-identical parity) |

### Toolchain & Z3 Verification Microbenchmarks

| Benchmark | Workload | Min | p50 | p95 |
|---|---|---:|---:|---:|
| `dirt_eval` | `dirt eval '1.wrap_add(2).wrap_mul(7)'` | 5.9 ms | **6.6 ms** | 7.7 ms |
| `compile_standalone` | `dirt bench/sum_tco.dirt <tmp.bin>` | 41.6 ms | **44.4 ms** | 171.1 ms |
| `z3_check_cold` | cold `dirt check` (4 Z3 laws, isolated temp DB) | 514.1 ms | **667.8 ms** | 945.8 ms |
| `z3_check_cached` | cached `dirt check` (4 BLAKE3 verdict hits) | 44.1 ms | **47.1 ms** | 50.3 ms |

- **Z3 BLAKE3 verdict cache speedup:** **14.17x** (`667.8 ms` cold -> `47.1 ms` cached).

## Key Takeaways & Signals

1. **Zero-cost static effect dispatch:** `effect_dispatch` runs within **1.02x** of `effect_pure` across 25M iterations with identical output, confirming static `provide` dispatch adds negligible runtime overhead.
2. **Perceus in-place reuse & O(1) Arena:** `array_push` verifies `>= 3,999,990` in-place reuses via `MemStats::reuse_count()` (**2.40x faster than Node.js**, **11.94x faster than Python 3**); `json_roundtrip` verifies zero arena string leaks via `MemStats::str_count()` while matching V8's `JSON.stringify`/`JSON.parse` (`61.1 ms` vs `61.4 ms`) and beating Python's `json` by **2.87x**.
3. **High-ROI optimization opportunities surfaced:**
   - Pure compute (`sum_tco`, `fib`) is ~2.9–3.9x behind `clang -O2`, pointing to C optimization level / inlining flags in `compile_c` as an immediate win.
   - `effect_dispatch` emits a `136.2 KB` binary vs `17.7 KB` for `effect_pure`, highlighting dead-runtime stripping for effect-using standalone binaries.

## Multi-Agent Swarm Benchmark (`bench/agent_swarm.dirt`)

Written 100% in Dirt (compiles via `dirt` into a ~265 KB standalone native ELF binary with zero runtime dependencies). Emulates concurrent coding agents working simultaneously against an **isolated atomic SQLite snapshot** of the real `dirt.db` via Dirt's native `Sys.sqlite_backup` (strips `remotes`, runs in a fresh `/tmp` sandbox, never modifies live `dirt.db`, git history, or `bin/dirt`).

Each writer agent (spawned concurrently via `RealTasks`) executes a realistic Dirt dev loop (`status`, `find`, `grep`, `cat`, `deps`, `callers` → `branch create` → `tee-batch` with pure fns + native laws + `RealEnv` boundary `host_test` → `check` → iterative `patch` → cached `check` → `test --only` → concurrent `merge`), while reader agents hammer read/query verbs concurrently until all writers complete, followed by `dirt branch prune` and full-repo reference probes (`full_compile`, `uncached_check`, `status`).

Telemetry collected per run:
- **Exact per-command kernel accounting** (`Sys.exec_metrics` via Linux `wait4` `rusage`): wall ms, CPU ms, `ru_maxrss`, page faults, and exit/OOM/`SQLITE_BUSY` error flags.
- **Process-tree aggregate RSS & WAL sampler**: true concurrent peak RAM across all worker processes + Z3 + Stage 1/2/3 self-host subprocesses, peak active process count, and peak SQLite WAL size.
- **Hill-climbing scorecard & `--compare` verdict** (native `SwarmReport::to_json` / `from_json`): primary `hillclimb_cost_gb_s = makespan_s * (peak_aggregate_rss_mb / 1024)` plus per-pillar regression gates and hard guardrails (`0` errors, `0` OOMs, `100%` merge success, single-process RSS `< 3500 MB`).

### Hill-Climbing Workflow

```bash
# 1. Compile and freeze the benchmark binary once so the measuring tool stays constant
dirt bench/agent_swarm.dirt /tmp/agent_swarm

# 2. Freeze an isolated, vacuumed fixture DB once (~4s) so every candidate tests the exact same repo state
/tmp/agent_swarm --snapshot-save /tmp/dirt-bench-fixture.db

# 3. Capture the baseline scorecard (profiles: quick | stress | check-only | probes-only)
/tmp/agent_swarm --db /tmp/dirt-bench-fixture.db --profile quick --repeats 3 --json /tmp/base.json

# 4. Evaluate a candidate binary against the frozen fixture & get PROMOTE / REJECT / TIE verdict
/tmp/agent_swarm --db /tmp/dirt-bench-fixture.db --profile quick --repeats 3 \
  --dirt-bin /path/to/candidate/dirt --json /tmp/cand.json --compare /tmp/base.json

# Fast inner loop without merge/promote (~46s)
/tmp/agent_swarm --db /tmp/dirt-bench-fixture.db --profile check-only --writers 2 --readers 1
```
