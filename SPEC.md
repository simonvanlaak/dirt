# Dirt Language & Database Specification (Stages 0–4)

> **Name:** `dirt` (`dirtlang.org`, `dirtlang.dev`, `github.com/dirt-lang`)  
> **Trajectory:** Stage 0 *(Done)* proved the DB-native + Z3 + mutation-gate + lean C/WASM thesis on finite-state logic. Stage 1 adds a unified typed Core IR, generics/collections, and an RC runtime to **partially self-host** Dirt's pure compiler core in Dirt; Stage 2 reaches **full zero-Rust self-hosting** + `Tasks` concurrency; Stages 3–4 scale to inductive proofs, Perceus reuse, multi-agent Postgres sync, and v1.0.

---

## Inspirations & Reuse Map (Don't Reinvent Solved Wheels)

| Source | What Dirt Reuses / Adapts Directly | Deferred / Left Out for MVP |
|---|---|---|
| **Bend 2** (`HigherOrderCO/bend`, ~5.7k LOC core) | Minimal dependent-type kernel (`bend.ts` + `bendtt.lean` theory: `Pi`, `Eq`, `{==}`, `Rewrite`, ADTs), structural termination on first shrinking arg (`safe.ts`), affine `+`/`-` ownership & proof erasure, strict external DAG, `?hole` goals | Bundled GPU/NVRTC runtime, JS web backend, `IO(T)` service-record plumbing, self-hosting |
| **Blood** (`anomalyco/blood`, MIT) | Rust-familiar surface syntax, static compile-time capabilities (`needs` / `provide` + adversarial pure models), definition-addressed incremental verdict caching, `std.Tape` + ShortLex shrinking, mutation gates (`verify.breaks`), `Spec.refine` conformance, `@export`, lean native/WASM codegen, compiler-checked `guide` | Explicit `mut` / borrow checker, 3.6M-LOC monorepo, `fails` side-channel, elaborate `@budget` counters |
| **Z3 / Verus** | Stateless SMT auto-proving for everyday backend `law`s (state machines, arithmetic, bounds, enums) with strict 1s timeout + concrete counterexamples | Unbounded SMT timeouts without manual `proof` fallback |
| **Unison** | Content-addressed AST storage in SQLite, immutable `defs` + mutable branch pointers, O(1) zero-reproof renames (`mv`), De Bruijn canonicalization, update propagation, deterministic text round-trip (`export`/`import`) | Mutual-recursion cycle hashes (eliminated by strict external DAG), Postgres multi-agent server (deferred) |
| **Lean 4 / Koka** | Simple correct RC/affine C runtime first; Perceus in-place reuse deferred until post-MVP profiling | Tracing GC, resumable algebraic effect continuations |
| **Zig** | Automatic compiler-maintained **Error Return Traces** attached on `?` (`def`, `ver`, `node`, compact `args`, `@secret` redaction) | Manual memory management / `unsafe` pointers |

---

## 0. Axioms (Working Hypotheses)

Treat these as strong engineering hypotheses to validate during the Plow MVP experiment:

