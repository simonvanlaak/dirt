use std::collections::{BTreeSet, HashMap};
use std::fs;
use std::path::Path;
use std::process::Command;

use crate::ast::{BinOp, Decl, Expr, ExprKind, Pattern, TypeExpr};
use crate::check::ModuleEnv;
use crate::validate::DirtError;

fn c_ident(s: &str) -> String {
    s.replace('.', "__")
}

fn c_type(ty: &TypeExpr, env: &ModuleEnv, ns: Option<&str>) -> String {
    match ty {
        TypeExpr::Named { name, args } => match name.as_str() {
            "Bool" => "bool".into(),
            "Unit" => "uint8_t".into(),
            "U8" => "uint8_t".into(),
            "U32" => "uint32_t".into(),
            "U64" | "Nat" => "uint64_t".into(),
            "I64" => "int64_t".into(),
            "String" => "const char*".into(),
            "Bytes" => "DirtBytes*".into(),
            "Array" => "DirtArray*".into(),
            "Map" => "DirtMap*".into(),
            "Box" => "void*".into(),
            "Option" if args.len() == 1 => format!("Opt__{}", c_type_tag(&args[0], env, ns)),
            "Result" if args.len() == 2 => {
                format!("Res__{}__{}", c_type_tag(&args[0], env, ns), c_type_tag(&args[1], env, ns))
            }
            _ => c_ident(&env.resolve_name(name, ns)),
        },
        TypeExpr::ErrorUnion(_) => "uint32_t".into(),
    }
}

fn c_type_tag(ty: &TypeExpr, env: &ModuleEnv, ns: Option<&str>) -> String {
    c_type(ty, env, ns).replace(' ', "_").replace('*', "ptr")
}

fn collect_res_opt(
    ty: &TypeExpr,
    env: &ModuleEnv,
    ns: Option<&str>,
    opts: &mut BTreeSet<(String, String)>,
    ress: &mut BTreeSet<(String, String, String, String)>,
) {
    if let TypeExpr::Named { name, args } = ty {
        if name == "Option" && args.len() == 1 {
            collect_res_opt(&args[0], env, ns, opts, ress);
            opts.insert((c_type_tag(&args[0], env, ns), c_type(&args[0], env, ns)));
        } else if name == "Result" && args.len() == 2 {
            collect_res_opt(&args[0], env, ns, opts, ress);
            collect_res_opt(&args[1], env, ns, opts, ress);
            ress.insert((
                c_type_tag(&args[0], env, ns),
                c_type(&args[0], env, ns),
                c_type_tag(&args[1], env, ns),
                c_type(&args[1], env, ns),
            ));
        } else {
            for a in args {
                collect_res_opt(a, env, ns, opts, ress);
            }
        }
    }
}

/// Emit standalone, zero-GC C99 for all pure defs in `env`.
/// Proofs and laws are 100% erased (0 bytes emitted — Axiom A7).
pub fn emit_c(env: &ModuleEnv) -> Result<String, DirtError> {
    emit_c_for_target(env, "wasm")
}

