# Dirt

> **A programming language optimized for agentic coding** that stores code as queryable data, enforces explicit contracts and structural budgets, and verifies behavior through formal proofs.

100% self-hosted in Dirt — zero Rust, zero Makefile, zero tracked bootstrap C in git. Prebuilt Linux x86_64 binaries and auditable C99 bootstrap seeds ship via [GitHub Releases](https://github.com/simonvanlaak/dirt/releases).

## Axioms

From [AGENTS.md](AGENTS.md):

1. **Syntax, tooling, and diagnostics optimize for agent priors and established conventions, not human ergonomics.**
2. **Code is canonical, queryable structure, not text files.**
3. **Trust comes from compact, exhaustive proofs, not example tests.**
4. **All effects and capabilities are explicit in contracts; ambient authority is forbidden.**
5. **Structural and dependency budgets are compile errors, not conventions.**
6. **Contract-preserving changes land autonomously; boundary and capability shifts require human approval.**
7. **Builds and verdicts are pure functions of declared inputs and toolchains, never host state.**
8. **The toolchain is self-hosted and minimal, emitting standalone artifacts without a heavy runtime.**

## Quick Start

### Install Prebuilt Binary (Linux x86_64)

```bash
curl -fsSL https://raw.githubusercontent.com/simonvanlaak/dirt/main/install.sh | sh
dirt --version          # Verify installation
dirt guide              # Compiler-checked language & CLI reference
dirt skill              # Compact (<4KB) agent skill & EBNF grammar
dirt skill --install    # Install global SKILL.md (~/.agents/skills/dirt/SKILL.md)
# Or install the Agent Skill directly from GitHub:
npx skills add simonvanlaak/dirt
```

*(Downloads the latest prebuilt binary from [GitHub Releases](https://github.com/simonvanlaak/dirt/releases), verifies its `SHA256SUMS` digest, and installs to `~/.local/bin/dirt` or `$DIRT_INSTALL_DIR`. Zero external SMT solver — formal verification runs 100% natively in Dirt. Core prerequisites: `libsqlite3` (for `dirt.db`) and `clang` (optional for `dirt build --direct` / `dirt build-wasm --direct`). Optional feature dependencies: `git` (GitHub mirror push & git-repo bags), `libssl`/`libcrypto` (HTTPS & RS256 Crypto), `libpq` (Postgres), `libz` (Archive).)*

### Run the Verified Examples

```bash
dirt example/ledger/ledger.dirt /tmp/ledger.bin && /tmp/ledger.bin
dirt example/http_ws/http_ws.dirt /tmp/http_ws.bin && /tmp/http_ws.bin
dirt example/db_service/db_service.dirt /tmp/db_service.bin && /tmp/db_service.bin
dirt example/queue_worker/queue_worker.dirt /tmp/queue_worker.bin && /tmp/queue_worker.bin
```

See [example/README.md](example/README.md) for all 5 examples (Double-Entry Ledger, HTTP/WS Router, Multi-Tenant DB Service, Queue & Cron Worker, and Standalone WASM32 Token Bucket).

### DB-First Workflow & Auto-SemVer

Code lives in SQLite (`dirt.db`) — `.dirt` mirror files are hidden locally (via git sparse-checkout) and generated ephemerally in `/tmp` only during `dirt push` / `dirt merge`:

```bash
dirt init                              # Initialize dirt.db (seeds version 0.1.0)
dirt branch create feat                # Create an isolated branch from main
export DIRT_BRANCH=feat                # Isolate parallel agents cleanly
dirt tee - --msg "add Math.clamp" <<'EOF'
fn Math.clamp(x: U64, hi: U64) -> U64 { if x > hi { hi } else { x } }
law Math.clamp_bounded(x: U64, hi: U64) -> { Math.clamp(x, hi) <= hi }
EOF
dirt patch Math.clamp - --msg "tweak"  # Surgical hunk patch (+50ms pre-check)
dirt check --strict                    # Z3 formal proofs + toolchain & mirror guard
dirt check src/ --budgets              # Hardcoded Axiom 5 structural & dependency budgets
dirt test --only selftest_my_fn        # Targeted host_test (def_deps slice)
dirt merge                             # 3-way merge + proof/test/budget gate + auto-SemVer bump + git push
dirt version derive                    # Deterministically regenerate M.x.y from dirt.db snapshots
dirt version log                       # Inspect replayable SemVer history (manual M via `dirt version set`)
```

## Capabilities

- **Formal Verification & Types (100% Native, Zero Z3):** Built-in self-hosted QF_LIA + Boolean prover, polynomial ring & inductive manual `proof` kernel, native counterexample finder, refinement types (`type Port = U64 where self >= 1`), exhaustive enum/option/result matching, structural & `sat_sub` termination checking, array-length reasoning, and `WeakLaw` mutation gating.
- **Explicit Capabilities (`needs` / `provide`):** Static effect tracking with swappable real & deterministic in-memory test layers (`Fs`/`ScopedFs`/`MemFs`, `Http`/`RealHttp`/`MemHttp`, `DbPool`/`RealDbPool`, `Queue`/`RealQueue`/`MemQueue`, `Ops`/`RealOps`/`MemOps`, `Async`/`RealAsync`/`MemAsync`, `Arena`/`RealArena`, `Archive`/`RealArchive`, `Crypto`/`RealCrypto`, `Process`, `Clock`, `Env`, `Tasks`).
- **Backend & Web Ready:**
  - HTTP/HTTPS server & streaming client (`GET`/`POST`/`PUT`/`PATCH`/`DELETE`, custom headers, chunked decoding, RFC 6455 WebSockets, zero-RAM `Http.request_stream`).
  - Cryptography (`BLAKE3`, `UUIDv4`, `HS256` & `RS256` JWTs, constant-time `HMAC-SHA256`, password hashing).
  - SQLite & Postgres pooling (`DbPool`), idempotent migrations, `@dirt/db` query builder with Z3-proved tenant/delete safety, durable job queues & cron (`Queue`), structured JSON logs + W3C `traceparent` OTel spans + graceful `SIGTERM` shutdown (`Ops`).
  - Compiler-derived `Struct.to_json()` / `Struct::from_json()`, pure `Yaml` parser, `Archive` (`gzip`/`tar.gz`/`zip` with path-traversal protection), streaming `Process.run_to_files`, `Array.map`/`filter`/`fold`, and `dirt emit-ts` typed TypeScript client generation.
- **DB-Native VCS & Supply Chain:** Early-cutoff interface hashing (`dirt diff --contracts`), DAG visibility (`dirt vis`), actor/model provenance (`dirt blame`, `dirt log --contracts`), hash-bound contract-gated PRs (`dirt pr`), lossless trunk snapshots & instant `dirt rollback`, hash sync (`dirt sync`), and zero-install-script BLAKE3 `.bag` packages (`dirt bag add|check-libs|audit|publish`) with declarative `NATIVE:` system library checks folded into `host_fingerprint`.
- **Agent-Native Tooling:** Built-in MCP server (`dirt mcp`), LSP (`dirt lsp`), Flight Recorder (`dirt record`/`replay`/`diff-run`), `dirt shovel`, `dirt context --contracts-only`, `dirt guide <@pkg>`, and `dirt eval`.

## Repo Layout

- **[AGENTS.md](AGENTS.md)** — Dirt definition and governing axioms.
- **[.agents/skills/dirt/SKILL.md](.agents/skills/dirt/SKILL.md)** — Generated Agent Skill (`dirt skill --frontmatter`), auto-discovered in-repo and installable via `npx skills add simonvanlaak/dirt` or `dirt skill --install`.
- **[src/](src/)** — GitHub-only 1-to-1 per-namespace mirror of the self-hosted Dirt compiler, verifier, runtime emitter, DB VCS, MCP/LSP servers, and self-tests (generated ephemerally in `/tmp` on `dirt push` and hidden locally via git sparse-checkout so main checkouts and worktrees stay mirror-free; canonical source is `dirt.db`).
- **[example/](example/README.md)** — Verified end-to-end examples (Ledger, HTTP/WS, DB Service, Queue Worker, WASM32).
- **[install.sh](install.sh)** — One-line verified installer for Linux `x86_64`.
- **[.github/workflows/ci.yml](.github/workflows/ci.yml)** — Unified CI gate + CD release pipeline (Linux `x86_64`), bootstrapping directly from GitHub Releases.