- **A1. Agent-Authored, Human-Directed:** Humans state goals; agents write and maintain code, `law`s, and `proof`s. Never sacrifice machine-checkability, determinism, or token economy for legacy human editors or text-file habits.
- **A2. Prove It or Fence It — Zero Unverified Code Comments:** Behavioral guarantees live in types, `needs`, error types, and `law`s—never `//` comments or pure unit-test suites. Runtime `host_test`s live strictly at the unprovable OS/FFI edge. Human/agent *"why"* rationale lives in `snapshots.message` (visible to agents via `dirt log <def>` / `cat --why`).
- **A3. One Canonical Core:** One canonical AST, one casing per kind, one output format. Ergonomic syntax sugar (like `if / else`) desugars immediately to canonical Core AST (`Match`).
- **A4. Explicit Over Implicit:** No hidden state, no hidden I/O (`needs { ... }`), no silent arithmetic traps, no stringly-typed errors (`Result<T, E>` grounded in canonical root kinds).
- **A5. Token Economy & Low Entropy:** Optimize CLI outputs, traces, and identifiers for LLM tokens and exact transcription (TOON/YAML, hidden hashes, small 64-bit integers).
- **A6. Code Is Structured Data in a DB (With Cheap Text Escape Hatch):** Content-addressed ASTs in SQLite, strict external DAG, transactional snapshots, and deterministic `dirt export`/`import` text round-tripping from M2.
- **A7. Zero-Cost Verification, Lean Runtime:** Proofs, `law`s, and `Ok`-path traces vanish at runtime; lean C/WASM codegen via `clang` with `@export` for embedding into existing apps.
- **A8. Small, Sound Core First:** Keep the Stage 0 Rust compiler small and sound; defer self-hosting until Dirt earns it on real apps.
- **A9. Sub-Second Feedback:** Hash-cached incremental verification (Z3 1s timeout + cached `verdicts`) and fast native/WASM builds.
- **A10. Code Is Complexity Management:** Local reasoning, strict DAGs, explicit dependency cones, and `dirt find --complex` metrics (before deciding whether hard AST caps are needed).
- **A11. Optimize for Changeability:** O(1) renames, automatic update propagation, instant blast-radius queries, proof-irrelevant caller hashes, loud `law_changed` diffs (no bureaucratic lock by default), and side-by-side `diff-run`.

---

## 1. Primitives & Safety Defaults

| Type | Semantics |
|---|---|
| `Bool`, `Unit` | Standard boolean and `()` unit type |
| `U8`, `U32`, `U64`, `I64` | Fixed-width integers; **no silent traps** — arithmetic is explicit (`checked_add -> Option<T>`, `wrap_add -> T`, `sat_add -> T`) so pure code cannot crash |
| `Nat` | Unbounded natural number for induction and proofs (`+` works directly) |
| `F64` | IEEE 754 float; excluded from propositional `==` in `law`s (use `F64.eq_bits`) |
| `String` | Immutable, **guaranteed valid UTF-8** byte slice |
| `Bytes`, `Array<T>` | Contiguous flat buffers |
| `Option<T>`, `Result<T, E>` | Standard algebraic enums; `E` must satisfy `Error` |

---

## 2. Canonical Surface Syntax (Rust-Style)

- **Grammar-enforced casing:** `PascalCase` (types, structs, enums, variants, effects, layers, errors, namespaces), `snake_case` (fn, law, proof, host_test, vars, fields), `SCREAMING_SNAKE_CASE` (constants), `_prefix` (ignored bindings).
- **Zero comments in code:** `//` and `/* */` are syntax errors inside `defs`. Rationale lives in `snapshots.message` (queried via `dirt log <def>` / `dirt cat --why <def>`).
- **Control flow:** `match` (flat 1-level patterns in Stage 0: `Ctor { a, b }`, literals `0`/`true`, `_`) plus `if cond { a } else { b }` sugar that desugars directly to `Match(cond, ...)` in the Core AST.

### Example: Pure State Machine + Hybrid Z3 Law + Errors
```rust
enum JobState { Pending, Running { attempt: U32 }, Done, Cancelled }
enum JobEvent { Start, Complete, Retry, Cancel }

error InvalidTransition : Conflict {
    from: JobState,
    event: JobEvent,
}

@export
fn transition(state: JobState, event: JobEvent) -> Result<JobState, InvalidTransition> {
    match state {
        JobState::Done => Result::Err(InvalidTransition { from: JobState::Done, event }),
        JobState::Cancelled => Result::Err(InvalidTransition { from: JobState::Cancelled, event }),
        JobState::Pending => match event {
            JobEvent::Start => Result::Ok(JobState::Running { attempt: 1 }),
            JobEvent::Cancel => Result::Ok(JobState::Cancelled),
            _ => Result::Err(InvalidTransition { from: JobState::Pending, event }),
        },
        JobState::Running { attempt } => match event {
            JobEvent::Complete => Result::Ok(JobState::Done),
            JobEvent::Cancel => Result::Ok(JobState::Cancelled),
            _ => Result::Err(InvalidTransition { from: JobState::Running { attempt }, event }),
        },
    }
}

law done_is_terminal(event: JobEvent) -> {
    match transition(JobState::Done, event) {
        Result::Err(_) => true,
        Result::Ok(_) => false,
    } == true
}
```
- **Hybrid Verification Pipeline:** `law` runs **50ms falsifier → Z3 auto-prover (1s timeout) → manual `proof` fallback** (paired 1-to-1 by `(name, kind)`).
- **Automatic Mutation Gate:** Dirt mutates `fn` (e.g., flipping a branch or returning a constant) and verifies at least one `law` breaks; surviving mutants report `WeakLaw`.
- **Honest Verification Labels:** `proved(z3)` / `proved(manual)` for unconditional pure proofs vs. `proved_under(PureDb)` for model-dependent effect proofs.

