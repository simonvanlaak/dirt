use std::collections::{BTreeSet, HashMap, HashSet};
use std::fs;
use std::path::Path;
use std::process::Command;

use crate::ast::{BinOp, Decl, Pattern, TypeExpr};
use crate::check::ModuleEnv;
use crate::core_ir::{
    CoreExpr, CoreExprKind, elaborate_fn, elaborate_layer_method, is_unknown_ty,
};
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
                format!(
                    "Res__{}__{}",
                    c_type_tag(&args[0], env, ns),
                    c_type_tag(&args[1], env, ns)
                )
            }
            _ => c_ident(&env.resolve_name(name, ns)),
        },
        TypeExpr::ErrorUnion(_) => "uint32_t".into(),
    }
}

fn is_rc_heap_ty(ty: &TypeExpr) -> bool {
    matches!(
        ty,
        TypeExpr::Named { name, .. } if matches!(name.as_str(), "Array" | "Map" | "Bytes")
    )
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

/// Emit standalone, zero-GC C99 for all pure/effectful defs in `env` from unified Core IR.
/// Proofs and laws are 100% erased (0 bytes emitted — Axiom A7).
pub fn emit_c(env: &ModuleEnv) -> Result<String, DirtError> {
    emit_c_for_target(env, "cpu")
}

pub fn emit_c_for_target(env: &ModuleEnv, target: &str) -> Result<String, DirtError> {
    let mut out = String::new();
    if target != "wasm" {
        out.push_str("#define _POSIX_C_SOURCE 200809L\n");
    }
    out.push_str("#include <stdint.h>\n#include <stdbool.h>\n");
    if target != "wasm" {
        out.push_str("#include <stdlib.h>\n#include <string.h>\n#include <stdio.h>\n#include <time.h>\n#include <unistd.h>\n#include <sys/wait.h>\n#include <dlfcn.h>\n");
    }
    out.push_str("\n#define DIRT_EXPORT __attribute__((visibility(\"default\")))\n\n");
    out.push_str(
        "static bool dirt_str_eq(const char* a, const char* b) {\n  if (a == b) return true;\n  if (!a || !b) return false;\n  while (*a && *b) { if (*a != *b) return false; a++; b++; }\n  return *a == *b;\n}\n\n",
    );

    if target != "wasm" {
        // Checked RC Heap Runtime with Perceus in-place reuse, recursive DirtDropFn destructors,
        // doubly-linked live tracking + atexit cleanup (zero leaks under ASan/LSan/UBSan).
        out.push_str(r#"typedef void (*DirtDropFn)(void*);
typedef struct DirtRcHeader {
  uint64_t rc;
  uint64_t size;
  DirtDropFn drop;
  struct DirtRcHeader* prev;
  struct DirtRcHeader* next;
} DirtRcHeader;
typedef struct DirtStrNode {
  struct DirtStrNode* next;
} DirtStrNode;

static DirtRcHeader* g_dirt_rc_head = NULL;
static DirtStrNode* g_dirt_str_head = NULL;
static bool g_dirt_cleanup_registered = false;
static uint64_t dirt_alloc_count = 0;
static uint64_t dirt_reuse_count = 0;
static uint64_t dirt_free_count = 0;

static void dirt_rt_cleanup(void) {
  while (g_dirt_rc_head) {
    DirtRcHeader* h = g_dirt_rc_head;
    g_dirt_rc_head = h->next;
    if (h->drop) h->drop((void*)(h + 1));
    free(h);
    dirt_free_count++;
  }
  while (g_dirt_str_head) {
    DirtStrNode* s = g_dirt_str_head;
    g_dirt_str_head = s->next;
    free(s);
  }
}

static void dirt_ensure_cleanup(void) {
  if (!g_dirt_cleanup_registered) {
    g_dirt_cleanup_registered = true;
    atexit(dirt_rt_cleanup);
  }
}

static char* dirt_str_alloc(size_t size) {
  dirt_ensure_cleanup();
  if (size > SIZE_MAX - sizeof(DirtStrNode)) { fprintf(stderr, "error: AllocOverflow\n"); abort(); }
  DirtStrNode* n = (DirtStrNode*)calloc(1, sizeof(DirtStrNode) + size);
  if (!n) { fprintf(stderr, "error: OutOfMemory\n"); abort(); }
  n->next = g_dirt_str_head;
  g_dirt_str_head = n;
  return (char*)(n + 1);
}

static void* dirt_rc_alloc_drop(size_t size, DirtDropFn drop) {
  dirt_ensure_cleanup();
  if (size > SIZE_MAX - sizeof(DirtRcHeader)) { fprintf(stderr, "error: AllocOverflow\n"); abort(); }
  DirtRcHeader* h = (DirtRcHeader*)calloc(1, sizeof(DirtRcHeader) + size);
  if (!h) { fprintf(stderr, "error: OutOfMemory\n"); abort(); }
  dirt_alloc_count++;
  h->rc = 1;
  h->size = (uint64_t)size;
  h->drop = drop;
  h->prev = NULL;
  h->next = g_dirt_rc_head;
  if (g_dirt_rc_head) g_dirt_rc_head->prev = h;
  g_dirt_rc_head = h;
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
  if (h->rc == 0) return;
  if (--h->rc == 0) {
    if (h->prev) h->prev->next = h->next;
    else g_dirt_rc_head = h->next;
    if (h->next) h->next->prev = h->prev;
    if (h->drop) h->drop(p);
    free(h);
    dirt_free_count++;
  }
}
DIRT_EXPORT uint64_t dirt_rt_alloc_count(void) { return dirt_alloc_count; }
DIRT_EXPORT uint64_t dirt_rt_reuse_count(void) { return dirt_reuse_count; }
DIRT_EXPORT uint64_t dirt_rt_free_count(void) { return dirt_free_count; }

typedef struct { uint64_t len; uint64_t cap; uint64_t* data; } DirtArray;
typedef struct { uint64_t len; uint8_t* data; } DirtBytes;
typedef struct { const char* key; uint64_t val; } DirtMapEntry;
typedef struct { uint64_t len; uint64_t cap; DirtMapEntry* entries; } DirtMap;

static void dirt_array_drop(void* p) {
  DirtArray* a = (DirtArray*)p;
  if (a && a->data) { free(a->data); a->data = NULL; }
}
static void dirt_bytes_drop(void* p) {
  DirtBytes* b = (DirtBytes*)p;
  if (b && b->data) { free(b->data); b->data = NULL; }
}
static void dirt_map_drop(void* p) {
  DirtMap* m = (DirtMap*)p;
  if (m && m->entries) { free(m->entries); m->entries = NULL; }
}

static DirtArray* dirt_array_new(void) {
  DirtArray* a = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop);
  a->len = 0; a->cap = 4;
  a->data = (uint64_t*)calloc(4, sizeof(uint64_t));
  return a;
}
static DirtArray* dirt_array_push(DirtArray* a, uint64_t val) {
  if (dirt_rc_is_unique(a)) {
    dirt_reuse_count++;
    if (a->len >= a->cap) {
      a->cap = a->cap ? a->cap * 2 : 4;
      a->data = (uint64_t*)realloc(a->data, a->cap * sizeof(uint64_t));
    }
    a->data[a->len++] = val;
    return a;
  }
  DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop);
  n->cap = (a ? a->len : 0) + 4;
  n->len = (a ? a->len : 0) + 1;
  n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t));
  if (a && a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t));
  n->data[n->len - 1] = val;
  dirt_rc_release(a);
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
  char* buf = dirt_str_alloc(32);
  snprintf(buf, 32, "%llu", (unsigned long long)n);
  return buf;
}
static const char* dirt_str_escape_c(const char* s) {
  if (!s) return "\"\"";
  size_t l = strlen(s);
  char* r = dirt_str_alloc(l * 2 + 4);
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
  DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop);
  n->len = a->len; n->cap = a->cap;
  n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t));
  if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t));
  if (i < n->len) n->data[i] = v;
  dirt_rc_release(a);
  return n;
}
static DirtMap* dirt_map_new(void) {
  DirtMap* m = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop);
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
  DirtMap* n = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop);
  n->cap = (m ? m->len : 0) + 8; n->len = m ? m->len : 0;
  n->entries = (DirtMapEntry*)malloc(n->cap * sizeof(DirtMapEntry));
  if (m && m->len > 0) memcpy(n->entries, m->entries, m->len * sizeof(DirtMapEntry));
  for (uint64_t i = 0; i < n->len; i++) {
    if (dirt_str_eq(n->entries[i].key, k)) { n->entries[i].val = v; dirt_rc_release(m); return n; }
  }
  n->entries[n->len].key = k; n->entries[n->len].val = v; n->len++;
  dirt_rc_release(m);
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
  DirtBytes* b = (DirtBytes*)dirt_rc_alloc_drop(sizeof(DirtBytes), dirt_bytes_drop);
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
  char* r = dirt_str_alloc(la + lb + 1);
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
  char* r = dirt_str_alloc(n + 1);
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