pub fn emit_c_for_target(env: &ModuleEnv, target: &str) -> Result<String, DirtError> {
    let mut out = String::new();
    if target != "wasm" {
        // P1 #8: Explicit POSIX feature macro for strict C99 portability
        out.push_str("#define _POSIX_C_SOURCE 200809L\n");
    }
    out.push_str("#include <stdint.h>\n#include <stdbool.h>\n");
    if target != "wasm" {
        out.push_str("#include <stdlib.h>\n#include <string.h>\n#include <stdio.h>\n#include <time.h>\n#include <unistd.h>\n#include <sys/wait.h>\n");
    }
    out.push_str("\n#define DIRT_EXPORT __attribute__((visibility(\"default\")))\n\n");
    out.push_str(
        "static bool dirt_str_eq(const char* a, const char* b) {\n  if (a == b) return true;\n  if (!a || !b) return false;\n  while (*a && *b) { if (*a != *b) return false; a++; b++; }\n  return *a == *b;\n}\n\n",
    );

    if target != "wasm" {
        // Stage 1.3 + Stage 3.2: Checked RC Heap Runtime with Perceus in-place reuse + safe POSIX host bindings!
        out.push_str(r#"typedef struct { uint64_t rc; uint64_t size; } DirtRcHeader;
static uint64_t dirt_alloc_count = 0;
static uint64_t dirt_reuse_count = 0;

static void* dirt_rc_alloc(size_t size) {
  if (size > SIZE_MAX - sizeof(DirtRcHeader)) { fprintf(stderr, "error: AllocOverflow\n"); abort(); }
  DirtRcHeader* h = (DirtRcHeader*)calloc(1, sizeof(DirtRcHeader) + size);
  if (!h) { fprintf(stderr, "error: OutOfMemory\n"); abort(); }
  dirt_alloc_count++;
  h->rc = 1;
  h->size = (uint64_t)size;
  return (void*)(h + 1);
}
static inline void dirt_rc_retain(void* p) {
  if (!p) return;
  ((DirtRcHeader*)p - 1)->rc++;
}
static inline bool dirt_rc_is_unique(void* p) {
  return p && ((DirtRcHeader*)p - 1)->rc == 1;
}
static inline void dirt_rc_release(void* p) {
  if (!p) return;
  DirtRcHeader* h = (DirtRcHeader*)p - 1;
  if (--h->rc == 0) free(h);
}
DIRT_EXPORT uint64_t dirt_rt_alloc_count(void) { return dirt_alloc_count; }
DIRT_EXPORT uint64_t dirt_rt_reuse_count(void) { return dirt_reuse_count; }

typedef struct { uint64_t len; uint64_t cap; uint64_t* data; } DirtArray;
typedef struct { uint64_t len; uint8_t* data; } DirtBytes;
typedef struct { const char* key; uint64_t val; } DirtMapEntry;
typedef struct { uint64_t len; uint64_t cap; DirtMapEntry* entries; } DirtMap;

static DirtArray* dirt_array_new(void) {
  DirtArray* a = (DirtArray*)dirt_rc_alloc(sizeof(DirtArray));
  a->len = 0; a->cap = 4;
  a->data = (uint64_t*)calloc(4, sizeof(uint64_t));
  return a;
}
static DirtArray* dirt_array_push(DirtArray* a, uint64_t val) {
  if (dirt_rc_is_unique(a)) {
    // Perceus in-place reuse: zero new DirtArray allocation when uniquely owned!
    dirt_reuse_count++;
    if (a->len >= a->cap) {
      a->cap = a->cap ? a->cap * 2 : 4;
      a->data = (uint64_t*)realloc(a->data, a->cap * sizeof(uint64_t));
    }
    a->data[a->len++] = val;
    return a;
  }
  DirtArray* n = (DirtArray*)dirt_rc_alloc(sizeof(DirtArray));
  n->cap = a->len + 4;
  n->len = a->len + 1;
  n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t));
  if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t));
  n->data[a->len] = val;
  return n;
}
static uint64_t dirt_array_len(DirtArray* a) { return a ? a->len : 0; }
static uint64_t dirt_array_get_u64(DirtArray* a, uint64_t i) { return (a && i < a->len) ? a->data[i] : 0; }
static const char* dirt_array_get_str(DirtArray* a, uint64_t i) {
  if (!a || i >= a->len || !a->data[i]) return "";
  return (const char*)(uintptr_t)a->data[i];
}
static uint64_t dirt_map_get_u64(DirtMap* m, const char* k) {
  if (!m) return 0;
  for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return m->entries[i].val; }
  return 0;
}
static const char* dirt_map_get_str(DirtMap* m, const char* k) {
  if (!m) return "";
  for (uint64_t i = 0; i < m->len; i++) {
    if (dirt_str_eq(m->entries[i].key, k) && m->entries[i].val) return (const char*)(uintptr_t)m->entries[i].val;
  }
  return "";
}
static uint64_t dirt_str_byte_at(const char* s, uint64_t i) {
  if (!s) return 0;
  size_t l = strlen(s);
  return i < l ? (uint64_t)(unsigned char)s[i] : 0;
}
static const char* dirt_u64_to_str(uint64_t n) {
  char* buf = (char*)dirt_rc_alloc(32);
  snprintf(buf, 32, "%llu", (unsigned long long)n);
  return buf;
}
static const char* dirt_str_escape_c(const char* s) {
  if (!s) return "\"\"";
  size_t l = strlen(s);
  char* r = (char*)dirt_rc_alloc(l * 2 + 4);
  size_t j = 0;
  r[j++] = '"';
  for (size_t i = 0; i < l; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '\\') { r[j++] = '\\'; r[j++] = '\\'; }
    else if (c == '"') { r[j++] = '\\'; r[j++] = '"'; }
    else if (c == '\n') { r[j++] = '\\'; r[j++] = 'n'; }
    else if (c == '\t') { r[j++] = '\\'; r[j++] = 't'; }
    else if (c == '\r') { r[j++] = '\\'; r[j++] = 'r'; }
    else { r[j++] = (char)c; }
  }
  r[j++] = '"';
  r[j] = '\0';
  return r;
}
static DirtArray* dirt_array_set(DirtArray* a, uint64_t i, uint64_t v) {
  if (!a) return a;
  if (dirt_rc_is_unique(a)) {
    dirt_reuse_count++;
    if (i < a->len) a->data[i] = v;
    return a;
  }
  DirtArray* n = (DirtArray*)dirt_rc_alloc(sizeof(DirtArray));
  n->len = a->len; n->cap = a->cap;
  n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t));
  if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t));
  if (i < n->len) n->data[i] = v;
  return n;
}
static DirtMap* dirt_map_new(void) {
  DirtMap* m = (DirtMap*)dirt_rc_alloc(sizeof(DirtMap));
  m->len = 0; m->cap = 8;
  m->entries = (DirtMapEntry*)calloc(8, sizeof(DirtMapEntry));
  return m;
}
static DirtMap* dirt_map_insert(DirtMap* m, const char* k, uint64_t v) {
  if (dirt_rc_is_unique(m)) {
    dirt_reuse_count++;
    for (uint64_t i = 0; i < m->len; i++) {
      if (dirt_str_eq(m->entries[i].key, k)) { m->entries[i].val = v; return m; }
    }
    if (m->len >= m->cap) {
      m->cap = m->cap ? m->cap * 2 : 8;
      m->entries = (DirtMapEntry*)realloc(m->entries, m->cap * sizeof(DirtMapEntry));
    }
    m->entries[m->len].key = k; m->entries[m->len].val = v; m->len++;
    return m;
  }
  DirtMap* n = (DirtMap*)dirt_rc_alloc(sizeof(DirtMap));
  n->cap = m->len + 8; n->len = m->len;
  n->entries = (DirtMapEntry*)malloc(n->cap * sizeof(DirtMapEntry));
  if (m->len > 0) memcpy(n->entries, m->entries, m->len * sizeof(DirtMapEntry));
  for (uint64_t i = 0; i < n->len; i++) {
    if (dirt_str_eq(n->entries[i].key, k)) { n->entries[i].val = v; return n; }
  }
  n->entries[n->len].key = k; n->entries[n->len].val = v; n->len++;
  return n;
}
static bool dirt_map_contains(DirtMap* m, const char* k) {
  if (!m) return false;
  for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return true; }
  return false;
}
static uint64_t dirt_map_len(DirtMap* m) { return m ? m->len : 0; }
static DirtBytes* dirt_bytes_from_str(const char* s) {
  size_t l = s ? strlen(s) : 0;
  DirtBytes* b = (DirtBytes*)dirt_rc_alloc(sizeof(DirtBytes));
  b->len = (uint64_t)l;
  b->data = (uint8_t*)malloc(l + 1);
  if (l) memcpy(b->data, s, l);
  b->data[l] = 0;
  return b;
}
static uint64_t dirt_bytes_len(DirtBytes* b) { return b ? b->len : 0; }
static uint64_t dirt_str_len(const char* s) { return s ? (uint64_t)strlen(s) : 0; }
static const char* dirt_str_concat(const char* a, const char* b) {
  size_t la = a ? strlen(a) : 0, lb = b ? strlen(b) : 0;
  char* r = (char*)dirt_rc_alloc(la + lb + 1);
  if (la) memcpy(r, a, la);
  if (lb) memcpy(r + la, b, lb);
  r[la + lb] = '\0';
  return r;
}
static const char* dirt_str_slice(const char* s, uint64_t start, uint64_t end) {
  size_t l = s ? strlen(s) : 0;
  if (start > l) start = l;
  if (end > l) end = l;
  if (end < start) end = start;
  size_t n = (size_t)(end - start);
  char* r = (char*)dirt_rc_alloc(n + 1);
  if (n) memcpy(r, s + start, n);
  r[n] = '\0';
  return r;
}
static bool dirt_str_contains(const char* s, const char* sub) {
  return s && sub && strstr(s, sub) != NULL;
}
static bool dirt_str_starts_with(const char* s, const char* pre) {
  return s && pre && strncmp(s, pre, strlen(pre)) == 0;
}
static int g_dirt_argc = 0;
static char** g_dirt_argv = NULL;
static uint64_t dirt_host_arg_count(void) { return (uint64_t)g_dirt_argc; }
static const char* dirt_host_arg(uint64_t idx) {
  return (idx < (uint64_t)g_dirt_argc && g_dirt_argv) ? g_dirt_argv[idx] : "";
}
static bool dirt_host_println(const char* s) {
  printf("%s\n", s ? s : "");
  return true;
}