### Static Capabilities & Adversarial Pure Models (`effect`, `layer`, `needs`, `provide`)
- Static compile-time wiring (`needs { Fs, Clock }` / `provide { layer_val }`), separating static implementation selection from runtime layer state values.
- Pure stdlib models (`PureDb`, `PureNet`, `Tasks.Deterministic`) explicitly model real backend failure modes (serialization conflicts, ambiguous timeouts, interleavings).
- `extern layer` is strictly fenced to host adapters (`RealFs`, `RealClock`), never imported by pure `defs` or `proof`s.

### Structured Errors & Automatic Return Traces
- Canonical stdlib root kinds: `NotFound`, `AlreadyExists`, `InvalidInput`, `PermissionDenied`, `Unauthenticated`, `Conflict`, `Exhausted`, `Timeout`, `Unavailable`, `IoFailed`, `Corrupted`.
- Bare `String` errors are forbidden (`Result<T, String>` is a compile error).
- Every `?` / `.ctx(...)` attaches `(def, ver, node, args)` on the `Err` path only (with `@secret` redaction), excluded from semantic equality and proofs.

---

## 3. Core AST & Soundness Contract (Minimal Dependent Core)

```text
Expr (diagnostic u32 node_id excluded from canonical hash):
  1. Var(de_bruijn_idx)                 -- local binder index
  2. SelfRef                            -- local self-reference (enables List<T>, len inside strict external DAG)
  3. Ref(def_hash)                      -- external acyclic reference
  4. Lit(Bool | U64 | I64 | Nat | Str)  -- primitive literal
  5. Type(u32 level)                    -- predicative universe hierarchy (never Type : Type; levels inferred)
  6. Pi(qty, dom, effects, cod)         -- dependent function type (qty: 0 | 1 | +)
  7. Lam(qty, dom, body)                -- function abstraction
  8. App(fn, arg)                       -- application
  9. Eq(ty, lhs, rhs)                   -- propositional equality { lhs == rhs }
 10. Refl                               -- {==} definitional equality witness
 11. Rewrite(eq_proof, motive, body)    -- equality elimination / rewriting for induction proofs
 12. Match(scrutinee, motive, arms)     -- exhaustive 1-level dependent match
 13. Ctor(type_hash, tag, fields)       -- struct/enum construction
 14. Provide(layer_hash, state, body)   -- static capability + runtime layer state
 15. Hole(name)                         -- typed hole ?name (compile-time goal; never proves a theorem)
```

### Soundness & Hashing Rules (Blocking for M2/M3)
1. **Kernel soundness:** Predicative universes (`Type_i : Type_{i+1}`, never `Type : Type`), strict positivity for inductive types, exhaustive elimination, structural descent on genuine subterms (no unrestricted recursion through higher-order args), and `?hole` / `extern layer` can never inhabit a `law`.
2. **Normative canonical binary codec (~120 LOC):** Fixed version byte, stable AST tags, unsigned LEB128 ints, length-prefixed UTF-8 strings, De Bruijn indices, **excluding** display names and diagnostic `node_id`s. Effects and error unions sort by **resolved `def_hash`** (not display name) to preserve rename invariance.
3. **Proof vs. theorem identity:** `verdicts` keys on `(law_hash, proof_hash, checker_version)` (not `proof_hash` alone); circular theorem dependencies (a proof invoking its own unproved `law`) are rejected.
4. **Update propagation & aliasing:** Store binding provenance (source binding name alongside `def_hash` in non-hashed metadata) so `dirt tee A --propagate` rewrites callers of `A` without ambiguously rewriting callers of an alias `B` that happened to share `A`'s old hash.

---