// Fenced extern layer host bindings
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
  char* buf = dirt_str_alloc((size_t)(sz > 0 ? sz : 0) + 1);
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
// Typed argv exec via fork/execlp/waitpid — ZERO shell injection!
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
// Shell-free Z3 solver invocation via pipe/fork/execlp/waitpid
static const char* dirt_host_run_z3(const char* smt_path) {
  if (!smt_path) return "error";
  int pfd[2];
  if (pipe(pfd) != 0) return "error";
  pid_t pid = fork();
  if (pid < 0) { close(pfd[0]); close(pfd[1]); return "error"; }
  if (pid == 0) {
    dup2(pfd[1], STDOUT_FILENO);
    close(pfd[0]); close(pfd[1]);
    execlp("z3", "z3", "-T:1", smt_path, (char*)NULL);
    _exit(127);
  }
  close(pfd[1]);
  char buf[256];
  size_t total = 0;
  ssize_t n = 0;
  while (total + 1 < sizeof(buf) && (n = read(pfd[0], buf + total, sizeof(buf) - 1 - total)) > 0) {
    total += (size_t)n;
  }
  close(pfd[0]);
  int status = 0;
  (void)waitpid(pid, &status, 0);
  buf[total] = '\0';
  size_t line_len = 0;
  while (line_len < total && buf[line_len] != '\n' && buf[line_len] != '\r') line_len++;
  char* r = dirt_str_alloc(line_len + 1);
  if (line_len) memcpy(r, buf, line_len);
  r[line_len] = '\0';
  return r;
}
// Parameterized SQLite3 via dlopen("libsqlite3.so.0") — ZERO shell, ZERO SQL injection!
static const char* dirt_host_sqlite_exec(const char* db_path, const char* sql, const char* p1, const char* p2, const char* p3) {
  if (!db_path || !sql) return "ERROR";
  static void* sq_lib = NULL;
  if (!sq_lib) sq_lib = dlopen("libsqlite3.so.0", RTLD_LAZY);
  if (!sq_lib) sq_lib = dlopen("libsqlite3.so", RTLD_LAZY);
  if (!sq_lib) return "ERROR:no_libsqlite3";
  typedef int (*fn_open)(const char*, void**);
  typedef int (*fn_close)(void*);
  typedef int (*fn_prep)(void*, const char*, int, void**, const char**);
  typedef int (*fn_bcount)(void*);
  typedef int (*fn_btext)(void*, int, const char*, int, void(*)(void*));
  typedef int (*fn_step)(void*);
  typedef int (*fn_ccount)(void*);
  typedef const unsigned char* (*fn_ctext)(void*, int);
  typedef int (*fn_fin)(void*);
  fn_open s_open = (fn_open)dlsym(sq_lib, "sqlite3_open");
  fn_close s_close = (fn_close)dlsym(sq_lib, "sqlite3_close");
  fn_prep s_prep = (fn_prep)dlsym(sq_lib, "sqlite3_prepare_v2");
  fn_bcount s_bcount = (fn_bcount)dlsym(sq_lib, "sqlite3_bind_parameter_count");
  fn_btext s_btext = (fn_btext)dlsym(sq_lib, "sqlite3_bind_text");
  fn_step s_step = (fn_step)dlsym(sq_lib, "sqlite3_step");
  fn_ccount s_ccount = (fn_ccount)dlsym(sq_lib, "sqlite3_column_count");
  fn_ctext s_ctext = (fn_ctext)dlsym(sq_lib, "sqlite3_column_text");
  fn_fin s_fin = (fn_fin)dlsym(sq_lib, "sqlite3_finalize");
  if (!s_open || !s_close || !s_prep || !s_bcount || !s_btext || !s_step || !s_ccount || !s_ctext || !s_fin) return "ERROR:dlsym";
  void* db = NULL;
  if (s_open(db_path, &db) != 0) { if (db) s_close(db); return "ERROR:open"; }
  void* stmt = NULL;
  if (s_prep(db, sql, -1, &stmt, NULL) != 0) { s_close(db); return "ERROR:prepare"; }
  int bc = s_bcount(stmt);
  const char* ps[3] = { p1 ? p1 : "", p2 ? p2 : "", p3 ? p3 : "" };
  for (int i = 1; i <= bc && i <= 3; i++) { s_btext(stmt, i, ps[i - 1], -1, NULL); }
  size_t cap = 4096, len = 0;
  char* acc = (char*)malloc(cap);
  if (!acc) { s_fin(stmt); s_close(db); return "ERROR:oom"; }
  acc[0] = '\0';
  int rc = 0;
  int rows = 0;
  while ((rc = s_step(stmt)) == 100) {
    int cc = s_ccount(stmt);
    if (rows > 0) {
      if (len + 2 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); }
      acc[len++] = '\n';
    }
    for (int c = 0; c < cc; c++) {
      const char* t = (const char*)s_ctext(stmt, c);
      if (!t) t = "";
      size_t tl = strlen(t);
      while (len + tl + 4 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); }
      if (c > 0) acc[len++] = '\t';
      memcpy(acc + len, t, tl);
      len += tl;
    }
    acc[len] = '\0';
    rows++;
  }
  s_fin(stmt);
  s_close(db);
  if (rc != 101) { free(acc); return "ERROR:step"; }
  if (rows == 0) { free(acc); return "OK"; }
  char* out = dirt_str_alloc(len + 1);
  memcpy(out, acc, len + 1);
  free(acc);
  return out;
}
static const char* dirt_str_strip_quoted(const char* s) {
  if (!s) return "";
  size_t l = strlen(s);
  char* r = dirt_str_alloc(l + 1);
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
  char* r = dirt_str_alloc(n + 1);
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
        out.push_str("typedef enum {\n");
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
                let ps_str = if ps.is_empty() {
                    "void".to_string()
                } else {
                    ps.join(", ")
                };
                out.push_str(&format!(
                    "static {} (*eff__{}__{})({}) = NULL;\n",
                    ret_c, eid, sig.name, ps_str
                ));
            }
        }
        out.push('\n');
    }

    // 5a. Forward declarations for all functions
    for (q, fdecl) in &env.fns {
        if let Decl::Fn {
            export,
            type_params,
            params,
            ret,
            effects,
            ..
        } = fdecl
        {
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

    // 5a2. Emit pure layer method bodies via unified Core IR
    let mut counter = 0u32;
    if target != "wasm" {
        for (lq, (_, methods)) in &env.layers {
            if env.extern_layers.contains(lq) {
                continue;
            }
            let l_ns = lq.rsplit_once('.').map(|(p, _)| p);
            let lid = c_ident(lq);
            for m in methods {
                let core_m = elaborate_layer_method(lq, m, env);
                let ret_c = c_type(&core_m.ret, env, l_ns);
                let ps: Vec<String> = core_m
                    .params
                    .iter()
                    .map(|(pname, pty, _)| format!("{} {}", c_type(pty, env, l_ns), pname))
                    .collect();
                let mut c_env = HashMap::new();
                for (pname, _, _) in &core_m.params {
                    c_env.insert(pname.clone(), pname.clone());
                }
                let mut ctx = EmitCtx::new(target != "wasm");
                let mut body_stmts = String::new();
                if let Ok(res_var) = emit_expr_c(
                    &core_m.body,
                    env,
                    l_ns,
                    &c_env,
                    &mut ctx,
                    &mut body_stmts,
                    &mut counter,
                ) {
                    out.push_str(&format!(
                        "static {} layer__{}__{}({}) {{\n{}  return {};\n}}\n\n",
                        ret_c,
                        lid,
                        core_m.name,
                        ps.join(", "),
                        body_stmts,
                        res_var
                    ));
                }
            }
        }
    }

    // 5b. Functions via unified Core IR (laws & proofs completely erased!)
    let mut main_entry: Option<(String, String)> = None;
    for (q, fdecl) in &env.fns {
        let Some(core_fn) = elaborate_fn(q, fdecl, env) else {
            continue;
        };
        if !core_fn.type_params.is_empty()
            || (target == "wasm" && !core_fn.resolved_effects.is_empty())
        {
            continue;
        }
        let ns = q.rsplit_once('.').map(|(p, _)| p);
        let id = c_ident(q);
        let ret_c = c_type(&core_fn.ret, env, ns);
        if core_fn.params.is_empty() && (q == "main" || q.ends_with(".main")) {
            main_entry = Some((id.clone(), ret_c.clone()));
        }
        let ps: Vec<String> = core_fn
            .params
            .iter()
            .map(|(pname, pty, _)| format!("{} {}", c_type(pty, env, ns), pname))
            .collect();
        let vis = if core_fn.export {
            "DIRT_EXPORT "
        } else {
            "static "
        };
        out.push_str(&format!(
            "{}{} {}({}) {{\n",
            vis,
            ret_c,
            id,
            ps.join(", ")
        ));

        let mut c_env = HashMap::new();
        for (pname, _, _) in &core_fn.params {
            c_env.insert(pname.clone(), pname.clone());
        }
        let mut ctx = EmitCtx::new(target != "wasm");
        let mut body_stmts = String::new();
        let res_var = emit_expr_c(
            &core_fn.body,
            env,
            ns,
            &c_env,
            &mut ctx,
            &mut body_stmts,
            &mut counter,
        )?;
        // If returning a borrowed heap parameter directly, retain so caller owns a fresh refcount!
        if ctx.rc_enabled
            && is_rc_heap_ty(&core_fn.ret)
            && core_fn.params.iter().any(|(pn, _, _)| pn == &res_var)
        {
            body_stmts.push_str(&format!("  dirt_rc_retain({});\n", res_var));
        }
        out.push_str(&body_stmts);
        out.push_str(&format!("  return {};\n}}\n\n", res_var));

        if core_fn.export
            && let Decl::Fn { params, ret, .. } = fdecl
        {
            emit_flat_wasm_bridge(&mut out, q, params, ret, env, ns);
        }
    }

    if target == "exe"
        && let Some((main_id, ret_c)) = main_entry
    {
        if ret_c == "const char*" {
            out.push_str(&format!(
                "int main(int argc, char** argv) {{ g_dirt_argc = argc; g_dirt_argv = argv; printf(\"%s\", {}()); return 0; }}\n",
                main_id
            ));
        } else if ret_c == "uint64_t" {
            out.push_str(&format!(
                "int main(int argc, char** argv) {{ g_dirt_argc = argc; g_dirt_argv = argv; return (int){}(); }}\n",
                main_id
            ));
        } else {
            out.push_str(&format!(
                "int main(int argc, char** argv) {{ g_dirt_argc = argc; g_dirt_argv = argv; (void){}(); return 0; }}\n",
                main_id
            ));
        }
    }

    Ok(out)
}

struct EmitCtx {
    rc_enabled: bool,
    /// Enclosing `provide` (ptr_name, saved_var) stack for LIFO restoration on `?` early return!
    active_provides: Vec<(String, String)>,
    /// Currently live owned heap C variables (Array/Map/Bytes) in the active straight-line scope.
    live_owned: Vec<String>,
    /// C variables bound with `let +x` (reusable — never mutated in place by consuming ops).
    reusable_c_vars: HashSet<String>,
}

impl EmitCtx {
    fn new(rc_enabled: bool) -> Self {
        Self {
            rc_enabled,
            active_provides: Vec::new(),
            live_owned: Vec::new(),
            reusable_c_vars: HashSet::new(),
        }
    }

    fn is_live_owned(&self, c_var: &str) -> bool {
        self.live_owned.iter().any(|v| v == c_var)
    }

    fn take_owned(&mut self, c_var: &str) -> bool {
        if let Some(pos) = self.live_owned.iter().rposition(|v| v == c_var) {
            self.live_owned.remove(pos);
            true
        } else {
            false
        }
    }
}

/// Emit a flat scalar WASM-callable wrapper for `@export` state-machine functions:
/// e.g. `dirt_export_Plow__transition_tag(uint32_t state_tag, uint32_t event_tag) -> int32_t`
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
    let ret_is_res_enum =
        matches!(ret, TypeExpr::Named { name, args } if name == "Result" && args.len() == 2);

    if all_enums && ret_is_res_enum {
        let mut sig_args = Vec::new();
        let mut init_stmts = String::new();
        let mut call_args = Vec::new();
        for p in params {
            let p_c = c_type(&p.ty, env, ns);
            sig_args.push(format!("uint32_t {}_tag", p.name));
            init_stmts.push_str(&format!(
                "  {} {} = {{0}}; {}.tag = ({}__Tag){}_tag;\n",
                p_c, p.name, p.name, p_c, p.name
            ));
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

/// Emit C99 directly from unified, type-annotated `CoreExpr`.
fn emit_expr_c(
    expr: &CoreExpr,
    env: &ModuleEnv,
    ns: Option<&str>,
    c_env: &HashMap<String, String>,
    ctx: &mut EmitCtx,
    stmts: &mut String,
    counter: &mut u32,
) -> Result<String, DirtError> {
    match &expr.kind {
        CoreExprKind::Var(v) => Ok(c_env.get(v).cloned().unwrap_or_else(|| v.clone())),
        CoreExprKind::LitBool(b) => Ok(if *b { "true".into() } else { "false".into() }),
        CoreExprKind::LitU8(n) => Ok(format!("{}ULL", n)),
        CoreExprKind::LitU32(n) => Ok(format!("{}ULL", n)),
        CoreExprKind::LitU64(n) => Ok(format!("{}ULL", n)),
        CoreExprKind::LitI64(n) => Ok(format!("{}LL", n)),
        CoreExprKind::LitStr(s) => Ok(format!("{:?}", s)),
        CoreExprKind::LitUnit => Ok("0".into()),
        CoreExprKind::BinOp { op, lhs, rhs } => {
            let l = emit_expr_c(lhs, env, ns, c_env, ctx, stmts, counter)?;
            let r = emit_expr_c(rhs, env, ns, c_env, ctx, stmts, counter)?;
            let is_str = matches!(&lhs.ty, TypeExpr::Named { name, .. } if name == "String")
                || matches!(&rhs.ty, TypeExpr::Named { name, .. } if name == "String");
            if is_str {
                return match op {
                    BinOp::Eq => Ok(format!("dirt_str_eq({}, {})", l, r)),
                    BinOp::Ne => Ok(format!("(!dirt_str_eq({}, {}))", l, r)),
                    _ => Err(DirtError::new(
                        "CodegenUnsupported",
                        "unsupported string comparison op in C",
                        None,
                    )),
                };
            }
            if matches!(op, BinOp::Eq | BinOp::Ne)
                && let TypeExpr::Named { name, .. } = &lhs.ty
                && let Some(variants) = env.enums.get(&env.resolve_name(name, ns))
            {
                if variants.iter().all(|v| v.fields.is_empty()) {
                    let cmp = if *op == BinOp::Eq { "==" } else { "!=" };
                    return Ok(format!("(({}).tag {} ({}).tag)", l, cmp, r));
                }
                return Err(DirtError::new(
                    "CodegenUnsupported",
                    format!(
                        "structural equality on payload-bearing enum '{}' not yet supported in C",
                        name
                    ),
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
        CoreExprKind::MethodCall { recv, method, args } => {
            let rty = &recv.ty;
            let (cty, max_lit) = match rty {
                TypeExpr::Named { name, .. } if name == "U8" => ("uint8_t", "UINT8_MAX"),
                TypeExpr::Named { name, .. } if name == "U32" => ("uint32_t", "UINT32_MAX"),
                _ => ("uint64_t", "UINT64_MAX"),
            };

            // Consuming RC methods (`push`, `set`, `insert`):
            // - If receiver is a non-reusable live-owned local Var: MOVE it (Perceus in-place reuse!).
            // - If receiver is a reusable (`+x`) or borrowed Var/Field: retain first so callee clones + releases retain!
            // - If receiver is a fresh temp expr: already uniquely owned by this expression!
            if matches!(method.as_str(), "push" | "set" | "insert") {
                let l = emit_expr_c(recv, env, ns, c_env, ctx, stmts, counter)?;
                if ctx.rc_enabled && is_rc_heap_ty(rty) {
                    if let CoreExprKind::Var(_) = &recv.kind {
                        if !ctx.reusable_c_vars.contains(&l) && ctx.take_owned(&l) {
                            // Moved! Callee owns `l` (enables Perceus in-place reuse when rc == 1).
                        } else {
                            stmts.push_str(&format!("  dirt_rc_retain({});\n", l));
                        }
                    } else if matches!(recv.kind, CoreExprKind::FieldAccess { .. }) {
                        stmts.push_str(&format!("  dirt_rc_retain({});\n", l));
                    }
                }
                return match method.as_str() {
                    "push" => {
                        let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                        if ctx.rc_enabled && is_rc_heap_ty(&args[0].ty) {
                            stmts.push_str(&format!("  dirt_rc_retain({});\n", arg0));
                        }
                        Ok(format!(
                            "dirt_array_push({}, (uint64_t)(uintptr_t)({}))",
                            l, arg0
                        ))
                    }
                    "set" => {
                        let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                        let arg1 = emit_expr_c(&args[1], env, ns, c_env, ctx, stmts, counter)?;
                        if ctx.rc_enabled && is_rc_heap_ty(&args[1].ty) {
                            stmts.push_str(&format!("  dirt_rc_retain({});\n", arg1));
                        }
                        Ok(format!(
                            "dirt_array_set({}, {}, (uint64_t)(uintptr_t)({}))",
                            l, arg0, arg1
                        ))
                    }
                    "insert" => {
                        let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                        let arg1 = emit_expr_c(&args[1], env, ns, c_env, ctx, stmts, counter)?;
                        if ctx.rc_enabled && is_rc_heap_ty(&args[1].ty) {
                            stmts.push_str(&format!("  dirt_rc_retain({});\n", arg1));
                        }
                        Ok(format!(
                            "dirt_map_insert({}, {}, (uint64_t)(uintptr_t)({}))",
                            l, arg0, arg1
                        ))
                    }
                    _ => unreachable!(),
                };
            }

            // Borrowing RC methods (`len`, `get_u64`, `get_str`, `contains`):
            // If receiver is an un-bound temporary heap allocation (e.g. `Array::new().push(1).len()`),
            // materialize into `_rcN`, call method, and eagerly release `_rcN`!
            let is_borrowing_heap_temp = ctx.rc_enabled
                && is_rc_heap_ty(rty)
                && matches!(method.as_str(), "len" | "get_u64" | "get_str" | "contains")
                && !matches!(recv.kind, CoreExprKind::Var(_) | CoreExprKind::FieldAccess { .. });

            let l_raw = emit_expr_c(recv, env, ns, c_env, ctx, stmts, counter)?;
            let (l, temp_to_release) = if is_borrowing_heap_temp {
                let tmp = fresh_var(counter, "rc");
                let r_cty = c_type(rty, env, ns);
                stmts.push_str(&format!("  {} {} = {};\n", r_cty, tmp, l_raw));
                (tmp.clone(), Some(tmp))
            } else {
                (l_raw, None)
            };

            let call_res: Result<String, DirtError> = match method.as_str() {
                "len" => {
                    if matches!(rty, TypeExpr::Named { name, .. } if name == "String") {
                        Ok(format!("dirt_str_len({})", l))
                    } else if matches!(rty, TypeExpr::Named { name, .. } if name == "Map") {
                        Ok(format!("dirt_map_len({})", l))
                    } else if matches!(rty, TypeExpr::Named { name, .. } if name == "Bytes") {
                        Ok(format!("dirt_bytes_len({})", l))
                    } else {
                        Ok(format!("dirt_array_len({})", l))
                    }
                }
                "get_u64" => {
                    let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                    if matches!(rty, TypeExpr::Named { name, .. } if name == "Map") {
                        Ok(format!("dirt_map_get_u64({}, {})", l, arg0))
                    } else {
                        Ok(format!("dirt_array_get_u64({}, {})", l, arg0))
                    }
                }
                "get_str" => {
                    let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                    if matches!(rty, TypeExpr::Named { name, .. } if name == "Map") {
                        Ok(format!("dirt_map_get_str({}, {})", l, arg0))
                    } else {
                        Ok(format!("dirt_array_get_str({}, {})", l, arg0))
                    }
                }
                "byte_at" => {
                    let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                    Ok(format!("dirt_str_byte_at({}, {})", l, arg0))
                }
                "escape_c" => Ok(format!("dirt_str_escape_c({})", l)),
                "to_str" => Ok(format!("dirt_u64_to_str((uint64_t)({}))", l)),
                "slice" => {
                    let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                    let arg1 = emit_expr_c(&args[1], env, ns, c_env, ctx, stmts, counter)?;
                    Ok(format!("dirt_str_slice({}, {}, {})", l, arg0, arg1))
                }
                "concat" => {
                    let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                    Ok(format!("dirt_str_concat({}, {})", l, arg0))
                }
                "contains" => {
                    let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                    if matches!(rty, TypeExpr::Named { name, .. } if name == "Map") {
                        Ok(format!("dirt_map_contains({}, {})", l, arg0))
                    } else {
                        Ok(format!("dirt_str_contains({}, {})", l, arg0))
                    }
                }
                "starts_with" => {
                    let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                    Ok(format!("dirt_str_starts_with({}, {})", l, arg0))
                }
                "strip_quoted" => Ok(format!("dirt_str_strip_quoted({})", l)),
                "is_uint" => Ok(format!("dirt_str_is_uint({})", l)),
                "extract_between" => {
                    let arg0 = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
                    let arg1 = emit_expr_c(&args[1], env, ns, c_env, ctx, stmts, counter)?;
                    Ok(format!("dirt_str_extract_between({}, {}, {})", l, arg0, arg1))
                }
                _ => {
                    let r = emit_expr_c(&args[0], env, ns, c_env, ctx, stmts, counter)?;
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
                            let lt = fresh_var(counter, "sa");
                            let rt = fresh_var(counter, "sb");
                            stmts.push_str(&format!(
                                "  {cty} {lt} = ({cty})({l});\n  {cty} {rt} = ({cty})({r});\n"
                            ));
                            Ok(format!(
                                "(({lt} > ({cty})({max_lit} - {rt})) ? ({cty}){max_lit} : ({cty})({lt} + {rt}))"
                            ))
                        }
                        "sat_sub" => {
                            let lt = fresh_var(counter, "sa");
                            let rt = fresh_var(counter, "sb");
                            stmts.push_str(&format!(
                                "  {cty} {lt} = ({cty})({l});\n  {cty} {rt} = ({cty})({r});\n"
                            ));
                            Ok(format!("(({lt} < {rt}) ? ({cty})0 : ({cty})({lt} - {rt}))"))
                        }
                        "bit_and" => Ok(format!("(({cty})(({cty})({l}) & ({cty})({r})))")),
                        "bit_or" => Ok(format!("(({cty})(({cty})({l}) | ({cty})({r})))")),
                        "bit_xor" => Ok(format!("(({cty})(({cty})({l}) ^ ({cty})({r})))")),
                        "shl" => Ok(format!(
                            "(({cty})(({cty})({l}) << (({r}) & {shift_mask})))"
                        )),
                        "shr" => Ok(format!(
                            "(({cty})(({cty})({l}) >> (({r}) & {shift_mask})))"
                        )),
                        other => Err(DirtError::new(
                            "CodegenUnsupported",
                            format!("method '{}' not yet in C codegen", other),
                            None,
                        )),
                    }
                }
            };

            let res = call_res?;
            if let Some(tmp) = temp_to_release {
                let rv = fresh_var(counter, "br");
                let r_cty = if is_unknown_ty(&expr.ty) {
                    "uint64_t".to_string()
                } else {
                    c_type(&expr.ty, env, ns)
                };
                stmts.push_str(&format!("  {} {} = {};\n", r_cty, rv, res));
                stmts.push_str(&format!("  dirt_rc_release({});\n", tmp));
                Ok(rv)
            } else {
                Ok(res)
            }
        }
        CoreExprKind::Call {
            resolved_callee,
            is_effect_op,
            args,
        } => {
            let mut cargs = Vec::new();
            let mut temp_heap_args = Vec::new();
            for a in args {
                let ca = emit_expr_c(a, env, ns, c_env, ctx, stmts, counter)?;
                // Callee borrows heap parameters: if caller passes a fresh temp allocation,
                // materialize it and eagerly release it after the call!
                if ctx.rc_enabled
                    && is_rc_heap_ty(&a.ty)
                    && !matches!(a.kind, CoreExprKind::Var(_) | CoreExprKind::FieldAccess { .. })
                {
                    let tmp = fresh_var(counter, "arg");
                    stmts.push_str(&format!("  {} {} = {};\n", c_type(&a.ty, env, ns), tmp, ca));
                    temp_heap_args.push(tmp.clone());
                    cargs.push(tmp);
                } else {
                    cargs.push(ca);
                }
            }
            let call_expr = if *is_effect_op
                && let Some((eq, mname)) = resolved_callee.rsplit_once('.')
            {
                let ptr = format!("eff__{}__{}", c_ident(eq), mname);
                stmts.push_str(&format!(
                    "  if (!{}) {{ fprintf(stderr, \"error: MissingProvider ({}.{})\\n\"); exit(1); }}\n",
                    ptr, eq, mname
                ));
                format!("{}({})", ptr, cargs.join(", "))
            } else {
                format!("{}({})", c_ident(resolved_callee), cargs.join(", "))
            };
            if !temp_heap_args.is_empty() {
                let rv = fresh_var(counter, "call");
                let r_cty = if is_unknown_ty(&expr.ty) {
                    "__auto_type".to_string()
                } else {
                    c_type(&expr.ty, env, ns)
                };
                stmts.push_str(&format!("  {} {} = {};\n", r_cty, rv, call_expr));
                for t in temp_heap_args {
                    stmts.push_str(&format!("  dirt_rc_release({});\n", t));
                }
                Ok(rv)
            } else {
                Ok(call_expr)
            }
        }
        CoreExprKind::Ctor {
            resolved_ty,
            variant,
            fields,
        } => {
            if resolved_ty == "Array" && variant.as_deref() == Some("new") {
                return Ok("dirt_array_new()".into());
            }
            if resolved_ty == "Map" && variant.as_deref() == Some("new") {
                return Ok("dirt_map_new()".into());
            }
            if resolved_ty == "Bytes" && variant.as_deref() == Some("from_str") {
                let s = emit_expr_c(&fields[0].1, env, ns, c_env, ctx, stmts, counter)?;
                return Ok(format!("dirt_bytes_from_str({})", s));
            }
            if resolved_ty == "Option" {
                let v = variant.as_deref().unwrap_or("");
                let octy = c_type(&expr.ty, env, ns);
                let tmp = fresh_var(counter, "opt");
                stmts.push_str(&format!("  {} {} = {{0}};\n", octy, tmp));
                if v == "Some" {
                    let inner = emit_expr_c(&fields[0].1, env, ns, c_env, ctx, stmts, counter)?;
                    if ctx.rc_enabled
                        && is_rc_heap_ty(&fields[0].1.ty)
                        && matches!(fields[0].1.kind, CoreExprKind::Var(_))
                    {
                        stmts.push_str(&format!("  dirt_rc_retain({});\n", inner));
                    }
                    stmts.push_str(&format!(
                        "  {}.is_some = 1;\n  {}.val = {};\n",
                        tmp, tmp, inner
                    ));
                } else {
                    stmts.push_str(&format!("  {}.is_some = 0;\n", tmp));
                }
                return Ok(tmp);
            }
            if resolved_ty == "Result" {
                let v = variant.as_deref().unwrap_or("");
                let rcty = c_type(&expr.ty, env, ns);
                let inner = emit_expr_c(&fields[0].1, env, ns, c_env, ctx, stmts, counter)?;
                if ctx.rc_enabled
                    && is_rc_heap_ty(&fields[0].1.ty)
                    && matches!(fields[0].1.kind, CoreExprKind::Var(_))
                {
                    stmts.push_str(&format!("  dirt_rc_retain({});\n", inner));
                }
                let tmp = fresh_var(counter, "res");
                stmts.push_str(&format!("  {} {} = {{0}};\n", rcty, tmp));
                if v == "Ok" {
                    stmts.push_str(&format!(
                        "  {}.is_ok = 1;\n  {}.data.ok = {};\n",
                        tmp, tmp, inner
                    ));
                } else {
                    stmts.push_str(&format!(
                        "  {}.is_ok = 0;\n  {}.data.err = {};\n",
                        tmp, tmp, inner
                    ));
                }
                return Ok(tmp);
            }
            let id = c_ident(resolved_ty);
            let tmp = fresh_var(counter, "val");
            stmts.push_str(&format!("  {} {} = {{0}};\n", id, tmp));
            if let Some(vname) = variant {
                stmts.push_str(&format!("  {}.tag = {}__{};\n", tmp, id, vname));
                for (fname, fexpr) in fields {
                    let fv = emit_expr_c(fexpr, env, ns, c_env, ctx, stmts, counter)?;
                    if ctx.rc_enabled
                        && is_rc_heap_ty(&fexpr.ty)
                        && matches!(fexpr.kind, CoreExprKind::Var(_) | CoreExprKind::FieldAccess { .. })
                    {
                        stmts.push_str(&format!("  dirt_rc_retain({});\n", fv));
                    }
                    stmts.push_str(&format!("  {}.data.{}.{} = {};\n", tmp, vname, fname, fv));
                }
            } else {
                if env.errors.contains_key(resolved_ty) {
                    stmts.push_str(&format!("  {}._trace_node = {};\n", tmp, expr.node_id));
                }
                for (fname, fexpr) in fields {
                    let fv = emit_expr_c(fexpr, env, ns, c_env, ctx, stmts, counter)?;
                    if ctx.rc_enabled
                        && is_rc_heap_ty(&fexpr.ty)
                        && matches!(fexpr.kind, CoreExprKind::Var(_) | CoreExprKind::FieldAccess { .. })
                    {
                        stmts.push_str(&format!("  dirt_rc_retain({});\n", fv));
                    }
                    stmts.push_str(&format!("  {}.{} = {};\n", tmp, fname, fv));
                }
            }
            Ok(tmp)
        }
        CoreExprKind::FieldAccess { base, field } => {
            let b = emit_expr_c(base, env, ns, c_env, ctx, stmts, counter)?;
            Ok(format!("{}.{}", b, field))
        }
        CoreExprKind::Let {
            name,
            reusable,
            value,
            body,
        } => {
            let v = emit_expr_c(value, env, ns, c_env, ctx, stmts, counter)?;
            let c_name = if c_env.contains_key(name) || c_env.values().any(|cv| cv == name) {
                fresh_var(counter, name)
            } else {
                name.clone()
            };
            let decl_ty = if is_unknown_ty(&value.ty) {
                "__auto_type".to_string()
            } else {
                c_type(&value.ty, env, ns)
            };
            stmts.push_str(&format!("  {} {} = {};\n", decl_ty, c_name, v));

            let heap_owned = ctx.rc_enabled && is_rc_heap_ty(&value.ty);
            if heap_owned {
                // If aliasing an existing Var or struct field, retain so this binding owns 1 refcount!
                if matches!(
                    value.kind,
                    CoreExprKind::Var(_) | CoreExprKind::FieldAccess { .. }
                ) {
                    stmts.push_str(&format!("  dirt_rc_retain({});\n", c_name));
                }
                ctx.live_owned.push(c_name.clone());
                if *reusable {
                    ctx.reusable_c_vars.insert(c_name.clone());
                }
            }

            let mut next_c_env = c_env.clone();
            next_c_env.insert(name.clone(), c_name.clone());
            let body_res = emit_expr_c(body, env, ns, &next_c_env, ctx, stmts, counter)?;

            if heap_owned {
                ctx.reusable_c_vars.remove(&c_name);
                if ctx.is_live_owned(&c_name) {
                    if body_res == c_name {
                        // Returning `c_name` directly: transfer ownership out of this Let!
                        ctx.take_owned(&c_name);
                    } else {
                        // Materialize body result BEFORE eagerly releasing `c_name`!
                        let lr = fresh_var(counter, "let");
                        let lr_ty = if is_unknown_ty(&body.ty) {
                            "__auto_type".to_string()
                        } else {
                            c_type(&body.ty, env, ns)
                        };
                        stmts.push_str(&format!("  {} {} = {};\n", lr_ty, lr, body_res));
                        ctx.take_owned(&c_name);
                        stmts.push_str(&format!("  dirt_rc_release({});\n", c_name));
                        return Ok(lr);
                    }
                }
            }
            Ok(body_res)
        }
        CoreExprKind::Match { scrutinee, arms } => {
            // Materialize scrutinee ONCE into a temporary so effects never re-execute!
            let scr_raw = emit_expr_c(scrutinee, env, ns, c_env, ctx, stmts, counter)?;
            let scr = fresh_var(counter, "scr");
            let scr_ty = if is_unknown_ty(&scrutinee.ty) {
                "__auto_type".to_string()
            } else {
                c_type(&scrutinee.ty, env, ns)
            };
            stmts.push_str(&format!("  {} {} = {};\n", scr_ty, scr, scr_raw));
            let scr_temp_heap = ctx.rc_enabled
                && is_rc_heap_ty(&scrutinee.ty)
                && !matches!(
                    scrutinee.kind,
                    CoreExprKind::Var(_) | CoreExprKind::FieldAccess { .. }
                );

            let out_var = fresh_var(counter, "m");
            let out_ty = if is_unknown_ty(&expr.ty) {
                "uint64_t".to_string()
            } else {
                c_type(&expr.ty, env, ns)
            };
            stmts.push_str(&format!("  {} {} = {{0}};\n", out_ty, out_var));

            // Treat outer live_owned as borrowed inside arms so branches never conditionally double-free!
            let outer_owned = std::mem::take(&mut ctx.live_owned);
            for (i, arm) in arms.iter().enumerate() {
                let prefix = if i == 0 { "if" } else { "else if" };
                let mut next_c_env = c_env.clone();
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
                        let cv = if c_env.contains_key(v) {
                            fresh_var(counter, v)
                        } else {
                            v.clone()
                        };
                        arm_stmts.push_str(&format!("    {} {} = {};\n", scr_ty, cv, scr));
                        next_c_env.insert(v.clone(), cv);
                    }
                    Pattern::LitBool(b) => {
                        let cond = if *b {
                            scr.clone()
                        } else {
                            format!("!({})", scr)
                        };
                        stmts.push_str(&format!("  {} ({}) {{\n", prefix, cond));
                    }
                    Pattern::LitU64(n) => {
                        stmts.push_str(&format!("  {} ({} == {}ULL) {{\n", prefix, scr, n));
                    }
                    Pattern::Ctor {
                        ty,
                        variant,
                        fields,
                    } => {
                        let vname = variant.as_deref().unwrap_or("");
                        if ty == "Option" {
                            let cond = if vname == "Some" {
                                format!("{}.is_some", scr)
                            } else {
                                format!("!{}.is_some", scr)
                            };
                            stmts.push_str(&format!("  {} ({}) {{\n", prefix, cond));
                            if vname == "Some"
                                && let Some((_, bind)) = fields.first()
                                && bind != "_"
                            {
                                let cv = if c_env.contains_key(bind) {
                                    fresh_var(counter, bind)
                                } else {
                                    bind.clone()
                                };
                                arm_stmts.push_str(&format!(
                                    "    __auto_type {} = {}.val;\n",
                                    cv, scr
                                ));
                                next_c_env.insert(bind.clone(), cv);
                            }
                        } else if ty == "Result" {
                            let cond = if vname == "Ok" {
                                format!("{}.is_ok", scr)
                            } else {
                                format!("!{}.is_ok", scr)
                            };
                            stmts.push_str(&format!("  {} ({}) {{\n", prefix, cond));
                            if let Some((_, bind)) = fields.first()
                                && bind != "_"
                            {
                                let cv = if c_env.contains_key(bind) {
                                    fresh_var(counter, bind)
                                } else {
                                    bind.clone()
                                };
                                let acc = if vname == "Ok" { "ok" } else { "err" };
                                arm_stmts.push_str(&format!(
                                    "    __auto_type {} = {}.data.{};\n",
                                    cv, scr, acc
                                ));
                                next_c_env.insert(bind.clone(), cv);
                            }
                        } else {
                            let q = env.resolve_name(ty, ns);
                            let id = c_ident(&q);
                            stmts.push_str(&format!(
                                "  {} ({}.tag == {}__{}) {{\n",
                                prefix, scr, id, vname
                            ));
                            for (fname, bind) in fields {
                                if bind != "_"
                                    && let Some((_, fty)) =
                                        arm.bindings.iter().find(|(b, _)| b == bind)
                                {
                                    let cv = if c_env.contains_key(bind) {
                                        fresh_var(counter, bind)
                                    } else {
                                        bind.clone()
                                    };
                                    arm_stmts.push_str(&format!(
                                        "    {} {} = {}.data.{}.{};\n",
                                        c_type(fty, env, ns),
                                        cv,
                                        scr,
                                        vname,
                                        fname
                                    ));
                                    next_c_env.insert(bind.clone(), cv);
                                }
                            }
                        }
                    }
                }
                let arm_val = emit_expr_c(
                    &arm.body,
                    env,
                    ns,
                    &next_c_env,
                    ctx,
                    &mut arm_stmts,
                    counter,
                )?;
                // If an arm returns a borrowed outer heap Var directly, retain so Match result owns 1 refcount!
                if ctx.rc_enabled
                    && is_rc_heap_ty(&expr.ty)
                    && matches!(arm.body.kind, CoreExprKind::Var(_))
                    && !ctx.take_owned(&arm_val)
                {
                    arm_stmts.push_str(&format!("    dirt_rc_retain({});\n", arm_val));
                }
                // Release any arm-local owned heap vars left alive
                let rem_arm_owned = std::mem::take(&mut ctx.live_owned);
                for v in rem_arm_owned.into_iter().rev() {
                    if v != arm_val {
                        arm_stmts.push_str(&format!("    dirt_rc_release({});\n", v));
                    }
                }
                stmts.push_str(&arm_stmts);
                stmts.push_str(&format!("    {} = {};\n  }}\n", out_var, arm_val));
            }
            ctx.live_owned = outer_owned;
            if scr_temp_heap {
                stmts.push_str(&format!("  dirt_rc_release({});\n", scr));
            }
            Ok(out_var)
        }
        CoreExprKind::Rewrite { body, .. } => {
            emit_expr_c(body, env, ns, c_env, ctx, stmts, counter)
        }
        CoreExprKind::Provide {
            resolved_layer,
            resolved_effect,
            body,
        } => {
            let Some((_, methods)) = env.layers.get(resolved_layer) else {
                return emit_expr_c(body, env, ns, c_env, ctx, stmts, counter);
            };
            let eid = c_ident(resolved_effect);
            let lid = c_ident(resolved_layer);
            let leaf = resolved_layer
                .rsplit('.')
                .next()
                .unwrap_or(resolved_layer);
            let is_extern = env.extern_layers.contains(resolved_layer);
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
                        ("RealProcess", "run_z3") => "dirt_host_run_z3".to_string(),
                        ("RealSqlite", "exec") => "dirt_host_sqlite_exec".to_string(),
                        ("RealArgs", "arg") => "dirt_host_arg".to_string(),
                        ("RealArgs", "arg_count") => "dirt_host_arg_count".to_string(),
                        ("RealIo", "println") => "dirt_host_println".to_string(),
                        _ => format!("layer__{}__{}", lid, m.name),
                    }
                } else {
                    format!("layer__{}__{}", lid, m.name)
                };
                stmts.push_str(&format!("  {} = {};\n", ptr, target_fn));
                saved.push((ptr.clone(), sav.clone()));
                ctx.active_provides.push((ptr, sav));
            }
            let res = emit_expr_c(body, env, ns, c_env, ctx, stmts, counter)?;
            let pv = fresh_var(counter, "prov");
            let pv_ty = if is_unknown_ty(&body.ty) {
                "__auto_type".to_string()
            } else {
                c_type(&body.ty, env, ns)
            };
            stmts.push_str(&format!("  {} {} = {};\n", pv_ty, pv, res));
            for (ptr, sav) in saved.into_iter().rev() {
                ctx.active_provides.pop();
                stmts.push_str(&format!("  {} = {};\n", ptr, sav));
            }
            Ok(pv)
        }
        CoreExprKind::Try(inner) => {
            // Materialize `?` operand ONCE; on Err, unwind ALL enclosing `provide` pointers LIFO
            // and release ALL live owned locals before returning!
            let iv_raw = emit_expr_c(inner, env, ns, c_env, ctx, stmts, counter)?;
            let iv = fresh_var(counter, "try");
            stmts.push_str(&format!("  __auto_type {} = {};\n", iv, iv_raw));
            stmts.push_str(&format!("  if (!{}.is_ok) {{\n", iv));
            for (ptr, sav) in ctx.active_provides.iter().rev() {
                stmts.push_str(&format!("    {} = {};\n", ptr, sav));
            }
            if ctx.rc_enabled {
                for v in ctx.live_owned.iter().rev() {
                    stmts.push_str(&format!("    dirt_rc_release({});\n", v));
                }
            }
            stmts.push_str(&format!("    return {};\n  }}\n", iv));
            Ok(format!("{}.data.ok", iv))
        }
        _ => Err(DirtError::new(
            "CodegenUnsupported",
            "expression not yet supported in C codegen",
            None,
        )),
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

    let output = cmd.output().map_err(|e| {
        DirtError::new("ToolMissing", format!("failed to run clang: {}", e), None)
    })?;
    let _ = fs::remove_file(&c_path);

    if !output.status.success() {
        return Err(DirtError::new(
            "CompileError",
            String::from_utf8_lossy(&output.stderr).trim().to_string(),
            None,
        ));
    }

    let bytes = fs::metadata(out_path)
        .map(|m| m.len() as usize)
        .unwrap_or(0);
    Ok(bytes)
}
