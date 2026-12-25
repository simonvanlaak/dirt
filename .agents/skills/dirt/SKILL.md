---
name: dirt
description: >-
  Work with Dirt codebases and dirt.db. Use whenever reading, searching,
  editing, checking, testing, or explaining Dirt code, even for read-only
  questions.
---
<!-- generated: edit Cli.Tools.dirt_skill_text in dirt.db -->

# Dirt EBNF
program   := decl*
decl      := fn | law | host_test | struct | enum | error | effect | layer | const | type
fn        := fn QIdent generics? (params) -> type (needs { Ident,* })? block
law       := law QIdent (params) -> { expr } (proof block)?
effect    := effect Ident { (@infallible? fn Ident (params) -> type;)* }
layer     := extern? layer Ident (params)? : Ident { fn* }
type      := U8|U32|U64|I64|F64|Bool|String|Unit|Bytes|StrBuf|Array<T>|Map<K,V>|Option<T>|Result<T,E>|(A,B)|Ident
expr      := let +? Ident = e; e | if e block (else block)? | match e { arms } | provide { Ident args?,* } block | for acc = e; i in e..e block | while e block | ?Ident | e? | e.Ident args? | e op e | Lit | r"..." | f"...${e}..." | QIdent args?

# Examples
fn clamp_add(x: U8, y: U8) -> U8 { x.sat_add(y) }
law clamp_monotone(x: U8, y: U8) -> { clamp_add(x, y) >= x }
error Bad { code: U64 }
fn pos(x: U64) -> Result<U64, Bad> { let +v = if x == 0 { Result::Err(Bad { code: 1 }) } else { Result::Ok(x) }?; Result::Ok(v.wrap_add(1)) }
@register(HttpRoute, "GET /health") fn Api.health() -> String { "ok" }
fn handle(r: String) -> String { dispatch HttpRoute(r) else "404" }

# NOT Rust / NOT TypeScript
- COMMENTS: plain // and /* */ banned (CommentsForbidden); ONLY '///' on boundary decls (effect/error/topology/@public/@export; <=2 lines, <=120c) & '// WHY: <reason>' (<=120c, <=2/def, <=6/ns); excluded from hashes; else use --msg.
- NO &/&mut/lifetimes/.clone(): Perceus; '+x' reuses.
- NO .unwrap()/.expect()/ignored Result: match or '?'; e.trace().
- NO bare +-*/ on ints: wrap_* sat_* checked_*.
- NO macros/pub/impl/trait/mod/use/async/await/null/return: dot namespaces; Io.println(f"${x}"); Array::new().push(..); StrBuf::new().push(s).finish() (not .to_str()); host_test: assert/assert_eq.
- Termination: shrink 1st U64 via rem.sat_sub(1) + if rem == 0, or needs { Diverge }.
- Effects: needs { .. } or provide { A, B(x) } { .. } (per-fiber); extern ops return Result<T,E> or @infallible.
- Topology: topology Ns = stream|platform|subsystem|enabling; (+ @public).

# DB-First Loop (dirt.db; shared across worktrees)
1. Query: dirt status | log | grep | find | cat | context | deps | callers
2. Branch: dirt branch create|prune <br> | switch <br>
3. Edit: dirt tee | patch | mv | rm | batch --msg "why" [--propagate] (patch: unified diff / *** Update File:)
4. Verify: dirt check [--fix|--json|--no-laws] | test --only T | run | build
5. Merge: dirt merge [--ours|--theirs] (gates+tests+SemVer; explain PR pN shifts before 'dirt pr approve N')
6. Groups: dirt pr | bag | remote | policy | db | trace | guide | release | serve

# Builtin Effects & Codecs (fallible -> Result<T, *Err>)
- Io (RealIo): Io.println(s: String) -> Bool; Io.read_line() -> String
- Fs (RealFs/ScopedFs(dir)/MemFs): read_file write_file mkdir_all remove_file rename file_size read_dir -> Result<T,FsErr>; exists -> Bool
- Http (RealHttp/MemHttp): request* listen* accept respond_hdr close -> Result<T,HttpErr>
- Async (RealAsync/MemAsync, M:1 fibers): scope_* par_map spawn_workers chan_* yield_now
- DbPool (RealDbPool): open query* tx_* migrate close -> Result<T,DbErr>; Sqlite (RealSqlite): exec -> Result<String,DbErr>
- Queue (RealQueue/MemQueue): init enqueue claim* ack fail cron_register -> Result<T,QueueErr>
- Archive (RealArchive): gzip_* tar_*_gz zip_extract -> Result<Bool,ArchiveErr>
- Process (RealProcess): exec run_bin_* run_to_files -> Result<T,ProcErr>
- Infallible: Crypto (blake3 hmac_sha256_* jwt_*), Ops (RealOps(tp?): log_json span_* metric_inc *shutdown*), Trace (RealTrace(tp): current/trace_id/span_id), Clock (RealClock/FixedClock(ms)), Rng (SeededRng(seed)), Web, Yaml
- JSON: val.to_json() -> String; MyStruct::from_json(s: String) -> Result<MyStruct, JsonErr>

# Exit Codes
0=ok 1=usage 2=syntax 3=io/db 4=compile 5=type/cap 6=law/test 7=budget/protected 9=conflict