## 4. Database Schema (SQLite MVP, Postgres-Ready)

```sql
CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);

CREATE TABLE defs (
    seq_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    hash        BLOB NOT NULL UNIQUE,          -- 32-byte BLAKE3 of (codec_ver || kind || canonical_ast || type_sig)
    kind        TEXT NOT NULL CHECK (kind IN (
                    'fn', 'struct', 'enum', 'error', 'effect',
                    'layer', 'law', 'proof', 'host_test'
                )),
    ast         BLOB NOT NULL,                 -- canonical binary AST
    type_sig    TEXT NOT NULL,
    effects     TEXT NOT NULL DEFAULT '',      -- sorted by resolved hash
    errors      TEXT NOT NULL DEFAULT '',      -- sorted by resolved hash
    created_at  INTEGER NOT NULL
);

CREATE TABLE def_deps (
    def_hash    BLOB NOT NULL REFERENCES defs(hash),
    dep_hash    BLOB NOT NULL REFERENCES defs(hash),
    PRIMARY KEY (def_hash, dep_hash)
);

CREATE TABLE snapshots (
    seq_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    hash        BLOB NOT NULL UNIQUE,
    parent_a    BLOB REFERENCES snapshots(hash),
    parent_b    BLOB REFERENCES snapshots(hash),
    author      TEXT NOT NULL,
    message     TEXT NOT NULL DEFAULT '',      -- "why" rationale (surfaced via `dirt log` / `cat --why`)
    created_at  INTEGER NOT NULL
);

CREATE TABLE snapshot_bindings (
    snapshot_hash BLOB NOT NULL REFERENCES snapshots(hash),
    name          TEXT NOT NULL,
    kind          TEXT NOT NULL,               -- lets `law X` and `proof X` share the same name
    version       INTEGER NOT NULL,
    def_hash      BLOB NOT NULL REFERENCES defs(hash),
    PRIMARY KEY (snapshot_hash, name, kind)
);

CREATE TABLE branches (
    name          TEXT PRIMARY KEY,
    snapshot_hash BLOB NOT NULL REFERENCES snapshots(hash)
);

CREATE TABLE verdicts (
    law_hash        BLOB NOT NULL REFERENCES defs(hash),
    proof_hash      BLOB NOT NULL,             -- empty BLOB when proved by Z3
    checker_version TEXT NOT NULL,
    kind            TEXT NOT NULL CHECK (kind IN ('type', 'proof', 'mutation', 'host_test')),
    prover          TEXT NOT NULL DEFAULT '',  -- 'z3' | 'manual' | ''
    status          TEXT NOT NULL CHECK (status IN ('pass', 'fail', 'timeout')),
    detail          TEXT NOT NULL DEFAULT '',
    checked_at      INTEGER NOT NULL,
    PRIMARY KEY (law_hash, proof_hash, checker_version, kind)
);

CREATE TABLE proposals (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    target_branch TEXT NOT NULL REFERENCES branches(name),
    base_snapshot BLOB NOT NULL REFERENCES snapshots(hash),
    head_snapshot BLOB NOT NULL REFERENCES snapshots(hash),
    status        TEXT NOT NULL CHECK (status IN ('open', 'checking', 'merged', 'rejected')),
    created_at    INTEGER NOT NULL
);
```
- **Transactional commits:** Every snapshot update runs inside a SQLite transaction with expected-head compare-and-swap (`WHERE snapshot_hash = ?expected`).
- **Read-only `dirt sql`:** Opens a read-only connection so agents cannot bypass invariants via raw SQL writes.
- **YAML-safe IDs:** Format snapshot/proposal IDs as `s12` / `p12` (never unquoted `#12` in YAML values, which YAML parses as a comment).

---

## 5. CLI & Output Formats (TOON + YAML, No JSON)