// Stage 2.1: Fenced extern layer host bindings
static uint64_t dirt_host_clock_now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}
static const char* dirt_host_fs_read(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) return "";
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  char* buf = (char*)dirt_rc_alloc((size_t)(sz > 0 ? sz : 0) + 1);
  if (sz > 0) (void)fread(buf, 1, (size_t)sz, f);
  buf[sz > 0 ? sz : 0] = '\0';
  fclose(f);
  return buf;
}
static bool dirt_host_fs_write(const char* path, const char* content) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  size_t len = strlen(content);
  bool ok = fwrite(content, 1, len, f) == len;
  fclose(f);
  return ok;
}
// P0 #1 (Self-Host Audit): Typed argv exec via fork/execlp/waitpid — ZERO shell injection!
static int64_t dirt_host_compile_c(const char* c_path, const char* out_path) {
  if (!c_path || !out_path) return 1;
  pid_t pid = fork();
  if (pid < 0) return 1;
  if (pid == 0) {
    execlp("clang", "clang", "-O3", "-Wl,--build-id=none", c_path, "-o", out_path, (char*)NULL);
    _exit(127);
  }
  int status = 0;
  if (waitpid(pid, &status, 0) < 0) return 1;
  return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1;
}
// P1 #6: Escape-aware string literal stripper for accurate comment scanning!
static const char* dirt_str_strip_quoted(const char* s) {
  if (!s) return "";
  size_t l = strlen(s);
  char* r = (char*)dirt_rc_alloc(l + 1);
  size_t j = 0;
  bool in_str = false;
  bool escaped = false;
  for (size_t i = 0; i < l; i++) {
    char c = s[i];
    if (in_str) {
      if (escaped) { escaped = false; }
      else if (c == '\\') { escaped = true; }
      else if (c == '"') { in_str = false; r[j++] = '"'; }
    } else if (c == '"') {
      in_str = true;
      r[j++] = '"';
    } else {
      r[j++] = c;
    }
  }
  r[j] = '\0';
  return r;
}
static bool dirt_str_is_uint(const char* s) {
  if (!s) return false;
  while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
  size_t digits = 0;
  while (*s >= '0' && *s <= '9') { digits++; s++; }
  while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
  return digits > 0 && *s == '\0';
}
static const char* dirt_str_extract_between(const char* s, const char* start_d, const char* end_d) {
  if (!s || !start_d || !end_d) return "";
  const char* a = strstr(s, start_d);
  if (!a) return "";
  a += strlen(start_d);
  const char* b = strstr(a, end_d);
  if (!b) return "";
  while (a < b && (*a == ' ' || *a == '\t' || *a == '\n' || *a == '\r')) a++;
  while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\n' || b[-1] == '\r')) b--;
  size_t n = (size_t)(b - a);
  char* r = (char*)dirt_rc_alloc(n + 1);
  if (n) memcpy(r, a, n);
  r[n] = '\0';
  return r;
}

