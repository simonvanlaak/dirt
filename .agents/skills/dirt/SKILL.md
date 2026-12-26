---
name: dirt
description: >-
  Use for all Dirt code and dirt.db work, including read-only queries.
  Run dirt directly in the target workspace. Check dirt status. Select once
  per agent with dirt switch <branch>, then use dirt check and dirt test.
---
<!-- generated: edit Core.Docs.dirt_skill_text in dirt.db -->

# Dirt EBNF
program   := decl*
decl      := fn | law | host_test | struct | enum | error | effect | layer | const | type
fn        := fn QIdent generics? (params) -> type (needs { Ident,* })? block
law       := law QIdent (params) -> { expr } (proof block)?
effect    := effect Ident { (@infallible? fn Ident (params) -> type;)* }
layer     := extern? layer Ident (params)? : Ident { fn* }
type      := u8|u32|u64|i64|f64|bool|String|Unit|Bytes|StrBuf|Vec<T>|Map<K,V>|Option<T>|Result<T,E>|(A,B)|Ident
expr      := let +? Ident = e; e | if e block (else block)? | match e { arms } | provide { Ident args?,* } block | for (a,b)|acc = e; i in e..e|arr block | break e? | while e block | ?Ident | e? | e.Ident args? | e op e | Lit | r"..." | f"...${e}..." | QIdent args?

# Examples
fn clamp_add(x: u8, y: u8) -> u8 { x +| y }
law clamp_monotone(x: u8, y: u8) -> { clamp_add(x, y) >= x }
error Bad { code: u64 }
fn pos(x: u64) -> Result<u64, Bad> { let v = if x == 0 { Err(Bad { code: 1 }) } else { Ok(x) }?; Ok(v +% 1) }
@register(HttpRoute, "GET /health") fn Api.health() -> String { "ok" }
fn handle(r: String) -> String { dispatch HttpRoute(r) else "404" }

# NOT Rust / NOT TypeScript
- COMMENTS: plain // and /* */ banned; only /// on boundary decls and // WHY: reason (else --msg).
- NO &mut lifetimes .clone(): Perceus RC; let x and params reusable by default (+x also ok).
- NO unwrap expect ignored Result: bare Some None Ok Err (or Option::/Result::), match or ?; e.trace().
- NO bare +-*/ on fixed ints: +% -% *% wrap, +| -| sat, or wrap_* sat_* checked_*.
- NO macros pub impl trait mod use async await null: dot namespaces; Io.println(f"${x}"); .is_empty() .ends_with() .get()->Option<T>; StrBuf::new().push(s).finish() (not .to_string()); host_test: assert assert_eq.
- Termination: bounded for (a,b) = init; x in arr { ... break e }, or rem -| 1, or needs { Diverge }.
- Effects: needs { .. } or provide { A, B(x) } { .. } per-fiber; extern ops return Result or @infallible.
- Topology: topology Ns = stream platform subsystem enabling (+ @public).

# Run dirt directly. No setup exports.
1. dirt status log find context deps callers
   dirt grep PATTERN --ns Ns -l (names only)
   Batch: `dirt cat Foo.a Foo.b:2..5 Bar.c:8..` or `dirt cat --full Foo.{a,b}` (Bash).
2. Once/agent: dirt switch <br> (creates if missing)
3. dirt tee | patch | mv | rm | batch --msg "why" [--propagate]
   dirt search [patch] lists ops or matches defs.
   dirt script [--dry-run] -e 'Dirt.defs("App.").len()' | dirt script App.audit | dirt guide script
   Scripts: Dirt.search("patch") or repo calls.
4. Verify: dirt check [--fix --json --no-laws] | test --only T | run | build
5. Merge: dirt merge [--ours --theirs] (control 0=all-pr 1=contract 2=yolo; on auto_pr_opened with llm reviewers, spawn a DIFFERENT-model review agent to run dirt pr approve/reject N --model <m>)

# Builtin Effects & Codecs (fallible -> Result<T, *Err>)
- Io (RealIo): Io.println(s: String) -> bool; Io.read_line() -> String
- Fs (RealFs ScopedFs(dir) MemFs): read_file write_file mkdir_all remove_file rename file_size read_dir exists
- Http (RealHttp MemHttp): request* listen* accept respond_hdr close
- Async (RealAsync MemAsync M:1): scope_* par_map spawn_workers chan_* yield_now
- DbPool (RealDbPool): open query* tx_* migrate close; Sqlite (RealSqlite): exec
- Queue (RealQueue MemQueue): init enqueue claim* ack fail cron_register
- Archive (RealArchive): gzip_* tar_*_gz zip_extract; Process (RealProcess): exec run_bin_* run_to_files
- Infallible: Crypto blake3 hmac_sha256_* jwt_*, Ops RealOps(tp?) log_json span_* metric_inc, Trace RealTrace(tp) current trace_id span_id, Clock RealClock FixedClock(ms), Rng SeededRng(seed), Web, Yaml
- JSON: val.to_json() -> String; MyStruct::from_json(s: String) -> Result<MyStruct, JsonErr>

# Exit Codes
0=ok 1=usage 2=syntax 3=io/db 4=compile 5=type/cap 6=law/test 7=budget/protected 9=conflict

dirt schema [verb] --json | capabilities | VERB --help
--branch:s -b:s --help -h --json --limit:positive -n:positive --max-tokens:positive --cursor:s --full
