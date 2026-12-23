# Dirt

> **MVP Hypothesis:** A definition-addressed, agent-first language combining **Bend 2**'s formal verification, **Z3** SMT automation, **Blood**'s static capabilities & mutation gates, and **Unison**'s content-addressed DB storage — targeting lean native & WASM modules (`@export`) that embed directly into existing apps.

See [SPEC.md](SPEC.md) for the full specification, working axioms, and MVP roadmap.

## MVP Goal (Vertical Slice First)

Instead of building a full general-purpose language + self-hosting compiler upfront, Dirt's MVP targets **one real stateful backend component** (e.g. a Plow job/credit state machine `transition(state, event) -> Result<State, TransitionError>`):

1. Store and query definitions as content-addressed ASTs in **SQLite** (`.dirt.db`) with deterministic **`dirt export` / `dirt import`** text round-tripping from M2.
2. Verify `law`s via **50ms falsifier → Z3 auto-prover (1s timeout) → manual `proof` fallback**, plus automatic **mutation gates** (`WeakLaw`) to ensure laws actually catch bugs.
3. Compile to lean **native C & WASM** via `clang` with **`@export`** so existing TypeScript/Rust apps can embed verified Dirt cores immediately.
4. Benchmark coding agents maintaining that component through real requirement changes vs. TypeScript/Rust + tests before investing in post-MVP features (Perceus reuse, Postgres multi-agent sync, `Tasks` concurrency, flight recorder, self-hosting).

## Key Design Decisions

- **Rust-familiar surface syntax** (`fn`, `struct`, `enum`, `match`, `if/else` desugaring to `match`, `?`) + `law`, `proof`, `needs`, `provide`, `error`, `?hole`, `host_test`, `@export`.
- **Zero code comments** (`//`, `/* */` banned); *"why"* rationale lives in commit messages (`snapshots.message`, surfaced via `dirt log` / `dirt cat --why`).
- **Static capabilities (`needs` / `provide`)** + adversarial pure models (`PureDb`, `PureMemFs`) with honest verification labels (`proved(z3)`, `proved(manual)`, `proved_under(PureDb)`).
- **Structured errors & Error Return Traces:** No bare `String` errors; canonical root kinds + reusable error unions + compiler-attached `(def, ver, node, args)` traces with `@secret` redaction.
- **Agent-native CLI:** Linux (`ls`, `cat`, `tee`, `mv`, `rm`, `find`, `tree`), Git (`branch`, `diff`, `log`, `propose`, `merge`), and read-only `sql` verbs with token-efficient **TOON/YAML** output and hidden `BLAKE3` hashes.

## Status

- **All Stages (Stage 0 → Stage 5) + 3-Stage Self-Hosting DB-Native Bootstrap Verified (`cargo test` 19/19 passing, 0 warnings, `cargo build --release` green, GCC ASan+LSan+UBSan green):**
  - **Self-Hosting Compiler & DB-Native CLI ([selfhost/dirtc.dirt](selfhost/dirtc.dirt)):** Escape-aware lexer, semantic checker (return/binary/condition types, `needs`/`provide` capability gates, match exhaustiveness, `ClosedLaw` rejection), live Z3 SMT law prover (`Process.run_z3`), SQLite DB VCS CLI (`init`, protected-`main` `tee`, `ls`, `cat`, `check`, proof-gated `merge`, `build` via parameterized `dlopen("libsqlite3.so.0")`), C99 codegen with `DirtDropFn` RC runtime, and shell-free `fork`/`execlp("clang", ...)` runner. Verified across a **3-stage bootstrap fixpoint** ([tests/stage2_real_selfhost_bootstrap.rs](tests/stage2_real_selfhost_bootstrap.rs)) AND **zero-Rust SQLite dogfooding + ASan/LSan/UBSan** ([tests/stage5_selfhost_checker_z3_db_e2e.rs](tests/stage5_selfhost_checker_z3_db_e2e.rs)): `stage2.c == stage3.c`, `blake3(stage2) == blake3(stage3) == blake3(db_built_dirtc)`.
  - **Unified Typed Core IR & Safe C99 Runtime ([src/core_ir.rs](src/core_ir.rs), [src/prover.rs](src/prover.rs), [src/eval.rs](src/eval.rs), [src/codegen.rs](src/codegen.rs)):** Z3 SMT lowering, reference evaluation, and C99/WASM codegen all consume a single type-directed, width-annotated, shadowing-safe `CoreExpr`. C99 emits eager Perceus RC `dirt_rc_release` + `DirtDropFn` destructors, LIFO `provide`+`?` effect-pointer unwinding, and passes GCC ASan+LSan+UBSan ([tests/stage5_coreir_rc_asan_unwind.rs](tests/stage5_coreir_rc_asan_unwind.rs)).
  - **Stage 0–4:** SQLite DB VCS, protected `main` (`branch` → `propose [--refactor]` → proof-gated `merge`), Linux/Git/read-only SQL CLI, Rust surface syntax (no comments), canonical binary AST (`BLAKE3`, `CODEC_VERSION = 2`), hygienic Z3 auto-prover + `WeakLaw` mutation gate, reference interpreter (`eval`/`trace`, `?` early return, Error Return Traces, `@secret` taint & redaction), C99/WASM `@export`, `host_test` + `Tape`, strict typed `record`/`replay`/`diff-run`, `.dirt.bundle` sync, generics, `Box`/`Array`/`Map`/`Bytes`/`String`, `Tasks.Deterministic`, `Rewrite`, `dirt sync`, `dirt diff --pr`, live `dirt lsp`/`dirt mcp`, and capability-audited `dirt pkg publish`/`install`.
  - **Audited 4 times by GPT-6.3 Astra (High) + GitHub Actions CI ([.github/workflows/ci.yml](.github/workflows/ci.yml)).**

## Identity

- **Name:** **Dirt** (permanent name locked in; `dirtlang.org`, `dirtlang.dev`, `github.com/dirt-lang`).