"#);
    }

    // 1. Enums (tagged value structs — zero heap allocs!)
    for (q, variants) in &env.enums {
        if env.generic_types.contains(q) {
            continue;
        }
        let id = c_ident(q);
        let ns = q.rsplit_once('.').map(|(p, _)| p);
        out.push_str(&format!("typedef enum {{\n"));
        for (i, v) in variants.iter().enumerate() {
            out.push_str(&format!("  {}__{} = {},\n", id, v.name, i));
        }
        out.push_str(&format!("}} {}__Tag;\n", id));
        out.push_str(&format!("typedef struct {{\n  {}__Tag tag;\n", id));
        let has_payload = variants.iter().any(|v| !v.fields.is_empty());
        if has_payload {
            out.push_str("  union {\n");
            for v in variants {
                if !v.fields.is_empty() {
                    out.push_str("    struct {\n");
                    for (fname, fty) in &v.fields {
                        out.push_str(&format!("      {} {};\n", c_type(fty, env, ns), fname));
                    }
                    out.push_str(&format!("    }} {};\n", v.name));
                }
            }
            out.push_str("  } data;\n");
        }
        out.push_str(&format!("}} {};\n\n", id));
    }

    // 2. Structs
    for (q, fields) in &env.structs {
        if env.generic_types.contains(q) {
            continue;
        }
        let id = c_ident(q);
        let ns = q.rsplit_once('.').map(|(p, _)| p);
        out.push_str("typedef struct {\n");
        if fields.is_empty() {
            out.push_str("  uint8_t _unit;\n");
        } else {
            for (fname, fty) in fields {
                out.push_str(&format!("  {} {};\n", c_type(fty, env, ns), fname));
            }
        }
        out.push_str(&format!("}} {};\n\n", id));
    }

    // 3. Errors (structured value structs + trace node_id!)
    for (q, (_, fields)) in &env.errors {
        let id = c_ident(q);
        let ns = q.rsplit_once('.').map(|(p, _)| p);
        out.push_str("typedef struct {\n  uint32_t _trace_node;\n");
        for (fname, fty) in fields {
            out.push_str(&format!("  {} {};\n", c_type(fty, env, ns), fname));
        }
        out.push_str(&format!("}} {};\n\n", id));
    }

    // 4. Option & Result monomorphized value structs
    let mut opts = BTreeSet::new();
    let mut ress = BTreeSet::new();
    for (q, f) in &env.fns {
        if let Decl::Fn { params, ret, .. } = f {
            let ns = q.rsplit_once('.').map(|(p, _)| p);
            for p in params {
                collect_res_opt(&p.ty, env, ns, &mut opts, &mut ress);
            }
            collect_res_opt(ret, env, ns, &mut opts, &mut ress);
        }
    }
    for (tag, cty) in &opts {
        out.push_str(&format!(
            "typedef struct {{ uint8_t is_some; {} val; }} Opt__{};\n",
            cty, tag
        ));
    }
    for (ok_tag, ok_cty, err_tag, err_cty) in &ress {
        out.push_str(&format!(
            "typedef struct {{ uint8_t is_ok; union {{ {} ok; {} err; }} data; }} Res__{}__{};\n",
            ok_cty, err_cty, ok_tag, err_tag
        ));
    }
    out.push('\n');

    // 4b. Static effect dispatch pointers & layer implementations (for cpu/exe targets)
    if target != "wasm" {
        for (eq, sigs) in &env.effects {
            let e_ns = eq.rsplit_once('.').map(|(p, _)| p);
            let eid = c_ident(eq);
            for sig in sigs {
                let ret_c = c_type(&sig.ret, env, e_ns);
                let ps: Vec<String> = sig.params.iter().map(|p| c_type(&p.ty, env, e_ns)).collect();
                let ps_str = if ps.is_empty() { "void".to_string() } else { ps.join(", ") };
                out.push_str(&format!("static {} (*eff__{}__{})({}) = NULL;\n", ret_c, eid, sig.name, ps_str));
            }
        }
        out.push('\n');
    }

    // 5a. Forward declarations for all functions (enables recursion & any call order)
    for (q, fdecl) in &env.fns {
        if let Decl::Fn { export, type_params, params, ret, effects, .. } = fdecl {
            if !type_params.is_empty() || (target == "wasm" && !effects.is_empty()) {
                continue;
            }
            let ns = q.rsplit_once('.').map(|(p, _)| p);
            let id = c_ident(q);
            let ret_c = c_type(ret, env, ns);
            let ps: Vec<String> = params
                .iter()
                .map(|p| format!("{} {}", c_type(&p.ty, env, ns), p.name))
                .collect();
            let vis = if *export { "DIRT_EXPORT " } else { "static " };
            out.push_str(&format!("{}{} {}({});\n", vis, ret_c, id, ps.join(", ")));
        }
    }
    out.push('\n');

    // 5a2. Emit pure layer method bodies for cpu/exe targets
    let mut counter = 0u32;
    if target != "wasm" {
        for (lq, (_, methods)) in &env.layers {
            if env.extern_layers.contains(lq) {
                continue;
            }
            let l_ns = lq.rsplit_once('.').map(|(p, _)| p);
            let lid = c_ident(lq);
            for m in methods {
                let ret_c = c_type(&m.ret, env, l_ns);
                let ps: Vec<String> = m
                    .params
                    .iter()
                    .map(|p| format!("{} {}", c_type(&p.ty, env, l_ns), p.name))
                    .collect();
                let mut var_types = HashMap::new();
                for p in &m.params {
                    var_types.insert(p.name.clone(), p.ty.clone());
                }
                let mut body_stmts = String::new();
                if let Ok(res_var) = emit_expr_c(&m.body, Some(&m.ret), env, l_ns, &var_types, &mut body_stmts, &mut counter) {
                    out.push_str(&format!("static {} layer__{}__{}({}) {{\n{}  return {};\n}}\n\n", ret_c, lid, m.name, ps.join(", "), body_stmts, res_var));
                }
            }
        }
    }

    // 5b. Functions (laws & proofs completely erased!)
    let mut main_entry: Option<(String, String)> = None;
    for (q, fdecl) in &env.fns {
        if let Decl::Fn { export, type_params, params, ret, body, effects, .. } = fdecl {
            if !type_params.is_empty() || (target == "wasm" && !effects.is_empty()) {
                continue;
            }
            let ns = q.rsplit_once('.').map(|(p, _)| p);
            let id = c_ident(q);
            let ret_c = c_type(ret, env, ns);
            if params.is_empty() && (q == "main" || q.ends_with(".main")) {
                main_entry = Some((id.clone(), ret_c.clone()));
            }
            let ps: Vec<String> = params
                .iter()
                .map(|p| format!("{} {}", c_type(&p.ty, env, ns), p.name))
                .collect();
            let vis = if *export { "DIRT_EXPORT " } else { "static " };
            out.push_str(&format!("{}{} {}({}) {{\n", vis, ret_c, id, ps.join(", ")));

            let mut var_types = HashMap::new();
            for p in params {
                var_types.insert(p.name.clone(), p.ty.clone());
            }
            let mut body_stmts = String::new();
            let res_var = emit_expr_c(body, Some(ret), env, ns, &var_types, &mut body_stmts, &mut counter)?;
            out.push_str(&body_stmts);
            out.push_str(&format!("  return {};\n}}\n\n", res_var));

            // Emit flat scalar WASM/C ABI bridge for @export functions taking/returning tagged enums/Results!
            if *export {
                emit_flat_wasm_bridge(&mut out, q, params, ret, env, ns);
            }
        }
    }

    if target == "exe"
        && let Some((main_id, ret_c)) = main_entry
    {
        if ret_c == "const char*" {
            out.push_str(&format!("int main(int argc, char** argv) {{ g_dirt_argc = argc; g_dirt_argv = argv; printf(\"%s\", {}()); return 0; }}\n", main_id));
        } else if ret_c == "uint64_t" {
            // P0 #2: Propagate main() U64 return value as the real OS exit code!
            out.push_str(&format!("int main(int argc, char** argv) {{ g_dirt_argc = argc; g_dirt_argv = argv; return (int){}(); }}\n", main_id));
        } else {
            out.push_str(&format!("int main(int argc, char** argv) {{ g_dirt_argc = argc; g_dirt_argv = argv; (void){}(); return 0; }}\n", main_id));
        }
    }

    Ok(out)
}

/// Emit a flat scalar WASM-callable wrapper for `@export` state-machine functions:
/// e.g. `dirt_export_Plow__transition_tag(uint32_t state_tag, uint32_t event_tag) -> int32_t`
/// Returns `>= 0` (Ok variant tag) or `-1` (Err)!
fn emit_flat_wasm_bridge(
    out: &mut String,
    qual: &str,
    params: &[crate::ast::Param],
    ret: &TypeExpr,
    env: &ModuleEnv,
    ns: Option<&str>,
) {
    let id = c_ident(qual);
    let all_enums = params.iter().all(|p| {
        matches!(&p.ty, TypeExpr::Named { name, args } if args.is_empty() && env.enums.contains_key(&env.resolve_name(name, ns)))
    });
    let ret_is_res_enum = matches!(ret, TypeExpr::Named { name, args } if name == "Result" && args.len() == 2);

    if all_enums && ret_is_res_enum {
        let mut sig_args = Vec::new();
        let mut init_stmts = String::new();
        let mut call_args = Vec::new();
        for p in params {
            let p_c = c_type(&p.ty, env, ns);
            sig_args.push(format!("uint32_t {}_tag", p.name));
            init_stmts.push_str(&format!("  {} {} = {{0}}; {}.tag = ({}__Tag){}_tag;\n", p_c, p.name, p.name, p_c, p.name));
            call_args.push(p.name.clone());
        }
        let ret_c = c_type(ret, env, ns);
        out.push_str(&format!(
            "DIRT_EXPORT int32_t dirt_export_{}_tag({}) {{\n{}  {} _r = {}({});\n  return _r.is_ok ? (int32_t)_r.data.ok.tag : -1;\n}}\n\n",
            id,
            sig_args.join(", "),
            init_stmts,
            ret_c,
            id,
            call_args.join(", ")
        ));
    }
}

fn fresh_var(counter: &mut u32, prefix: &str) -> String {
    *counter += 1;
    format!("_{}{}", prefix, *counter)
}

