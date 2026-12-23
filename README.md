# Dirt

> **100% Self-Hosted, Zero-Rust, Formally Verified, DB-Native Programming Language** (`dirtlang.org`, `dirtlang.dev`, `github.com/simonvanlaak/dirt`)

Dirt combines **Bend 2**'s affine ownership & termination discipline, **Z3** deterministic SMT auto-proving, **Blood**'s static capabilities (`needs`/`provide`), **Unison**'s content-addressed De Bruijn DB storage, and **Zig**'s Error Return Traces into a self-hosted compiler written entirely in Dirt ([src/dirt.dirt](src/dirt.dirt)) — compiling to lean native ELF binaries and WASM32 (`@export`) modules with **zero Rust required**.

See [SPEC.md](SPEC.md) for the complete language & database specification.

## Quick Start (Zero Rust!)

Prerequisites: `clang`, `lld`, `z3`, `libsqlite3.so.0` (optional: `libpq.so.5` for Postgres backends, `gcc` for ASan/UBSan).

```bash
# 1. Bootstrap bin/dirt from bootstrap/dirt.c -> compiles src/dirt.dirt (proving all 6 compiler laws via Z3)
make bootstrap

# 2. Verify 3-stage bit-for-bit fixpoint (bootstrap/dirt.c == stage2.c == stage3.c, identical ELF hashes)
make verify-fixpoint

# 3. Run the 143-case self-hosted test suite (written in Dirt itself: tests/suite.dirt)
./bin/dirt test tests/suite.dirt

# 4. Self-promote bootstrap/dirt.c directly via Dirt CLI (no Makefile needed!)
./bin/dirt promote

# 5. Run GCC AddressSanitizer + LeakSanitizer + UndefinedBehaviorSanitizer (0 errors, 0 leaks)
make asan

# 6. Initialize local Dirt VCS database (dirt.db) with auto-mirror to GitHub on `dirt merge`
make db-init

# Or run the entire verification gate at once:
make all
```

## Dirt-VCS-First Workflow (Built-in CI Gate + Automatic Git Backup)

Dirt uses its own content-addressed SQLite (or Postgres `postgres://...`) VCS as the primary CI gate:

1. `main` is structurally protected (`ProtectedBranch`).
2. Agents fork `main` (`dirt branch create dirt.db feat`) and edit via `tee-batch`/`import`/`tee` (with `--msg "<why>"` rationale) or semantic `mv`.
3. `dirt propose dirt.db feat [--refactor]` opens a YAML-safe proposal (`p1`); `dirt diff` highlights `law_changed`.
4. `dirt merge dirt.db p1` runs 3-way per-definition merge (`MergeConflict` on concurrent edits to the same def), `--refactor` law-invariance checks, full type/affine/termination/capability checks, and Z3 proofs (`UnverifiedMerge` blocks unverified code).
5. Once `main` is verified & merged, if a Git mirror is configured (`dirt mirror dirt.db src/dirt.dirt origin main`), `dirt merge` exports `main` (plus `.dirt.why` rationale sidecar), commits under a file lock, and pushes `origin/main` (use `--no-push` for offline merges).

## Architecture & Repo Layout

- **[src/dirt.dirt](src/dirt.dirt)** — The entire Dirt compiler, type/affine/termination/capability checker, deterministic Z3 SMT prover, `Tape` property falsifier + ShortLex shrinker, multi-operator `WeakLaw` mutation gate, BLAKE3-256 De Bruijn canonical codec (`CODEC_VERSION = 1`), C99/WASM32 backend (with `goto _tco;` tail-call loops, atomic RC, Perceus in-place reuse, and Error Return Traces), SQLite/Postgres DB VCS CLI, Flight Recorder (`record`/`replay`/`diff-run`), canonical formatter (`dirt fmt`), capability-audited package CLI (`dirt pkg`), native MCP server (`dirt mcp`), and stdio LSP server (`dirt lsp`).
- **[bootstrap/dirt.c](bootstrap/dirt.c)** — Deterministic, bit-identical C99 bootstrap seed generated directly by `src/dirt.dirt` compiling itself (`./bin/dirt promote` / `make verify-fixpoint`).
- **[tests/suite.dirt](tests/suite.dirt)** — 143-case end-to-end functional & adversarial soundness suite written in Dirt and executed by `./bin/dirt test tests/suite.dirt`.
- **[Makefile](Makefile)** — Thin wrapper for bootstrap, 3-stage fixpoint check, test suite, ASan+LSan+UBSan gate, and `make db-init`.

## What the Self-Hosted Compiler Enforces & Supports

