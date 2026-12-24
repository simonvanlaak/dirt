---
name: dirt
description: >-
  Work with Dirt codebases and dirt.db. Use whenever reading, searching,
  editing, checking, testing, or explaining Dirt code, even for read-only
  questions.
---

# Dirt Grammar (EBNF)
program   := decl*
decl      := fn_decl | law_decl | host_test | struct_decl | enum_decl | error_decl | effect_decl | layer_decl | const_decl | type_decl
fn_decl   := 'fn' QIdent generics? '(' params ')' '->' type needs? block
law_decl  := 'law' QIdent '(' params ')' '->' '{' expr '}' ('proof' block)?
host_test := 'host_test' QIdent '(' ')' block
struct_decl := 'struct' Ident generics? '{' (Ident ':' type (',' | ';')?)* '}'
enum_decl   := 'enum' Ident generics? '{' (Ident ('(' type ')')? ','?)* '}'
error_decl  := 'error' Ident '{' (Ident ':' type ','?)* '}'
effect_decl := 'effect' Ident '{' ('fn' Ident '(' params ')' '->' type ';')* '}'
layer_decl  := 'extern'? 'layer' Ident 'for' Ident '{' fn_decl* '}'
needs     := 'needs' '{' Ident (',' Ident)* '}'
params    := (param (',' param)*)? ; param := '+'? Ident ':' type
type      := 'U8'|'U32'|'U64'|'I64'|'F64'|'Bool'|'String'|'Unit'|'Bytes'|'StrBuf'
           | 'Array<' type '>' | 'Map<' type ',' type '>' | 'Option<' type '>' | 'Result<' type ',' type '>'
           | '(' type ',' type ')' | Ident generics?
expr      := 'let' '+'? Ident '=' expr ';' expr
           | 'let' '(' Ident ',' Ident ')' '=' expr ';' expr
           | 'if' expr block ('else' ('if' expr block | block))
           | 'match' expr '{' (pat '=>' expr ','?)* '}'
           | 'provide' '{' Ident '}' block
           | 'while' expr block  (requires needs { Diverge })
           | '?' Ident           (typed hole; forbidden in laws)
           | expr '?'            (Result propagation)
           | expr '.' Ident ('(' args ')')?
           | expr ('=='|'!='|'<'|'<='|'>'|'>='|'&&'|'||') expr
           | IntLit | F64Lit | StrLit | r"..." | f"...${expr}..." | 'true' | 'false' | QIdent ('(' args ')')?

# Canonical Examples
fn clamp_add(x: U8, y: U8) -> U8 { x.sat_add(y) }
law clamp_monotone(x: U8, y: U8) -> { clamp_add(x, y) >= x }

error BadInput { code: U64 }
fn parse_pos(x: U64) -> Result<U64, BadInput> {
    if x == 0 { Result::Err(BadInput { code: 1 }) } else { Result::Ok(x) }
}
fn use_pos(x: U64) -> Result<U64, BadInput> { let +v = parse_pos(x)?; Result::Ok(v.wrap_add(1)) }

effect Clock { fn now() -> U64; }
layer FixedClock for Clock { fn now() -> U64 { 42 } }
fn read_ts() -> U64 needs { Clock } { Clock.now() }
law ts_is_42(x: U8) -> { provide { FixedClock } { read_ts() } == 42 }

fn todo_example(x: U64) -> U64 { ?impl_me }

# NOT Rust / NOT TypeScript (Top Traps)
- ZERO COMMENTS: // and /* */ are compile errors (CommentsForbidden). Store rationale via --msg "...".
- NO & / &mut / lifetimes / .clone(): Perceus value semantics; mark reusable bindings/params with '+x'.
- NO .unwrap() / .expect(): handle Result/Option with exhaustive match or propagate with '?'.
- NO bare + - * / on ints: use .wrap_add/.sat_add/.checked_add/.wrap_sub/.sat_sub/.wrap_mul/.wrap_div.
- NO macros (println!/format!/vec!): use Io.println(f"...${x}...") and Array::new().push(...).
- NO pub/impl/trait/mod/use/async/await/null/return/for: DB-native dot namespaces (fn Auth.check); bounded recursion with U64 measure.
- ALL recursion must terminate: pass decreasing first U64 param (rem.sat_sub(1)) with 'if rem == 0' base case.
- ALL effects explicit: declare 'needs { Fs, Process, Sqlite, Io, Dom, ... }' or wrap in 'provide { Real... / BrowserDom / MemDom } { ... }'.
- NO README.md / prose docs for bags or modules; query contracts via 'dirt guide @pkg' & 'dirt context --contracts-only'. Build web apps via 'dirt build-web <out.html>' (zero JS files).

# DB-First Agent Loop (source lives in dirt.db — query and mutate via dirt CLI, never edit .dirt mirrors which are hidden locally and generated ephemerally on push; worktrees auto-share <git-common-dir>/dirt.db — isolate via DIRT_BRANCH, never init a shadow DB)
1. Inspect & query: dirt status | dirt log | dirt grep <pat> | dirt find [--kind|--needs|--unproved] | dirt cat <def> [--lines 1..50] | dirt context <def> [--contracts-only] | dirt deps|callers <def>
2. Isolate branch:  export DIRT_BRANCH=<branch>  (create via `dirt branch create <branch>`, leave shared head on main)
3. Mutate defs:     dirt tee --msg "why" (stdin) | dirt patch <def> - --msg "why" | dirt batch --msg "why"
4. Verify / Run:    dirt check (types + Z3 + budgets + cached host_tests in one call) | dirt run (cached compile + execute main)
5. Land:            dirt merge (full gate + WeakLaw mutation + auto-SemVer + mirror; inspect via dirt version derive|log)

# Builtin Auto-Declared Effects & Codecs (just use provide { Real... } { ... })
- Io (RealIo): Io.println(s: String) -> Bool
- Crypto (RealCrypto): Crypto.blake3(s), Crypto.hmac_sha256_hex(secret, msg) -> String, Crypto.hmac_sha256_verify(secret, msg, expected_hex) -> Bool (supports sha256= prefix), Crypto.jwt_sign_rs256(pem, payload), Crypto.jwt_verify_rs256(pub, tok)
- Fs (RealFs/ScopedFs/MemFs): read_file, write_file, exists, mkdir_all, remove_file, rename, file_size, read_dir
- Http (RealHttp/MemHttp): request(method, url, hdrs, body), request_stream(method, url, hdrs, in_p, out_p), listen/accept/respond_hdr
- Derived JSON on every plain struct: val.to_json() -> String; MyStruct::from_json(s: String) -> Option<MyStruct>

# Semantic Exit Codes
0=ok  1=usage/not-found  2=syntax/comments  3=io/db  4=compile  5=type/cap  6=law/test-fail  7=protected/budget/toolchain  9=merge-conflict