fn infer_expr_type_c(
    expr: &Expr,
    var_types: &HashMap<String, TypeExpr>,
    env: &ModuleEnv,
    ns: Option<&str>,
) -> Option<TypeExpr> {
    match &expr.kind {
        ExprKind::Var(v) => var_types.get(v).cloned(),
        ExprKind::LitStr(_) => Some(TypeExpr::Named { name: "String".into(), args: vec![] }),
        ExprKind::LitBool(_) => Some(TypeExpr::Named { name: "Bool".into(), args: vec![] }),
        ExprKind::LitU64(_) => Some(TypeExpr::Named { name: "U64".into(), args: vec![] }),
        ExprKind::LitI64(_) => Some(TypeExpr::Named { name: "I64".into(), args: vec![] }),
        ExprKind::BinOp { op, .. } => {
            if *op == BinOp::Add {
                Some(TypeExpr::Named { name: "U64".into(), args: vec![] })
            } else {
                Some(TypeExpr::Named { name: "Bool".into(), args: vec![] })
            }
        }
        ExprKind::Call { callee, .. } => {
            if let Some((eff_part, mname)) = callee.rsplit_once('.') {
                let eq = env.resolve_name(eff_part, ns);
                if let Some(sigs) = env.effects.get(&eq)
                    && let Some(sig) = sigs.iter().find(|s| s.name == mname)
                {
                    return Some(sig.ret.clone());
                }
            }
            let q = env.resolve_name(callee, ns);
            if let Some(Decl::Fn { ret, .. }) = env.fns.get(&q) {
                Some(ret.clone())
            } else {
                None
            }
        }
        ExprKind::Ctor { ty, .. } => Some(TypeExpr::Named { name: ty.clone(), args: vec![] }),
        ExprKind::MethodCall { recv, method, .. } => {
            let rty = infer_expr_type_c(recv, var_types, env, ns);
            match method.as_str() {
                "wrap_add" | "wrap_sub" | "wrap_mul" | "sat_add" | "sat_sub" | "sat_mul"
                | "bit_and" | "bit_or" | "bit_xor" | "shl" | "shr" | "push" | "set" | "insert" => rty,
                "concat" | "slice" | "strip_quoted" | "extract_between" | "get_str" | "escape_c" | "to_str" => {
                    Some(TypeExpr::Named { name: "String".into(), args: vec![] })
                }
                "len" | "byte_at" | "get_u64" => Some(TypeExpr::Named { name: "U64".into(), args: vec![] }),
                "contains" | "starts_with" | "is_uint" => Some(TypeExpr::Named { name: "Bool".into(), args: vec![] }),
                _ => None,
            }
        }
        ExprKind::FieldAccess { base, field } => {
            if let Some(TypeExpr::Named { name, .. }) = infer_expr_type_c(base, var_types, env, ns) {
                let q = env.resolve_name(&name, ns);
                if let Some(fs) = env.structs.get(&q)
                    && let Some((_, fty)) = fs.iter().find(|(f, _)| f == field)
                {
                    return Some(fty.clone());
                }
            }
            None
        }
        ExprKind::Let { name, value, body, .. } => {
            let mut next_vars = var_types.clone();
            if let Some(vty) = infer_expr_type_c(value, var_types, env, ns) {
                next_vars.insert(name.clone(), vty);
            }
            infer_expr_type_c(body, &next_vars, env, ns)
        }
        ExprKind::Match { arms, .. } => arms.first().and_then(|a| infer_expr_type_c(&a.body, var_types, env, ns)),
        ExprKind::Provide { body, .. } | ExprKind::Rewrite { body, .. } => {
            infer_expr_type_c(body, var_types, env, ns)
        }
        _ => None,
    }
}