- **DB & Navigation:** `dirt init`, `dirt ls [prefix]`, `dirt cat <Name[@vN]> [--kind K] [--why] [--hash]`, `dirt tee <Name>`, `dirt mv <Old> <New>`, `dirt rm <Name>`, `dirt find [--kind K] [--needs E] [--dup] [--complex] [--unproved]`, `dirt tree <Name> [--reverse]`, `dirt sql "<ro-query>"`.
- **VCS & Proposals:** `dirt branch`, `dirt diff <a> <b>` (highlights `law_changed`), `dirt log [Name|Branch]`, `dirt propose --to main [--refactor]`, `dirt merge <pN>`. Direct `tee`/`mv`/`rm` edits to `main` are rejected (`BranchProtected`); agents always work on branches and land via `propose` → `merge`.
- **Deterministic Text Mirror & Bundles:**
  - `dirt export --branch <name> --out <dir>` / `dirt import <dir>` (moved forward to **M2** — canonical `.dirt` files with kind-aware naming + manifest so `.dirt.db` never locks you in).
  - `dirt bundle <branch> -o <file>.dirt.bundle` / `dirt pull <url-or-path>` (M5).
- **Verify, Run & Embed:** `dirt check`, `dirt test`, `dirt eval`, `dirt dump [--ast|--norm|--c]`, `dirt build <entry> --target cpu|wasm`, `dirt replay` / `dirt diff-run` (M5), `dirt guide` (compiler-generated tables + concise 1-line rules + CI-verified examples).

---

## 6. Multi-Stage Implementation Roadmap (Stage 0 → Stage 4)

### Stage 0 — MVP Vertical Slice *(Done)*
Prove the core DB-native + Z3 + mutation-gate + lean WASM thesis on finite-state backend logic.
- **M1:** SQLite DB, transactional CAS snapshots, protected `main` (`branch` → `propose [--refactor]` → proof-gated `merge` with LCA 3-way merge), read-only `dirt sql`, Linux/Git CLI, TOON/YAML output, prose-free `dirt guide`.
- **M2:** Rust-style parser (`if/else` → `Match`, strict casing, zero comments), `SelfRef` + De Bruijn canonical binary codec (`BLAKE3`), `def_deps` DAG, fixed-point update propagation, `dirt dump [--ast|--norm|--c]`, `dirt tree`, deterministic `export`/`import`.
- **M3:** Typechecker + static capability gates (`effect`/`layer`/`needs`/`provide`), hygienic Z3 SMT auto-prover (1s timeout, `proved(z3)` / `proved_under(Layer)` / `proved(manual)`), cached `verdicts`, automatic `WeakLaw` mutation gate, `must_fail` soundness suite.
- **M4:** Reference interpreter (`eval`/`trace` with `?` early return, Error Return Traces, concrete `U8`/`U32`/`U64` arithmetic, `@secret` taint propagation & redaction), lean C99/WASM `@export` codegen (`clang`), Plow state-machine A/B benchmark.
- **M5 (Stage 0 subset):** Atomic batch `tee --ns`, wildcard `cat Ns.*`, `host_test` + `Tape` PRNG (`dirt test --replay`), strict typed flight recorder (`record`/`replay`/`diff-run`), and content-verified `.dirt.bundle` sync (`bundle`/`pull`).
- **Exit gate *(Passed)*:** 11/11 integration suites green, 0 compiler warnings, all 20 adversarial audit findings (two GPT-6.3 Astra High audits) fixed and regression-tested.

---

### Stage 1 — Typed Core IR, Collections & Partial Self-Hosting *(Next — Dogfooding Dirt on Dirt)*
Eliminate Stage 0's multi-walker drift and add the minimum language/runtime features needed to write Dirt's own pure compiler core in Dirt.
- **1.1 Unified Typed & Resolved Core IR:** `check` elaborates into one resolved, width-annotated Core IR consumed directly by canonical hashing, Z3 lowering, interpreter, and C/WASM codegen (single source of truth). Modularize `db.rs` into `vcs`, `propagate`, `replay`, and `bundle`.
- **1.2 Generics, Recursive Types & Core Collections:** User-defined generics (`fn`, `struct`, `enum`), `Box<T>` (recursive ASTs), `Array<T>`, `Map<K, V>`, `Bytes`, `String` ops (`len`, `slice`, `concat`, UTF-8 char iteration), full arithmetic (`*`, `/`, `%`, bitwise, signed `I64` methods, `F64.eq_bits`), and typed S-expr/C builders.
- **1.3 Simple RC Heap Runtime & Full C/WASM Parity:** Correct reference-counted C99 runtime (zero GC pauses), full C/WASM emission for recursion, `Option`/`Result`, `?` Error Return Traces, `provide`/static layer dispatch, and rich `@export` wire serialization.
- **1.4 Partial Self-Hosting (Pure Compiler Brain in Dirt):** Implement Dirt's pure compiler core (lexer, parser, canonical binary encoder, typechecker, Z3 emitter, C codegen) inside `.dirt.db`, compiled to native C and linked into a thin ~300-line Rust/C host shim (CLI args, SQLite, spawning `z3`/`clang`). Prove compiler invariants as Dirt `law`s (canonical hash determinism, alpha-equivalence, codec round-trip).
- **Exit gate:** The Dirt-in-Dirt compiler passes the entire Stage 0 + Stage 1 `must_fail` soundness suite and compiles itself to identical C output (`stage1(stage1) == stage1`).