- **Zero code comments & rich diagnostics:** `//` and `/* */` are lex-time errors (`CommentsForbidden`); rationale lives in `rationale`/`snapshots` (`--msg`, `cat --why`, `.dirt.why` sidecar). Every diagnostic reports `at <line>:<col>` spans and `hint:` guidance.
- **Strict soundness (all adversarial probes verified in `tests/suite.dirt`):**
  - Strictly distinct integer widths (`U8`, `U32`, `U64`, `I64`, `Nat`) with polymorphic `IntLit` and explicit `.to_u8()`/`.to_u32()`/`.to_u64()`/`.to_i64()`/`.to_nat()` lowered identically in C99 and Z3.
  - Bare `+` restricted to `Nat`; fixed-width arithmetic is explicit (`wrap_*`, `sat_*`, `checked_* -> Option<T>`).
  - Function call argument type & arity checking, `if`/`match` branch type checking, and exhaustive `match` (`NonExhaustiveMatch`).
  - Control-flow-aware affine analysis (`AffineMoveError`, `max` across `if`/`else` and `match` arms, shadowing-aware).
  - Termination checking requiring nonzero guards (`$nonzero:<p0>`) on unsigned `sat_sub(k >= 1)` recursion, ADT structural subterm descent, and a call-graph mutual-recursion ban (`MutualRecursionForbidden`). Explicit `needs { Diverge }` enables unbounded `while` loops strictly outside pure fns/laws/proofs.
  - Honest verification: deterministic Z3 `rlimit=500000` (with concrete `(get-model)` counterexamples on `sat`), `proved(z3)` vs `proved_under(<Layer>)` vs `proved(refl)` labels, high-rlimit manual proofs (`rlimit=2000000`) rejecting false/circular/hole/extern proofs (`ProofUnverified`, `CircularProof`), multi-operator `WeakLaw` mutation gate, and `Tape`-driven property falsifier + ShortLex shrinking (`dirt falsify` / `dirt test --replay <seed>`).
  - `@budget(N)` static AST token budgets (`BudgetExceeded`), `@secret` taint & `<REDACTED>` trace redaction, typed holes (`?name` -> `HoleGoal`, `HoleInLaw`), canonical error roots (`UnknownErrorRoot`), `Result<T, String>` ban (`StringErrorForbidden`), `F64.eq_bits` (`FloatEqInLaw`), `DroppedResult` ban, and casing lint (`NamingViolation`).
- **Frozen BLAKE3-256 De Bruijn Canonical Codec (`CODEC_VERSION = 1`):**
  - Pure C11 BLAKE3-256 verified against RFC golden vectors (`""`, `"abc"`, multi-chunk >1024B).
  - Alpha-equivalent functions share identical 64-hex BLAKE3 hashes; `if/else` desugars to `(Match ...)` in `dirt dump --ast` / `--norm`; `dirt mv` rewrites declaration & callers while preserving canonical hashes.
- **Lean Runtime, Concurrency, Flight Recorder & Backend Stdlib:**
  - Atomic C11 `<stdatomic.h>` RC + Perceus in-place reuse (verified `>= 5000` reuses on 5000 pushes via `MemStats::reuse_count()`), O(1) open-addressing `DirtMap`, O(1) cached `dirt_str_len`/`byte_at`, UTF-8 validation & codepoint-safe `.slice()`, `StrBuf`, total `get_opt_u64`/`get_opt_str -> Option<T>`, `Box<T>`, generic structs, `for` folds, and `goto _tco;` O(1)-stack tail calls.
  - Four-layer OS/SQLite read-only enforcement (`SQLITE_OPEN_READONLY`, `PRAGMA query_only = ON`, `sqlite3_stmt_readonly`, single-statement tail check) blocking CTE `WITH ... DELETE` attacks on both CLI `dirt sql` and MCP `dirt_sql`.
  - Host `extern layer` stdlib: `RealFs`, `RealProcess`, `RealSqlite`, `RealPg` (`dlopen("libpq.so.5")`), `RealEnv`, `RealCrypto` (`blake3`, `sha256`, `hmac_sha256`, `random_u64`), `RealHttp` (POSIX TCP client & server), `RealClock`, `RealTasks` (POSIX pthreads + channels), `RealArgs`, `RealIo`.
  - Flight Recorder (`dirt record`, `dirt replay`, `dirt diff-run`), BLAKE3-signed bundles (`dirt bundle`, `dirt pull`, `dirt pkg audit`, `dirt pkg install`), canonical formatter (`dirt fmt [--check]`), `dirt mcp <db>`, and `dirt lsp <db>`.