fn emit_expr_c(
    expr: &Expr,
    expected: Option<&TypeExpr>,
    env: &ModuleEnv,
    ns: Option<&str>,
    var_types: &HashMap<String, TypeExpr>,
    stmts: &mut String,
    counter: &mut u32,
) -> Result<String, DirtError> {
    match &expr.kind {
        ExprKind::Var(v) => Ok(v.clone()),
        ExprKind::LitBool(b) => Ok(if *b { "true".into() } else { "false".into() }),
        ExprKind::LitU64(n) => Ok(format!("{}ULL", n)),
        ExprKind::LitI64(n) => Ok(format!("{}LL", n)),
        ExprKind::LitStr(s) => Ok(format!("{:?}", s)),
        ExprKind::LitUnit => Ok("0".into()),
        ExprKind::BinOp { op, lhs, rhs } => {
            let l = emit_expr_c(lhs, None, env, ns, var_types, stmts, counter)?;
            let r = emit_expr_c(rhs, None, env, ns, var_types, stmts, counter)?;
            let is_str = matches!(
                infer_expr_type_c(lhs, var_types, env, ns),
                Some(TypeExpr::Named { ref name, .. }) if name == "String"
            ) || matches!(
                infer_expr_type_c(rhs, var_types, env, ns),
                Some(TypeExpr::Named { ref name, .. }) if name == "String"
            );
            if is_str {
                return match op {
                    BinOp::Eq => Ok(format!("dirt_str_eq({}, {})", l, r)),
                    BinOp::Ne => Ok(format!("(!dirt_str_eq({}, {}))", l, r)),
                    _ => Err(DirtError::new("CodegenUnsupported", "unsupported string comparison op in C", None)),
                };
            }
            if matches!(op, BinOp::Eq | BinOp::Ne)
                && let Some(TypeExpr::Named { name, .. }) = infer_expr_type_c(lhs, var_types, env, ns)
                && let Some(variants) = env.enums.get(&env.resolve_name(&name, ns))
            {
                // P1 #11: Only use tag-only equality for payload-free enums!
                if variants.iter().all(|v| v.fields.is_empty()) {
                    let cmp = if *op == BinOp::Eq { "==" } else { "!=" };
                    return Ok(format!("(({}).tag {} ({}).tag)", l, cmp, r));
                }
                return Err(DirtError::new(
                    "CodegenUnsupported",
                    format!("structural equality on payload-bearing enum '{}' not yet supported in C", name),
                    None,
                ));
            }
            let sym = match op {
                BinOp::Eq => "==",
                BinOp::Ne => "!=",
                BinOp::Lt => "<",
                BinOp::Le => "<=",
                BinOp::Gt => ">",
                BinOp::Ge => ">=",
                BinOp::And => "&&",
                BinOp::Or => "||",
                BinOp::Add => "+",
            };
            Ok(format!("({} {} {})", l, sym, r))
        }
        ExprKind::MethodCall { recv, method, args } => {
            // P1 #10: Preserve concrete integer width (uint8_t/uint32_t/uint64_t) so Clang NEVER
            // widens uint8_t arithmetic to signed int and miscompiles wrap_add(1) == 0!
            let rty = infer_expr_type_c(recv, var_types, env, ns);
            let (cty, max_lit) = match rty.as_ref() {
                Some(TypeExpr::Named { name, .. }) if name == "U8" => ("uint8_t", "UINT8_MAX"),
                Some(TypeExpr::Named { name, .. }) if name == "U32" => ("uint32_t", "UINT32_MAX"),
                _ => ("uint64_t", "UINT64_MAX"),
            };
            let l = emit_expr_c(recv, rty.as_ref(), env, ns, var_types, stmts, counter)?;
            match method.as_str() {
                "len" => {
                    if matches!(rty.as_ref(), Some(TypeExpr::Named { name, .. }) if name == "String") {
                        return Ok(format!("dirt_str_len({})", l));
                    }
                    if matches!(rty.as_ref(), Some(TypeExpr::Named { name, .. }) if name == "Map") {
                        return Ok(format!("dirt_map_len({})", l));
                    }
                    if matches!(rty.as_ref(), Some(TypeExpr::Named { name, .. }) if name == "Bytes") {
                        return Ok(format!("dirt_bytes_len({})", l));
                    }
                    return Ok(format!("dirt_array_len({})", l));
                }
                "push" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    return Ok(format!("dirt_array_push({}, (uint64_t)(uintptr_t)({}))", l, arg0));
                }
                "set" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    let arg1 = emit_expr_c(&args[1], None, env, ns, var_types, stmts, counter)?;
                    return Ok(format!("dirt_array_set({}, {}, (uint64_t)(uintptr_t)({}))", l, arg0, arg1));
                }
                "insert" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    let arg1 = emit_expr_c(&args[1], None, env, ns, var_types, stmts, counter)?;
                    return Ok(format!("dirt_map_insert({}, {}, (uint64_t)(uintptr_t)({}))", l, arg0, arg1));
                }
                "get_u64" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    if matches!(rty.as_ref(), Some(TypeExpr::Named { name, .. }) if name == "Map") {
                        return Ok(format!("dirt_map_get_u64({}, {})", l, arg0));
                    }
                    return Ok(format!("dirt_array_get_u64({}, {})", l, arg0));
                }
                "get_str" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    if matches!(rty.as_ref(), Some(TypeExpr::Named { name, .. }) if name == "Map") {
                        return Ok(format!("dirt_map_get_str({}, {})", l, arg0));
                    }
                    return Ok(format!("dirt_array_get_str({}, {})", l, arg0));
                }
                "byte_at" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    return Ok(format!("dirt_str_byte_at({}, {})", l, arg0));
                }
                "escape_c" => {
                    return Ok(format!("dirt_str_escape_c({})", l));
                }
                "to_str" => {
                    return Ok(format!("dirt_u64_to_str((uint64_t)({}))", l));
                }
                "slice" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    let arg1 = emit_expr_c(&args[1], None, env, ns, var_types, stmts, counter)?;
                    return Ok(format!("dirt_str_slice({}, {}, {})", l, arg0, arg1));
                }
                "concat" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    return Ok(format!("dirt_str_concat({}, {})", l, arg0));
                }
                "contains" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    if matches!(rty.as_ref(), Some(TypeExpr::Named { name, .. }) if name == "Map") {
                        return Ok(format!("dirt_map_contains({}, {})", l, arg0));
                    }
                    return Ok(format!("dirt_str_contains({}, {})", l, arg0));
                }
                "starts_with" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    return Ok(format!("dirt_str_starts_with({}, {})", l, arg0));
                }
                "strip_quoted" => {
                    return Ok(format!("dirt_str_strip_quoted({})", l));
                }
                "is_uint" => {
                    return Ok(format!("dirt_str_is_uint({})", l));
                }
                "extract_between" => {
                    let arg0 = emit_expr_c(&args[0], None, env, ns, var_types, stmts, counter)?;
                    let arg1 = emit_expr_c(&args[1], None, env, ns, var_types, stmts, counter)?;
                    return Ok(format!("dirt_str_extract_between({}, {}, {})", l, arg0, arg1));
                }
                _ => {}
            }
            let r = emit_expr_c(&args[0], rty.as_ref(), env, ns, var_types, stmts, counter)?;
            // P1 #7: Mask shift counts by concrete bit width (C99 §6.5.7 UB prevention)!
            let shift_mask = match cty {
                "uint8_t" => "7U",
                "uint32_t" => "31U",
                _ => "63U",
            };
            match method.as_str() {
                "wrap_add" => Ok(format!("(({cty})(({cty})({l}) + ({cty})({r})))")),
                "wrap_sub" => Ok(format!("(({cty})(({cty})({l}) - ({cty})({r})))")),
                "wrap_mul" => Ok(format!("(({cty})(({cty})({l}) * ({cty})({r})))")),
                "sat_add" => {
                    // P1 #11: Materialize operands ONCE so side-effecting expressions never execute twice!
                    let lt = fresh_var(counter, "sa");
                    let rt = fresh_var(counter, "sb");
                    stmts.push_str(&format!("  {cty} {lt} = ({cty})({l});\n  {cty} {rt} = ({cty})({r});\n"));
                    Ok(format!("(({lt} > ({cty})({max_lit} - {rt})) ? ({cty}){max_lit} : ({cty})({lt} + {rt}))"))
                }
                "sat_sub" => {
                    let lt = fresh_var(counter, "sa");
                    let rt = fresh_var(counter, "sb");
                    stmts.push_str(&format!("  {cty} {lt} = ({cty})({l});\n  {cty} {rt} = ({cty})({r});\n"));
                    Ok(format!("(({lt} < {rt}) ? ({cty})0 : ({cty})({lt} - {rt}))"))
                }
                "bit_and" => Ok(format!("(({cty})(({cty})({l}) & ({cty})({r})))")),
                "bit_or" => Ok(format!("(({cty})(({cty})({l}) | ({cty})({r})))")),
                "bit_xor" => Ok(format!("(({cty})(({cty})({l}) ^ ({cty})({r})))")),
                "shl" => Ok(format!("(({cty})(({cty})({l}) << (({r}) & {shift_mask})))")),
                "shr" => Ok(format!("(({cty})(({cty})({l}) >> (({r}) & {shift_mask})))")),
                other => Err(DirtError::new("CodegenUnsupported", format!("method '{}' not yet in C codegen", other), None)),
            }
        }
        ExprKind::Call { callee, args } => {
            let mut cargs = Vec::new();
            for a in args {
                cargs.push(emit_expr_c(a, None, env, ns, var_types, stmts, counter)?);
            }
            if let Some((eff_part, mname)) = callee.rsplit_once('.') {
                let eq = env.resolve_name(eff_part, ns);
                if env.effects.contains_key(&eq) {
                    // P0 #3: Guard against NULL effect provider before calling!
                    let ptr = format!("eff__{}__{}", c_ident(&eq), mname);
                    stmts.push_str(&format!(
                        "  if (!{}) {{ fprintf(stderr, \"error: MissingProvider ({}.{})\\n\"); exit(1); }}\n",
                        ptr, eq, mname
                    ));
                    return Ok(format!("{}({})", ptr, cargs.join(", ")));
                }
            }
            let q = env.resolve_name(callee, ns);
            Ok(format!("{}({})", c_ident(&q), cargs.join(", ")))
        }
        ExprKind::Ctor { ty, variant, fields } => {
            if ty == "Array" && variant.as_deref() == Some("new") {
                return Ok("dirt_array_new()".into());
            }
            if ty == "Map" && variant.as_deref() == Some("new") {
                return Ok("dirt_map_new()".into());
            }
            if ty == "Bytes" && variant.as_deref() == Some("from_str") {
                let s = emit_expr_c(&fields[0].1, None, env, ns, var_types, stmts, counter)?;
                return Ok(format!("dirt_bytes_from_str({})", s));
            }
            if ty == "Option" {
                let v = variant.as_deref().unwrap_or("");
                let Some(exp) = expected else {
                    return Err(DirtError::new("CodegenError", "Option ctor requires expected type", None));
                };
                let tmp = fresh_var(counter, "opt");
                let octy = c_type(exp, env, ns);
                stmts.push_str(&format!("  {} {} = {{0}};\n", octy, tmp));
                if v == "Some" {
                    let inner = emit_expr_c(&fields[0].1, None, env, ns, var_types, stmts, counter)?;
                    stmts.push_str(&format!("  {}.is_some = 1;\n  {}.val = {};\n", tmp, tmp, inner));
                } else {
                    stmts.push_str(&format!("  {}.is_some = 0;\n", tmp));
                }
                return Ok(tmp);
            }
            if ty == "Result" {
                let v = variant.as_deref().unwrap_or("");
                let Some(exp) = expected else {
                    return Err(DirtError::new("CodegenError", "Result ctor requires expected type", None));
                };
                let (ok_ty, err_ty) = match exp {
                    TypeExpr::Named { name, args } if name == "Result" && args.len() == 2 => (&args[0], &args[1]),
                    _ => return Err(DirtError::new("CodegenError", "expected Result<T, E>", None)),
                };
                let inner_exp = if v == "Ok" { Some(ok_ty) } else { Some(err_ty) };
                let inner = emit_expr_c(&fields[0].1, inner_exp, env, ns, var_types, stmts, counter)?;
                let tmp = fresh_var(counter, "res");
                let rcty = c_type(exp, env, ns);
                stmts.push_str(&format!("  {} {} = {{0}};\n", rcty, tmp));
                if v == "Ok" {
                    stmts.push_str(&format!("  {}.is_ok = 1;\n  {}.data.ok = {};\n", tmp, tmp, inner));
                } else {
                    stmts.push_str(&format!("  {}.is_ok = 0;\n  {}.data.err = {};\n", tmp, tmp, inner));
                }
                return Ok(tmp);
            }
            let q = env.resolve_name(ty, ns);
            let id = c_ident(&q);
            let tmp = fresh_var(counter, "val");
            stmts.push_str(&format!("  {} {} = {{0}};\n", id, tmp));
            if let Some(vname) = variant {
                stmts.push_str(&format!("  {}.tag = {}__{};\n", tmp, id, vname));
                for (fname, fexpr) in fields {
                    let fv = emit_expr_c(fexpr, None, env, ns, var_types, stmts, counter)?;
                    stmts.push_str(&format!("  {}.data.{}.{} = {};\n", tmp, vname, fname, fv));
                }
            } else {
                if env.errors.contains_key(&q) {
                    stmts.push_str(&format!("  {}._trace_node = {};\n", tmp, expr.node_id));
                }
                for (fname, fexpr) in fields {
                    let fv = emit_expr_c(fexpr, None, env, ns, var_types, stmts, counter)?;
                    stmts.push_str(&format!("  {}.{} = {};\n", tmp, fname, fv));
                }
            }
            Ok(tmp)
        }
        ExprKind::FieldAccess { base, field } => {
            let b = emit_expr_c(base, None, env, ns, var_types, stmts, counter)?;
            Ok(format!("{}.{}", b, field))
        }
        ExprKind::Let { name, reusable, value, body } => {
            let v = emit_expr_c(value, None, env, ns, var_types, stmts, counter)?;
            stmts.push_str(&format!("  __auto_type {} = {};\n", name, v));
            // P0 #5: Retain when aliasing an existing heap Var (or reusable let!) so Perceus never mutates shared values in place!
            let vty_opt = infer_expr_type_c(value, var_types, env, ns);
            if (*reusable || matches!(value.kind, ExprKind::Var(_)))
                && matches!(vty_opt.as_ref(), Some(TypeExpr::Named { name: tn, .. }) if matches!(tn.as_str(), "Array" | "Map" | "Bytes"))
            {
                stmts.push_str(&format!("  dirt_rc_retain({});\n", name));
            }
            // P0 #1: Preserve concrete width/type of `let` bindings so `U8.wrap_add(1)` NEVER widens to U64!
            let mut next_vars = var_types.clone();
            if let Some(vty) = vty_opt {
                next_vars.insert(name.clone(), vty);
            }
            emit_expr_c(body, expected, env, ns, &next_vars, stmts, counter)
        }
        ExprKind::Match { scrutinee, arms } => {
            // P0 #4: Materialize scrutinee ONCE into a temporary so effects never re-execute!
            let scr_raw = emit_expr_c(scrutinee, None, env, ns, var_types, stmts, counter)?;
            let scr = fresh_var(counter, "scr");
            stmts.push_str(&format!("  __auto_type {} = {};\n", scr, scr_raw));
            let out_var = fresh_var(counter, "m");
            let out_ty = expected
                .map(|t| c_type(t, env, ns))
                .or_else(|| {
                    arms.first()
                        .and_then(|a| infer_expr_type_c(&a.body, var_types, env, ns))
                        .map(|t| c_type(&t, env, ns))
                })
                .unwrap_or_else(|| "uint64_t".into());
            stmts.push_str(&format!("  {} {} = {{0}};\n", out_ty, out_var));

            for (i, arm) in arms.iter().enumerate() {
                let prefix = if i == 0 { "if" } else { "else if" };
                let mut next_vars = var_types.clone();
                let mut arm_stmts = String::new();
                match &arm.pat {
                    Pattern::Wildcard => {
                        if i == 0 {
                            stmts.push_str("  {\n");
                        } else {
                            stmts.push_str("  else {\n");
                        }
                    }
                    Pattern::Var(v) => {
                        if i == 0 {
                            stmts.push_str("  {\n");
                        } else {
                            stmts.push_str("  else {\n");
                        }
                        arm_stmts.push_str(&format!("    __auto_type {} = {};\n", v, scr));
                    }
                    Pattern::LitBool(b) => {
                        let cond = if *b { scr.clone() } else { format!("!({})", scr) };
                        stmts.push_str(&format!("  {} ({}) {{\n", prefix, cond));
                    }
                    Pattern::LitU64(n) => {
                        stmts.push_str(&format!("  {} ({} == {}ULL) {{\n", prefix, scr, n));
                    }
                    Pattern::Ctor { ty, variant, fields } => {
                        let vname = variant.as_deref().unwrap_or("");
                        if ty == "Option" {
                            let cond = if vname == "Some" { format!("{}.is_some", scr) } else { format!("!{}.is_some", scr) };
                            stmts.push_str(&format!("  {} ({}) {{\n", prefix, cond));
                            if vname == "Some" && let Some((_, bind)) = fields.first() && bind != "_" {
                                arm_stmts.push_str(&format!("    __auto_type {} = {}.val;\n", bind, scr));
                            }
                        } else if ty == "Result" {
                            let cond = if vname == "Ok" { format!("{}.is_ok", scr) } else { format!("!{}.is_ok", scr) };
                            stmts.push_str(&format!("  {} ({}) {{\n", prefix, cond));
                            if let Some((_, bind)) = fields.first() && bind != "_" {
                                let acc = if vname == "Ok" { "ok" } else { "err" };
                                arm_stmts.push_str(&format!("    __auto_type {} = {}.data.{};\n", bind, scr, acc));
                            }
                        } else {
                            let q = env.resolve_name(ty, ns);
                            let id = c_ident(&q);
                            stmts.push_str(&format!("  {} ({}.tag == {}__{}) {{\n", prefix, scr, id, vname));
                            if let Some(variants) = env.enums.get(&q)
                                && let Some(vdef) = variants.iter().find(|v| v.name == vname)
                            {
                                for (fname, bind) in fields {
                                    if let Some((_, fty)) = vdef.fields.iter().find(|(f, _)| f == fname)
                                        && bind != "_"
                                    {
                                        arm_stmts.push_str(&format!(
                                            "    {} {} = {}.data.{}.{};\n",
                                            c_type(fty, env, ns),
                                            bind,
                                            scr,
                                            vname,
                                            fname
                                        ));
                                        next_vars.insert(bind.clone(), fty.clone());
                                    }
                                }
                            }
                        }
                    }
                }
                let arm_val = emit_expr_c(&arm.body, expected, env, ns, &next_vars, &mut arm_stmts, counter)?;
                stmts.push_str(&arm_stmts);
                stmts.push_str(&format!("    {} = {};\n  }}\n", out_var, arm_val));
            }
            Ok(out_var)
        }
        ExprKind::Rewrite { body, .. } => {
            emit_expr_c(body, expected, env, ns, var_types, stmts, counter)
        }
        ExprKind::Provide { layer, body } => {
            let lq = env.resolve_name(layer, ns);
            let Some((eff_name, methods)) = env.layers.get(&lq) else {
                return emit_expr_c(body, expected, env, ns, var_types, stmts, counter);
            };
            let l_ns = lq.rsplit_once('.').map(|(p, _)| p);
            let eq = env.resolve_name(eff_name, l_ns);
            let eid = c_ident(&eq);
            let lid = c_ident(&lq);
            let leaf = lq.rsplit('.').next().unwrap_or(&lq);
            let is_extern = env.extern_layers.contains(&lq);
            let mut saved = Vec::new();
            for m in methods {
                let ptr = format!("eff__{}__{}", eid, m.name);
                let sav = fresh_var(counter, "sav");
                stmts.push_str(&format!("  __auto_type {} = {};\n", sav, ptr));
                let target_fn = if is_extern {
                    match (leaf, m.name.as_str()) {
                        ("RealFs", "read_file") => "dirt_host_fs_read".to_string(),
                        ("RealFs", "write_file") => "dirt_host_fs_write".to_string(),
                        ("RealClock", "now") => "dirt_host_clock_now".to_string(),
                        ("RealProcess", "compile_c") => "dirt_host_compile_c".to_string(),
                        ("RealArgs", "arg") => "dirt_host_arg".to_string(),
                        ("RealArgs", "arg_count") => "dirt_host_arg_count".to_string(),
                        ("RealIo", "println") => "dirt_host_println".to_string(),
                        _ => format!("layer__{}__{}", lid, m.name),
                    }
                } else {
                    format!("layer__{}__{}", lid, m.name)
                };
                stmts.push_str(&format!("  {} = {};\n", ptr, target_fn));
                saved.push((ptr, sav));
            }
            let res = emit_expr_c(body, expected, env, ns, var_types, stmts, counter)?;
            let pv = fresh_var(counter, "prov");
            stmts.push_str(&format!("  __auto_type {} = {};\n", pv, res));
            for (ptr, sav) in saved {
                stmts.push_str(&format!("  {} = {};\n", ptr, sav));
            }
            Ok(pv)
        }
        ExprKind::Try(inner) => {
            // P0 #4: Materialize `?` operand ONCE so effects never execute twice!
            let iv_raw = emit_expr_c(inner, None, env, ns, var_types, stmts, counter)?;
            let iv = fresh_var(counter, "try");
            stmts.push_str(&format!("  __auto_type {} = {};\n", iv, iv_raw));
            stmts.push_str(&format!("  if (!{}.is_ok) {{ return {}; }}\n", iv, iv));
            Ok(format!("{}.data.ok", iv))
        }
        _ => Err(DirtError::new("CodegenUnsupported", "expression not yet supported in C codegen", None)),
    }
}