---

### Stage 2 — Host I/O (`extern layer`), Concurrency & Full Self-Hosting *(Zero Rust)*
Replace the Rust bootstrap shim completely and make Dirt capable of running standalone backend services.
- **2.1 Fenced `extern layer` FFI:** Safe host adapters (`RealFs`, `RealEnv`, `RealClock`, `RealProcess`, `RealSqlite`), strictly forbidden inside pure `defs`/`laws`/`proofs`, each paired with an adversarial pure stdlib model (`PureMemFs`, `PureClock`, `PureDb`).
- **2.2 Full Self-Hosting:** Replace the Stage 1 Rust host shim with Dirt + `extern layer`. `dirt` builds `dirt` directly from `.dirt.db` into a standalone native binary with zero Rust dependency.
- **2.3 Structured Concurrency (`Tasks`):** Scoped task nurseries, cancellation, channels, and `Tasks.Deterministic` (deterministic interleaving simulator driven by `std.Tape` for reproducible concurrency testing + `record`/`replay`).
- **2.4 Network & Backend Stdlib:** `extern layer` HTTP server/client, Postgres driver, TLS/crypto, and edge wire codecs (JSON/HTTP strictly at the I/O edge; CLI remains TOON/YAML).
- **Exit gate:** Zero-Rust 2-stage bootstrap (`dirt_n` compiles `dirt_{n+1}` with identical binary hash), plus a verified concurrent HTTP + DB service tested under `Tasks.Deterministic` + `record`/`replay`.

---

### Stage 3 — Inductive Proofs, Performance & Multi-Agent Scale
Scale verification to recursive data structures, optimize runtime performance, and support many agents working concurrently across machines.
- **3.1 Inductive Verification (`Rewrite` & Recursive Proofs):** Full `Rewrite` equality elimination, structural induction over recursive ADTs (`List<T>`, `Array<T>`, ASTs), and Z3 `define-fun-rec` + fuel hints.
- **3.2 Perceus In-Place Reuse & `@budget`:** Compile-time affine/RC reuse optimization (zero-allocation in-place updates when refcount == 1) and static `@budget` complexity/step annotations.
- **3.3 Multi-Agent DB & Live Tooling:** Postgres-backed multi-agent Dirt server (branch-per-agent, atomic CAS proposals, shared cross-machine `verdicts` cache), GitHub PR integration for `.dirt.bundle` + `law_changed` summaries, and a thin LSP/MCP server.
- **Exit gate:** Multi-agent concurrent `propose`/`merge` stress test on Postgres, measurable Perceus allocation reduction on the self-hosted compiler, and inductive proofs over Dirt's own canonical encoder.

---

### Stage 4 — Ecosystem, Hardening & v1.0 Freeze
Lock the binary format and ship a stable, reproducible v1.0.
- **4.1 Frozen Canonical Codec v1:** Freeze `CODEC_VERSION = 1` with backward-compatibility guarantees, cross-platform golden hash vectors, and reproducible builds.
- **4.2 Capability-Audited Package Registry:** Content-addressed dependencies by `BLAKE3` hash (no name squatting), mandatory `needs` capability manifests on every package, and signed `.dirt.bundle` distribution.
- **4.3 Final Permanent Name & v1.0 Release:** Replace working title `dirt`, publish standalone binaries, CI-verified `dirt guide`, and public agent-productivity benchmarks.