pub fn compile_c(c_source: &str, target: &str, out_path: &Path) -> Result<usize, DirtError> {
    let c_path = out_path.with_extension("dirt.c");
    fs::write(&c_path, c_source)
        .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;

    let mut cmd = Command::new("clang");
    match target {
        "wasm" => {
            cmd.args([
                "--target=wasm32",
                "-O3",
                "-nostdlib",
                "-Wl,--no-entry",
                "-Wl,--export-all",
            ]);
        }
        "cpu" => {
            cmd.args(["-O3", "-shared", "-fPIC"]);
        }
        "exe" => {
            cmd.args(["-O3"]);
        }
        other => {
            return Err(DirtError::new(
                "InvalidInput",
                format!("unknown target '{}'", other),
                Some("use --target cpu, --target wasm, or --target exe"),
            ));
        }
    }
    cmd.arg(&c_path).arg("-o").arg(out_path);

    let output = cmd
        .output()
        .map_err(|e| DirtError::new("ToolMissing", format!("failed to run clang: {}", e), None))?;
    let _ = fs::remove_file(&c_path);

    if !output.status.success() {
        return Err(DirtError::new(
            "CompileError",
            String::from_utf8_lossy(&output.stderr).trim().to_string(),
            None,
        ));
    }

    let bytes = fs::metadata(out_path).map(|m| m.len() as usize).unwrap_or(0);
    Ok(bytes)
}
