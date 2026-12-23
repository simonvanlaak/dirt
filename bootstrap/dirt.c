#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#include <dlfcn.h>
#define DIRT_EXPORT __attribute__((visibility("default")))

static bool dirt_str_eq(const char* a, const char* b) {
  if (a == b) return true;
  if (!a || !b) return false;
  while (*a && *b) { if (*a != *b) return false; a++; b++; }
  return *a == *b;
}
typedef void (*DirtDropFn)(void*);
typedef struct DirtRcHeader { uint64_t rc; uint64_t size; DirtDropFn drop; struct DirtRcHeader* prev; struct DirtRcHeader* next; } DirtRcHeader;
typedef struct DirtStrNode { struct DirtStrNode* next; } DirtStrNode;
static DirtRcHeader* g_dirt_rc_head = NULL;
static DirtStrNode* g_dirt_str_head = NULL;
static bool g_dirt_cleanup_reg = false;
static void dirt_rt_cleanup(void) { while (g_dirt_rc_head) { DirtRcHeader* h = g_dirt_rc_head; g_dirt_rc_head = h->next; if (h->drop) h->drop((void*)(h + 1)); free(h); } while (g_dirt_str_head) { DirtStrNode* s = g_dirt_str_head; g_dirt_str_head = s->next; free(s); } }
static void dirt_ensure_cleanup(void) { if (!g_dirt_cleanup_reg) { g_dirt_cleanup_reg = true; atexit(dirt_rt_cleanup); } }
static char* dirt_str_alloc(size_t size) { dirt_ensure_cleanup(); DirtStrNode* n = (DirtStrNode*)calloc(1, sizeof(DirtStrNode) + size); if (!n) abort(); n->next = g_dirt_str_head; g_dirt_str_head = n; return (char*)(n + 1); }
static void* dirt_rc_alloc_drop(size_t size, DirtDropFn drop) { dirt_ensure_cleanup(); DirtRcHeader* h = (DirtRcHeader*)calloc(1, sizeof(DirtRcHeader) + size); if (!h) abort(); h->rc = 1; h->size = (uint64_t)size; h->drop = drop; h->prev = NULL; h->next = g_dirt_rc_head; if (g_dirt_rc_head) g_dirt_rc_head->prev = h; g_dirt_rc_head = h; return (void*)(h + 1); }
static inline void dirt_rc_retain(void* p) { if (p) ((DirtRcHeader*)p - 1)->rc++; }
static inline bool dirt_rc_is_unique(void* p) { return p && ((DirtRcHeader*)p - 1)->rc == 1; }
static inline void dirt_rc_release(void* p) { if (!p) return; DirtRcHeader* h = (DirtRcHeader*)p - 1; if (h->rc == 0) return; if (--h->rc == 0) { if (h->prev) h->prev->next = h->next; else g_dirt_rc_head = h->next; if (h->next) h->next->prev = h->prev; if (h->drop) h->drop(p); free(h); } }
typedef struct { uint64_t len; uint64_t cap; uint64_t* data; } DirtArray;
typedef struct { uint64_t len; uint8_t* data; } DirtBytes;
typedef struct { const char* key; uint64_t val; } DirtMapEntry;
typedef struct { uint64_t len; uint64_t cap; DirtMapEntry* entries; } DirtMap;
static void dirt_array_drop(void* p) { DirtArray* a = (DirtArray*)p; if (a && a->data) { free(a->data); a->data = NULL; } }
static void dirt_bytes_drop(void* p) { DirtBytes* b = (DirtBytes*)p; if (b && b->data) { free(b->data); b->data = NULL; } }
static void dirt_map_drop(void* p) { DirtMap* m = (DirtMap*)p; if (m && m->entries) { free(m->entries); m->entries = NULL; } }
static DirtArray* dirt_array_new(void) { DirtArray* a = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); a->len = 0; a->cap = 4; a->data = (uint64_t*)calloc(4, sizeof(uint64_t)); return a; }
static DirtArray* dirt_array_push(DirtArray* a, uint64_t val) { if (dirt_rc_is_unique(a)) { if (a->len >= a->cap) { a->cap = a->cap ? a->cap * 2 : 4; a->data = (uint64_t*)realloc(a->data, a->cap * sizeof(uint64_t)); } a->data[a->len++] = val; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->cap = a->len + 4; n->len = a->len + 1; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); n->data[a->len] = val; return n; }
static uint64_t dirt_array_len(DirtArray* a) { return a ? a->len : 0; }
static uint64_t dirt_array_get_u64(DirtArray* a, uint64_t i) { return (a && i < a->len) ? a->data[i] : 0; }
static const char* dirt_array_get_str(DirtArray* a, uint64_t i) { return (a && i < a->len && a->data[i]) ? (const char*)(uintptr_t)a->data[i] : ""; }
static DirtArray* dirt_array_set(DirtArray* a, uint64_t i, uint64_t v) { if (!a) return a; if (dirt_rc_is_unique(a)) { if (i < a->len) a->data[i] = v; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->len = a->len; n->cap = a->cap; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); if (i < n->len) n->data[i] = v; return n; }
static DirtMap* dirt_map_new(void) { DirtMap* m = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); m->len = 0; m->cap = 8; m->entries = (DirtMapEntry*)calloc(8, sizeof(DirtMapEntry)); return m; }
static DirtMap* dirt_map_insert(DirtMap* m, const char* k, uint64_t v) { if (dirt_rc_is_unique(m)) { for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) { m->entries[i].val = v; return m; } } if (m->len >= m->cap) { m->cap = m->cap ? m->cap * 2 : 8; m->entries = (DirtMapEntry*)realloc(m->entries, m->cap * sizeof(DirtMapEntry)); } m->entries[m->len].key = k; m->entries[m->len].val = v; m->len++; return m; } DirtMap* n = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); n->cap = m->len + 8; n->len = m->len; n->entries = (DirtMapEntry*)malloc(n->cap * sizeof(DirtMapEntry)); if (m->len > 0) memcpy(n->entries, m->entries, m->len * sizeof(DirtMapEntry)); for (uint64_t i = 0; i < n->len; i++) { if (dirt_str_eq(n->entries[i].key, k)) { n->entries[i].val = v; return n; } } n->entries[n->len].key = k; n->entries[n->len].val = v; n->len++; return n; }
static bool dirt_map_contains(DirtMap* m, const char* k) { if (!m) return false; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return true; } return false; }
static uint64_t dirt_map_len(DirtMap* m) { return m ? m->len : 0; }
static uint64_t dirt_map_get_u64(DirtMap* m, const char* k) { if (!m) return 0; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return m->entries[i].val; } return 0; }
static const char* dirt_map_get_str(DirtMap* m, const char* k) { if (!m) return ""; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k) && m->entries[i].val) return (const char*)(uintptr_t)m->entries[i].val; } return ""; }
static DirtBytes* dirt_bytes_from_str(const char* s) { size_t l = s ? strlen(s) : 0; DirtBytes* b = (DirtBytes*)dirt_rc_alloc_drop(sizeof(DirtBytes), dirt_bytes_drop); b->len = (uint64_t)l; b->data = (uint8_t*)malloc(l + 1); if (l) memcpy(b->data, s, l); b->data[l] = 0; return b; }
static uint64_t dirt_bytes_len(DirtBytes* b) { return b ? b->len : 0; }
static uint64_t dirt_str_len(const char* s) { return s ? (uint64_t)strlen(s) : 0; }
static uint64_t dirt_str_byte_at(const char* s, uint64_t i) { if (!s) return 0; size_t l = strlen(s); return i < l ? (uint64_t)(unsigned char)s[i] : 0; }
static const char* dirt_u64_to_str(uint64_t n) { char* buf = dirt_str_alloc(32); snprintf(buf, 32, "%llu", (unsigned long long)n); return buf; }
static const char* dirt_str_concat(const char* a, const char* b) { size_t la = a ? strlen(a) : 0, lb = b ? strlen(b) : 0; char* r = dirt_str_alloc(la + lb + 1); if (la) memcpy(r, a, la); if (lb) memcpy(r + la, b, lb); r[la + lb] = '\0'; return r; }
static const char* dirt_str_slice(const char* s, uint64_t start, uint64_t end) { size_t l = s ? strlen(s) : 0; if (start > l) start = l; if (end > l) end = l; if (end < start) end = start; size_t n = (size_t)(end - start); char* r = dirt_str_alloc(n + 1); if (n) memcpy(r, s + start, n); r[n] = '\0'; return r; }
static bool dirt_str_contains(const char* s, const char* sub) { return s && sub && strstr(s, sub) != NULL; }
static bool dirt_str_starts_with(const char* s, const char* pre) { return s && pre && strncmp(s, pre, strlen(pre)) == 0; }
static int g_dirt_argc = 0;
static char** g_dirt_argv = NULL;
static uint64_t dirt_host_arg_count(void) { return (uint64_t)g_dirt_argc; }
static const char* dirt_host_arg(uint64_t idx) { return (idx < (uint64_t)g_dirt_argc && g_dirt_argv) ? g_dirt_argv[idx] : ""; }
static bool dirt_host_println(const char* s) { printf("%s\n", s ? s : ""); return true; }
static uint64_t dirt_host_clock_now(void) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL); }
static const char* dirt_host_fs_read(const char* path) { FILE* f = fopen(path, "rb"); if (!f) return ""; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); char* buf = dirt_str_alloc((size_t)(sz > 0 ? sz : 0) + 1); if (sz > 0) { size_t _rd = fread(buf, 1, (size_t)sz, f); (void)_rd; } buf[sz > 0 ? sz : 0] = '\0'; fclose(f); return buf; }
static bool dirt_host_fs_write(const char* path, const char* content) { FILE* f = fopen(path, "wb"); if (!f) return false; size_t len = strlen(content); bool ok = fwrite(content, 1, len, f) == len; fclose(f); return ok; }
static int64_t dirt_host_compile_c(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp("clang", "clang", "-O3", "-Wno-parentheses-equality", "-Wl,--build-id=none", c_path, "-o", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }
static int64_t dirt_host_compile_wasm(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp("clang", "clang", "--target=wasm32", "-O3", "-Wno-parentheses-equality", "-nostdlib", "-Wl,--no-entry", "-Wl,--export-all", c_path, "-o", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }
static const char* dirt_host_run_z3(const char* smt_path) { if (!smt_path) return "error"; int pfd[2]; if (pipe(pfd) != 0) return "error"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return "error"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); close(pfd[0]); close(pfd[1]); execlp("z3", "z3", "-T:1", smt_path, (char*)NULL); _exit(127); } close(pfd[1]); char buf[256]; size_t total = 0; ssize_t n = 0; while (total + 1 < sizeof(buf) && (n = read(pfd[0], buf + total, sizeof(buf) - 1 - total)) > 0) total += (size_t)n; close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); buf[total] = '\0'; size_t ll = 0; while (ll < total && buf[ll] != '\n' && buf[ll] != '\r') ll++; char* r = dirt_str_alloc(ll + 1); if (ll) memcpy(r, buf, ll); r[ll] = '\0'; return r; }
static const char* dirt_host_run_bin_out(const char* bin, const char* a1, const char* a2, const char* a3, const char* a4, const char* a5) { if (!bin) return "127\n"; int pfd[2]; if (pipe(pfd) != 0) return "127\n"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return "127\n"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); dup2(pfd[1], STDERR_FILENO); close(pfd[0]); close(pfd[1]); char* argv[7]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; if (a3 && a3[0]) argv[k++] = (char*)a3; if (a4 && a4[0]) argv[k++] = (char*)a4; if (a5 && a5[0]) argv[k++] = (char*)a5; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(pfd[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(pfd[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\0'; } close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, "%d\n%s", code, acc); free(acc); return r; }
static const char* dirt_host_sqlite_exec(const char* db_path, const char* sql, const char* p1, const char* p2, const char* p3) { if (!db_path || !sql) return "ERROR"; static void* sq_lib = NULL; if (!sq_lib) sq_lib = dlopen("libsqlite3.so.0", RTLD_LAZY); if (!sq_lib) sq_lib = dlopen("libsqlite3.so", RTLD_LAZY); if (!sq_lib) return "ERROR"; typedef int (*fn_open)(const char*, void**); typedef int (*fn_close)(void*); typedef int (*fn_prep)(void*, const char*, int, void**, const char**); typedef int (*fn_bcount)(void*); typedef int (*fn_btext)(void*, int, const char*, int, void(*)(void*)); typedef int (*fn_step)(void*); typedef int (*fn_ccount)(void*); typedef const unsigned char* (*fn_ctext)(void*, int); typedef int (*fn_fin)(void*); fn_open s_open = (fn_open)dlsym(sq_lib, "sqlite3_open"); fn_close s_close = (fn_close)dlsym(sq_lib, "sqlite3_close"); fn_prep s_prep = (fn_prep)dlsym(sq_lib, "sqlite3_prepare_v2"); fn_bcount s_bcount = (fn_bcount)dlsym(sq_lib, "sqlite3_bind_parameter_count"); fn_btext s_btext = (fn_btext)dlsym(sq_lib, "sqlite3_bind_text"); fn_step s_step = (fn_step)dlsym(sq_lib, "sqlite3_step"); fn_ccount s_ccount = (fn_ccount)dlsym(sq_lib, "sqlite3_column_count"); fn_ctext s_ctext = (fn_ctext)dlsym(sq_lib, "sqlite3_column_text"); fn_fin s_fin = (fn_fin)dlsym(sq_lib, "sqlite3_finalize"); if (!s_open || !s_close || !s_prep || !s_bcount || !s_btext || !s_step || !s_ccount || !s_ctext || !s_fin) return "ERROR"; void* db = NULL; if (s_open(db_path, &db) != 0) { if (db) s_close(db); return "ERROR"; } void* stmt = NULL; if (s_prep(db, sql, -1, &stmt, NULL) != 0) { s_close(db); return "ERROR"; } int bc = s_bcount(stmt); const char* ps[3] = { p1 ? p1 : "", p2 ? p2 : "", p3 ? p3 : "" }; for (int i = 1; i <= bc && i <= 3; i++) s_btext(stmt, i, ps[i - 1], -1, NULL); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; int rc = 0; int rows = 0; while ((rc = s_step(stmt)) == 100) { int cc = s_ccount(stmt); if (rows > 0) { if (len + 2 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } acc[len++] = '\n'; } for (int c = 0; c < cc; c++) { const char* t = (const char*)s_ctext(stmt, c); if (!t) t = ""; size_t tl = strlen(t); while (len + tl + 4 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } if (c > 0) acc[len++] = '\t'; memcpy(acc + len, t, tl); len += tl; } acc[len] = '\0'; rows++; } s_fin(stmt); s_close(db); if (rc != 101) { free(acc); return "ERROR"; } if (rows == 0) { free(acc); return "OK"; } char* out = dirt_str_alloc(len + 1); memcpy(out, acc, len + 1); free(acc); return out; }

typedef enum {
  TypeTag__TyBool = 0,
  TypeTag__TyU8 = 1,
  TypeTag__TyU32 = 2,
  TypeTag__TyU64 = 3,
  TypeTag__TyStr = 4,
} TypeTag__Tag;
typedef struct { TypeTag__Tag tag; } TypeTag;

typedef enum {
  OpKind__OpEq = 0,
  OpKind__OpAdd = 1,
  OpKind__OpAnd = 2,
} OpKind__Tag;
typedef struct { OpKind__Tag tag; } OpKind;

typedef struct {
  DirtArray* kinds;
  DirtArray* texts;
  DirtArray* lines;
  DirtArray* cols;
  DirtArray* offsets;
  const char* err;
} TokStream;

typedef struct {
  DirtArray* names;
  DirtArray* kinds;
  DirtArray* srcs;
  DirtArray* tstarts;
  DirtArray* tends;
  DirtMap* name_set;
  const char* err;
} SplitRes;

typedef struct {
  uint64_t pos;
  uint64_t line;
  uint64_t col;
} WsRes;

typedef struct {
  DirtMap* eff_ret;
  DirtMap* eff_methods;
  DirtMap* layer_eff;
  DirtMap* layer_extern;
  DirtMap* fn_ret;
  DirtMap* fn_needs;
  DirtMap* fn_export;
  DirtMap* struct_fields;
  DirtMap* enum_set;
  const char* c_types;
  const char* c_effs;
  const char* c_fwd;
  const char* wasm_fwd;
  const char* smt_sorts;
  const char* smt_ctors;
  const char* main_ret;
  const char* err;
} SymTables;

typedef struct {
  uint64_t pos;
  const char* bty;
  const char* cty;
} TypeRes;

typedef struct {
  uint64_t pos;
  const char* c_params;
  const char* c_types;
  const char* smt_params;
  const char* smt_decls;
  const char* first_param;
  const char* param_names_csv;
  DirtMap* vtypes;
} ParamsRes;

typedef struct {
  uint64_t pos;
  const char* stmts;
  const char* expr;
  const char* ty;
  uint64_t counter;
  const char* err;
} ExprRes;

typedef struct {
  uint64_t pos;
  const char* tags_c;
  const char* union_c;
  const char* smt_ctors;
  bool has_payload;
  DirtMap* struct_fields;
} EnumRes;

typedef struct {
  uint64_t pos;
  const char* stmts;
  DirtMap* vtypes;
} PatRes;

typedef struct {
  const char* pre;
  const char* post;
} GenTypesRes;

typedef struct {
  const char* c_code;
  const char* wasm_code;
  DirtArray* law_names;
  DirtArray* law_smts;
  const char* err;
} CompileRes;

static const char* (*eff__Fs__read_file)(const char*) = NULL;
static bool (*eff__Fs__write_file)(const char*, const char*) = NULL;
static int64_t (*eff__Process__compile_c)(const char*, const char*) = NULL;
static int64_t (*eff__Process__compile_wasm)(const char*, const char*) = NULL;
static const char* (*eff__Process__run_z3)(const char*) = NULL;
static const char* (*eff__Process__run_bin_out)(const char*, const char*, const char*, const char*, const char*, const char*) = NULL;
static const char* (*eff__Sqlite__exec)(const char*, const char*, const char*, const char*, const char*) = NULL;
static uint64_t (*eff__Args__arg_count)(void) = NULL;
static const char* (*eff__Args__arg)(uint64_t) = NULL;
static bool (*eff__Io__println)(const char*) = NULL;

static bool fn_u__check_op_types(OpKind op, TypeTag lhs, TypeTag rhs);
static DirtArray* fn_u__empty_u64s();
static DirtArray* fn_u__empty_strs();
static DirtMap* fn_u__empty_str_map();
static DirtMap* fn_u__empty_u64_map();
static bool fn_u__is_ws(uint64_t b);
static bool fn_u__is_digit(uint64_t b);
static bool fn_u__is_upper(uint64_t b);
static bool fn_u__is_lower(uint64_t b);
static bool fn_u__is_ident_start(uint64_t b);
static bool fn_u__is_ident_cont(uint64_t b);
static const char* fn_u__hex_nibble(uint64_t n);
static const char* fn_u__u64_to_hex_loop(uint64_t rem, uint64_t val, uint64_t shift, const char* acc);
static uint64_t fn_u__fnv1a_loop(uint64_t rem, const char* s, uint64_t idx, uint64_t h);
static const char* fn_u__content_hash(const char* src);
static bool fn_u__is_int_type(const char* t);
static bool fn_u__is_copy_type(const char* t);
static bool fn_u__types_compat(const char* a, const char* b);
static const char* fn_u__smt_sort_of(const char* bty, DirtMap* enum_set);
static const char* fn_u__smt_range_assert(const char* pname, const char* bty);
static const char* fn_u__repeat_char(uint64_t rem, const char* ch, const char* acc);
static const char* fn_u__fmt_diag(const char* code, TokStream ts, uint64_t pos, const char* detail, const char* hint);
static WsRes fn_u__scan_ws(uint64_t rem, const char* src, uint64_t pos, uint64_t line, uint64_t col);
static uint64_t fn_u__scan_ident(uint64_t rem, const char* src, uint64_t pos);
static uint64_t fn_u__scan_int(uint64_t rem, const char* src, uint64_t pos);
static uint64_t fn_u__scan_str(uint64_t rem, const char* src, uint64_t pos, bool escaped);
static TokStream fn_u__lex_loop(uint64_t rem, const char* src, uint64_t pos, uint64_t line, uint64_t col, DirtArray* kinds, DirtArray* texts, DirtArray* lines, DirtArray* cols, DirtArray* offsets);
static TokStream fn_u__lex_source(const char* src);
static const char* fn_u__mangle_type_loop(uint64_t rem, const char* s, uint64_t idx, const char* acc);
static const char* fn_u__mangle_type_name(const char* bty);
static uint64_t fn_u__find_top_comma(uint64_t rem, const char* s, uint64_t idx, uint64_t depth);
static const char* fn_u__opt_inner(const char* bty);
static const char* fn_u__res_ok_ty(const char* bty);
static const char* fn_u__res_err_ty(const char* bty);
static bool fn_u__is_builtin_c_type(const char* bty);
static const char* fn_u__c_type_of(const char* bty);
static ExprRes fn_u__collect_angles(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth, const char* acc);
static uint64_t fn_u__skip_braced(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth);
static TypeRes fn_u__parse_type_ref(TokStream ts, uint64_t pos);
static ParamsRes fn_u__parse_params_loop(uint64_t rem, TokStream ts, uint64_t pos, const char* c_params, const char* c_types, const char* smt_params, const char* smt_decls, const char* first_param, const char* pnames_csv, DirtMap* vtypes, DirtMap* enum_set, bool first);
static ParamsRes fn_u__parse_params(TokStream ts, uint64_t pos, DirtMap* enum_set);
static ExprRes fn_u__parse_needs_csv(uint64_t rem, TokStream ts, uint64_t pos, const char* acc);
static uint64_t fn_u__scan_csv_item(uint64_t rem, const char* s, uint64_t idx);
static DirtMap* fn_u__insert_effs_csv(uint64_t rem, const char* csv, uint64_t idx, DirtMap* vt);
static bool fn_u__check_effs_allowed(uint64_t rem, const char* csv, uint64_t idx, DirtMap* vt);
static EnumRes fn_u__collect_enum_variants(uint64_t rem, TokStream ts, uint64_t pos, const char* ename, uint64_t idx, const char* c_acc, const char* u_acc, const char* smt_acc, bool has_payload, DirtMap* sf);
static GenTypesRes fn_u__collect_generic_typedefs_loop(uint64_t rem, TokStream ts, uint64_t pos, DirtMap* seen, const char* pre, const char* post);
static PatRes fn_u__parse_pat_fields(uint64_t rem, TokStream ts, uint64_t pos, const char* pfx, const char* scr_v, const char* vname, SymTables syms, DirtMap* vtypes, const char* stmts_acc);
static SymTables fn_u__collect_struct_fields(uint64_t rem, TokStream ts, uint64_t pos, const char* sname, const char* acc, DirtMap* sf);
static SymTables fn_u__collect_effect_methods(uint64_t rem, TokStream ts, uint64_t pos, const char* ename, SymTables syms, const char* mlist);
static uint64_t fn_u__parse_u64_str(uint64_t rem, const char* s, uint64_t idx, uint64_t acc);
static uint64_t fn_u__str_to_u64(const char* s);
static SymTables fn_u__collect_decls_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, uint64_t pending_exp);
static const char* fn_u__host_fn_for(const char* lname, const char* mname);
static ExprRes fn_u__emit_provide_setup(uint64_t rem, const char* mlist, uint64_t idx, const char* ename, const char* lname, uint64_t is_ext, uint64_t counter, const char* setup_acc, const char* restore_acc);
static uint64_t fn_u__binop_prec(uint64_t k);
static bool fn_u__check_binop_ok(uint64_t k, const char* lty, const char* rty);
static const char* fn_u__emit_binop_c(uint64_t k, const char* l, const char* lty, const char* r, const char* rty, bool is_enum);
static const char* fn_u__emit_binop_smt(uint64_t k, const char* l, const char* r);
static bool fn_u__check_sat_sub_descent(TokStream ts, uint64_t arg_pos, const char* p0);
static uint64_t fn_u__count_var_uses(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* vname, uint64_t count, uint64_t depth);
static ExprRes fn_u__emit_smt_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* aux_s);
static ExprRes fn_u__emit_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* lhs_stmts, const char* aux_s);
static ExprRes fn_u__emit_layer_methods(uint64_t rem, TokStream ts, uint64_t pos, const char* lname, SymTables syms, const char* c_acc, const char* smt_acc);
static CompileRes fn_u__emit_fns_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, const char* acc, const char* wasm_acc, const char* smt_fns, DirtArray* law_names, DirtArray* law_smts);
static const char* fn_u__emit_c_runtime();
static CompileRes fn_u__compile_dirt_source(const char* src);
static uint64_t fn_u__verify_laws_loop(uint64_t rem, uint64_t idx, DirtArray* law_names, DirtArray* law_smts, const char* tmp_prefix, const char* db_path, const char* branch);
static uint64_t fn_u__compile_file(const char* src, const char* out_path);
static SplitRes fn_u__split_decls_loop(uint64_t rem, const char* src, TokStream ts, uint64_t pos, uint64_t attr_start, bool has_attr, DirtArray* names, DirtArray* kinds, DirtArray* srcs, DirtArray* tstarts, DirtArray* tends, DirtMap* name_set);
static uint64_t fn_u__index_def_deps_loop(uint64_t rem, const char* db, const char* branch, const char* dname, TokStream ts, uint64_t pos, uint64_t end_pos, DirtMap* name_set, DirtMap* seen);
static uint64_t fn_u__store_split_defs_loop(uint64_t rem, uint64_t idx, const char* db, const char* branch, TokStream ts, SplitRes sr);
static uint64_t fn_u__db_init(const char* db);
static uint64_t fn_u__db_tee_batch(const char* db, const char* branch, const char* file_path);
static uint64_t fn_u__db_tee(const char* db, const char* branch, const char* name, const char* file_path);
static uint64_t fn_u__db_mv(const char* db, const char* branch, const char* old_name, const char* new_name);
static uint64_t fn_u__db_rm(const char* db, const char* branch, const char* name);
static uint64_t fn_u__db_deps(const char* db, const char* branch, const char* name);
static uint64_t fn_u__db_callers(const char* db, const char* branch, const char* name);
static const char* fn_u__db_load_branch_src(const char* db, const char* branch);
static uint64_t fn_u__db_sql(const char* db, const char* query);
static uint64_t fn_u__db_check(const char* db, const char* branch);
static uint64_t fn_u__db_merge(const char* db, const char* src_branch);
static uint64_t fn_u__db_build(const char* db, const char* branch, const char* out_path);
static uint64_t fn_u__db_build_wasm(const char* db, const char* branch, const char* out_path);
static uint64_t fn_u__print_guide();
static uint64_t fn_u__run_compiler();
static uint64_t fn_u__main();

static bool fn_u__check_op_types(OpKind op, TypeTag lhs, TypeTag rhs) {
  __auto_type _scr1 = op;
  bool _m2 = {0};
  if (_scr1.tag == OpKind__OpEq) {
    _m2 = ((lhs).tag == (rhs).tag);
  }
  else if (_scr1.tag == OpKind__OpAnd) {
  __auto_type _scr3 = lhs;
  bool _m4 = {0};
  if (_scr3.tag == TypeTag__TyBool) {
  __auto_type _scr5 = rhs;
  bool _m6 = {0};
  if (_scr5.tag == TypeTag__TyBool) {
    _m6 = true;
  }
  else {
    _m6 = false;
  }
    _m4 = _m6;
  }
  else {
    _m4 = false;
  }
    _m2 = _m4;
  }
  else if (_scr1.tag == OpKind__OpAdd) {
  __auto_type _scr7 = lhs;
  bool _m8 = {0};
  if (_scr7.tag == TypeTag__TyU64) {
  __auto_type _scr9 = rhs;
  bool _m10 = {0};
  if (_scr9.tag == TypeTag__TyU64) {
    _m10 = true;
  }
  else {
    _m10 = false;
  }
    _m8 = _m10;
  }
  else {
    _m8 = false;
  }
    _m2 = _m8;
  }
  return _m2;
}

static DirtArray* fn_u__empty_u64s() {
  return dirt_array_new();
}

static DirtArray* fn_u__empty_strs() {
  return dirt_array_new();
}

static DirtMap* fn_u__empty_str_map() {
  return dirt_map_new();
}

static DirtMap* fn_u__empty_u64_map() {
  return dirt_map_new();
}

static bool fn_u__is_ws(uint64_t b) {
  return ((((b == 32ULL) || (b == 10ULL)) || (b == 13ULL)) || (b == 9ULL));
}

static bool fn_u__is_digit(uint64_t b) {
  return ((b >= 48ULL) && (b <= 57ULL));
}

static bool fn_u__is_upper(uint64_t b) {
  return ((b >= 65ULL) && (b <= 90ULL));
}

static bool fn_u__is_lower(uint64_t b) {
  return ((b >= 97ULL) && (b <= 122ULL));
}

static bool fn_u__is_ident_start(uint64_t b) {
  return ((fn_u__is_upper(b) || fn_u__is_lower(b)) || (b == 95ULL));
}

static bool fn_u__is_ident_cont(uint64_t b) {
  return (fn_u__is_ident_start(b) || fn_u__is_digit(b));
}

static const char* fn_u__hex_nibble(uint64_t n) {
  __auto_type v = ((uint64_t)((uint64_t)(n) & (uint64_t)(15ULL)));
  const char* _if15 = {0};
  if ((v == 0ULL)) {
    _if15 = "0";
  } else {
  const char* _if14 = {0};
  if ((v == 1ULL)) {
    _if14 = "1";
  } else {
  const char* _if13 = {0};
  if ((v == 2ULL)) {
    _if13 = "2";
  } else {
  const char* _if12 = {0};
  if ((v == 3ULL)) {
    _if12 = "3";
  } else {
  const char* _if11 = {0};
  if ((v == 4ULL)) {
    _if11 = "4";
  } else {
  const char* _if10 = {0};
  if ((v == 5ULL)) {
    _if10 = "5";
  } else {
  const char* _if9 = {0};
  if ((v == 6ULL)) {
    _if9 = "6";
  } else {
  const char* _if8 = {0};
  if ((v == 7ULL)) {
    _if8 = "7";
  } else {
  const char* _if7 = {0};
  if ((v == 8ULL)) {
    _if7 = "8";
  } else {
  const char* _if6 = {0};
  if ((v == 9ULL)) {
    _if6 = "9";
  } else {
  const char* _if5 = {0};
  if ((v == 10ULL)) {
    _if5 = "a";
  } else {
  const char* _if4 = {0};
  if ((v == 11ULL)) {
    _if4 = "b";
  } else {
  const char* _if3 = {0};
  if ((v == 12ULL)) {
    _if3 = "c";
  } else {
  const char* _if2 = {0};
  if ((v == 13ULL)) {
    _if2 = "d";
  } else {
  const char* _if1 = {0};
  if ((v == 14ULL)) {
    _if1 = "e";
  } else {
    _if1 = "f";
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
    _if9 = _if8;
  }
    _if10 = _if9;
  }
    _if11 = _if10;
  }
    _if12 = _if11;
  }
    _if13 = _if12;
  }
    _if14 = _if13;
  }
    _if15 = _if14;
  }
  return _if15;
}

static const char* fn_u__u64_to_hex_loop(uint64_t rem, uint64_t val, uint64_t shift, const char* acc) {
_tco:;
  const char* _if9 = {0};
  if ((rem == 0ULL)) {
    _if9 = acc;
  } else {
  __auto_type nib = fn_u__hex_nibble(((uint64_t)((uint64_t)(val) >> ((shift) & 63U))));
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  uint64_t _sa5 = (uint64_t)(shift);
  uint64_t _sb6 = (uint64_t)(4ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = val;
  __auto_type _ta7 = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  __auto_type _ta8 = dirt_str_concat(acc, nib);
  rem = _ta3;
  val = _ta4;
  shift = _ta7;
  acc = _ta8;
  goto _tco;
    _if9 = (const char*){0};
  }
  return _if9;
}

static uint64_t fn_u__fnv1a_loop(uint64_t rem, const char* s, uint64_t idx, uint64_t h) {
_tco:;
  uint64_t _if8 = {0};
  if ((rem == 0ULL)) {
    _if8 = h;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  uint64_t _if7 = {0};
  if ((b == 0ULL)) {
    _if7 = h;
  } else {
  __auto_type nh = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(h) ^ (uint64_t)(b)))) * (uint64_t)(1099511628211ULL)));
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = s;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta6 = nh;
  rem = _ta3;
  s = _ta4;
  idx = _ta5;
  h = _ta6;
  goto _tco;
    _if7 = (uint64_t){0};
  }
    _if8 = _if7;
  }
  return _if8;
}

static const char* fn_u__content_hash(const char* src) {
  __auto_type h = fn_u__fnv1a_loop(((uint64_t)((uint64_t)(dirt_str_len(src)) + (uint64_t)(1ULL))), src, 0ULL, 14695981039346656037ULL);
  return fn_u__u64_to_hex_loop(16ULL, h, 60ULL, "");
}

static bool fn_u__is_int_type(const char* t) {
  return ((((dirt_str_eq(t, "U8") || dirt_str_eq(t, "U32")) || dirt_str_eq(t, "U64")) || dirt_str_eq(t, "I64")) || dirt_str_eq(t, "Nat"));
}

static bool fn_u__is_copy_type(const char* t) {
  return ((dirt_str_eq(t, "Bool") || dirt_str_eq(t, "Unit")) || fn_u__is_int_type(t));
}

static bool fn_u__types_compat(const char* a, const char* b) {
  bool _if4 = {0};
  if (dirt_str_eq(a, b)) {
    _if4 = true;
  } else {
  bool _if3 = {0};
  if ((fn_u__is_int_type(a) && fn_u__is_int_type(b))) {
    _if3 = true;
  } else {
  bool _if2 = {0};
  if ((((dirt_str_eq(a, "Array") && dirt_str_starts_with(b, "Array<"))) || ((dirt_str_eq(b, "Array") && dirt_str_starts_with(a, "Array<"))))) {
    _if2 = true;
  } else {
  bool _if1 = {0};
  if ((((dirt_str_eq(a, "Map") && dirt_str_starts_with(b, "Map<"))) || ((dirt_str_eq(b, "Map") && dirt_str_starts_with(a, "Map<"))))) {
    _if1 = true;
  } else {
    _if1 = false;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
  return _if4;
}

static const char* fn_u__smt_sort_of(const char* bty, DirtMap* enum_set) {
  const char* _if3 = {0};
  if (dirt_str_eq(bty, "Bool")) {
    _if3 = "Bool";
  } else {
  const char* _if2 = {0};
  if ((fn_u__is_int_type(bty) || dirt_str_eq(bty, "Unit"))) {
    _if2 = "Int";
  } else {
  const char* _if1 = {0};
  if (dirt_map_contains(enum_set, bty)) {
    _if1 = bty;
  } else {
    _if1 = "";
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
  return _if3;
}

static const char* fn_u__smt_range_assert(const char* pname, const char* bty) {
  const char* _if4 = {0};
  if (dirt_str_eq(bty, "U8")) {
    _if4 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(assert (and (>= v__", pname), " 0) (< v__"), pname), " 256)))\n");
  } else {
  const char* _if3 = {0};
  if (dirt_str_eq(bty, "U32")) {
    _if3 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(assert (and (>= v__", pname), " 0) (< v__"), pname), " 4294967296)))\n");
  } else {
  const char* _if2 = {0};
  if (dirt_str_eq(bty, "U64")) {
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(assert (and (>= v__", pname), " 0) (< v__"), pname), " 18446744073709551616)))\n");
  } else {
  const char* _if1 = {0};
  if (dirt_str_eq(bty, "Nat")) {
    _if1 = dirt_str_concat(dirt_str_concat("(assert (>= v__", pname), " 0))\n");
  } else {
    _if1 = "";
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
  return _if4;
}

static const char* fn_u__repeat_char(uint64_t rem, const char* ch, const char* acc) {
_tco:;
  const char* _if6 = {0};
  if ((rem == 0ULL)) {
    _if6 = acc;
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ch;
  __auto_type _ta5 = dirt_str_concat(acc, ch);
  rem = _ta3;
  ch = _ta4;
  acc = _ta5;
  goto _tco;
    _if6 = (const char*){0};
  }
  return _if6;
}

static const char* fn_u__fmt_diag(const char* code, TokStream ts, uint64_t pos, const char* detail, const char* hint) {
  __auto_type ln = dirt_array_get_u64((ts).lines, pos);
  __auto_type cl = dirt_array_get_u64((ts).cols, pos);
  __auto_type tok = dirt_array_get_str((ts).texts, pos);
  __auto_type base = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(code, " at "), dirt_u64_to_str((uint64_t)(ln))), ":"), dirt_u64_to_str((uint64_t)(cl))), " (token '"), tok), "'): "), detail);
  const char* _if1 = {0};
  if (dirt_str_eq(hint, "")) {
    _if1 = base;
  } else {
    _if1 = dirt_str_concat(dirt_str_concat(base, " | hint: "), hint);
  }
  return _if1;
}

static WsRes fn_u__scan_ws(uint64_t rem, const char* src, uint64_t pos, uint64_t line, uint64_t col) {
_tco:;
  WsRes _if19 = {0};
  if ((rem == 0ULL)) {
  WsRes _st1 = {0};
  _st1.pos = pos;
  _st1.line = line;
  _st1.col = col;
    _if19 = _st1;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  WsRes _if18 = {0};
  if ((b == 10ULL)) {
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = src;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta7 = ((uint64_t)((uint64_t)(line) + (uint64_t)(1ULL)));
  __auto_type _ta8 = 1ULL;
  rem = _ta4;
  src = _ta5;
  pos = _ta6;
  line = _ta7;
  col = _ta8;
  goto _tco;
    _if18 = (WsRes){0};
  } else {
  WsRes _if17 = {0};
  if ((((b == 32ULL) || (b == 13ULL)) || (b == 9ULL))) {
  uint64_t _sa9 = (uint64_t)(rem);
  uint64_t _sb10 = (uint64_t)(1ULL);
  __auto_type _ta11 = ((_sa9 < _sb10) ? (uint64_t)0 : (uint64_t)(_sa9 - _sb10));
  __auto_type _ta12 = src;
  __auto_type _ta13 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta14 = line;
  __auto_type _ta15 = ((uint64_t)((uint64_t)(col) + (uint64_t)(1ULL)));
  rem = _ta11;
  src = _ta12;
  pos = _ta13;
  line = _ta14;
  col = _ta15;
  goto _tco;
    _if17 = (WsRes){0};
  } else {
  WsRes _st16 = {0};
  _st16.pos = pos;
  _st16.line = line;
  _st16.col = col;
    _if17 = _st16;
  }
    _if18 = _if17;
  }
    _if19 = _if18;
  }
  return _if19;
}

static uint64_t fn_u__scan_ident(uint64_t rem, const char* src, uint64_t pos) {
_tco:;
  uint64_t _if7 = {0};
  if ((rem == 0ULL)) {
    _if7 = pos;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  uint64_t _if6 = {0};
  if (fn_u__is_ident_cont(b)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = src;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  rem = _ta3;
  src = _ta4;
  pos = _ta5;
  goto _tco;
    _if6 = (uint64_t){0};
  } else {
    _if6 = pos;
  }
    _if7 = _if6;
  }
  return _if7;
}

static uint64_t fn_u__scan_int(uint64_t rem, const char* src, uint64_t pos) {
_tco:;
  uint64_t _if7 = {0};
  if ((rem == 0ULL)) {
    _if7 = pos;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  uint64_t _if6 = {0};
  if (fn_u__is_digit(b)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = src;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  rem = _ta3;
  src = _ta4;
  pos = _ta5;
  goto _tco;
    _if6 = (uint64_t){0};
  } else {
    _if6 = pos;
  }
    _if7 = _if6;
  }
  return _if7;
}

static uint64_t fn_u__scan_str(uint64_t rem, const char* src, uint64_t pos, bool escaped) {
_tco:;
  uint64_t _if23 = {0};
  if ((rem == 0ULL)) {
    _if23 = 0ULL;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  uint64_t _if22 = {0};
  if ((b == 0ULL)) {
    _if22 = 0ULL;
  } else {
  uint64_t _if21 = {0};
  if (escaped) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = src;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta6 = false;
  rem = _ta3;
  src = _ta4;
  pos = _ta5;
  escaped = _ta6;
  goto _tco;
    _if21 = (uint64_t){0};
  } else {
  uint64_t _if20 = {0};
  if ((b == 92ULL)) {
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
  __auto_type _ta9 = ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8));
  __auto_type _ta10 = src;
  __auto_type _ta11 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta12 = true;
  rem = _ta9;
  src = _ta10;
  pos = _ta11;
  escaped = _ta12;
  goto _tco;
    _if20 = (uint64_t){0};
  } else {
  uint64_t _if19 = {0};
  if ((b == 34ULL)) {
    _if19 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  } else {
  uint64_t _sa13 = (uint64_t)(rem);
  uint64_t _sb14 = (uint64_t)(1ULL);
  __auto_type _ta15 = ((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14));
  __auto_type _ta16 = src;
  __auto_type _ta17 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta18 = false;
  rem = _ta15;
  src = _ta16;
  pos = _ta17;
  escaped = _ta18;
  goto _tco;
    _if19 = (uint64_t){0};
  }
    _if20 = _if19;
  }
    _if21 = _if20;
  }
    _if22 = _if21;
  }
    _if23 = _if22;
  }
  return _if23;
}

static TokStream fn_u__lex_loop(uint64_t rem, const char* src, uint64_t pos, uint64_t line, uint64_t col, DirtArray* kinds, DirtArray* texts, DirtArray* lines, DirtArray* cols, DirtArray* offsets) {
_tco:;
  TokStream _if215 = {0};
  if ((rem == 0ULL)) {
  TokStream _st1 = {0};
  _st1.kinds = dirt_array_push(kinds, (uint64_t)(uintptr_t)(0ULL));
  _st1.texts = dirt_array_push(texts, (uint64_t)(uintptr_t)(""));
  _st1.lines = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  _st1.cols = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  _st1.offsets = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  _st1.err = "";
    _if215 = _st1;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  TokStream _if214 = {0};
  if ((b == 0ULL)) {
  TokStream _st2 = {0};
  _st2.kinds = dirt_array_push(kinds, (uint64_t)(uintptr_t)(0ULL));
  _st2.texts = dirt_array_push(texts, (uint64_t)(uintptr_t)(""));
  _st2.lines = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  _st2.cols = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  _st2.offsets = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  _st2.err = "";
    _if214 = _st2;
  } else {
  TokStream _if213 = {0};
  if (fn_u__is_ws(b)) {
  __auto_type wr = fn_u__scan_ws(rem, src, pos, line, col);
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = src;
  __auto_type _ta7 = (wr).pos;
  __auto_type _ta8 = (wr).line;
  __auto_type _ta9 = (wr).col;
  __auto_type _ta10 = kinds;
  __auto_type _ta11 = texts;
  __auto_type _ta12 = lines;
  __auto_type _ta13 = cols;
  __auto_type _ta14 = offsets;
  rem = _ta5;
  src = _ta6;
  pos = _ta7;
  line = _ta8;
  col = _ta9;
  kinds = _ta10;
  texts = _ta11;
  lines = _ta12;
  cols = _ta13;
  offsets = _ta14;
  goto _tco;
    _if213 = (TokStream){0};
  } else {
  TokStream _if212 = {0};
  if ((b == 47ULL)) {
  __auto_type b2 = dirt_str_byte_at(src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  TokStream _if17 = {0};
  if (((b2 == 47ULL) || (b2 == 42ULL))) {
  TokStream _st15 = {0};
  _st15.kinds = kinds;
  _st15.texts = texts;
  _st15.lines = lines;
  _st15.cols = cols;
  _st15.offsets = offsets;
  _st15.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("CommentsForbidden at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": code comments are banned (Axiom A2)");
    _if17 = _st15;
  } else {
  TokStream _st16 = {0};
  _st16.kinds = kinds;
  _st16.texts = texts;
  _st16.lines = lines;
  _st16.cols = cols;
  _st16.offsets = offsets;
  _st16.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("SyntaxError at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": unexpected '/'");
    _if17 = _st16;
  }
    _if212 = _if17;
  } else {
  TokStream _if211 = {0};
  if ((b == 34ULL)) {
  __auto_type end = fn_u__scan_str(rem, src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), false);
  TokStream _if33 = {0};
  if ((end == 0ULL)) {
  TokStream _st18 = {0};
  _st18.kinds = kinds;
  _st18.texts = texts;
  _st18.lines = lines;
  _st18.cols = cols;
  _st18.offsets = offsets;
  _st18.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("SyntaxError at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": unterminated string literal");
    _if33 = _st18;
  } else {
  __auto_type raw = dirt_str_slice(src, pos, end);
  uint64_t _sa19 = (uint64_t)(rem);
  uint64_t _sb20 = (uint64_t)(1ULL);
  uint64_t _sa25 = (uint64_t)(end);
  uint64_t _sb26 = (uint64_t)(pos);
  __auto_type _ta21 = ((_sa19 < _sb20) ? (uint64_t)0 : (uint64_t)(_sa19 - _sb20));
  __auto_type _ta22 = src;
  __auto_type _ta23 = end;
  __auto_type _ta24 = line;
  __auto_type _ta27 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa25 < _sb26) ? (uint64_t)0 : (uint64_t)(_sa25 - _sb26)))));
  __auto_type _ta28 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(3ULL));
  __auto_type _ta29 = dirt_array_push(texts, (uint64_t)(uintptr_t)(raw));
  __auto_type _ta30 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta31 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta32 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta21;
  src = _ta22;
  pos = _ta23;
  line = _ta24;
  col = _ta27;
  kinds = _ta28;
  texts = _ta29;
  lines = _ta30;
  cols = _ta31;
  offsets = _ta32;
  goto _tco;
    _if33 = (TokStream){0};
  }
    _if211 = _if33;
  } else {
  TokStream _if210 = {0};
  if (fn_u__is_digit(b)) {
  __auto_type end = fn_u__scan_int(rem, src, pos);
  __auto_type lit = dirt_str_slice(src, pos, end);
  uint64_t _sa34 = (uint64_t)(rem);
  uint64_t _sb35 = (uint64_t)(1ULL);
  uint64_t _sa40 = (uint64_t)(end);
  uint64_t _sb41 = (uint64_t)(pos);
  __auto_type _ta36 = ((_sa34 < _sb35) ? (uint64_t)0 : (uint64_t)(_sa34 - _sb35));
  __auto_type _ta37 = src;
  __auto_type _ta38 = end;
  __auto_type _ta39 = line;
  __auto_type _ta42 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa40 < _sb41) ? (uint64_t)0 : (uint64_t)(_sa40 - _sb41)))));
  __auto_type _ta43 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(2ULL));
  __auto_type _ta44 = dirt_array_push(texts, (uint64_t)(uintptr_t)(lit));
  __auto_type _ta45 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta46 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta47 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta36;
  src = _ta37;
  pos = _ta38;
  line = _ta39;
  col = _ta42;
  kinds = _ta43;
  texts = _ta44;
  lines = _ta45;
  cols = _ta46;
  offsets = _ta47;
  goto _tco;
    _if210 = (TokStream){0};
  } else {
  TokStream _if209 = {0};
  if (fn_u__is_ident_start(b)) {
  __auto_type end = fn_u__scan_ident(rem, src, pos);
  __auto_type id = dirt_str_slice(src, pos, end);
  uint64_t _sa48 = (uint64_t)(rem);
  uint64_t _sb49 = (uint64_t)(1ULL);
  uint64_t _sa54 = (uint64_t)(end);
  uint64_t _sb55 = (uint64_t)(pos);
  __auto_type _ta50 = ((_sa48 < _sb49) ? (uint64_t)0 : (uint64_t)(_sa48 - _sb49));
  __auto_type _ta51 = src;
  __auto_type _ta52 = end;
  __auto_type _ta53 = line;
  __auto_type _ta56 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa54 < _sb55) ? (uint64_t)0 : (uint64_t)(_sa54 - _sb55)))));
  __auto_type _ta57 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(1ULL));
  __auto_type _ta58 = dirt_array_push(texts, (uint64_t)(uintptr_t)(id));
  __auto_type _ta59 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta60 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta61 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta50;
  src = _ta51;
  pos = _ta52;
  line = _ta53;
  col = _ta56;
  kinds = _ta57;
  texts = _ta58;
  lines = _ta59;
  cols = _ta60;
  offsets = _ta61;
  goto _tco;
    _if209 = (TokStream){0};
  } else {
  __auto_type b2 = dirt_str_byte_at(src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  TokStream _if208 = {0};
  if (((b == 58ULL) && (b2 == 58ULL))) {
  uint64_t _sa62 = (uint64_t)(rem);
  uint64_t _sb63 = (uint64_t)(1ULL);
  __auto_type _ta64 = ((_sa62 < _sb63) ? (uint64_t)0 : (uint64_t)(_sa62 - _sb63));
  __auto_type _ta65 = src;
  __auto_type _ta66 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta67 = line;
  __auto_type _ta68 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta69 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(12ULL));
  __auto_type _ta70 = dirt_array_push(texts, (uint64_t)(uintptr_t)("::"));
  __auto_type _ta71 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta72 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta73 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta64;
  src = _ta65;
  pos = _ta66;
  line = _ta67;
  col = _ta68;
  kinds = _ta69;
  texts = _ta70;
  lines = _ta71;
  cols = _ta72;
  offsets = _ta73;
  goto _tco;
    _if208 = (TokStream){0};
  } else {
  TokStream _if207 = {0};
  if (((b == 45ULL) && (b2 == 62ULL))) {
  uint64_t _sa74 = (uint64_t)(rem);
  uint64_t _sb75 = (uint64_t)(1ULL);
  __auto_type _ta76 = ((_sa74 < _sb75) ? (uint64_t)0 : (uint64_t)(_sa74 - _sb75));
  __auto_type _ta77 = src;
  __auto_type _ta78 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta79 = line;
  __auto_type _ta80 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta81 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(15ULL));
  __auto_type _ta82 = dirt_array_push(texts, (uint64_t)(uintptr_t)("->"));
  __auto_type _ta83 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta84 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta85 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta76;
  src = _ta77;
  pos = _ta78;
  line = _ta79;
  col = _ta80;
  kinds = _ta81;
  texts = _ta82;
  lines = _ta83;
  cols = _ta84;
  offsets = _ta85;
  goto _tco;
    _if207 = (TokStream){0};
  } else {
  TokStream _if206 = {0};
  if (((b == 61ULL) && (b2 == 62ULL))) {
  uint64_t _sa86 = (uint64_t)(rem);
  uint64_t _sb87 = (uint64_t)(1ULL);
  __auto_type _ta88 = ((_sa86 < _sb87) ? (uint64_t)0 : (uint64_t)(_sa86 - _sb87));
  __auto_type _ta89 = src;
  __auto_type _ta90 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta91 = line;
  __auto_type _ta92 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta93 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(16ULL));
  __auto_type _ta94 = dirt_array_push(texts, (uint64_t)(uintptr_t)("=>"));
  __auto_type _ta95 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta96 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta97 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta88;
  src = _ta89;
  pos = _ta90;
  line = _ta91;
  col = _ta92;
  kinds = _ta93;
  texts = _ta94;
  lines = _ta95;
  cols = _ta96;
  offsets = _ta97;
  goto _tco;
    _if206 = (TokStream){0};
  } else {
  TokStream _if205 = {0};
  if (((b == 61ULL) && (b2 == 61ULL))) {
  uint64_t _sa98 = (uint64_t)(rem);
  uint64_t _sb99 = (uint64_t)(1ULL);
  __auto_type _ta100 = ((_sa98 < _sb99) ? (uint64_t)0 : (uint64_t)(_sa98 - _sb99));
  __auto_type _ta101 = src;
  __auto_type _ta102 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta103 = line;
  __auto_type _ta104 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta105 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(18ULL));
  __auto_type _ta106 = dirt_array_push(texts, (uint64_t)(uintptr_t)("=="));
  __auto_type _ta107 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta108 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta109 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta100;
  src = _ta101;
  pos = _ta102;
  line = _ta103;
  col = _ta104;
  kinds = _ta105;
  texts = _ta106;
  lines = _ta107;
  cols = _ta108;
  offsets = _ta109;
  goto _tco;
    _if205 = (TokStream){0};
  } else {
  TokStream _if204 = {0};
  if (((b == 33ULL) && (b2 == 61ULL))) {
  uint64_t _sa110 = (uint64_t)(rem);
  uint64_t _sb111 = (uint64_t)(1ULL);
  __auto_type _ta112 = ((_sa110 < _sb111) ? (uint64_t)0 : (uint64_t)(_sa110 - _sb111));
  __auto_type _ta113 = src;
  __auto_type _ta114 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta115 = line;
  __auto_type _ta116 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta117 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(19ULL));
  __auto_type _ta118 = dirt_array_push(texts, (uint64_t)(uintptr_t)("!="));
  __auto_type _ta119 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta120 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta121 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta112;
  src = _ta113;
  pos = _ta114;
  line = _ta115;
  col = _ta116;
  kinds = _ta117;
  texts = _ta118;
  lines = _ta119;
  cols = _ta120;
  offsets = _ta121;
  goto _tco;
    _if204 = (TokStream){0};
  } else {
  TokStream _if203 = {0};
  if (((b == 60ULL) && (b2 == 61ULL))) {
  uint64_t _sa122 = (uint64_t)(rem);
  uint64_t _sb123 = (uint64_t)(1ULL);
  __auto_type _ta124 = ((_sa122 < _sb123) ? (uint64_t)0 : (uint64_t)(_sa122 - _sb123));
  __auto_type _ta125 = src;
  __auto_type _ta126 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta127 = line;
  __auto_type _ta128 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta129 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(20ULL));
  __auto_type _ta130 = dirt_array_push(texts, (uint64_t)(uintptr_t)("<="));
  __auto_type _ta131 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta132 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta133 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta124;
  src = _ta125;
  pos = _ta126;
  line = _ta127;
  col = _ta128;
  kinds = _ta129;
  texts = _ta130;
  lines = _ta131;
  cols = _ta132;
  offsets = _ta133;
  goto _tco;
    _if203 = (TokStream){0};
  } else {
  TokStream _if202 = {0};
  if (((b == 62ULL) && (b2 == 61ULL))) {
  uint64_t _sa134 = (uint64_t)(rem);
  uint64_t _sb135 = (uint64_t)(1ULL);
  __auto_type _ta136 = ((_sa134 < _sb135) ? (uint64_t)0 : (uint64_t)(_sa134 - _sb135));
  __auto_type _ta137 = src;
  __auto_type _ta138 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta139 = line;
  __auto_type _ta140 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta141 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(21ULL));
  __auto_type _ta142 = dirt_array_push(texts, (uint64_t)(uintptr_t)(">="));
  __auto_type _ta143 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta144 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta145 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta136;
  src = _ta137;
  pos = _ta138;
  line = _ta139;
  col = _ta140;
  kinds = _ta141;
  texts = _ta142;
  lines = _ta143;
  cols = _ta144;
  offsets = _ta145;
  goto _tco;
    _if202 = (TokStream){0};
  } else {
  TokStream _if201 = {0};
  if (((b == 38ULL) && (b2 == 38ULL))) {
  uint64_t _sa146 = (uint64_t)(rem);
  uint64_t _sb147 = (uint64_t)(1ULL);
  __auto_type _ta148 = ((_sa146 < _sb147) ? (uint64_t)0 : (uint64_t)(_sa146 - _sb147));
  __auto_type _ta149 = src;
  __auto_type _ta150 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta151 = line;
  __auto_type _ta152 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta153 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(22ULL));
  __auto_type _ta154 = dirt_array_push(texts, (uint64_t)(uintptr_t)("&&"));
  __auto_type _ta155 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta156 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta157 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta148;
  src = _ta149;
  pos = _ta150;
  line = _ta151;
  col = _ta152;
  kinds = _ta153;
  texts = _ta154;
  lines = _ta155;
  cols = _ta156;
  offsets = _ta157;
  goto _tco;
    _if201 = (TokStream){0};
  } else {
  TokStream _if200 = {0};
  if (((b == 124ULL) && (b2 == 124ULL))) {
  uint64_t _sa158 = (uint64_t)(rem);
  uint64_t _sb159 = (uint64_t)(1ULL);
  __auto_type _ta160 = ((_sa158 < _sb159) ? (uint64_t)0 : (uint64_t)(_sa158 - _sb159));
  __auto_type _ta161 = src;
  __auto_type _ta162 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta163 = line;
  __auto_type _ta164 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta165 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(23ULL));
  __auto_type _ta166 = dirt_array_push(texts, (uint64_t)(uintptr_t)("||"));
  __auto_type _ta167 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta168 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta169 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta160;
  src = _ta161;
  pos = _ta162;
  line = _ta163;
  col = _ta164;
  kinds = _ta165;
  texts = _ta166;
  lines = _ta167;
  cols = _ta168;
  offsets = _ta169;
  goto _tco;
    _if200 = (TokStream){0};
  } else {
  uint64_t _if185 = {0};
  if ((b == 40ULL)) {
    _if185 = 4ULL;
  } else {
  uint64_t _if184 = {0};
  if ((b == 41ULL)) {
    _if184 = 5ULL;
  } else {
  uint64_t _if183 = {0};
  if ((b == 123ULL)) {
    _if183 = 6ULL;
  } else {
  uint64_t _if182 = {0};
  if ((b == 125ULL)) {
    _if182 = 7ULL;
  } else {
  uint64_t _if181 = {0};
  if ((b == 60ULL)) {
    _if181 = 8ULL;
  } else {
  uint64_t _if180 = {0};
  if ((b == 62ULL)) {
    _if180 = 9ULL;
  } else {
  uint64_t _if179 = {0};
  if ((b == 44ULL)) {
    _if179 = 10ULL;
  } else {
  uint64_t _if178 = {0};
  if ((b == 58ULL)) {
    _if178 = 11ULL;
  } else {
  uint64_t _if177 = {0};
  if ((b == 59ULL)) {
    _if177 = 13ULL;
  } else {
  uint64_t _if176 = {0};
  if ((b == 46ULL)) {
    _if176 = 14ULL;
  } else {
  uint64_t _if175 = {0};
  if ((b == 61ULL)) {
    _if175 = 17ULL;
  } else {
  uint64_t _if174 = {0};
  if ((b == 43ULL)) {
    _if174 = 24ULL;
  } else {
  uint64_t _if173 = {0};
  if ((b == 45ULL)) {
    _if173 = 25ULL;
  } else {
  uint64_t _if172 = {0};
  if ((b == 64ULL)) {
    _if172 = 26ULL;
  } else {
  uint64_t _if171 = {0};
  if ((b == 124ULL)) {
    _if171 = 27ULL;
  } else {
  uint64_t _if170 = {0};
  if ((b == 63ULL)) {
    _if170 = 28ULL;
  } else {
    _if170 = 99ULL;
  }
    _if171 = _if170;
  }
    _if172 = _if171;
  }
    _if173 = _if172;
  }
    _if174 = _if173;
  }
    _if175 = _if174;
  }
    _if176 = _if175;
  }
    _if177 = _if176;
  }
    _if178 = _if177;
  }
    _if179 = _if178;
  }
    _if180 = _if179;
  }
    _if181 = _if180;
  }
    _if182 = _if181;
  }
    _if183 = _if182;
  }
    _if184 = _if183;
  }
    _if185 = _if184;
  }
  __auto_type k = _if185;
  TokStream _if199 = {0};
  if ((k == 99ULL)) {
  TokStream _st186 = {0};
  _st186.kinds = kinds;
  _st186.texts = texts;
  _st186.lines = lines;
  _st186.cols = cols;
  _st186.offsets = offsets;
  _st186.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("SyntaxError at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": unexpected character");
    _if199 = _st186;
  } else {
  __auto_type ch = dirt_str_slice(src, pos, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _sa187 = (uint64_t)(rem);
  uint64_t _sb188 = (uint64_t)(1ULL);
  __auto_type _ta189 = ((_sa187 < _sb188) ? (uint64_t)0 : (uint64_t)(_sa187 - _sb188));
  __auto_type _ta190 = src;
  __auto_type _ta191 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta192 = line;
  __auto_type _ta193 = ((uint64_t)((uint64_t)(col) + (uint64_t)(1ULL)));
  __auto_type _ta194 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(k));
  __auto_type _ta195 = dirt_array_push(texts, (uint64_t)(uintptr_t)(ch));
  __auto_type _ta196 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta197 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta198 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta189;
  src = _ta190;
  pos = _ta191;
  line = _ta192;
  col = _ta193;
  kinds = _ta194;
  texts = _ta195;
  lines = _ta196;
  cols = _ta197;
  offsets = _ta198;
  goto _tco;
    _if199 = (TokStream){0};
  }
    _if200 = _if199;
  }
    _if201 = _if200;
  }
    _if202 = _if201;
  }
    _if203 = _if202;
  }
    _if204 = _if203;
  }
    _if205 = _if204;
  }
    _if206 = _if205;
  }
    _if207 = _if206;
  }
    _if208 = _if207;
  }
    _if209 = _if208;
  }
    _if210 = _if209;
  }
    _if211 = _if210;
  }
    _if212 = _if211;
  }
    _if213 = _if212;
  }
    _if214 = _if213;
  }
    _if215 = _if214;
  }
  return _if215;
}

static TokStream fn_u__lex_source(const char* src) {
  __auto_type lim = ((uint64_t)((uint64_t)(dirt_str_len(src)) + (uint64_t)(4ULL)));
  return fn_u__lex_loop(lim, src, 0ULL, 1ULL, 1ULL, fn_u__empty_u64s(), fn_u__empty_strs(), fn_u__empty_u64s(), fn_u__empty_u64s(), fn_u__empty_u64s());
}

static const char* fn_u__mangle_type_loop(uint64_t rem, const char* s, uint64_t idx, const char* acc) {
_tco:;
  const char* _if21 = {0};
  if (((rem == 0ULL) || (idx >= dirt_str_len(s)))) {
    _if21 = acc;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  const char* _if20 = {0};
  if ((b == 32ULL)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = s;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta6 = acc;
  rem = _ta3;
  s = _ta4;
  idx = _ta5;
  acc = _ta6;
  goto _tco;
    _if20 = (const char*){0};
  } else {
  const char* _if19 = {0};
  if (fn_u__is_ident_cont(b)) {
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
  __auto_type _ta9 = ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8));
  __auto_type _ta10 = s;
  __auto_type _ta11 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta12 = dirt_str_concat(acc, dirt_str_slice(s, idx, ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)))));
  rem = _ta9;
  s = _ta10;
  idx = _ta11;
  acc = _ta12;
  goto _tco;
    _if19 = (const char*){0};
  } else {
  uint64_t _sa13 = (uint64_t)(rem);
  uint64_t _sb14 = (uint64_t)(1ULL);
  __auto_type _ta15 = ((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14));
  __auto_type _ta16 = s;
  __auto_type _ta17 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta18 = dirt_str_concat(acc, "_");
  rem = _ta15;
  s = _ta16;
  idx = _ta17;
  acc = _ta18;
  goto _tco;
    _if19 = (const char*){0};
  }
    _if20 = _if19;
  }
    _if21 = _if20;
  }
  return _if21;
}

static const char* fn_u__mangle_type_name(const char* bty) {
  return fn_u__mangle_type_loop(((uint64_t)((uint64_t)(dirt_str_len(bty)) + (uint64_t)(1ULL))), bty, 0ULL, "");
}

static uint64_t fn_u__find_top_comma(uint64_t rem, const char* s, uint64_t idx, uint64_t depth) {
_tco:;
  uint64_t _if24 = {0};
  if (((rem == 0ULL) || (idx >= dirt_str_len(s)))) {
    _if24 = idx;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  uint64_t _if23 = {0};
  if ((b == 60ULL)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = s;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta6 = ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL)));
  rem = _ta3;
  s = _ta4;
  idx = _ta5;
  depth = _ta6;
  goto _tco;
    _if23 = (uint64_t){0};
  } else {
  uint64_t _if22 = {0};
  if ((b == 62ULL)) {
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
  uint64_t _sa12 = (uint64_t)(depth);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type _ta9 = ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8));
  __auto_type _ta10 = s;
  __auto_type _ta11 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta14 = ((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13));
  rem = _ta9;
  s = _ta10;
  idx = _ta11;
  depth = _ta14;
  goto _tco;
    _if22 = (uint64_t){0};
  } else {
  uint64_t _if21 = {0};
  if (((b == 44ULL) && (depth == 0ULL))) {
    _if21 = idx;
  } else {
  uint64_t _sa15 = (uint64_t)(rem);
  uint64_t _sb16 = (uint64_t)(1ULL);
  __auto_type _ta17 = ((_sa15 < _sb16) ? (uint64_t)0 : (uint64_t)(_sa15 - _sb16));
  __auto_type _ta18 = s;
  __auto_type _ta19 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta20 = depth;
  rem = _ta17;
  s = _ta18;
  idx = _ta19;
  depth = _ta20;
  goto _tco;
    _if21 = (uint64_t){0};
  }
    _if22 = _if21;
  }
    _if23 = _if22;
  }
    _if24 = _if23;
  }
  return _if24;
}

static const char* fn_u__opt_inner(const char* bty) {
  const char* _if3 = {0};
  if ((dirt_str_starts_with(bty, "Option<") && (dirt_str_len(bty) > 8ULL))) {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(bty));
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = dirt_str_slice(bty, 7ULL, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
  } else {
    _if3 = "U64";
  }
  return _if3;
}

static const char* fn_u__res_ok_ty(const char* bty) {
  const char* _if3 = {0};
  if ((dirt_str_starts_with(bty, "Result<") && (dirt_str_len(bty) > 8ULL))) {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(bty));
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type inner = dirt_str_slice(bty, 7ULL, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
  __auto_type ci = fn_u__find_top_comma(((uint64_t)((uint64_t)(dirt_str_len(inner)) + (uint64_t)(1ULL))), inner, 0ULL, 0ULL);
    _if3 = dirt_str_slice(inner, 0ULL, ci);
  } else {
    _if3 = "U64";
  }
  return _if3;
}

static const char* fn_u__res_err_ty(const char* bty) {
  const char* _if4 = {0};
  if ((dirt_str_starts_with(bty, "Result<") && (dirt_str_len(bty) > 8ULL))) {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(bty));
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type inner = dirt_str_slice(bty, 7ULL, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
  __auto_type ci = fn_u__find_top_comma(((uint64_t)((uint64_t)(dirt_str_len(inner)) + (uint64_t)(1ULL))), inner, 0ULL, 0ULL);
  const char* _if3 = {0};
  if ((ci < dirt_str_len(inner))) {
    _if3 = dirt_str_slice(inner, ((uint64_t)((uint64_t)(ci) + (uint64_t)(1ULL))), dirt_str_len(inner));
  } else {
    _if3 = "U64";
  }
    _if4 = _if3;
  } else {
    _if4 = "U64";
  }
  return _if4;
}

static bool fn_u__is_builtin_c_type(const char* bty) {
  return ((((((((fn_u__is_copy_type(bty) || dirt_str_eq(bty, "String")) || dirt_str_eq(bty, "Array")) || dirt_str_starts_with(bty, "Array<")) || dirt_str_eq(bty, "Map")) || dirt_str_starts_with(bty, "Map<")) || dirt_str_eq(bty, "Bytes")) || dirt_str_eq(bty, "Box")) || dirt_str_starts_with(bty, "Box<"));
}

static const char* fn_u__c_type_of(const char* bty) {
  const char* _if13 = {0};
  if (dirt_str_eq(bty, "Bool")) {
    _if13 = "bool";
  } else {
  const char* _if12 = {0};
  if (dirt_str_eq(bty, "Unit")) {
    _if12 = "uint8_t";
  } else {
  const char* _if11 = {0};
  if (dirt_str_eq(bty, "U8")) {
    _if11 = "uint8_t";
  } else {
  const char* _if10 = {0};
  if (dirt_str_eq(bty, "U32")) {
    _if10 = "uint32_t";
  } else {
  const char* _if9 = {0};
  if ((dirt_str_eq(bty, "U64") || dirt_str_eq(bty, "Nat"))) {
    _if9 = "uint64_t";
  } else {
  const char* _if8 = {0};
  if (dirt_str_eq(bty, "I64")) {
    _if8 = "int64_t";
  } else {
  const char* _if7 = {0};
  if (dirt_str_eq(bty, "String")) {
    _if7 = "const char*";
  } else {
  const char* _if6 = {0};
  if ((dirt_str_eq(bty, "Array") || dirt_str_starts_with(bty, "Array<"))) {
    _if6 = "DirtArray*";
  } else {
  const char* _if5 = {0};
  if ((dirt_str_eq(bty, "Map") || dirt_str_starts_with(bty, "Map<"))) {
    _if5 = "DirtMap*";
  } else {
  const char* _if4 = {0};
  if (dirt_str_eq(bty, "Bytes")) {
    _if4 = "DirtBytes*";
  } else {
  const char* _if3 = {0};
  if ((dirt_str_eq(bty, "Box") || dirt_str_starts_with(bty, "Box<"))) {
    _if3 = "void*";
  } else {
  const char* _if2 = {0};
  if (dirt_str_starts_with(bty, "Option<")) {
    _if2 = dirt_str_concat("Opt__", fn_u__mangle_type_name(fn_u__opt_inner(bty)));
  } else {
  const char* _if1 = {0};
  if (dirt_str_starts_with(bty, "Result<")) {
    _if1 = dirt_str_concat(dirt_str_concat(dirt_str_concat("Res__", fn_u__mangle_type_name(fn_u__res_ok_ty(bty))), "__"), fn_u__mangle_type_name(fn_u__res_err_ty(bty)));
  } else {
    _if1 = bty;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
    _if9 = _if8;
  }
    _if10 = _if9;
  }
    _if11 = _if10;
  }
    _if12 = _if11;
  }
    _if13 = _if12;
  }
  return _if13;
}

static ExprRes fn_u__collect_angles(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth, const char* acc) {
_tco:;
  ExprRes _if30 = {0};
  if (((rem == 0ULL) || (depth == 0ULL))) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = acc;
  _st1.ty = "";
  _st1.counter = 0ULL;
  _st1.err = "";
    _if30 = _st1;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if29 = {0};
  if ((k == 0ULL)) {
  ExprRes _st2 = {0};
  _st2.pos = pos;
  _st2.stmts = "";
  _st2.expr = acc;
  _st2.ty = "";
  _st2.counter = 0ULL;
  _st2.err = "";
    _if29 = _st2;
  } else {
  ExprRes _if28 = {0};
  if ((k == 8ULL)) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = ts;
  __auto_type _ta7 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta8 = ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL)));
  __auto_type _ta9 = dirt_str_concat(acc, "<");
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  depth = _ta8;
  acc = _ta9;
  goto _tco;
    _if28 = (ExprRes){0};
  } else {
  ExprRes _if27 = {0};
  if ((k == 9ULL)) {
  uint64_t _sa10 = (uint64_t)(depth);
  uint64_t _sb11 = (uint64_t)(1ULL);
  __auto_type nd = ((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11));
  const char* _if12 = {0};
  if ((nd == 0ULL)) {
    _if12 = dirt_str_concat(acc, ">");
  } else {
    _if12 = dirt_str_concat(acc, ">");
  }
  __auto_type na = _if12;
  uint64_t _sa13 = (uint64_t)(rem);
  uint64_t _sb14 = (uint64_t)(1ULL);
  __auto_type _ta15 = ((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14));
  __auto_type _ta16 = ts;
  __auto_type _ta17 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta18 = nd;
  __auto_type _ta19 = na;
  rem = _ta15;
  ts = _ta16;
  pos = _ta17;
  depth = _ta18;
  acc = _ta19;
  goto _tco;
    _if27 = (ExprRes){0};
  } else {
  uint64_t _sa20 = (uint64_t)(rem);
  uint64_t _sb21 = (uint64_t)(1ULL);
  __auto_type _ta22 = ((_sa20 < _sb21) ? (uint64_t)0 : (uint64_t)(_sa20 - _sb21));
  __auto_type _ta23 = ts;
  __auto_type _ta24 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta25 = depth;
  __auto_type _ta26 = dirt_str_concat(acc, txt);
  rem = _ta22;
  ts = _ta23;
  pos = _ta24;
  depth = _ta25;
  acc = _ta26;
  goto _tco;
    _if27 = (ExprRes){0};
  }
    _if28 = _if27;
  }
    _if29 = _if28;
  }
    _if30 = _if29;
  }
  return _if30;
}

static uint64_t fn_u__skip_braced(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth) {
_tco:;
  uint64_t _if24 = {0};
  if (((rem == 0ULL) || (depth == 0ULL))) {
    _if24 = pos;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  uint64_t _if23 = {0};
  if ((k == 0ULL)) {
    _if23 = pos;
  } else {
  uint64_t _if22 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta6 = ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL)));
  rem = _ta3;
  ts = _ta4;
  pos = _ta5;
  depth = _ta6;
  goto _tco;
    _if22 = (uint64_t){0};
  } else {
  uint64_t _if21 = {0};
  if ((k == 7ULL)) {
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
  uint64_t _sa12 = (uint64_t)(depth);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type _ta9 = ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8));
  __auto_type _ta10 = ts;
  __auto_type _ta11 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta14 = ((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13));
  rem = _ta9;
  ts = _ta10;
  pos = _ta11;
  depth = _ta14;
  goto _tco;
    _if21 = (uint64_t){0};
  } else {
  uint64_t _sa15 = (uint64_t)(rem);
  uint64_t _sb16 = (uint64_t)(1ULL);
  __auto_type _ta17 = ((_sa15 < _sb16) ? (uint64_t)0 : (uint64_t)(_sa15 - _sb16));
  __auto_type _ta18 = ts;
  __auto_type _ta19 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta20 = depth;
  rem = _ta17;
  ts = _ta18;
  pos = _ta19;
  depth = _ta20;
  goto _tco;
    _if21 = (uint64_t){0};
  }
    _if22 = _if21;
  }
    _if23 = _if22;
  }
    _if24 = _if23;
  }
  return _if24;
}

static TypeRes fn_u__parse_type_ref(TokStream ts, uint64_t pos) {
  __auto_type name = dirt_array_get_str((ts).texts, pos);
  __auto_type next = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  TypeRes _if3 = {0};
  if ((dirt_array_get_u64((ts).kinds, next) == 8ULL)) {
  __auto_type ar = fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(next) + (uint64_t)(1ULL))), 1ULL, "<");
  __auto_type full = dirt_str_concat(name, (ar).expr);
  TypeRes _st1 = {0};
  _st1.pos = (ar).pos;
  _st1.bty = full;
  _st1.cty = fn_u__c_type_of(full);
    _if3 = _st1;
  } else {
  TypeRes _st2 = {0};
  _st2.pos = next;
  _st2.bty = name;
  _st2.cty = fn_u__c_type_of(name);
    _if3 = _st2;
  }
  return _if3;
}

static ParamsRes fn_u__parse_params_loop(uint64_t rem, TokStream ts, uint64_t pos, const char* c_params, const char* c_types, const char* smt_params, const char* smt_decls, const char* first_param, const char* pnames_csv, DirtMap* vtypes, DirtMap* enum_set, bool first) {
_tco:;
  ParamsRes _if25 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 5ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ParamsRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.c_params = c_params;
  _st1.c_types = c_types;
  _st1.smt_params = smt_params;
  _st1.smt_decls = smt_decls;
  _st1.first_param = first_param;
  _st1.param_names_csv = pnames_csv;
  _st1.vtypes = vtypes;
    _if25 = _st1;
  } else {
  __auto_type is_reuse = (dirt_array_get_u64((ts).kinds, pos) == 24ULL);
  uint64_t _if2 = {0};
  if ((is_reuse || (dirt_array_get_u64((ts).kinds, pos) == 25ULL))) {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  } else {
    _if2 = pos;
  }
  __auto_type p0 = _if2;
  __auto_type pname = dirt_array_get_str((ts).texts, p0);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(2ULL))));
  const char* _if3 = {0};
  if (first) {
    _if3 = "";
  } else {
    _if3 = ", ";
  }
  __auto_type sep = _if3;
  const char* _if4 = {0};
  if (first) {
    _if4 = "";
  } else {
    _if4 = ",";
  }
  __auto_type csep = _if4;
  const char* _if5 = {0};
  if (first) {
    _if5 = "";
  } else {
    _if5 = " ";
  }
  __auto_type ssep = _if5;
  __auto_type bty = (tr).bty;
  __auto_type cty = (tr).cty;
  __auto_type np = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(c_params, sep), cty), " "), pname);
  __auto_type nt = dirt_str_concat(dirt_str_concat(c_types, sep), cty);
  __auto_type npn = dirt_str_concat(dirt_str_concat(pnames_csv, csep), pname);
  __auto_type ssort = fn_u__smt_sort_of(bty, enum_set);
  const char* _if6 = {0};
  if ((dirt_str_eq(ssort, "") || dirt_str_eq(smt_params, "SKIP"))) {
    _if6 = "SKIP";
  } else {
    _if6 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_params, ssep), "(v__"), pname), " "), ssort), ")");
  }
  __auto_type nsp = _if6;
  const char* _if7 = {0};
  if ((dirt_str_eq(ssort, "") || dirt_str_eq(smt_decls, "SKIP"))) {
    _if7 = "SKIP";
  } else {
    _if7 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_decls, "(declare-const v__"), pname), " "), ssort), ")\n"), fn_u__smt_range_assert(pname, bty));
  }
  __auto_type nsd = _if7;
  __auto_type nv0 = dirt_map_insert(vtypes, pname, (uint64_t)(uintptr_t)(bty));
  dirt_rc_retain(nv0);
  DirtMap* _if8 = {0};
  if ((is_reuse || fn_u__is_copy_type(bty))) {
    _if8 = dirt_map_insert(nv0, dirt_str_concat("$reuse:", pname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if8 = nv0;
  }
  __auto_type nv = _if8;
  dirt_rc_retain(nv);
  const char* _if9 = {0};
  if (first) {
    _if9 = pname;
  } else {
    _if9 = first_param;
  }
  __auto_type fp = _if9;
  uint64_t _if10 = {0};
  if ((dirt_array_get_u64((ts).kinds, (tr).pos) == 10ULL)) {
    _if10 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL)));
  } else {
    _if10 = (tr).pos;
  }
  __auto_type p_after = _if10;
  uint64_t _sa11 = (uint64_t)(rem);
  uint64_t _sb12 = (uint64_t)(1ULL);
  __auto_type _ta13 = ((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12));
  __auto_type _ta14 = ts;
  __auto_type _ta15 = p_after;
  __auto_type _ta16 = np;
  __auto_type _ta17 = nt;
  __auto_type _ta18 = nsp;
  __auto_type _ta19 = nsd;
  __auto_type _ta20 = fp;
  __auto_type _ta21 = npn;
  __auto_type _ta22 = nv;
  __auto_type _ta23 = enum_set;
  __auto_type _ta24 = false;
  rem = _ta13;
  ts = _ta14;
  pos = _ta15;
  c_params = _ta16;
  c_types = _ta17;
  smt_params = _ta18;
  smt_decls = _ta19;
  first_param = _ta20;
  pnames_csv = _ta21;
  vtypes = _ta22;
  enum_set = _ta23;
  first = _ta24;
  goto _tco;
    _if25 = (ParamsRes){0};
  }
  return _if25;
}

static ParamsRes fn_u__parse_params(TokStream ts, uint64_t pos, DirtMap* enum_set) {
  return fn_u__parse_params_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), "", "", "", "", "", "", fn_u__empty_str_map(), enum_set, true);
}

static ExprRes fn_u__parse_needs_csv(uint64_t rem, TokStream ts, uint64_t pos, const char* acc) {
_tco:;
  ExprRes _if10 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ExprRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.stmts = "";
  _st1.expr = acc;
  _st1.ty = "";
  _st1.counter = 0ULL;
  _st1.err = "";
    _if10 = _st1;
  } else {
  __auto_type ename = dirt_array_get_str((ts).texts, pos);
  const char* _if2 = {0};
  if (dirt_str_eq(acc, "")) {
    _if2 = "";
  } else {
    _if2 = ",";
  }
  __auto_type sep = _if2;
  __auto_type p1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  uint64_t _if3 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 10ULL)) {
    _if3 = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  } else {
    _if3 = p1;
  }
  __auto_type p2 = _if3;
  uint64_t _sa4 = (uint64_t)(rem);
  uint64_t _sb5 = (uint64_t)(1ULL);
  __auto_type _ta6 = ((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5));
  __auto_type _ta7 = ts;
  __auto_type _ta8 = p2;
  __auto_type _ta9 = dirt_str_concat(dirt_str_concat(acc, sep), ename);
  rem = _ta6;
  ts = _ta7;
  pos = _ta8;
  acc = _ta9;
  goto _tco;
    _if10 = (ExprRes){0};
  }
  return _if10;
}

static uint64_t fn_u__scan_csv_item(uint64_t rem, const char* s, uint64_t idx) {
_tco:;
  uint64_t _if7 = {0};
  if ((rem == 0ULL)) {
    _if7 = idx;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  uint64_t _if6 = {0};
  if (((b == 0ULL) || (b == 44ULL))) {
    _if6 = idx;
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = s;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  rem = _ta3;
  s = _ta4;
  idx = _ta5;
  goto _tco;
    _if6 = (uint64_t){0};
  }
    _if7 = _if6;
  }
  return _if7;
}

static DirtMap* fn_u__insert_effs_csv(uint64_t rem, const char* csv, uint64_t idx, DirtMap* vt) {
_tco:;
  __auto_type clen = dirt_str_len(csv);
  DirtMap* _if8 = {0};
  if (((rem == 0ULL) || (idx >= clen))) {
    _if8 = vt;
  } else {
  __auto_type end = fn_u__scan_csv_item(rem, csv, idx);
  __auto_type en = dirt_str_slice(csv, idx, end);
  __auto_type nvt = dirt_map_insert(vt, dirt_str_concat("$eff:", en), (uint64_t)(uintptr_t)("1"));
  dirt_rc_retain(nvt);
  uint64_t _if1 = {0};
  if ((end < clen)) {
    _if1 = ((uint64_t)((uint64_t)(end) + (uint64_t)(1ULL)));
  } else {
    _if1 = clen;
  }
  __auto_type ni = _if1;
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = csv;
  __auto_type _ta6 = ni;
  __auto_type _ta7 = nvt;
  rem = _ta4;
  csv = _ta5;
  idx = _ta6;
  vt = _ta7;
  goto _tco;
    _if8 = (DirtMap*){0};
  }
  return _if8;
}

static bool fn_u__check_effs_allowed(uint64_t rem, const char* csv, uint64_t idx, DirtMap* vt) {
_tco:;
  __auto_type clen = dirt_str_len(csv);
  bool _if9 = {0};
  if (((rem == 0ULL) || (idx >= clen))) {
    _if9 = true;
  } else {
  __auto_type end = fn_u__scan_csv_item(rem, csv, idx);
  __auto_type en = dirt_str_slice(csv, idx, end);
  bool _if8 = {0};
  if (dirt_map_contains(vt, dirt_str_concat("$eff:", en))) {
  uint64_t _if1 = {0};
  if ((end < clen)) {
    _if1 = ((uint64_t)((uint64_t)(end) + (uint64_t)(1ULL)));
  } else {
    _if1 = clen;
  }
  __auto_type ni = _if1;
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = csv;
  __auto_type _ta6 = ni;
  __auto_type _ta7 = vt;
  rem = _ta4;
  csv = _ta5;
  idx = _ta6;
  vt = _ta7;
  goto _tco;
    _if8 = (bool){0};
  } else {
    _if8 = false;
  }
    _if9 = _if8;
  }
  return _if9;
}

static EnumRes fn_u__collect_enum_variants(uint64_t rem, TokStream ts, uint64_t pos, const char* ename, uint64_t idx, const char* c_acc, const char* u_acc, const char* smt_acc, bool has_payload, DirtMap* sf) {
_tco:;
  EnumRes _if30 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  EnumRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.tags_c = c_acc;
  _st1.union_c = u_acc;
  _st1.smt_ctors = smt_acc;
  _st1.has_payload = has_payload;
  _st1.struct_fields = sf;
    _if30 = _st1;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, pos);
  __auto_type line = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", ename), "__"), vname), " = "), dirt_u64_to_str((uint64_t)(idx))), ",\n");
  const char* _if2 = {0};
  if (dirt_str_eq(smt_acc, "")) {
    _if2 = "";
  } else {
    _if2 = " ";
  }
  __auto_type ssep = _if2;
  __auto_type sc = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(ssep, "(dt__"), ename), "__"), vname), ")");
  __auto_type p1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  EnumRes _if29 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 6ULL)) {
  __auto_type pfx = dirt_str_concat(dirt_str_concat(ename, "::"), vname);
  __auto_type fr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL))), pfx, "", sf);
  __auto_type p_after_b = fn_u__str_to_u64((fr).c_fwd);
  uint64_t _if3 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_b) == 10ULL)) {
    _if3 = ((uint64_t)((uint64_t)(p_after_b) + (uint64_t)(1ULL)));
  } else {
    _if3 = p_after_b;
  }
  __auto_type p2 = _if3;
  __auto_type umem = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    struct {\n", (fr).c_types), "    } "), vname), ";\n");
  uint64_t _sa4 = (uint64_t)(rem);
  uint64_t _sb5 = (uint64_t)(1ULL);
  __auto_type _ta6 = ((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5));
  __auto_type _ta7 = ts;
  __auto_type _ta8 = p2;
  __auto_type _ta9 = ename;
  __auto_type _ta10 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta11 = dirt_str_concat(c_acc, line);
  __auto_type _ta12 = dirt_str_concat(u_acc, umem);
  __auto_type _ta13 = smt_acc;
  __auto_type _ta14 = true;
  __auto_type _ta15 = (fr).struct_fields;
  rem = _ta6;
  ts = _ta7;
  pos = _ta8;
  ename = _ta9;
  idx = _ta10;
  c_acc = _ta11;
  u_acc = _ta12;
  smt_acc = _ta13;
  has_payload = _ta14;
  sf = _ta15;
  goto _tco;
    _if29 = (EnumRes){0};
  } else {
  uint64_t _if16 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 10ULL)) {
    _if16 = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  } else {
    _if16 = p1;
  }
  __auto_type p2 = _if16;
  uint64_t _sa17 = (uint64_t)(rem);
  uint64_t _sb18 = (uint64_t)(1ULL);
  __auto_type _ta19 = ((_sa17 < _sb18) ? (uint64_t)0 : (uint64_t)(_sa17 - _sb18));
  __auto_type _ta20 = ts;
  __auto_type _ta21 = p2;
  __auto_type _ta22 = ename;
  __auto_type _ta23 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta24 = dirt_str_concat(c_acc, line);
  __auto_type _ta25 = u_acc;
  __auto_type _ta26 = dirt_str_concat(smt_acc, sc);
  __auto_type _ta27 = has_payload;
  __auto_type _ta28 = sf;
  rem = _ta19;
  ts = _ta20;
  pos = _ta21;
  ename = _ta22;
  idx = _ta23;
  c_acc = _ta24;
  u_acc = _ta25;
  smt_acc = _ta26;
  has_payload = _ta27;
  sf = _ta28;
  goto _tco;
    _if29 = (EnumRes){0};
  }
    _if30 = _if29;
  }
  return _if30;
}

static GenTypesRes fn_u__collect_generic_typedefs_loop(uint64_t rem, TokStream ts, uint64_t pos, DirtMap* seen, const char* pre, const char* post) {
_tco:;
  GenTypesRes _if55 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  GenTypesRes _st1 = {0};
  _st1.pre = pre;
  _st1.post = post;
    _if55 = _st1;
  } else {
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  GenTypesRes _if54 = {0};
  if ((((dirt_str_eq(txt, "Option") || dirt_str_eq(txt, "Result"))) && (k1 == 8ULL))) {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  GenTypesRes _if45 = {0};
  if (dirt_map_contains(seen, (tr).cty)) {
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = ts;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta7 = seen;
  __auto_type _ta8 = pre;
  __auto_type _ta9 = post;
  rem = _ta4;
  ts = _ta5;
  pos = _ta6;
  seen = _ta7;
  pre = _ta8;
  post = _ta9;
  goto _tco;
    _if45 = (GenTypesRes){0};
  } else {
  __auto_type nseen = dirt_map_insert(seen, (tr).cty, (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(nseen);
  GenTypesRes _if44 = {0};
  if (dirt_str_eq(txt, "Option")) {
  __auto_type inner = fn_u__opt_inner((tr).bty);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct { bool is_some; ", fn_u__c_type_of(inner)), " val; } "), (tr).cty), ";\n");
  GenTypesRes _if26 = {0};
  if (fn_u__is_builtin_c_type(inner)) {
  uint64_t _sa10 = (uint64_t)(rem);
  uint64_t _sb11 = (uint64_t)(1ULL);
  __auto_type _ta12 = ((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11));
  __auto_type _ta13 = ts;
  __auto_type _ta14 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta15 = nseen;
  __auto_type _ta16 = dirt_str_concat(pre, td);
  __auto_type _ta17 = post;
  rem = _ta12;
  ts = _ta13;
  pos = _ta14;
  seen = _ta15;
  pre = _ta16;
  post = _ta17;
  goto _tco;
    _if26 = (GenTypesRes){0};
  } else {
  uint64_t _sa18 = (uint64_t)(rem);
  uint64_t _sb19 = (uint64_t)(1ULL);
  __auto_type _ta20 = ((_sa18 < _sb19) ? (uint64_t)0 : (uint64_t)(_sa18 - _sb19));
  __auto_type _ta21 = ts;
  __auto_type _ta22 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta23 = nseen;
  __auto_type _ta24 = pre;
  __auto_type _ta25 = dirt_str_concat(post, td);
  rem = _ta20;
  ts = _ta21;
  pos = _ta22;
  seen = _ta23;
  pre = _ta24;
  post = _ta25;
  goto _tco;
    _if26 = (GenTypesRes){0};
  }
    _if44 = _if26;
  } else {
  __auto_type ok_t = fn_u__res_ok_ty((tr).bty);
  __auto_type err_t = fn_u__res_err_ty((tr).bty);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct { bool is_ok; union { ", fn_u__c_type_of(ok_t)), " ok; "), fn_u__c_type_of(err_t)), " err; } data; } "), (tr).cty), ";\n");
  GenTypesRes _if43 = {0};
  if ((fn_u__is_builtin_c_type(ok_t) && fn_u__is_builtin_c_type(err_t))) {
  uint64_t _sa27 = (uint64_t)(rem);
  uint64_t _sb28 = (uint64_t)(1ULL);
  __auto_type _ta29 = ((_sa27 < _sb28) ? (uint64_t)0 : (uint64_t)(_sa27 - _sb28));
  __auto_type _ta30 = ts;
  __auto_type _ta31 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta32 = nseen;
  __auto_type _ta33 = dirt_str_concat(pre, td);
  __auto_type _ta34 = post;
  rem = _ta29;
  ts = _ta30;
  pos = _ta31;
  seen = _ta32;
  pre = _ta33;
  post = _ta34;
  goto _tco;
    _if43 = (GenTypesRes){0};
  } else {
  uint64_t _sa35 = (uint64_t)(rem);
  uint64_t _sb36 = (uint64_t)(1ULL);
  __auto_type _ta37 = ((_sa35 < _sb36) ? (uint64_t)0 : (uint64_t)(_sa35 - _sb36));
  __auto_type _ta38 = ts;
  __auto_type _ta39 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta40 = nseen;
  __auto_type _ta41 = pre;
  __auto_type _ta42 = dirt_str_concat(post, td);
  rem = _ta37;
  ts = _ta38;
  pos = _ta39;
  seen = _ta40;
  pre = _ta41;
  post = _ta42;
  goto _tco;
    _if43 = (GenTypesRes){0};
  }
    _if44 = _if43;
  }
    _if45 = _if44;
  }
    _if54 = _if45;
  } else {
  uint64_t _sa46 = (uint64_t)(rem);
  uint64_t _sb47 = (uint64_t)(1ULL);
  __auto_type _ta48 = ((_sa46 < _sb47) ? (uint64_t)0 : (uint64_t)(_sa46 - _sb47));
  __auto_type _ta49 = ts;
  __auto_type _ta50 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta51 = seen;
  __auto_type _ta52 = pre;
  __auto_type _ta53 = post;
  rem = _ta48;
  ts = _ta49;
  pos = _ta50;
  seen = _ta51;
  pre = _ta52;
  post = _ta53;
  goto _tco;
    _if54 = (GenTypesRes){0};
  }
    _if55 = _if54;
  }
  return _if55;
}

static PatRes fn_u__parse_pat_fields(uint64_t rem, TokStream ts, uint64_t pos, const char* pfx, const char* scr_v, const char* vname, SymTables syms, DirtMap* vtypes, const char* stmts_acc) {
_tco:;
  PatRes _if17 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  PatRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.stmts = stmts_acc;
  _st1.vtypes = vtypes;
    _if17 = _st1;
  } else {
  __auto_type fname = dirt_array_get_str((ts).texts, pos);
  __auto_type p1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type has_alias = (dirt_array_get_u64((ts).kinds, p1) == 11ULL);
  const char* _if2 = {0};
  if (has_alias) {
    _if2 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL))));
  } else {
    _if2 = fname;
  }
  __auto_type bname = _if2;
  uint64_t _if3 = {0};
  if (has_alias) {
    _if3 = ((uint64_t)((uint64_t)(p1) + (uint64_t)(2ULL)));
  } else {
    _if3 = p1;
  }
  __auto_type p_after = _if3;
  uint64_t _if4 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after) == 10ULL)) {
    _if4 = ((uint64_t)((uint64_t)(p_after) + (uint64_t)(1ULL)));
  } else {
    _if4 = p_after;
  }
  __auto_type p_next = _if4;
  __auto_type fty = dirt_map_get_str((syms).struct_fields, dirt_str_concat(dirt_str_concat(pfx, "."), fname));
  __auto_type nvt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(fty));
  dirt_rc_retain(nvt0);
  DirtMap* _if5 = {0};
  if (fn_u__is_copy_type(fty)) {
    _if5 = dirt_map_insert(nvt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if5 = nvt0;
  }
  __auto_type nvt = _if5;
  dirt_rc_retain(nvt);
  __auto_type bind = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    __auto_type ", bname), " = "), scr_v), ".data."), vname), "."), fname), ";\n");
  uint64_t _sa6 = (uint64_t)(rem);
  uint64_t _sb7 = (uint64_t)(1ULL);
  __auto_type _ta8 = ((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7));
  __auto_type _ta9 = ts;
  __auto_type _ta10 = p_next;
  __auto_type _ta11 = pfx;
  __auto_type _ta12 = scr_v;
  __auto_type _ta13 = vname;
  __auto_type _ta14 = syms;
  __auto_type _ta15 = nvt;
  __auto_type _ta16 = dirt_str_concat(stmts_acc, bind);
  rem = _ta8;
  ts = _ta9;
  pos = _ta10;
  pfx = _ta11;
  scr_v = _ta12;
  vname = _ta13;
  syms = _ta14;
  vtypes = _ta15;
  stmts_acc = _ta16;
  goto _tco;
    _if17 = (PatRes){0};
  }
  return _if17;
}

static SymTables fn_u__collect_struct_fields(uint64_t rem, TokStream ts, uint64_t pos, const char* sname, const char* acc, DirtMap* sf) {
_tco:;
  SymTables _if11 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  SymTables _st1 = {0};
  _st1.eff_ret = fn_u__empty_str_map();
  _st1.eff_methods = fn_u__empty_str_map();
  _st1.layer_eff = fn_u__empty_str_map();
  _st1.layer_extern = fn_u__empty_u64_map();
  _st1.fn_ret = fn_u__empty_str_map();
  _st1.fn_needs = fn_u__empty_str_map();
  _st1.fn_export = fn_u__empty_u64_map();
  _st1.struct_fields = sf;
  _st1.enum_set = fn_u__empty_u64_map();
  _st1.c_types = acc;
  _st1.c_effs = "";
  _st1.c_fwd = dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))));
  _st1.wasm_fwd = "";
  _st1.smt_sorts = "";
  _st1.smt_ctors = "";
  _st1.main_ret = "";
  _st1.err = "";
    _if11 = _st1;
  } else {
  __auto_type fname = dirt_array_get_str((ts).texts, pos);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type key = dirt_str_concat(dirt_str_concat(sname, "."), fname);
  __auto_type nsf = dirt_map_insert(sf, key, (uint64_t)(uintptr_t)((tr).bty));
  dirt_rc_retain(nsf);
  __auto_type line = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", (tr).cty), " "), fname), ";\n");
  uint64_t _if2 = {0};
  if ((dirt_array_get_u64((ts).kinds, (tr).pos) == 10ULL)) {
    _if2 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL)));
  } else {
    _if2 = (tr).pos;
  }
  __auto_type p2 = _if2;
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = ts;
  __auto_type _ta7 = p2;
  __auto_type _ta8 = sname;
  __auto_type _ta9 = dirt_str_concat(acc, line);
  __auto_type _ta10 = nsf;
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  sname = _ta8;
  acc = _ta9;
  sf = _ta10;
  goto _tco;
    _if11 = (SymTables){0};
  }
  return _if11;
}

static SymTables fn_u__collect_effect_methods(uint64_t rem, TokStream ts, uint64_t pos, const char* ename, SymTables syms, const char* mlist) {
_tco:;
  SymTables _if14 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  __auto_type nem = dirt_map_insert((syms).eff_methods, ename, (uint64_t)(uintptr_t)(mlist));
  dirt_rc_retain(nem);
  SymTables _st1 = {0};
  _st1.eff_ret = (syms).eff_ret;
  _st1.eff_methods = nem;
  _st1.layer_eff = (syms).layer_eff;
  _st1.layer_extern = (syms).layer_extern;
  _st1.fn_ret = (syms).fn_ret;
  _st1.fn_needs = (syms).fn_needs;
  _st1.fn_export = (syms).fn_export;
  _st1.struct_fields = (syms).struct_fields;
  _st1.enum_set = (syms).enum_set;
  _st1.c_types = (syms).c_types;
  _st1.c_effs = (syms).c_effs;
  _st1.c_fwd = dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))));
  _st1.wasm_fwd = (syms).wasm_fwd;
  _st1.smt_sorts = (syms).smt_sorts;
  _st1.smt_ctors = (syms).smt_ctors;
  _st1.main_ret = (syms).main_ret;
  _st1.err = "";
    _if14 = _st1;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  const char* _if2 = {0};
  if (dirt_str_eq((pr).c_types, "")) {
    _if2 = "void";
  } else {
    _if2 = (pr).c_types;
  }
  __auto_type ps_s = _if2;
  __auto_type ptr_decl = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("static ", (tr).cty), " (*eff__"), ename), "__"), mname), ")("), ps_s), ") = NULL;\n");
  __auto_type key = dirt_str_concat(dirt_str_concat(ename, "."), mname);
  __auto_type ner = dirt_map_insert((syms).eff_ret, key, (uint64_t)(uintptr_t)((tr).bty));
  dirt_rc_retain(ner);
  const char* _if3 = {0};
  if (dirt_str_eq(mlist, "")) {
    _if3 = "";
  } else {
    _if3 = ",";
  }
  __auto_type sep = _if3;
  __auto_type nml = dirt_str_concat(dirt_str_concat(mlist, sep), mname);
  uint64_t _if4 = {0};
  if ((dirt_array_get_u64((ts).kinds, (tr).pos) == 13ULL)) {
    _if4 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL)));
  } else {
    _if4 = (tr).pos;
  }
  __auto_type next_pos = _if4;
  SymTables _st5 = {0};
  _st5.eff_ret = ner;
  _st5.eff_methods = (syms).eff_methods;
  _st5.layer_eff = (syms).layer_eff;
  _st5.layer_extern = (syms).layer_extern;
  _st5.fn_ret = (syms).fn_ret;
  _st5.fn_needs = (syms).fn_needs;
  _st5.fn_export = (syms).fn_export;
  _st5.struct_fields = (syms).struct_fields;
  _st5.enum_set = (syms).enum_set;
  _st5.c_types = (syms).c_types;
  _st5.c_effs = dirt_str_concat((syms).c_effs, ptr_decl);
  _st5.c_fwd = (syms).c_fwd;
  _st5.wasm_fwd = (syms).wasm_fwd;
  _st5.smt_sorts = (syms).smt_sorts;
  _st5.smt_ctors = (syms).smt_ctors;
  _st5.main_ret = (syms).main_ret;
  _st5.err = "";
  __auto_type nsyms = _st5;
  uint64_t _sa6 = (uint64_t)(rem);
  uint64_t _sb7 = (uint64_t)(1ULL);
  __auto_type _ta8 = ((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7));
  __auto_type _ta9 = ts;
  __auto_type _ta10 = next_pos;
  __auto_type _ta11 = ename;
  __auto_type _ta12 = nsyms;
  __auto_type _ta13 = nml;
  rem = _ta8;
  ts = _ta9;
  pos = _ta10;
  ename = _ta11;
  syms = _ta12;
  mlist = _ta13;
  goto _tco;
    _if14 = (SymTables){0};
  }
  return _if14;
}

static uint64_t fn_u__parse_u64_str(uint64_t rem, const char* s, uint64_t idx, uint64_t acc) {
_tco:;
  uint64_t _if10 = {0};
  if ((rem == 0ULL)) {
    _if10 = acc;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  uint64_t _if9 = {0};
  if (fn_u__is_digit(b)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  uint64_t _sa6 = (uint64_t)(b);
  uint64_t _sb7 = (uint64_t)(48ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = s;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta8 = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(acc) * (uint64_t)(10ULL)))) + (uint64_t)(((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7)))));
  rem = _ta3;
  s = _ta4;
  idx = _ta5;
  acc = _ta8;
  goto _tco;
    _if9 = (uint64_t){0};
  } else {
    _if9 = acc;
  }
    _if10 = _if9;
  }
  return _if10;
}

static uint64_t fn_u__str_to_u64(const char* s) {
  return fn_u__parse_u64_str(((uint64_t)((uint64_t)(dirt_str_len(s)) + (uint64_t)(1ULL))), s, 0ULL, 0ULL);
}

static SymTables fn_u__collect_decls_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, uint64_t pending_exp) {
_tco:;
  SymTables _if91 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if91 = syms;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SymTables _if90 = {0};
  if (dirt_str_eq(kw, "@")) {
  __auto_type aname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  uint64_t _if1 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 4ULL)) {
    _if1 = ((uint64_t)((uint64_t)(p1) + (uint64_t)(3ULL)));
  } else {
    _if1 = p1;
  }
  __auto_type p2 = _if1;
  uint64_t _if2 = {0};
  if (dirt_str_eq(aname, "export")) {
    _if2 = 1ULL;
  } else {
    _if2 = pending_exp;
  }
  __auto_type nexp = _if2;
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = ts;
  __auto_type _ta7 = p2;
  __auto_type _ta8 = syms;
  __auto_type _ta9 = nexp;
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  syms = _ta8;
  pending_exp = _ta9;
  goto _tco;
    _if90 = (SymTables){0};
  } else {
  SymTables _if89 = {0};
  if (dirt_str_eq(kw, "enum")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type er = fn_u__collect_enum_variants(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, 0ULL, "", "", "", false, (syms).struct_fields);
  const char* _if10 = {0};
  if ((er).has_payload) {
    _if10 = dirt_str_concat(dirt_str_concat(" union { uint8_t _empty;\n", (er).union_c), "  } data; ");
  } else {
    _if10 = " ";
  }
  __auto_type body_u = _if10;
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef enum {\n", (er).tags_c), "} "), ename), "__Tag;\ntypedef struct { "), ename), "__Tag tag;"), body_u), "} "), ename), ";\n\n");
  const char* _if11 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if11 = "";
  } else {
    _if11 = " ";
  }
  __auto_type ssep = _if11;
  const char* _if12 = {0};
  if ((er).has_payload) {
    _if12 = (syms).smt_sorts;
  } else {
    _if12 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_sorts, ssep), "("), ename), " 0)");
  }
  __auto_type nsorts = _if12;
  const char* _if13 = {0};
  if ((er).has_payload) {
    _if13 = (syms).smt_ctors;
  } else {
    _if13 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_ctors, ssep), "("), (er).smt_ctors), ")");
  }
  __auto_type nctors = _if13;
  DirtMap* _if14 = {0};
  if ((er).has_payload) {
    _if14 = (syms).enum_set;
  } else {
    _if14 = dirt_map_insert((syms).enum_set, ename, (uint64_t)(uintptr_t)(1ULL));
  }
  __auto_type neset = _if14;
  dirt_rc_retain(neset);
  SymTables _st15 = {0};
  _st15.eff_ret = (syms).eff_ret;
  _st15.eff_methods = (syms).eff_methods;
  _st15.layer_eff = (syms).layer_eff;
  _st15.layer_extern = (syms).layer_extern;
  _st15.fn_ret = (syms).fn_ret;
  _st15.fn_needs = (syms).fn_needs;
  _st15.fn_export = (syms).fn_export;
  _st15.struct_fields = (er).struct_fields;
  _st15.enum_set = neset;
  _st15.c_types = dirt_str_concat((syms).c_types, td);
  _st15.c_effs = (syms).c_effs;
  _st15.c_fwd = (syms).c_fwd;
  _st15.wasm_fwd = (syms).wasm_fwd;
  _st15.smt_sorts = nsorts;
  _st15.smt_ctors = nctors;
  _st15.main_ret = (syms).main_ret;
  _st15.err = "";
  __auto_type nsyms = _st15;
  uint64_t _sa16 = (uint64_t)(rem);
  uint64_t _sb17 = (uint64_t)(1ULL);
  __auto_type _ta18 = ((_sa16 < _sb17) ? (uint64_t)0 : (uint64_t)(_sa16 - _sb17));
  __auto_type _ta19 = ts;
  __auto_type _ta20 = (er).pos;
  __auto_type _ta21 = nsyms;
  __auto_type _ta22 = 0ULL;
  rem = _ta18;
  ts = _ta19;
  pos = _ta20;
  syms = _ta21;
  pending_exp = _ta22;
  goto _tco;
    _if89 = (SymTables){0};
  } else {
  SymTables _if88 = {0};
  if (dirt_str_eq(kw, "error")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _if23 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL)) {
    _if23 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if23 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_brace = _if23;
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(p_brace) + (uint64_t)(1ULL))), ename, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n  uint32_t _trace_node;\n", (sr).c_types), "} "), ename), ";\n\n");
  SymTables _st24 = {0};
  _st24.eff_ret = (syms).eff_ret;
  _st24.eff_methods = (syms).eff_methods;
  _st24.layer_eff = (syms).layer_eff;
  _st24.layer_extern = (syms).layer_extern;
  _st24.fn_ret = (syms).fn_ret;
  _st24.fn_needs = (syms).fn_needs;
  _st24.fn_export = (syms).fn_export;
  _st24.struct_fields = (sr).struct_fields;
  _st24.enum_set = (syms).enum_set;
  _st24.c_types = dirt_str_concat((syms).c_types, td);
  _st24.c_effs = (syms).c_effs;
  _st24.c_fwd = (syms).c_fwd;
  _st24.wasm_fwd = (syms).wasm_fwd;
  _st24.smt_sorts = (syms).smt_sorts;
  _st24.smt_ctors = (syms).smt_ctors;
  _st24.main_ret = (syms).main_ret;
  _st24.err = "";
  __auto_type nsyms = _st24;
  uint64_t _sa25 = (uint64_t)(rem);
  uint64_t _sb26 = (uint64_t)(1ULL);
  __auto_type _ta27 = ((_sa25 < _sb26) ? (uint64_t)0 : (uint64_t)(_sa25 - _sb26));
  __auto_type _ta28 = ts;
  __auto_type _ta29 = next_pos;
  __auto_type _ta30 = nsyms;
  __auto_type _ta31 = 0ULL;
  rem = _ta27;
  ts = _ta28;
  pos = _ta29;
  syms = _ta30;
  pending_exp = _ta31;
  goto _tco;
    _if88 = (SymTables){0};
  } else {
  SymTables _if87 = {0};
  if (dirt_str_eq(kw, "struct")) {
  __auto_type sname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), sname, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n", (sr).c_types), "} "), sname), ";\n\n");
  SymTables _st32 = {0};
  _st32.eff_ret = (syms).eff_ret;
  _st32.eff_methods = (syms).eff_methods;
  _st32.layer_eff = (syms).layer_eff;
  _st32.layer_extern = (syms).layer_extern;
  _st32.fn_ret = (syms).fn_ret;
  _st32.fn_needs = (syms).fn_needs;
  _st32.fn_export = (syms).fn_export;
  _st32.struct_fields = (sr).struct_fields;
  _st32.enum_set = (syms).enum_set;
  _st32.c_types = dirt_str_concat((syms).c_types, td);
  _st32.c_effs = (syms).c_effs;
  _st32.c_fwd = (syms).c_fwd;
  _st32.wasm_fwd = (syms).wasm_fwd;
  _st32.smt_sorts = (syms).smt_sorts;
  _st32.smt_ctors = (syms).smt_ctors;
  _st32.main_ret = (syms).main_ret;
  _st32.err = "";
  __auto_type nsyms = _st32;
  uint64_t _sa33 = (uint64_t)(rem);
  uint64_t _sb34 = (uint64_t)(1ULL);
  __auto_type _ta35 = ((_sa33 < _sb34) ? (uint64_t)0 : (uint64_t)(_sa33 - _sb34));
  __auto_type _ta36 = ts;
  __auto_type _ta37 = next_pos;
  __auto_type _ta38 = nsyms;
  __auto_type _ta39 = 0ULL;
  rem = _ta35;
  ts = _ta36;
  pos = _ta37;
  syms = _ta38;
  pending_exp = _ta39;
  goto _tco;
    _if87 = (SymTables){0};
  } else {
  SymTables _if86 = {0};
  if (dirt_str_eq(kw, "effect")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type res = fn_u__collect_effect_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, syms, "");
  __auto_type next_pos = fn_u__str_to_u64((res).c_fwd);
  SymTables _st40 = {0};
  _st40.eff_ret = (res).eff_ret;
  _st40.eff_methods = (res).eff_methods;
  _st40.layer_eff = (res).layer_eff;
  _st40.layer_extern = (res).layer_extern;
  _st40.fn_ret = (res).fn_ret;
  _st40.fn_needs = (res).fn_needs;
  _st40.fn_export = (res).fn_export;
  _st40.struct_fields = (res).struct_fields;
  _st40.enum_set = (res).enum_set;
  _st40.c_types = (res).c_types;
  _st40.c_effs = (res).c_effs;
  _st40.c_fwd = (syms).c_fwd;
  _st40.wasm_fwd = (syms).wasm_fwd;
  _st40.smt_sorts = (res).smt_sorts;
  _st40.smt_ctors = (res).smt_ctors;
  _st40.main_ret = (res).main_ret;
  _st40.err = "";
  __auto_type nsyms = _st40;
  uint64_t _sa41 = (uint64_t)(rem);
  uint64_t _sb42 = (uint64_t)(1ULL);
  __auto_type _ta43 = ((_sa41 < _sb42) ? (uint64_t)0 : (uint64_t)(_sa41 - _sb42));
  __auto_type _ta44 = ts;
  __auto_type _ta45 = next_pos;
  __auto_type _ta46 = nsyms;
  __auto_type _ta47 = 0ULL;
  rem = _ta43;
  ts = _ta44;
  pos = _ta45;
  syms = _ta46;
  pending_exp = _ta47;
  goto _tco;
    _if86 = (SymTables){0};
  } else {
  SymTables _if85 = {0};
  if ((dirt_str_eq(kw, "extern") || dirt_str_eq(kw, "layer"))) {
  uint64_t _if48 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if48 = 1ULL;
  } else {
    _if48 = 0ULL;
  }
  __auto_type is_ext = _if48;
  uint64_t _if49 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if49 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if49 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p0 = _if49;
  __auto_type lname = dirt_array_get_str((ts).texts, p0);
  __auto_type eff = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(2ULL))));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(4ULL))), 1ULL);
  SymTables _st50 = {0};
  _st50.eff_ret = (syms).eff_ret;
  _st50.eff_methods = (syms).eff_methods;
  _st50.layer_eff = dirt_map_insert((syms).layer_eff, lname, (uint64_t)(uintptr_t)(eff));
  _st50.layer_extern = dirt_map_insert((syms).layer_extern, lname, (uint64_t)(uintptr_t)(is_ext));
  _st50.fn_ret = (syms).fn_ret;
  _st50.fn_needs = (syms).fn_needs;
  _st50.fn_export = (syms).fn_export;
  _st50.struct_fields = (syms).struct_fields;
  _st50.enum_set = (syms).enum_set;
  _st50.c_types = (syms).c_types;
  _st50.c_effs = (syms).c_effs;
  _st50.c_fwd = (syms).c_fwd;
  _st50.wasm_fwd = (syms).wasm_fwd;
  _st50.smt_sorts = (syms).smt_sorts;
  _st50.smt_ctors = (syms).smt_ctors;
  _st50.main_ret = (syms).main_ret;
  _st50.err = "";
  __auto_type nsyms = _st50;
  uint64_t _sa51 = (uint64_t)(rem);
  uint64_t _sb52 = (uint64_t)(1ULL);
  __auto_type _ta53 = ((_sa51 < _sb52) ? (uint64_t)0 : (uint64_t)(_sa51 - _sb52));
  __auto_type _ta54 = ts;
  __auto_type _ta55 = next_pos;
  __auto_type _ta56 = nsyms;
  __auto_type _ta57 = 0ULL;
  rem = _ta53;
  ts = _ta54;
  pos = _ta55;
  syms = _ta56;
  pending_exp = _ta57;
  goto _tco;
    _if85 = (SymTables){0};
  } else {
  SymTables _if84 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  SymTables _if67 = {0};
  if ((dirt_str_eq(kw, "law") && dirt_str_eq((pr).c_params, ""))) {
  SymTables _st58 = {0};
  _st58.eff_ret = (syms).eff_ret;
  _st58.eff_methods = (syms).eff_methods;
  _st58.layer_eff = (syms).layer_eff;
  _st58.layer_extern = (syms).layer_extern;
  _st58.fn_ret = (syms).fn_ret;
  _st58.fn_needs = (syms).fn_needs;
  _st58.fn_export = (syms).fn_export;
  _st58.struct_fields = (syms).struct_fields;
  _st58.enum_set = (syms).enum_set;
  _st58.c_types = (syms).c_types;
  _st58.c_effs = (syms).c_effs;
  _st58.c_fwd = (syms).c_fwd;
  _st58.wasm_fwd = (syms).wasm_fwd;
  _st58.smt_sorts = (syms).smt_sorts;
  _st58.smt_ctors = (syms).smt_ctors;
  _st58.main_ret = (syms).main_ret;
  _st58.err = fn_u__fmt_diag("ClosedLaw", ts, pos, "law must quantify at least one parameter", "add (x: T)");
    _if67 = _st58;
  } else {
  uint64_t _if59 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if59 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if59 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if59;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa60 = (uint64_t)(rem);
  uint64_t _sb61 = (uint64_t)(1ULL);
  __auto_type _ta62 = ((_sa60 < _sb61) ? (uint64_t)0 : (uint64_t)(_sa60 - _sb61));
  __auto_type _ta63 = ts;
  __auto_type _ta64 = next_pos;
  __auto_type _ta65 = syms;
  __auto_type _ta66 = 0ULL;
  rem = _ta62;
  ts = _ta63;
  pos = _ta64;
  syms = _ta65;
  pending_exp = _ta66;
  goto _tco;
    _if67 = (SymTables){0};
  }
    _if84 = _if67;
  } else {
  SymTables _if83 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if69 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if69 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st68 = {0};
  _st68.pos = (tr).pos;
  _st68.stmts = "";
  _st68.expr = "";
  _st68.ty = "";
  _st68.counter = 0ULL;
  _st68.err = "";
    _if69 = _st68;
  }
  __auto_type nr = _if69;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), 1ULL);
  const char* _if70 = {0};
  if ((pending_exp == 1ULL)) {
    _if70 = "DIRT_EXPORT ";
  } else {
    _if70 = "static ";
  }
  __auto_type vis = _if70;
  const char* _if71 = {0};
  if ((pending_exp == 1ULL)) {
    _if71 = fname;
  } else {
    _if71 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if71;
  __auto_type fwd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ");\n");
  const char* _if72 = {0};
  if ((dirt_str_eq((nr).expr, "") && fn_u__is_copy_type((tr).bty))) {
    _if72 = dirt_str_concat((syms).wasm_fwd, fwd);
  } else {
    _if72 = (syms).wasm_fwd;
  }
  __auto_type wfwd = _if72;
  const char* _if73 = {0};
  if (dirt_str_eq(fname, "main")) {
    _if73 = (tr).bty;
  } else {
    _if73 = (syms).main_ret;
  }
  __auto_type mret = _if73;
  SymTables _st74 = {0};
  _st74.eff_ret = (syms).eff_ret;
  _st74.eff_methods = (syms).eff_methods;
  _st74.layer_eff = (syms).layer_eff;
  _st74.layer_extern = (syms).layer_extern;
  _st74.fn_ret = dirt_map_insert((syms).fn_ret, fname, (uint64_t)(uintptr_t)((tr).bty));
  _st74.fn_needs = dirt_map_insert((syms).fn_needs, fname, (uint64_t)(uintptr_t)((nr).expr));
  _st74.fn_export = dirt_map_insert((syms).fn_export, fname, (uint64_t)(uintptr_t)(pending_exp));
  _st74.struct_fields = (syms).struct_fields;
  _st74.enum_set = (syms).enum_set;
  _st74.c_types = (syms).c_types;
  _st74.c_effs = (syms).c_effs;
  _st74.c_fwd = dirt_str_concat((syms).c_fwd, fwd);
  _st74.wasm_fwd = wfwd;
  _st74.smt_sorts = (syms).smt_sorts;
  _st74.smt_ctors = (syms).smt_ctors;
  _st74.main_ret = mret;
  _st74.err = "";
  __auto_type nsyms = _st74;
  uint64_t _sa75 = (uint64_t)(rem);
  uint64_t _sb76 = (uint64_t)(1ULL);
  __auto_type _ta77 = ((_sa75 < _sb76) ? (uint64_t)0 : (uint64_t)(_sa75 - _sb76));
  __auto_type _ta78 = ts;
  __auto_type _ta79 = next_pos;
  __auto_type _ta80 = nsyms;
  __auto_type _ta81 = 0ULL;
  rem = _ta77;
  ts = _ta78;
  pos = _ta79;
  syms = _ta80;
  pending_exp = _ta81;
  goto _tco;
    _if83 = (SymTables){0};
  } else {
  SymTables _st82 = {0};
  _st82.eff_ret = (syms).eff_ret;
  _st82.eff_methods = (syms).eff_methods;
  _st82.layer_eff = (syms).layer_eff;
  _st82.layer_extern = (syms).layer_extern;
  _st82.fn_ret = (syms).fn_ret;
  _st82.fn_needs = (syms).fn_needs;
  _st82.fn_export = (syms).fn_export;
  _st82.struct_fields = (syms).struct_fields;
  _st82.enum_set = (syms).enum_set;
  _st82.c_types = (syms).c_types;
  _st82.c_effs = (syms).c_effs;
  _st82.c_fwd = (syms).c_fwd;
  _st82.wasm_fwd = (syms).wasm_fwd;
  _st82.smt_sorts = (syms).smt_sorts;
  _st82.smt_ctors = (syms).smt_ctors;
  _st82.main_ret = (syms).main_ret;
  _st82.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected top-level declaration", "expected fn, struct, enum, effect, layer, law, or proof");
    _if83 = _st82;
  }
    _if84 = _if83;
  }
    _if85 = _if84;
  }
    _if86 = _if85;
  }
    _if87 = _if86;
  }
    _if88 = _if87;
  }
    _if89 = _if88;
  }
    _if90 = _if89;
  }
    _if91 = _if90;
  }
  return _if91;
}

static const char* fn_u__host_fn_for(const char* lname, const char* mname) {
  const char* _if11 = {0};
  if ((dirt_str_eq(lname, "RealFs") && dirt_str_eq(mname, "read_file"))) {
    _if11 = "dirt_host_fs_read";
  } else {
  const char* _if10 = {0};
  if ((dirt_str_eq(lname, "RealFs") && dirt_str_eq(mname, "write_file"))) {
    _if10 = "dirt_host_fs_write";
  } else {
  const char* _if9 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_c"))) {
    _if9 = "dirt_host_compile_c";
  } else {
  const char* _if8 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_wasm"))) {
    _if8 = "dirt_host_compile_wasm";
  } else {
  const char* _if7 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_z3"))) {
    _if7 = "dirt_host_run_z3";
  } else {
  const char* _if6 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_bin_out"))) {
    _if6 = "dirt_host_run_bin_out";
  } else {
  const char* _if5 = {0};
  if ((dirt_str_eq(lname, "RealSqlite") && dirt_str_eq(mname, "exec"))) {
    _if5 = "dirt_host_sqlite_exec";
  } else {
  const char* _if4 = {0};
  if ((dirt_str_eq(lname, "RealArgs") && dirt_str_eq(mname, "arg"))) {
    _if4 = "dirt_host_arg";
  } else {
  const char* _if3 = {0};
  if ((dirt_str_eq(lname, "RealArgs") && dirt_str_eq(mname, "arg_count"))) {
    _if3 = "dirt_host_arg_count";
  } else {
  const char* _if2 = {0};
  if ((dirt_str_eq(lname, "RealIo") && dirt_str_eq(mname, "println"))) {
    _if2 = "dirt_host_println";
  } else {
  const char* _if1 = {0};
  if ((dirt_str_eq(lname, "RealClock") && dirt_str_eq(mname, "now"))) {
    _if1 = "dirt_host_clock_now";
  } else {
    _if1 = "NULL";
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
    _if9 = _if8;
  }
    _if10 = _if9;
  }
    _if11 = _if10;
  }
  return _if11;
}

static ExprRes fn_u__emit_provide_setup(uint64_t rem, const char* mlist, uint64_t idx, const char* ename, const char* lname, uint64_t is_ext, uint64_t counter, const char* setup_acc, const char* restore_acc) {
_tco:;
  __auto_type mlen = dirt_str_len(mlist);
  ExprRes _if17 = {0};
  if (((rem == 0ULL) || (idx >= mlen))) {
  ExprRes _st1 = {0};
  _st1.pos = 0ULL;
  _st1.stmts = setup_acc;
  _st1.expr = restore_acc;
  _st1.ty = "";
  _st1.counter = counter;
  _st1.err = "";
    _if17 = _st1;
  } else {
  __auto_type end = fn_u__scan_csv_item(rem, mlist, idx);
  __auto_type mname = dirt_str_slice(mlist, idx, end);
  __auto_type ptr = dirt_str_concat(dirt_str_concat(dirt_str_concat("eff__", ename), "__"), mname);
  __auto_type sav = dirt_str_concat("_sav", dirt_u64_to_str((uint64_t)(counter)));
  const char* _if2 = {0};
  if ((is_ext == 1ULL)) {
    _if2 = fn_u__host_fn_for(lname, mname);
  } else {
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat("layer__", lname), "__"), mname);
  }
  __auto_type hfn = _if2;
  ExprRes _if16 = {0};
  if (dirt_str_eq(hfn, "NULL")) {
  ExprRes _st3 = {0};
  _st3.pos = 0ULL;
  _st3.stmts = "";
  _st3.expr = "";
  _st3.ty = "";
  _st3.counter = counter;
  _st3.err = "UnknownExternOp";
    _if16 = _st3;
  } else {
  __auto_type s1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  __auto_type ", sav), " = "), ptr), ";\n  "), ptr), " = "), hfn), ";\n");
  __auto_type r1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", ptr), " = "), sav), ";\n");
  uint64_t _if4 = {0};
  if ((end < mlen)) {
    _if4 = ((uint64_t)((uint64_t)(end) + (uint64_t)(1ULL)));
  } else {
    _if4 = mlen;
  }
  __auto_type next_i = _if4;
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type _ta7 = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  __auto_type _ta8 = mlist;
  __auto_type _ta9 = next_i;
  __auto_type _ta10 = ename;
  __auto_type _ta11 = lname;
  __auto_type _ta12 = is_ext;
  __auto_type _ta13 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta14 = dirt_str_concat(setup_acc, s1);
  __auto_type _ta15 = dirt_str_concat(restore_acc, r1);
  rem = _ta7;
  mlist = _ta8;
  idx = _ta9;
  ename = _ta10;
  lname = _ta11;
  is_ext = _ta12;
  counter = _ta13;
  setup_acc = _ta14;
  restore_acc = _ta15;
  goto _tco;
    _if16 = (ExprRes){0};
  }
    _if17 = _if16;
  }
  return _if17;
}

static uint64_t fn_u__binop_prec(uint64_t k) {
  uint64_t _if4 = {0};
  if ((k == 23ULL)) {
    _if4 = 1ULL;
  } else {
  uint64_t _if3 = {0};
  if ((k == 22ULL)) {
    _if3 = 2ULL;
  } else {
  uint64_t _if2 = {0};
  if (((((((k == 18ULL) || (k == 19ULL)) || (k == 8ULL)) || (k == 9ULL)) || (k == 20ULL)) || (k == 21ULL))) {
    _if2 = 3ULL;
  } else {
  uint64_t _if1 = {0};
  if ((k == 24ULL)) {
    _if1 = 4ULL;
  } else {
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
  return _if4;
}

static bool fn_u__check_binop_ok(uint64_t k, const char* lty, const char* rty) {
  bool _if2 = {0};
  if (((k == 22ULL) || (k == 23ULL))) {
    _if2 = (dirt_str_eq(lty, "Bool") && dirt_str_eq(rty, "Bool"));
  } else {
  bool _if1 = {0};
  if ((((((k == 8ULL) || (k == 9ULL)) || (k == 20ULL)) || (k == 21ULL)) || (k == 24ULL))) {
    _if1 = (fn_u__is_int_type(lty) && fn_u__is_int_type(rty));
  } else {
    _if1 = fn_u__types_compat(lty, rty);
  }
    _if2 = _if1;
  }
  return _if2;
}

static const char* fn_u__emit_binop_c(uint64_t k, const char* l, const char* lty, const char* r, const char* rty, bool is_enum) {
  const char* _if12 = {0};
  if (((((k == 18ULL) || (k == 19ULL))) && ((dirt_str_eq(lty, "String") || dirt_str_eq(rty, "String"))))) {
  const char* _if1 = {0};
  if ((k == 18ULL)) {
    _if1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_eq(", l), ", "), r), ")");
  } else {
    _if1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(!dirt_str_eq(", l), ", "), r), "))");
  }
    _if12 = _if1;
  } else {
  const char* _if11 = {0};
  if (((((k == 18ULL) || (k == 19ULL))) && is_enum)) {
  const char* _if2 = {0};
  if ((k == 18ULL)) {
    _if2 = "==";
  } else {
    _if2 = "!=";
  }
  __auto_type sym = _if2;
    _if11 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", l), ").tag "), sym), " ("), r), ").tag)");
  } else {
  const char* _if10 = {0};
  if ((k == 23ULL)) {
    _if10 = "||";
  } else {
  const char* _if9 = {0};
  if ((k == 22ULL)) {
    _if9 = "&&";
  } else {
  const char* _if8 = {0};
  if ((k == 18ULL)) {
    _if8 = "==";
  } else {
  const char* _if7 = {0};
  if ((k == 19ULL)) {
    _if7 = "!=";
  } else {
  const char* _if6 = {0};
  if ((k == 8ULL)) {
    _if6 = "<";
  } else {
  const char* _if5 = {0};
  if ((k == 9ULL)) {
    _if5 = ">";
  } else {
  const char* _if4 = {0};
  if ((k == 20ULL)) {
    _if4 = "<=";
  } else {
  const char* _if3 = {0};
  if ((k == 21ULL)) {
    _if3 = ">=";
  } else {
    _if3 = "+";
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
    _if9 = _if8;
  }
    _if10 = _if9;
  }
  __auto_type sym = _if10;
    _if11 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(", l), " "), sym), " "), r), ")");
  }
    _if12 = _if11;
  }
  return _if12;
}

static const char* fn_u__emit_binop_smt(uint64_t k, const char* l, const char* r) {
  const char* _if8 = {0};
  if ((k == 23ULL)) {
    _if8 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(or ", l), " "), r), ")");
  } else {
  const char* _if7 = {0};
  if ((k == 22ULL)) {
    _if7 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(and ", l), " "), r), ")");
  } else {
  const char* _if6 = {0};
  if ((k == 18ULL)) {
    _if6 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(= ", l), " "), r), ")");
  } else {
  const char* _if5 = {0};
  if ((k == 19ULL)) {
    _if5 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(not (= ", l), " "), r), "))");
  } else {
  const char* _if4 = {0};
  if ((k == 8ULL)) {
    _if4 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(< ", l), " "), r), ")");
  } else {
  const char* _if3 = {0};
  if ((k == 9ULL)) {
    _if3 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(> ", l), " "), r), ")");
  } else {
  const char* _if2 = {0};
  if ((k == 20ULL)) {
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(<= ", l), " "), r), ")");
  } else {
  const char* _if1 = {0};
  if ((k == 21ULL)) {
    _if1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(>= ", l), " "), r), ")");
  } else {
    _if1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(+ ", l), " "), r), ")");
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
  return _if8;
}

static bool fn_u__check_sat_sub_descent(TokStream ts, uint64_t arg_pos, const char* p0) {
  bool _if2 = {0};
  if (dirt_str_eq(p0, "")) {
    _if2 = false;
  } else {
  __auto_type t0 = dirt_array_get_str((ts).texts, arg_pos);
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(arg_pos) + (uint64_t)(1ULL))));
  __auto_type t2 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(arg_pos) + (uint64_t)(2ULL))));
  __auto_type k3 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(arg_pos) + (uint64_t)(3ULL))));
  __auto_type k4 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(arg_pos) + (uint64_t)(4ULL))));
  __auto_type t4 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(arg_pos) + (uint64_t)(4ULL))));
  bool _if1 = {0};
  if ((((((dirt_str_eq(t0, p0) && (k1 == 14ULL)) && dirt_str_eq(t2, "sat_sub")) && (k3 == 4ULL)) && (k4 == 2ULL)) && (fn_u__str_to_u64(t4) >= 1ULL))) {
    _if1 = true;
  } else {
    _if1 = false;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__count_var_uses(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* vname, uint64_t count, uint64_t depth) {
_tco:;
  uint64_t _if67 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if67 = count;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  uint64_t _if66 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta6 = end_pos;
  __auto_type _ta7 = vname;
  __auto_type _ta8 = count;
  __auto_type _ta9 = ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL)));
  rem = _ta3;
  ts = _ta4;
  pos = _ta5;
  end_pos = _ta6;
  vname = _ta7;
  count = _ta8;
  depth = _ta9;
  goto _tco;
    _if66 = (uint64_t){0};
  } else {
  uint64_t _if65 = {0};
  if ((k == 7ULL)) {
  uint64_t _sa10 = (uint64_t)(rem);
  uint64_t _sb11 = (uint64_t)(1ULL);
  uint64_t _sa18 = (uint64_t)(depth);
  uint64_t _sb19 = (uint64_t)(1ULL);
  __auto_type _ta12 = ((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11));
  __auto_type _ta13 = ts;
  __auto_type _ta14 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta15 = end_pos;
  __auto_type _ta16 = vname;
  __auto_type _ta17 = count;
  __auto_type _ta20 = ((_sa18 < _sb19) ? (uint64_t)0 : (uint64_t)(_sa18 - _sb19));
  rem = _ta12;
  ts = _ta13;
  pos = _ta14;
  end_pos = _ta15;
  vname = _ta16;
  count = _ta17;
  depth = _ta20;
  goto _tco;
    _if65 = (uint64_t){0};
  } else {
  uint64_t _if64 = {0};
  if (((depth == 0ULL) && dirt_str_eq(txt, "let"))) {
  uint64_t _if21 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 24ULL)) {
    _if21 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if21 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_n = _if21;
  uint64_t _if31 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_n), vname)) {
    _if31 = count;
  } else {
  uint64_t _sa22 = (uint64_t)(rem);
  uint64_t _sb23 = (uint64_t)(1ULL);
  __auto_type _ta24 = ((_sa22 < _sb23) ? (uint64_t)0 : (uint64_t)(_sa22 - _sb23));
  __auto_type _ta25 = ts;
  __auto_type _ta26 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta27 = end_pos;
  __auto_type _ta28 = vname;
  __auto_type _ta29 = count;
  __auto_type _ta30 = depth;
  rem = _ta24;
  ts = _ta25;
  pos = _ta26;
  end_pos = _ta27;
  vname = _ta28;
  count = _ta29;
  depth = _ta30;
  goto _tco;
    _if31 = (uint64_t){0};
  }
    _if64 = _if31;
  } else {
  uint64_t _if63 = {0};
  if ((((depth == 0ULL) && (k == 1ULL)) && dirt_str_eq(txt, vname))) {
  uint64_t _if34 = {0};
  if ((pos > 0ULL)) {
  uint64_t _sa32 = (uint64_t)(pos);
  uint64_t _sb33 = (uint64_t)(1ULL);
    _if34 = dirt_array_get_u64((ts).kinds, ((_sa32 < _sb33) ? (uint64_t)0 : (uint64_t)(_sa32 - _sb33)));
  } else {
    _if34 = 0ULL;
  }
  __auto_type prev_k = _if34;
  __auto_type next_k = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _if53 = {0};
  if (((prev_k == 14ULL) || (next_k == 11ULL))) {
  uint64_t _sa35 = (uint64_t)(rem);
  uint64_t _sb36 = (uint64_t)(1ULL);
  __auto_type _ta37 = ((_sa35 < _sb36) ? (uint64_t)0 : (uint64_t)(_sa35 - _sb36));
  __auto_type _ta38 = ts;
  __auto_type _ta39 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta40 = end_pos;
  __auto_type _ta41 = vname;
  __auto_type _ta42 = count;
  __auto_type _ta43 = depth;
  rem = _ta37;
  ts = _ta38;
  pos = _ta39;
  end_pos = _ta40;
  vname = _ta41;
  count = _ta42;
  depth = _ta43;
  goto _tco;
    _if53 = (uint64_t){0};
  } else {
  uint64_t _sa44 = (uint64_t)(rem);
  uint64_t _sb45 = (uint64_t)(1ULL);
  __auto_type _ta46 = ((_sa44 < _sb45) ? (uint64_t)0 : (uint64_t)(_sa44 - _sb45));
  __auto_type _ta47 = ts;
  __auto_type _ta48 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta49 = end_pos;
  __auto_type _ta50 = vname;
  __auto_type _ta51 = ((uint64_t)((uint64_t)(count) + (uint64_t)(1ULL)));
  __auto_type _ta52 = depth;
  rem = _ta46;
  ts = _ta47;
  pos = _ta48;
  end_pos = _ta49;
  vname = _ta50;
  count = _ta51;
  depth = _ta52;
  goto _tco;
    _if53 = (uint64_t){0};
  }
    _if63 = _if53;
  } else {
  uint64_t _sa54 = (uint64_t)(rem);
  uint64_t _sb55 = (uint64_t)(1ULL);
  __auto_type _ta56 = ((_sa54 < _sb55) ? (uint64_t)0 : (uint64_t)(_sa54 - _sb55));
  __auto_type _ta57 = ts;
  __auto_type _ta58 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta59 = end_pos;
  __auto_type _ta60 = vname;
  __auto_type _ta61 = count;
  __auto_type _ta62 = depth;
  rem = _ta56;
  ts = _ta57;
  pos = _ta58;
  end_pos = _ta59;
  vname = _ta60;
  count = _ta61;
  depth = _ta62;
  goto _tco;
    _if63 = (uint64_t){0};
  }
    _if64 = _if63;
  }
    _if65 = _if64;
  }
    _if66 = _if65;
  }
    _if67 = _if66;
  }
  return _if67;
}

static ExprRes fn_u__emit_smt_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* aux_s) {
_tco:;
  ExprRes _if276 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "";
  _st1.ty = "";
  _st1.counter = counter;
  _st1.err = "SkipSmt";
    _if276 = _st1;
  } else {
  ExprRes _if275 = {0};
  if ((mode == 0ULL)) {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  ExprRes _if23 = {0};
  if (dirt_str_eq(kw, "let")) {
  __auto_type is_reuse = (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 24ULL);
  uint64_t _if2 = {0};
  if (is_reuse) {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_name = _if2;
  __auto_type vname = dirt_array_get_str((ts).texts, p_name);
  uint64_t _sa3 = (uint64_t)(fuel);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type vr = fn_u__emit_smt_expr(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), 1ULL, ts, ((uint64_t)((uint64_t)(p_name) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if10 = {0};
  if ((!dirt_str_eq((vr).err, ""))) {
    _if10 = vr;
  } else {
  __auto_type nvt = dirt_map_insert(vtypes, vname, (uint64_t)(uintptr_t)((vr).ty));
  dirt_rc_retain(nvt);
  uint64_t _if5 = {0};
  if ((dirt_array_get_u64((ts).kinds, (vr).pos) == 13ULL)) {
    _if5 = ((uint64_t)((uint64_t)((vr).pos) + (uint64_t)(1ULL)));
  } else {
    _if5 = (vr).pos;
  }
  __auto_type p_body = _if5;
  uint64_t _sa6 = (uint64_t)(fuel);
  uint64_t _sb7 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7)), 0ULL, ts, p_body, syms, nvt, (vr).counter, "", "", "");
  ExprRes _if9 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if9 = br;
  } else {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(let ((v__", vname), " "), (vr).expr), ")) "), (br).expr), ")");
  ExprRes _st8 = {0};
  _st8.pos = (br).pos;
  _st8.stmts = "";
  _st8.expr = e;
  _st8.ty = (br).ty;
  _st8.counter = (br).counter;
  _st8.err = "";
    _if9 = _st8;
  }
    _if10 = _if9;
  }
    _if23 = _if10;
  } else {
  uint64_t _sa11 = (uint64_t)(fuel);
  uint64_t _sb12 = (uint64_t)(1ULL);
  __auto_type _ta13 = ((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12));
  __auto_type _ta14 = 1ULL;
  __auto_type _ta15 = ts;
  __auto_type _ta16 = pos;
  __auto_type _ta17 = syms;
  __auto_type _ta18 = vtypes;
  __auto_type _ta19 = counter;
  __auto_type _ta20 = "";
  __auto_type _ta21 = "";
  __auto_type _ta22 = "";
  fuel = _ta13;
  mode = _ta14;
  ts = _ta15;
  pos = _ta16;
  syms = _ta17;
  vtypes = _ta18;
  counter = _ta19;
  lhs_expr = _ta20;
  lhs_ty = _ta21;
  aux_s = _ta22;
  goto _tco;
    _if23 = (ExprRes){0};
  }
    _if275 = _if23;
  } else {
  ExprRes _if274 = {0};
  if ((mode == 1ULL)) {
  uint64_t _sa24 = (uint64_t)(fuel);
  uint64_t _sb25 = (uint64_t)(1ULL);
  __auto_type lr = fn_u__emit_smt_expr(((_sa24 < _sb25) ? (uint64_t)0 : (uint64_t)(_sa24 - _sb25)), 2ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if38 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
    _if38 = lr;
  } else {
  uint64_t _sa26 = (uint64_t)(fuel);
  uint64_t _sb27 = (uint64_t)(1ULL);
  __auto_type _ta28 = ((_sa26 < _sb27) ? (uint64_t)0 : (uint64_t)(_sa26 - _sb27));
  __auto_type _ta29 = 10ULL;
  __auto_type _ta30 = ts;
  __auto_type _ta31 = (lr).pos;
  __auto_type _ta32 = syms;
  __auto_type _ta33 = vtypes;
  __auto_type _ta34 = (lr).counter;
  __auto_type _ta35 = (lr).expr;
  __auto_type _ta36 = (lr).ty;
  __auto_type _ta37 = "1";
  fuel = _ta28;
  mode = _ta29;
  ts = _ta30;
  pos = _ta31;
  syms = _ta32;
  vtypes = _ta33;
  counter = _ta34;
  lhs_expr = _ta35;
  lhs_ty = _ta36;
  aux_s = _ta37;
  goto _tco;
    _if38 = (ExprRes){0};
  }
    _if274 = _if38;
  } else {
  ExprRes _if273 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if59 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa39 = (uint64_t)(fuel);
  uint64_t _sb40 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_smt_expr(((_sa39 < _sb40) ? (uint64_t)0 : (uint64_t)(_sa39 - _sb40)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if57 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if57 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa41 = (uint64_t)(fuel);
  uint64_t _sb42 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_smt_expr(((_sa41 < _sb42) ? (uint64_t)0 : (uint64_t)(_sa41 - _sb42)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if56 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if56 = rr2;
  } else {
  __auto_type comb = fn_u__emit_binop_smt(k, lhs_expr, (rr2).expr);
  const char* _if43 = {0};
  if ((k == 24ULL)) {
    _if43 = "U64";
  } else {
    _if43 = "Bool";
  }
  __auto_type rty = _if43;
  uint64_t _sa44 = (uint64_t)(fuel);
  uint64_t _sb45 = (uint64_t)(1ULL);
  __auto_type _ta46 = ((_sa44 < _sb45) ? (uint64_t)0 : (uint64_t)(_sa44 - _sb45));
  __auto_type _ta47 = 10ULL;
  __auto_type _ta48 = ts;
  __auto_type _ta49 = (rr2).pos;
  __auto_type _ta50 = syms;
  __auto_type _ta51 = vtypes;
  __auto_type _ta52 = (rr2).counter;
  __auto_type _ta53 = comb;
  __auto_type _ta54 = rty;
  __auto_type _ta55 = aux_s;
  fuel = _ta46;
  mode = _ta47;
  ts = _ta48;
  pos = _ta49;
  syms = _ta50;
  vtypes = _ta51;
  counter = _ta52;
  lhs_expr = _ta53;
  lhs_ty = _ta54;
  aux_s = _ta55;
  goto _tco;
    _if56 = (ExprRes){0};
  }
    _if57 = _if56;
  }
    _if59 = _if57;
  } else {
  ExprRes _st58 = {0};
  _st58.pos = pos;
  _st58.stmts = "";
  _st58.expr = lhs_expr;
  _st58.ty = lhs_ty;
  _st58.counter = counter;
  _st58.err = "";
    _if59 = _st58;
  }
    _if273 = _if59;
  } else {
  ExprRes _if272 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa60 = (uint64_t)(fuel);
  uint64_t _sb61 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_smt_expr(((_sa60 < _sb61) ? (uint64_t)0 : (uint64_t)(_sa60 - _sb61)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if74 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if74 = pr;
  } else {
  uint64_t _sa62 = (uint64_t)(fuel);
  uint64_t _sb63 = (uint64_t)(1ULL);
  __auto_type _ta64 = ((_sa62 < _sb63) ? (uint64_t)0 : (uint64_t)(_sa62 - _sb63));
  __auto_type _ta65 = 11ULL;
  __auto_type _ta66 = ts;
  __auto_type _ta67 = (pr).pos;
  __auto_type _ta68 = syms;
  __auto_type _ta69 = vtypes;
  __auto_type _ta70 = (pr).counter;
  __auto_type _ta71 = (pr).expr;
  __auto_type _ta72 = (pr).ty;
  __auto_type _ta73 = "";
  fuel = _ta64;
  mode = _ta65;
  ts = _ta66;
  pos = _ta67;
  syms = _ta68;
  vtypes = _ta69;
  counter = _ta70;
  lhs_expr = _ta71;
  lhs_ty = _ta72;
  aux_s = _ta73;
  goto _tco;
    _if74 = (ExprRes){0};
  }
    _if272 = _if74;
  } else {
  ExprRes _if271 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if140 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if138 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  uint64_t _sa75 = (uint64_t)(fuel);
  uint64_t _sb76 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa75 < _sb76) ? (uint64_t)0 : (uint64_t)(_sa75 - _sb76)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if136 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if136 = ar;
  } else {
  ExprRes _if135 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) != 5ULL)) {
  ExprRes _st77 = {0};
  _st77.pos = (ar).pos;
  _st77.stmts = "";
  _st77.expr = "";
  _st77.ty = "";
  _st77.counter = (ar).counter;
  _st77.err = "SkipSmt";
    _if135 = _st77;
  } else {
  const char* _if79 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if79 = "256";
  } else {
  const char* _if78 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if78 = "4294967296";
  } else {
    _if78 = "18446744073709551616";
  }
    _if79 = _if78;
  }
  __auto_type modulus = _if79;
  const char* _if81 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if81 = "255";
  } else {
  const char* _if80 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if80 = "4294967295";
  } else {
    _if80 = "18446744073709551615";
  }
    _if81 = _if80;
  }
  __auto_type maxv = _if81;
  ExprRes _if134 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ ", lhs_expr), " "), (ar).expr), ") "), modulus), ")");
  uint64_t _sa82 = (uint64_t)(fuel);
  uint64_t _sb83 = (uint64_t)(1ULL);
  __auto_type _ta84 = ((_sa82 < _sb83) ? (uint64_t)0 : (uint64_t)(_sa82 - _sb83));
  __auto_type _ta85 = 11ULL;
  __auto_type _ta86 = ts;
  __auto_type _ta87 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta88 = syms;
  __auto_type _ta89 = vtypes;
  __auto_type _ta90 = (ar).counter;
  __auto_type _ta91 = e;
  __auto_type _ta92 = lhs_ty;
  __auto_type _ta93 = "";
  fuel = _ta84;
  mode = _ta85;
  ts = _ta86;
  pos = _ta87;
  syms = _ta88;
  vtypes = _ta89;
  counter = _ta90;
  lhs_expr = _ta91;
  lhs_ty = _ta92;
  aux_s = _ta93;
  goto _tco;
    _if134 = (ExprRes){0};
  } else {
  ExprRes _if133 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ (- ", lhs_expr), " "), (ar).expr), ") "), modulus), ") "), modulus), ")");
  uint64_t _sa94 = (uint64_t)(fuel);
  uint64_t _sb95 = (uint64_t)(1ULL);
  __auto_type _ta96 = ((_sa94 < _sb95) ? (uint64_t)0 : (uint64_t)(_sa94 - _sb95));
  __auto_type _ta97 = 11ULL;
  __auto_type _ta98 = ts;
  __auto_type _ta99 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta100 = syms;
  __auto_type _ta101 = vtypes;
  __auto_type _ta102 = (ar).counter;
  __auto_type _ta103 = e;
  __auto_type _ta104 = lhs_ty;
  __auto_type _ta105 = "";
  fuel = _ta96;
  mode = _ta97;
  ts = _ta98;
  pos = _ta99;
  syms = _ta100;
  vtypes = _ta101;
  counter = _ta102;
  lhs_expr = _ta103;
  lhs_ty = _ta104;
  aux_s = _ta105;
  goto _tco;
    _if133 = (ExprRes){0};
  } else {
  ExprRes _if132 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (> (+ ", lhs_expr), " "), (ar).expr), ") "), maxv), ") "), maxv), " (+ "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa106 = (uint64_t)(fuel);
  uint64_t _sb107 = (uint64_t)(1ULL);
  __auto_type _ta108 = ((_sa106 < _sb107) ? (uint64_t)0 : (uint64_t)(_sa106 - _sb107));
  __auto_type _ta109 = 11ULL;
  __auto_type _ta110 = ts;
  __auto_type _ta111 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta112 = syms;
  __auto_type _ta113 = vtypes;
  __auto_type _ta114 = (ar).counter;
  __auto_type _ta115 = e;
  __auto_type _ta116 = lhs_ty;
  __auto_type _ta117 = "";
  fuel = _ta108;
  mode = _ta109;
  ts = _ta110;
  pos = _ta111;
  syms = _ta112;
  vtypes = _ta113;
  counter = _ta114;
  lhs_expr = _ta115;
  lhs_ty = _ta116;
  aux_s = _ta117;
  goto _tco;
    _if132 = (ExprRes){0};
  } else {
  ExprRes _if131 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (< (- ", lhs_expr), " "), (ar).expr), ") 0) 0 (- "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa118 = (uint64_t)(fuel);
  uint64_t _sb119 = (uint64_t)(1ULL);
  __auto_type _ta120 = ((_sa118 < _sb119) ? (uint64_t)0 : (uint64_t)(_sa118 - _sb119));
  __auto_type _ta121 = 11ULL;
  __auto_type _ta122 = ts;
  __auto_type _ta123 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta124 = syms;
  __auto_type _ta125 = vtypes;
  __auto_type _ta126 = (ar).counter;
  __auto_type _ta127 = e;
  __auto_type _ta128 = lhs_ty;
  __auto_type _ta129 = "";
  fuel = _ta120;
  mode = _ta121;
  ts = _ta122;
  pos = _ta123;
  syms = _ta124;
  vtypes = _ta125;
  counter = _ta126;
  lhs_expr = _ta127;
  lhs_ty = _ta128;
  aux_s = _ta129;
  goto _tco;
    _if131 = (ExprRes){0};
  } else {
  ExprRes _st130 = {0};
  _st130.pos = (ar).pos;
  _st130.stmts = "";
  _st130.expr = "";
  _st130.ty = "";
  _st130.counter = (ar).counter;
  _st130.err = "SkipSmt";
    _if131 = _st130;
  }
    _if132 = _if131;
  }
    _if133 = _if132;
  }
    _if134 = _if133;
  }
    _if135 = _if134;
  }
    _if136 = _if135;
  }
    _if138 = _if136;
  } else {
  ExprRes _st137 = {0};
  _st137.pos = pos;
  _st137.stmts = "";
  _st137.expr = "";
  _st137.ty = "";
  _st137.counter = counter;
  _st137.err = "SkipSmt";
    _if138 = _st137;
  }
    _if140 = _if138;
  } else {
  ExprRes _st139 = {0};
  _st139.pos = pos;
  _st139.stmts = "";
  _st139.expr = lhs_expr;
  _st139.ty = lhs_ty;
  _st139.counter = counter;
  _st139.err = "";
    _if140 = _st139;
  }
    _if271 = _if140;
  } else {
  ExprRes _if270 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if159 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st141 = {0};
  _st141.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st141.stmts = "";
  _st141.expr = lhs_expr;
  _st141.ty = "";
  _st141.counter = counter;
  _st141.err = "";
    _if159 = _st141;
  } else {
  uint64_t _sa142 = (uint64_t)(fuel);
  uint64_t _sb143 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa142 < _sb143) ? (uint64_t)0 : (uint64_t)(_sa142 - _sb143)), 1ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if158 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if158 = ar;
  } else {
  const char* _if144 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if144 = "";
  } else {
    _if144 = " ";
  }
  __auto_type sep = _if144;
  uint64_t _if145 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if145 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if145 = (ar).pos;
  }
  __auto_type p1 = _if145;
  uint64_t _sa146 = (uint64_t)(fuel);
  uint64_t _sb147 = (uint64_t)(1ULL);
  __auto_type _ta148 = ((_sa146 < _sb147) ? (uint64_t)0 : (uint64_t)(_sa146 - _sb147));
  __auto_type _ta149 = 13ULL;
  __auto_type _ta150 = ts;
  __auto_type _ta151 = p1;
  __auto_type _ta152 = syms;
  __auto_type _ta153 = vtypes;
  __auto_type _ta154 = (ar).counter;
  __auto_type _ta155 = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  __auto_type _ta156 = "";
  __auto_type _ta157 = "";
  fuel = _ta148;
  mode = _ta149;
  ts = _ta150;
  pos = _ta151;
  syms = _ta152;
  vtypes = _ta153;
  counter = _ta154;
  lhs_expr = _ta155;
  lhs_ty = _ta156;
  aux_s = _ta157;
  goto _tco;
    _if158 = (ExprRes){0};
  }
    _if159 = _if158;
  }
    _if270 = _if159;
  } else {
  ExprRes _if269 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if187 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st160 = {0};
  _st160.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st160.stmts = "";
  _st160.expr = lhs_expr;
  _st160.ty = lhs_ty;
  _st160.counter = counter;
  _st160.err = "";
    _if187 = _st160;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  ExprRes _if186 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  uint64_t _sa161 = (uint64_t)(fuel);
  uint64_t _sb162 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa161 < _sb162) ? (uint64_t)0 : (uint64_t)(_sa161 - _sb162)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if166 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if166 = br;
  } else {
  uint64_t _if163 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if163 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if163 = (br).pos;
  }
  __auto_type p1 = _if163;
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  const char* _if164 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if164 = (br).ty;
  } else {
    _if164 = lhs_ty;
  }
  __auto_type rty = _if164;
  ExprRes _st165 = {0};
  _st165.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st165.stmts = "";
  _st165.expr = closed;
  _st165.ty = rty;
  _st165.counter = 0ULL;
  _st165.err = "";
    _if166 = _st165;
  }
    _if186 = _if166;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa167 = (uint64_t)(fuel);
  uint64_t _sb168 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa167 < _sb168) ? (uint64_t)0 : (uint64_t)(_sa167 - _sb168)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if185 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if185 = br;
  } else {
  uint64_t _if169 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if169 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if169 = (br).pos;
  }
  __auto_type p1 = _if169;
  const char* _if170 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if170 = (br).ty;
  } else {
    _if170 = lhs_ty;
  }
  __auto_type rty = _if170;
  ExprRes _if184 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 7ULL)) {
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  ExprRes _st171 = {0};
  _st171.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st171.stmts = "";
  _st171.expr = closed;
  _st171.ty = rty;
  _st171.counter = 0ULL;
  _st171.err = "";
    _if184 = _st171;
  } else {
  __auto_type cond = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(= ", aux_s), " dt__"), p_tok), "__"), vname), ")");
  __auto_type piece = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", cond), " "), (br).expr), " ");
  uint64_t _sa172 = (uint64_t)(fuel);
  uint64_t _sb173 = (uint64_t)(1ULL);
  __auto_type _ta174 = ((_sa172 < _sb173) ? (uint64_t)0 : (uint64_t)(_sa172 - _sb173));
  __auto_type _ta175 = 15ULL;
  __auto_type _ta176 = ts;
  __auto_type _ta177 = p1;
  __auto_type _ta178 = syms;
  __auto_type _ta179 = vtypes;
  __auto_type _ta180 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta181 = dirt_str_concat(lhs_expr, piece);
  __auto_type _ta182 = rty;
  __auto_type _ta183 = aux_s;
  fuel = _ta174;
  mode = _ta175;
  ts = _ta176;
  pos = _ta177;
  syms = _ta178;
  vtypes = _ta179;
  counter = _ta180;
  lhs_expr = _ta181;
  lhs_ty = _ta182;
  aux_s = _ta183;
  goto _tco;
    _if184 = (ExprRes){0};
  }
    _if185 = _if184;
  }
    _if186 = _if185;
  }
    _if187 = _if186;
  }
    _if269 = _if187;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if268 = {0};
  if ((k == 2ULL)) {
  ExprRes _st188 = {0};
  _st188.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st188.stmts = "";
  _st188.expr = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  _st188.ty = "U64";
  _st188.counter = counter;
  _st188.err = "";
    _if268 = _st188;
  } else {
  ExprRes _if267 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st189 = {0};
  _st189.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st189.stmts = "";
  _st189.expr = dirt_str_concat(dirt_str_concat("(- ", num), ")");
  _st189.ty = "I64";
  _st189.counter = counter;
  _st189.err = "";
    _if267 = _st189;
  } else {
  ExprRes _if266 = {0};
  if ((k == 4ULL)) {
  uint64_t _sa190 = (uint64_t)(fuel);
  uint64_t _sb191 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_smt_expr(((_sa190 < _sb191) ? (uint64_t)0 : (uint64_t)(_sa190 - _sb191)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if195 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if195 = ir;
  } else {
  ExprRes _if194 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st192 = {0};
  _st192.pos = (ir).pos;
  _st192.stmts = "";
  _st192.expr = "";
  _st192.ty = "";
  _st192.counter = (ir).counter;
  _st192.err = "SkipSmt";
    _if194 = _st192;
  } else {
  ExprRes _st193 = {0};
  _st193.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st193.stmts = "";
  _st193.expr = (ir).expr;
  _st193.ty = (ir).ty;
  _st193.counter = (ir).counter;
  _st193.err = "";
    _if194 = _st193;
  }
    _if195 = _if194;
  }
    _if266 = _if195;
  } else {
  ExprRes _if265 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa196 = (uint64_t)(fuel);
  uint64_t _sb197 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa196 < _sb197) ? (uint64_t)0 : (uint64_t)(_sa196 - _sb197)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if201 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if201 = br;
  } else {
  ExprRes _if200 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st198 = {0};
  _st198.pos = (br).pos;
  _st198.stmts = "";
  _st198.expr = "";
  _st198.ty = "";
  _st198.counter = (br).counter;
  _st198.err = "SkipSmt";
    _if200 = _st198;
  } else {
  ExprRes _st199 = {0};
  _st199.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st199.stmts = "";
  _st199.expr = (br).expr;
  _st199.ty = (br).ty;
  _st199.counter = (br).counter;
  _st199.err = "";
    _if200 = _st199;
  }
    _if201 = _if200;
  }
    _if265 = _if201;
  } else {
  ExprRes _if264 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st202 = {0};
  _st202.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st202.stmts = "";
  _st202.expr = txt;
  _st202.ty = "Bool";
  _st202.counter = counter;
  _st202.err = "";
    _if264 = _st202;
  } else {
  ExprRes _if263 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa203 = (uint64_t)(fuel);
  uint64_t _sb204 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_smt_expr(((_sa203 < _sb204) ? (uint64_t)0 : (uint64_t)(_sa203 - _sb204)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if216 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if216 = cr;
  } else {
  uint64_t _sa205 = (uint64_t)(fuel);
  uint64_t _sb206 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_smt_expr(((_sa205 < _sb206) ? (uint64_t)0 : (uint64_t)(_sa205 - _sb206)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vtypes, (cr).counter, "", "", "");
  ExprRes _if215 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if215 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if212 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa207 = (uint64_t)(fuel);
  uint64_t _sb208 = (uint64_t)(1ULL);
    _if212 = fn_u__emit_smt_expr(((_sa207 < _sb208) ? (uint64_t)0 : (uint64_t)(_sa207 - _sb208)), 3ULL, ts, p_else, syms, vtypes, (tr).counter, "", "", "");
  } else {
  uint64_t _sa209 = (uint64_t)(fuel);
  uint64_t _sb210 = (uint64_t)(1ULL);
  __auto_type ei = fn_u__emit_smt_expr(((_sa209 < _sb210) ? (uint64_t)0 : (uint64_t)(_sa209 - _sb210)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vtypes, (tr).counter, "", "", "");
  ExprRes _st211 = {0};
  _st211.pos = ((uint64_t)((uint64_t)((ei).pos) + (uint64_t)(1ULL)));
  _st211.stmts = "";
  _st211.expr = (ei).expr;
  _st211.ty = (ei).ty;
  _st211.counter = (ei).counter;
  _st211.err = (ei).err;
    _if212 = _st211;
  }
  __auto_type er = _if212;
  ExprRes _if214 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if214 = er;
  } else {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", (cr).expr), " "), (tr).expr), " "), (er).expr), ")");
  ExprRes _st213 = {0};
  _st213.pos = (er).pos;
  _st213.stmts = "";
  _st213.expr = e;
  _st213.ty = (tr).ty;
  _st213.counter = (er).counter;
  _st213.err = "";
    _if214 = _st213;
  }
    _if215 = _if214;
  }
    _if216 = _if215;
  }
    _if263 = _if216;
  } else {
  ExprRes _if262 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa217 = (uint64_t)(fuel);
  uint64_t _sb218 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_smt_expr(((_sa217 < _sb218) ? (uint64_t)0 : (uint64_t)(_sa217 - _sb218)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if231 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if231 = sr;
  } else {
  uint64_t _sa219 = (uint64_t)(fuel);
  uint64_t _sb220 = (uint64_t)(1ULL);
  __auto_type _ta221 = ((_sa219 < _sb220) ? (uint64_t)0 : (uint64_t)(_sa219 - _sb220));
  __auto_type _ta222 = 15ULL;
  __auto_type _ta223 = ts;
  __auto_type _ta224 = ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL)));
  __auto_type _ta225 = syms;
  __auto_type _ta226 = vtypes;
  __auto_type _ta227 = 0ULL;
  __auto_type _ta228 = "";
  __auto_type _ta229 = "";
  __auto_type _ta230 = (sr).expr;
  fuel = _ta221;
  mode = _ta222;
  ts = _ta223;
  pos = _ta224;
  syms = _ta225;
  vtypes = _ta226;
  counter = _ta227;
  lhs_expr = _ta228;
  lhs_ty = _ta229;
  aux_s = _ta230;
  goto _tco;
    _if231 = (ExprRes){0};
  }
    _if262 = _if231;
  } else {
  ExprRes _if261 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  ExprRes _if237 = {0};
  if ((is_ext == 1ULL)) {
  ExprRes _st232 = {0};
  _st232.pos = pos;
  _st232.stmts = "";
  _st232.expr = "";
  _st232.ty = "";
  _st232.counter = counter;
  _st232.err = "ExternLayerInPure";
    _if237 = _st232;
  } else {
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type nvt = dirt_map_insert(vtypes, dirt_str_concat("$layer:", ename), (uint64_t)(uintptr_t)(lname));
  dirt_rc_retain(nvt);
  uint64_t _sa233 = (uint64_t)(fuel);
  uint64_t _sb234 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa233 < _sb234) ? (uint64_t)0 : (uint64_t)(_sa233 - _sb234)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, counter, "", "", "");
  ExprRes _if236 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if236 = br;
  } else {
  ExprRes _st235 = {0};
  _st235.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st235.stmts = "";
  _st235.expr = (br).expr;
  _st235.ty = (br).ty;
  _st235.counter = (br).counter;
  _st235.err = "";
    _if236 = _st235;
  }
    _if237 = _if236;
  }
    _if261 = _if237;
  } else {
  ExprRes _if260 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if258 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if240 = {0};
  if (dirt_map_contains((syms).enum_set, txt)) {
  ExprRes _st238 = {0};
  _st238.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st238.stmts = "";
  _st238.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat("dt__", txt), "__"), vname);
  _st238.ty = txt;
  _st238.counter = counter;
  _st238.err = "";
    _if240 = _st238;
  } else {
  ExprRes _st239 = {0};
  _st239.pos = pos;
  _st239.stmts = "";
  _st239.expr = "";
  _st239.ty = "";
  _st239.counter = counter;
  _st239.err = "SkipSmt";
    _if240 = _st239;
  }
    _if258 = _if240;
  } else {
  ExprRes _if257 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  __auto_type lname = dirt_map_get_str(vtypes, dirt_str_concat("$layer:", txt));
  ExprRes _if247 = {0};
  if (dirt_str_eq(lname, "")) {
  ExprRes _st241 = {0};
  _st241.pos = pos;
  _st241.stmts = "";
  _st241.expr = "";
  _st241.ty = "";
  _st241.counter = counter;
  _st241.err = "SkipSmt";
    _if247 = _st241;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa242 = (uint64_t)(fuel);
  uint64_t _sb243 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa242 < _sb243) ? (uint64_t)0 : (uint64_t)(_sa242 - _sb243)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if246 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if246 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  __auto_type sym = dirt_str_concat(dirt_str_concat(dirt_str_concat("lm__", lname), "__"), mname);
  const char* _if244 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if244 = sym;
  } else {
    _if244 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(", sym), " "), (ar).expr), ")");
  }
  __auto_type e = _if244;
  ExprRes _st245 = {0};
  _st245.pos = (ar).pos;
  _st245.stmts = "";
  _st245.expr = e;
  _st245.ty = rty;
  _st245.counter = (ar).counter;
  _st245.err = "";
    _if246 = _st245;
  }
    _if247 = _if246;
  }
    _if257 = _if247;
  } else {
  ExprRes _if256 = {0};
  if (((k1 == 4ULL) && dirt_map_contains((syms).fn_ret, txt))) {
  uint64_t _sa248 = (uint64_t)(fuel);
  uint64_t _sb249 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa248 < _sb249) ? (uint64_t)0 : (uint64_t)(_sa248 - _sb249)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if252 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if252 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if250 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if250 = dirt_str_concat("fn__", txt);
  } else {
    _if250 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(fn__", txt), " "), (ar).expr), ")");
  }
  __auto_type e = _if250;
  ExprRes _st251 = {0};
  _st251.pos = (ar).pos;
  _st251.stmts = "";
  _st251.expr = e;
  _st251.ty = rty;
  _st251.counter = (ar).counter;
  _st251.err = "";
    _if252 = _st251;
  }
    _if256 = _if252;
  } else {
  ExprRes _if255 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  ExprRes _st253 = {0};
  _st253.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st253.stmts = "";
  _st253.expr = dirt_str_concat("v__", txt);
  _st253.ty = dirt_map_get_str(vtypes, txt);
  _st253.counter = counter;
  _st253.err = "";
    _if255 = _st253;
  } else {
  ExprRes _st254 = {0};
  _st254.pos = pos;
  _st254.stmts = "";
  _st254.expr = "";
  _st254.ty = "";
  _st254.counter = counter;
  _st254.err = "SkipSmt";
    _if255 = _st254;
  }
    _if256 = _if255;
  }
    _if257 = _if256;
  }
    _if258 = _if257;
  }
    _if260 = _if258;
  } else {
  ExprRes _st259 = {0};
  _st259.pos = pos;
  _st259.stmts = "";
  _st259.expr = "";
  _st259.ty = "";
  _st259.counter = counter;
  _st259.err = "SkipSmt";
    _if260 = _st259;
  }
    _if261 = _if260;
  }
    _if262 = _if261;
  }
    _if263 = _if262;
  }
    _if264 = _if263;
  }
    _if265 = _if264;
  }
    _if266 = _if265;
  }
    _if267 = _if266;
  }
    _if268 = _if267;
  }
    _if269 = _if268;
  }
    _if270 = _if269;
  }
    _if271 = _if270;
  }
    _if272 = _if271;
  }
    _if273 = _if272;
  }
    _if274 = _if273;
  }
    _if275 = _if274;
  }
    _if276 = _if275;
  }
  return _if276;
}

static ExprRes fn_u__emit_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* lhs_stmts, const char* aux_s) {
_tco:;
  ExprRes _if816 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "0";
  _st1.ty = "U64";
  _st1.counter = counter;
  _st1.err = "FuelExhausted";
    _if816 = _st1;
  } else {
  ExprRes _if815 = {0};
  if ((mode == 0ULL)) {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  ExprRes _if32 = {0};
  if (dirt_str_eq(kw, "let")) {
  __auto_type is_reuse = (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 24ULL);
  uint64_t _if2 = {0};
  if (is_reuse) {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_name = _if2;
  __auto_type vname = dirt_array_get_str((ts).texts, p_name);
  uint64_t _sa3 = (uint64_t)(fuel);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type vr = fn_u__emit_expr(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), 1ULL, ts, ((uint64_t)((uint64_t)(p_name) + (uint64_t)(2ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if18 = {0};
  if ((!dirt_str_eq((vr).err, ""))) {
    _if18 = vr;
  } else {
  __auto_type vty = (vr).ty;
  uint64_t _if5 = {0};
  if ((dirt_array_get_u64((ts).kinds, (vr).pos) == 13ULL)) {
    _if5 = ((uint64_t)((uint64_t)((vr).pos) + (uint64_t)(1ULL)));
  } else {
    _if5 = (vr).pos;
  }
  __auto_type p_body = _if5;
  ExprRes _if17 = {0};
  if ((dirt_str_starts_with(vname, "_") && dirt_str_starts_with(vty, "Result<"))) {
  ExprRes _st6 = {0};
  _st6.pos = p_name;
  _st6.stmts = "";
  _st6.expr = "0";
  _st6.ty = "U64";
  _st6.counter = (vr).counter;
  _st6.err = fn_u__fmt_diag("DroppedResult", ts, p_name, dirt_str_concat(dirt_str_concat("cannot discard Result '", vty), "' with '_' binding"), "handle with match or propagate with '?'");
    _if17 = _st6;
  } else {
  uint64_t _if9 = {0};
  if ((is_reuse || fn_u__is_copy_type(vty))) {
    _if9 = 0ULL;
  } else {
  __auto_type end_blk = fn_u__skip_braced(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, p_body, 1ULL);
  uint64_t _sa7 = (uint64_t)(end_blk);
  uint64_t _sb8 = (uint64_t)(p_body);
    _if9 = fn_u__count_var_uses(((uint64_t)((uint64_t)(((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8))) + (uint64_t)(1ULL))), ts, p_body, end_blk, vname, 0ULL, 0ULL);
  }
  __auto_type uses = _if9;
  ExprRes _if16 = {0};
  if ((uses > 1ULL)) {
  ExprRes _st10 = {0};
  _st10.pos = p_name;
  _st10.stmts = "";
  _st10.expr = "0";
  _st10.ty = "U64";
  _st10.counter = (vr).counter;
  _st10.err = fn_u__fmt_diag("AffineMoveError", ts, p_name, dirt_str_concat(dirt_str_concat("non-copy binding '", vname), "' used more than once"), dirt_str_concat(dirt_str_concat("mark binding reusable with 'let +", vname), "'"));
    _if16 = _st10;
  } else {
  __auto_type vdecl = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((vr).stmts, "  __auto_type "), vname), " = "), (vr).expr), ";\n");
  const char* _if11 = {0};
  if ((is_reuse && (((((dirt_str_eq(vty, "Array") || dirt_str_starts_with(vty, "Array<")) || dirt_str_eq(vty, "Map")) || dirt_str_starts_with(vty, "Map<")) || dirt_str_eq(vty, "Bytes"))))) {
    _if11 = dirt_str_concat(dirt_str_concat("  dirt_rc_retain(", vname), ");\n");
  } else {
    _if11 = "";
  }
  __auto_type ret_stmt = _if11;
  __auto_type nvt0 = dirt_map_insert(vtypes, vname, (uint64_t)(uintptr_t)(vty));
  dirt_rc_retain(nvt0);
  DirtMap* _if12 = {0};
  if ((is_reuse || fn_u__is_copy_type(vty))) {
    _if12 = dirt_map_insert(nvt0, dirt_str_concat("$reuse:", vname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if12 = nvt0;
  }
  __auto_type nvt = _if12;
  dirt_rc_retain(nvt);
  uint64_t _sa13 = (uint64_t)(fuel);
  uint64_t _sb14 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14)), 0ULL, ts, p_body, syms, nvt, (vr).counter, "", "", "", "");
  ExprRes _st15 = {0};
  _st15.pos = (br).pos;
  _st15.stmts = dirt_str_concat(dirt_str_concat(vdecl, ret_stmt), (br).stmts);
  _st15.expr = (br).expr;
  _st15.ty = (br).ty;
  _st15.counter = (br).counter;
  _st15.err = (br).err;
    _if16 = _st15;
  }
    _if17 = _if16;
  }
    _if18 = _if17;
  }
    _if32 = _if18;
  } else {
  uint64_t _sa19 = (uint64_t)(fuel);
  uint64_t _sb20 = (uint64_t)(1ULL);
  __auto_type _ta21 = ((_sa19 < _sb20) ? (uint64_t)0 : (uint64_t)(_sa19 - _sb20));
  __auto_type _ta22 = 1ULL;
  __auto_type _ta23 = ts;
  __auto_type _ta24 = pos;
  __auto_type _ta25 = syms;
  __auto_type _ta26 = vtypes;
  __auto_type _ta27 = counter;
  __auto_type _ta28 = "";
  __auto_type _ta29 = "";
  __auto_type _ta30 = "";
  __auto_type _ta31 = "";
  fuel = _ta21;
  mode = _ta22;
  ts = _ta23;
  pos = _ta24;
  syms = _ta25;
  vtypes = _ta26;
  counter = _ta27;
  lhs_expr = _ta28;
  lhs_ty = _ta29;
  lhs_stmts = _ta30;
  aux_s = _ta31;
  goto _tco;
    _if32 = (ExprRes){0};
  }
    _if815 = _if32;
  } else {
  ExprRes _if814 = {0};
  if ((mode == 1ULL)) {
  uint64_t _sa33 = (uint64_t)(fuel);
  uint64_t _sb34 = (uint64_t)(1ULL);
  __auto_type lr = fn_u__emit_expr(((_sa33 < _sb34) ? (uint64_t)0 : (uint64_t)(_sa33 - _sb34)), 2ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if48 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
    _if48 = lr;
  } else {
  uint64_t _sa35 = (uint64_t)(fuel);
  uint64_t _sb36 = (uint64_t)(1ULL);
  __auto_type _ta37 = ((_sa35 < _sb36) ? (uint64_t)0 : (uint64_t)(_sa35 - _sb36));
  __auto_type _ta38 = 10ULL;
  __auto_type _ta39 = ts;
  __auto_type _ta40 = (lr).pos;
  __auto_type _ta41 = syms;
  __auto_type _ta42 = vtypes;
  __auto_type _ta43 = (lr).counter;
  __auto_type _ta44 = (lr).expr;
  __auto_type _ta45 = (lr).ty;
  __auto_type _ta46 = (lr).stmts;
  __auto_type _ta47 = "1";
  fuel = _ta37;
  mode = _ta38;
  ts = _ta39;
  pos = _ta40;
  syms = _ta41;
  vtypes = _ta42;
  counter = _ta43;
  lhs_expr = _ta44;
  lhs_ty = _ta45;
  lhs_stmts = _ta46;
  aux_s = _ta47;
  goto _tco;
    _if48 = (ExprRes){0};
  }
    _if814 = _if48;
  } else {
  ExprRes _if813 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if72 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa49 = (uint64_t)(fuel);
  uint64_t _sb50 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_expr(((_sa49 < _sb50) ? (uint64_t)0 : (uint64_t)(_sa49 - _sb50)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if70 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if70 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa51 = (uint64_t)(fuel);
  uint64_t _sb52 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_expr(((_sa51 < _sb52) ? (uint64_t)0 : (uint64_t)(_sa51 - _sb52)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, (rr).stmts, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if69 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if69 = rr2;
  } else {
  ExprRes _if68 = {0};
  if (fn_u__check_binop_ok(k, lhs_ty, (rr2).ty)) {
  __auto_type is_en = (dirt_map_contains((syms).enum_set, lhs_ty) || dirt_map_contains((syms).enum_set, (rr2).ty));
  __auto_type comb = fn_u__emit_binop_c(k, lhs_expr, lhs_ty, (rr2).expr, (rr2).ty, is_en);
  const char* _if53 = {0};
  if ((k == 24ULL)) {
    _if53 = "U64";
  } else {
    _if53 = "Bool";
  }
  __auto_type rty = _if53;
  uint64_t _sa54 = (uint64_t)(fuel);
  uint64_t _sb55 = (uint64_t)(1ULL);
  __auto_type _ta56 = ((_sa54 < _sb55) ? (uint64_t)0 : (uint64_t)(_sa54 - _sb55));
  __auto_type _ta57 = 10ULL;
  __auto_type _ta58 = ts;
  __auto_type _ta59 = (rr2).pos;
  __auto_type _ta60 = syms;
  __auto_type _ta61 = vtypes;
  __auto_type _ta62 = (rr2).counter;
  __auto_type _ta63 = comb;
  __auto_type _ta64 = rty;
  __auto_type _ta65 = dirt_str_concat(lhs_stmts, (rr2).stmts);
  __auto_type _ta66 = aux_s;
  fuel = _ta56;
  mode = _ta57;
  ts = _ta58;
  pos = _ta59;
  syms = _ta60;
  vtypes = _ta61;
  counter = _ta62;
  lhs_expr = _ta63;
  lhs_ty = _ta64;
  lhs_stmts = _ta65;
  aux_s = _ta66;
  goto _tco;
    _if68 = (ExprRes){0};
  } else {
  ExprRes _st67 = {0};
  _st67.pos = pos;
  _st67.stmts = "";
  _st67.expr = "0";
  _st67.ty = "U64";
  _st67.counter = (rr2).counter;
  _st67.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("incompatible binary operand types '", lhs_ty), "' and '"), (rr2).ty), "'"), "");
    _if68 = _st67;
  }
    _if69 = _if68;
  }
    _if70 = _if69;
  }
    _if72 = _if70;
  } else {
  ExprRes _st71 = {0};
  _st71.pos = pos;
  _st71.stmts = lhs_stmts;
  _st71.expr = lhs_expr;
  _st71.ty = lhs_ty;
  _st71.counter = counter;
  _st71.err = "";
    _if72 = _st71;
  }
    _if813 = _if72;
  } else {
  ExprRes _if812 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa73 = (uint64_t)(fuel);
  uint64_t _sb74 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_expr(((_sa73 < _sb74) ? (uint64_t)0 : (uint64_t)(_sa73 - _sb74)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if88 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if88 = pr;
  } else {
  uint64_t _sa75 = (uint64_t)(fuel);
  uint64_t _sb76 = (uint64_t)(1ULL);
  __auto_type _ta77 = ((_sa75 < _sb76) ? (uint64_t)0 : (uint64_t)(_sa75 - _sb76));
  __auto_type _ta78 = 11ULL;
  __auto_type _ta79 = ts;
  __auto_type _ta80 = (pr).pos;
  __auto_type _ta81 = syms;
  __auto_type _ta82 = vtypes;
  __auto_type _ta83 = (pr).counter;
  __auto_type _ta84 = (pr).expr;
  __auto_type _ta85 = (pr).ty;
  __auto_type _ta86 = (pr).stmts;
  __auto_type _ta87 = "";
  fuel = _ta77;
  mode = _ta78;
  ts = _ta79;
  pos = _ta80;
  syms = _ta81;
  vtypes = _ta82;
  counter = _ta83;
  lhs_expr = _ta84;
  lhs_ty = _ta85;
  lhs_stmts = _ta86;
  aux_s = _ta87;
  goto _tco;
    _if88 = (ExprRes){0};
  }
    _if812 = _if88;
  } else {
  ExprRes _if811 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if437 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if415 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  uint64_t _sa89 = (uint64_t)(fuel);
  uint64_t _sb90 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa89 < _sb90) ? (uint64_t)0 : (uint64_t)(_sa89 - _sb90)), 12ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if401 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if401 = ar;
  } else {
  __auto_type st = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type a0 = (ar).expr;
  __auto_type a1 = (ar).ty;
  ExprRes _if400 = {0};
  if (dirt_str_eq(mname, "len")) {
  const char* _if93 = {0};
  if (dirt_str_eq(lhs_ty, "String")) {
    _if93 = dirt_str_concat(dirt_str_concat("dirt_str_len(", lhs_expr), ")");
  } else {
  const char* _if92 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if92 = dirt_str_concat(dirt_str_concat("dirt_map_len(", lhs_expr), ")");
  } else {
  const char* _if91 = {0};
  if (dirt_str_eq(lhs_ty, "Bytes")) {
    _if91 = dirt_str_concat(dirt_str_concat("dirt_bytes_len(", lhs_expr), ")");
  } else {
    _if91 = dirt_str_concat(dirt_str_concat("dirt_array_len(", lhs_expr), ")");
  }
    _if92 = _if91;
  }
    _if93 = _if92;
  }
  __auto_type call = _if93;
  uint64_t _sa94 = (uint64_t)(fuel);
  uint64_t _sb95 = (uint64_t)(1ULL);
  __auto_type _ta96 = ((_sa94 < _sb95) ? (uint64_t)0 : (uint64_t)(_sa94 - _sb95));
  __auto_type _ta97 = 11ULL;
  __auto_type _ta98 = ts;
  __auto_type _ta99 = (ar).pos;
  __auto_type _ta100 = syms;
  __auto_type _ta101 = vtypes;
  __auto_type _ta102 = (ar).counter;
  __auto_type _ta103 = call;
  __auto_type _ta104 = "U64";
  __auto_type _ta105 = st;
  __auto_type _ta106 = "";
  fuel = _ta96;
  mode = _ta97;
  ts = _ta98;
  pos = _ta99;
  syms = _ta100;
  vtypes = _ta101;
  counter = _ta102;
  lhs_expr = _ta103;
  lhs_ty = _ta104;
  lhs_stmts = _ta105;
  aux_s = _ta106;
  goto _tco;
    _if400 = (ExprRes){0};
  } else {
  ExprRes _if399 = {0};
  if (dirt_str_eq(mname, "concat")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_concat(", lhs_expr), ", "), a0), ")");
  uint64_t _sa107 = (uint64_t)(fuel);
  uint64_t _sb108 = (uint64_t)(1ULL);
  __auto_type _ta109 = ((_sa107 < _sb108) ? (uint64_t)0 : (uint64_t)(_sa107 - _sb108));
  __auto_type _ta110 = 11ULL;
  __auto_type _ta111 = ts;
  __auto_type _ta112 = (ar).pos;
  __auto_type _ta113 = syms;
  __auto_type _ta114 = vtypes;
  __auto_type _ta115 = (ar).counter;
  __auto_type _ta116 = call;
  __auto_type _ta117 = "String";
  __auto_type _ta118 = st;
  __auto_type _ta119 = "";
  fuel = _ta109;
  mode = _ta110;
  ts = _ta111;
  pos = _ta112;
  syms = _ta113;
  vtypes = _ta114;
  counter = _ta115;
  lhs_expr = _ta116;
  lhs_ty = _ta117;
  lhs_stmts = _ta118;
  aux_s = _ta119;
  goto _tco;
    _if399 = (ExprRes){0};
  } else {
  ExprRes _if398 = {0};
  if (dirt_str_eq(mname, "slice")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_slice(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa120 = (uint64_t)(fuel);
  uint64_t _sb121 = (uint64_t)(1ULL);
  __auto_type _ta122 = ((_sa120 < _sb121) ? (uint64_t)0 : (uint64_t)(_sa120 - _sb121));
  __auto_type _ta123 = 11ULL;
  __auto_type _ta124 = ts;
  __auto_type _ta125 = (ar).pos;
  __auto_type _ta126 = syms;
  __auto_type _ta127 = vtypes;
  __auto_type _ta128 = (ar).counter;
  __auto_type _ta129 = call;
  __auto_type _ta130 = "String";
  __auto_type _ta131 = st;
  __auto_type _ta132 = "";
  fuel = _ta122;
  mode = _ta123;
  ts = _ta124;
  pos = _ta125;
  syms = _ta126;
  vtypes = _ta127;
  counter = _ta128;
  lhs_expr = _ta129;
  lhs_ty = _ta130;
  lhs_stmts = _ta131;
  aux_s = _ta132;
  goto _tco;
    _if398 = (ExprRes){0};
  } else {
  ExprRes _if397 = {0};
  if (dirt_str_eq(mname, "contains")) {
  const char* _if133 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if133 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_contains(", lhs_expr), ", "), a0), ")");
  } else {
    _if133 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_contains(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if133;
  uint64_t _sa134 = (uint64_t)(fuel);
  uint64_t _sb135 = (uint64_t)(1ULL);
  __auto_type _ta136 = ((_sa134 < _sb135) ? (uint64_t)0 : (uint64_t)(_sa134 - _sb135));
  __auto_type _ta137 = 11ULL;
  __auto_type _ta138 = ts;
  __auto_type _ta139 = (ar).pos;
  __auto_type _ta140 = syms;
  __auto_type _ta141 = vtypes;
  __auto_type _ta142 = (ar).counter;
  __auto_type _ta143 = call;
  __auto_type _ta144 = "Bool";
  __auto_type _ta145 = st;
  __auto_type _ta146 = "";
  fuel = _ta136;
  mode = _ta137;
  ts = _ta138;
  pos = _ta139;
  syms = _ta140;
  vtypes = _ta141;
  counter = _ta142;
  lhs_expr = _ta143;
  lhs_ty = _ta144;
  lhs_stmts = _ta145;
  aux_s = _ta146;
  goto _tco;
    _if397 = (ExprRes){0};
  } else {
  ExprRes _if396 = {0};
  if (dirt_str_eq(mname, "starts_with")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_starts_with(", lhs_expr), ", "), a0), ")");
  uint64_t _sa147 = (uint64_t)(fuel);
  uint64_t _sb148 = (uint64_t)(1ULL);
  __auto_type _ta149 = ((_sa147 < _sb148) ? (uint64_t)0 : (uint64_t)(_sa147 - _sb148));
  __auto_type _ta150 = 11ULL;
  __auto_type _ta151 = ts;
  __auto_type _ta152 = (ar).pos;
  __auto_type _ta153 = syms;
  __auto_type _ta154 = vtypes;
  __auto_type _ta155 = (ar).counter;
  __auto_type _ta156 = call;
  __auto_type _ta157 = "Bool";
  __auto_type _ta158 = st;
  __auto_type _ta159 = "";
  fuel = _ta149;
  mode = _ta150;
  ts = _ta151;
  pos = _ta152;
  syms = _ta153;
  vtypes = _ta154;
  counter = _ta155;
  lhs_expr = _ta156;
  lhs_ty = _ta157;
  lhs_stmts = _ta158;
  aux_s = _ta159;
  goto _tco;
    _if396 = (ExprRes){0};
  } else {
  ExprRes _if395 = {0};
  if (dirt_str_eq(mname, "strip_quoted")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_strip_quoted(", lhs_expr), ")");
  uint64_t _sa160 = (uint64_t)(fuel);
  uint64_t _sb161 = (uint64_t)(1ULL);
  __auto_type _ta162 = ((_sa160 < _sb161) ? (uint64_t)0 : (uint64_t)(_sa160 - _sb161));
  __auto_type _ta163 = 11ULL;
  __auto_type _ta164 = ts;
  __auto_type _ta165 = (ar).pos;
  __auto_type _ta166 = syms;
  __auto_type _ta167 = vtypes;
  __auto_type _ta168 = (ar).counter;
  __auto_type _ta169 = call;
  __auto_type _ta170 = "String";
  __auto_type _ta171 = st;
  __auto_type _ta172 = "";
  fuel = _ta162;
  mode = _ta163;
  ts = _ta164;
  pos = _ta165;
  syms = _ta166;
  vtypes = _ta167;
  counter = _ta168;
  lhs_expr = _ta169;
  lhs_ty = _ta170;
  lhs_stmts = _ta171;
  aux_s = _ta172;
  goto _tco;
    _if395 = (ExprRes){0};
  } else {
  ExprRes _if394 = {0};
  if (dirt_str_eq(mname, "is_uint")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_is_uint(", lhs_expr), ")");
  uint64_t _sa173 = (uint64_t)(fuel);
  uint64_t _sb174 = (uint64_t)(1ULL);
  __auto_type _ta175 = ((_sa173 < _sb174) ? (uint64_t)0 : (uint64_t)(_sa173 - _sb174));
  __auto_type _ta176 = 11ULL;
  __auto_type _ta177 = ts;
  __auto_type _ta178 = (ar).pos;
  __auto_type _ta179 = syms;
  __auto_type _ta180 = vtypes;
  __auto_type _ta181 = (ar).counter;
  __auto_type _ta182 = call;
  __auto_type _ta183 = "Bool";
  __auto_type _ta184 = st;
  __auto_type _ta185 = "";
  fuel = _ta175;
  mode = _ta176;
  ts = _ta177;
  pos = _ta178;
  syms = _ta179;
  vtypes = _ta180;
  counter = _ta181;
  lhs_expr = _ta182;
  lhs_ty = _ta183;
  lhs_stmts = _ta184;
  aux_s = _ta185;
  goto _tco;
    _if394 = (ExprRes){0};
  } else {
  ExprRes _if393 = {0};
  if (dirt_str_eq(mname, "extract_between")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_extract_between(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa186 = (uint64_t)(fuel);
  uint64_t _sb187 = (uint64_t)(1ULL);
  __auto_type _ta188 = ((_sa186 < _sb187) ? (uint64_t)0 : (uint64_t)(_sa186 - _sb187));
  __auto_type _ta189 = 11ULL;
  __auto_type _ta190 = ts;
  __auto_type _ta191 = (ar).pos;
  __auto_type _ta192 = syms;
  __auto_type _ta193 = vtypes;
  __auto_type _ta194 = (ar).counter;
  __auto_type _ta195 = call;
  __auto_type _ta196 = "String";
  __auto_type _ta197 = st;
  __auto_type _ta198 = "";
  fuel = _ta188;
  mode = _ta189;
  ts = _ta190;
  pos = _ta191;
  syms = _ta192;
  vtypes = _ta193;
  counter = _ta194;
  lhs_expr = _ta195;
  lhs_ty = _ta196;
  lhs_stmts = _ta197;
  aux_s = _ta198;
  goto _tco;
    _if393 = (ExprRes){0};
  } else {
  ExprRes _if392 = {0};
  if (dirt_str_eq(mname, "byte_at")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_byte_at(", lhs_expr), ", "), a0), ")");
  uint64_t _sa199 = (uint64_t)(fuel);
  uint64_t _sb200 = (uint64_t)(1ULL);
  __auto_type _ta201 = ((_sa199 < _sb200) ? (uint64_t)0 : (uint64_t)(_sa199 - _sb200));
  __auto_type _ta202 = 11ULL;
  __auto_type _ta203 = ts;
  __auto_type _ta204 = (ar).pos;
  __auto_type _ta205 = syms;
  __auto_type _ta206 = vtypes;
  __auto_type _ta207 = (ar).counter;
  __auto_type _ta208 = call;
  __auto_type _ta209 = "U64";
  __auto_type _ta210 = st;
  __auto_type _ta211 = "";
  fuel = _ta201;
  mode = _ta202;
  ts = _ta203;
  pos = _ta204;
  syms = _ta205;
  vtypes = _ta206;
  counter = _ta207;
  lhs_expr = _ta208;
  lhs_ty = _ta209;
  lhs_stmts = _ta210;
  aux_s = _ta211;
  goto _tco;
    _if392 = (ExprRes){0};
  } else {
  ExprRes _if391 = {0};
  if (dirt_str_eq(mname, "escape_c")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_escape_c(", lhs_expr), ")");
  uint64_t _sa212 = (uint64_t)(fuel);
  uint64_t _sb213 = (uint64_t)(1ULL);
  __auto_type _ta214 = ((_sa212 < _sb213) ? (uint64_t)0 : (uint64_t)(_sa212 - _sb213));
  __auto_type _ta215 = 11ULL;
  __auto_type _ta216 = ts;
  __auto_type _ta217 = (ar).pos;
  __auto_type _ta218 = syms;
  __auto_type _ta219 = vtypes;
  __auto_type _ta220 = (ar).counter;
  __auto_type _ta221 = call;
  __auto_type _ta222 = "String";
  __auto_type _ta223 = st;
  __auto_type _ta224 = "";
  fuel = _ta214;
  mode = _ta215;
  ts = _ta216;
  pos = _ta217;
  syms = _ta218;
  vtypes = _ta219;
  counter = _ta220;
  lhs_expr = _ta221;
  lhs_ty = _ta222;
  lhs_stmts = _ta223;
  aux_s = _ta224;
  goto _tco;
    _if391 = (ExprRes){0};
  } else {
  ExprRes _if390 = {0};
  if (dirt_str_eq(mname, "to_str")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_u64_to_str((uint64_t)(", lhs_expr), "))");
  uint64_t _sa225 = (uint64_t)(fuel);
  uint64_t _sb226 = (uint64_t)(1ULL);
  __auto_type _ta227 = ((_sa225 < _sb226) ? (uint64_t)0 : (uint64_t)(_sa225 - _sb226));
  __auto_type _ta228 = 11ULL;
  __auto_type _ta229 = ts;
  __auto_type _ta230 = (ar).pos;
  __auto_type _ta231 = syms;
  __auto_type _ta232 = vtypes;
  __auto_type _ta233 = (ar).counter;
  __auto_type _ta234 = call;
  __auto_type _ta235 = "String";
  __auto_type _ta236 = st;
  __auto_type _ta237 = "";
  fuel = _ta227;
  mode = _ta228;
  ts = _ta229;
  pos = _ta230;
  syms = _ta231;
  vtypes = _ta232;
  counter = _ta233;
  lhs_expr = _ta234;
  lhs_ty = _ta235;
  lhs_stmts = _ta236;
  aux_s = _ta237;
  goto _tco;
    _if390 = (ExprRes){0};
  } else {
  ExprRes _if389 = {0};
  if (dirt_str_eq(mname, "push")) {
  uint64_t _sa238 = (uint64_t)(fuel);
  uint64_t _sb239 = (uint64_t)(1ULL);
  __auto_type p_elem = fn_u__emit_expr(((_sa238 < _sb239) ? (uint64_t)0 : (uint64_t)(_sa238 - _sb239)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  const char* _if240 = {0};
  if (dirt_str_eq(lhs_ty, "Array")) {
    _if240 = dirt_str_concat(dirt_str_concat("Array<", (p_elem).ty), ">");
  } else {
    _if240 = lhs_ty;
  }
  __auto_type out_arr_ty = _if240;
  ExprRes _if255 = {0};
  if ((((!dirt_str_eq(lhs_ty, "Array")) && (!dirt_str_eq(lhs_ty, dirt_str_concat(dirt_str_concat("Array<", (p_elem).ty), ">")))) && (((dirt_str_eq(lhs_ty, "Array<U64>") && fn_u__is_int_type((p_elem).ty))) == false))) {
  ExprRes _st241 = {0};
  _st241.pos = (ar).pos;
  _st241.stmts = "";
  _st241.expr = "0";
  _st241.ty = "U64";
  _st241.counter = (ar).counter;
  _st241.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("push element type '", (p_elem).ty), "' does not match '"), lhs_ty), "'"), "");
    _if255 = _st241;
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_push(", lhs_expr), ", (uint64_t)(uintptr_t)("), a0), "))");
  uint64_t _sa242 = (uint64_t)(fuel);
  uint64_t _sb243 = (uint64_t)(1ULL);
  __auto_type _ta244 = ((_sa242 < _sb243) ? (uint64_t)0 : (uint64_t)(_sa242 - _sb243));
  __auto_type _ta245 = 11ULL;
  __auto_type _ta246 = ts;
  __auto_type _ta247 = (ar).pos;
  __auto_type _ta248 = syms;
  __auto_type _ta249 = vtypes;
  __auto_type _ta250 = (ar).counter;
  __auto_type _ta251 = call;
  __auto_type _ta252 = out_arr_ty;
  __auto_type _ta253 = st;
  __auto_type _ta254 = "";
  fuel = _ta244;
  mode = _ta245;
  ts = _ta246;
  pos = _ta247;
  syms = _ta248;
  vtypes = _ta249;
  counter = _ta250;
  lhs_expr = _ta251;
  lhs_ty = _ta252;
  lhs_stmts = _ta253;
  aux_s = _ta254;
  goto _tco;
    _if255 = (ExprRes){0};
  }
    _if389 = _if255;
  } else {
  ExprRes _if388 = {0};
  if (dirt_str_eq(mname, "set")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_set(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa256 = (uint64_t)(fuel);
  uint64_t _sb257 = (uint64_t)(1ULL);
  __auto_type _ta258 = ((_sa256 < _sb257) ? (uint64_t)0 : (uint64_t)(_sa256 - _sb257));
  __auto_type _ta259 = 11ULL;
  __auto_type _ta260 = ts;
  __auto_type _ta261 = (ar).pos;
  __auto_type _ta262 = syms;
  __auto_type _ta263 = vtypes;
  __auto_type _ta264 = (ar).counter;
  __auto_type _ta265 = call;
  __auto_type _ta266 = lhs_ty;
  __auto_type _ta267 = st;
  __auto_type _ta268 = "";
  fuel = _ta258;
  mode = _ta259;
  ts = _ta260;
  pos = _ta261;
  syms = _ta262;
  vtypes = _ta263;
  counter = _ta264;
  lhs_expr = _ta265;
  lhs_ty = _ta266;
  lhs_stmts = _ta267;
  aux_s = _ta268;
  goto _tco;
    _if388 = (ExprRes){0};
  } else {
  ExprRes _if387 = {0};
  if (dirt_str_eq(mname, "insert")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_insert(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa269 = (uint64_t)(fuel);
  uint64_t _sb270 = (uint64_t)(1ULL);
  __auto_type _ta271 = ((_sa269 < _sb270) ? (uint64_t)0 : (uint64_t)(_sa269 - _sb270));
  __auto_type _ta272 = 11ULL;
  __auto_type _ta273 = ts;
  __auto_type _ta274 = (ar).pos;
  __auto_type _ta275 = syms;
  __auto_type _ta276 = vtypes;
  __auto_type _ta277 = (ar).counter;
  __auto_type _ta278 = call;
  __auto_type _ta279 = lhs_ty;
  __auto_type _ta280 = st;
  __auto_type _ta281 = "";
  fuel = _ta271;
  mode = _ta272;
  ts = _ta273;
  pos = _ta274;
  syms = _ta275;
  vtypes = _ta276;
  counter = _ta277;
  lhs_expr = _ta278;
  lhs_ty = _ta279;
  lhs_stmts = _ta280;
  aux_s = _ta281;
  goto _tco;
    _if387 = (ExprRes){0};
  } else {
  ExprRes _if386 = {0};
  if (dirt_str_eq(mname, "get_u64")) {
  ExprRes _if297 = {0};
  if ((dirt_str_eq(lhs_ty, "Array<String>") || dirt_str_eq(lhs_ty, "Map<String,String>"))) {
  ExprRes _st282 = {0};
  _st282.pos = (ar).pos;
  _st282.stmts = "";
  _st282.expr = "0";
  _st282.ty = "U64";
  _st282.counter = (ar).counter;
  _st282.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_u64 called on String collection '", lhs_ty), "'"), "use get_str");
    _if297 = _st282;
  } else {
  const char* _if283 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if283 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_u64(", lhs_expr), ", "), a0), ")");
  } else {
    _if283 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_u64(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if283;
  uint64_t _sa284 = (uint64_t)(fuel);
  uint64_t _sb285 = (uint64_t)(1ULL);
  __auto_type _ta286 = ((_sa284 < _sb285) ? (uint64_t)0 : (uint64_t)(_sa284 - _sb285));
  __auto_type _ta287 = 11ULL;
  __auto_type _ta288 = ts;
  __auto_type _ta289 = (ar).pos;
  __auto_type _ta290 = syms;
  __auto_type _ta291 = vtypes;
  __auto_type _ta292 = (ar).counter;
  __auto_type _ta293 = call;
  __auto_type _ta294 = "U64";
  __auto_type _ta295 = st;
  __auto_type _ta296 = "";
  fuel = _ta286;
  mode = _ta287;
  ts = _ta288;
  pos = _ta289;
  syms = _ta290;
  vtypes = _ta291;
  counter = _ta292;
  lhs_expr = _ta293;
  lhs_ty = _ta294;
  lhs_stmts = _ta295;
  aux_s = _ta296;
  goto _tco;
    _if297 = (ExprRes){0};
  }
    _if386 = _if297;
  } else {
  ExprRes _if385 = {0};
  if (dirt_str_eq(mname, "get_str")) {
  ExprRes _if313 = {0};
  if ((((dirt_str_eq(lhs_ty, "Array<U64>") || dirt_str_eq(lhs_ty, "Array<U32>")) || dirt_str_eq(lhs_ty, "Array<U8>")) || dirt_str_eq(lhs_ty, "Map<String,U64>"))) {
  ExprRes _st298 = {0};
  _st298.pos = (ar).pos;
  _st298.stmts = "";
  _st298.expr = "0";
  _st298.ty = "U64";
  _st298.counter = (ar).counter;
  _st298.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_str called on integer collection '", lhs_ty), "'"), "use get_u64");
    _if313 = _st298;
  } else {
  const char* _if299 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if299 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_str(", lhs_expr), ", "), a0), ")");
  } else {
    _if299 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if299;
  uint64_t _sa300 = (uint64_t)(fuel);
  uint64_t _sb301 = (uint64_t)(1ULL);
  __auto_type _ta302 = ((_sa300 < _sb301) ? (uint64_t)0 : (uint64_t)(_sa300 - _sb301));
  __auto_type _ta303 = 11ULL;
  __auto_type _ta304 = ts;
  __auto_type _ta305 = (ar).pos;
  __auto_type _ta306 = syms;
  __auto_type _ta307 = vtypes;
  __auto_type _ta308 = (ar).counter;
  __auto_type _ta309 = call;
  __auto_type _ta310 = "String";
  __auto_type _ta311 = st;
  __auto_type _ta312 = "";
  fuel = _ta302;
  mode = _ta303;
  ts = _ta304;
  pos = _ta305;
  syms = _ta306;
  vtypes = _ta307;
  counter = _ta308;
  lhs_expr = _ta309;
  lhs_ty = _ta310;
  lhs_stmts = _ta311;
  aux_s = _ta312;
  goto _tco;
    _if313 = (ExprRes){0};
  }
    _if385 = _if313;
  } else {
  ExprRes _if384 = {0};
  if ((((((((((dirt_str_eq(mname, "wrap_add") || dirt_str_eq(mname, "wrap_sub")) || dirt_str_eq(mname, "wrap_mul")) || dirt_str_eq(mname, "sat_add")) || dirt_str_eq(mname, "sat_sub")) || dirt_str_eq(mname, "bit_xor")) || dirt_str_eq(mname, "bit_and")) || dirt_str_eq(mname, "bit_or")) || dirt_str_eq(mname, "shl")) || dirt_str_eq(mname, "shr"))) {
  ExprRes _if382 = {0};
  if (fn_u__is_int_type(lhs_ty)) {
  const char* _if315 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if315 = "uint8_t";
  } else {
  const char* _if314 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if314 = "uint32_t";
  } else {
    _if314 = "uint64_t";
  }
    _if315 = _if314;
  }
  __auto_type cty = _if315;
  const char* _if317 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if317 = "UINT8_MAX";
  } else {
  const char* _if316 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if316 = "UINT32_MAX";
  } else {
    _if316 = "UINT64_MAX";
  }
    _if317 = _if316;
  }
  __auto_type max_lit = _if317;
  const char* _if319 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if319 = "7U";
  } else {
  const char* _if318 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if318 = "31U";
  } else {
    _if318 = "63U";
  }
    _if319 = _if318;
  }
  __auto_type smask = _if319;
  ExprRes _if380 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " < "), vb), ") ? ("), cty), ")0 : ("), cty), ")("), va), " - "), vb), "))");
  uint64_t _sa320 = (uint64_t)(fuel);
  uint64_t _sb321 = (uint64_t)(1ULL);
  __auto_type _ta322 = ((_sa320 < _sb321) ? (uint64_t)0 : (uint64_t)(_sa320 - _sb321));
  __auto_type _ta323 = 11ULL;
  __auto_type _ta324 = ts;
  __auto_type _ta325 = (ar).pos;
  __auto_type _ta326 = syms;
  __auto_type _ta327 = vtypes;
  __auto_type _ta328 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta329 = call;
  __auto_type _ta330 = lhs_ty;
  __auto_type _ta331 = dirt_str_concat(st, mat);
  __auto_type _ta332 = "";
  fuel = _ta322;
  mode = _ta323;
  ts = _ta324;
  pos = _ta325;
  syms = _ta326;
  vtypes = _ta327;
  counter = _ta328;
  lhs_expr = _ta329;
  lhs_ty = _ta330;
  lhs_stmts = _ta331;
  aux_s = _ta332;
  goto _tco;
    _if380 = (ExprRes){0};
  } else {
  ExprRes _if379 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " > ("), cty), ")("), max_lit), " - "), vb), ")) ? ("), cty), ")"), max_lit), " : ("), cty), ")("), va), " + "), vb), "))");
  uint64_t _sa333 = (uint64_t)(fuel);
  uint64_t _sb334 = (uint64_t)(1ULL);
  __auto_type _ta335 = ((_sa333 < _sb334) ? (uint64_t)0 : (uint64_t)(_sa333 - _sb334));
  __auto_type _ta336 = 11ULL;
  __auto_type _ta337 = ts;
  __auto_type _ta338 = (ar).pos;
  __auto_type _ta339 = syms;
  __auto_type _ta340 = vtypes;
  __auto_type _ta341 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta342 = call;
  __auto_type _ta343 = lhs_ty;
  __auto_type _ta344 = dirt_str_concat(st, mat);
  __auto_type _ta345 = "";
  fuel = _ta335;
  mode = _ta336;
  ts = _ta337;
  pos = _ta338;
  syms = _ta339;
  vtypes = _ta340;
  counter = _ta341;
  lhs_expr = _ta342;
  lhs_ty = _ta343;
  lhs_stmts = _ta344;
  aux_s = _ta345;
  goto _tco;
    _if379 = (ExprRes){0};
  } else {
  ExprRes _if378 = {0};
  if ((dirt_str_eq(mname, "shl") || dirt_str_eq(mname, "shr"))) {
  const char* _if346 = {0};
  if (dirt_str_eq(mname, "shl")) {
    _if346 = "<<";
  } else {
    _if346 = ">>";
  }
  __auto_type op = _if346;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " (("), a0), ") & "), smask), ")))");
  uint64_t _sa347 = (uint64_t)(fuel);
  uint64_t _sb348 = (uint64_t)(1ULL);
  __auto_type _ta349 = ((_sa347 < _sb348) ? (uint64_t)0 : (uint64_t)(_sa347 - _sb348));
  __auto_type _ta350 = 11ULL;
  __auto_type _ta351 = ts;
  __auto_type _ta352 = (ar).pos;
  __auto_type _ta353 = syms;
  __auto_type _ta354 = vtypes;
  __auto_type _ta355 = (ar).counter;
  __auto_type _ta356 = call;
  __auto_type _ta357 = lhs_ty;
  __auto_type _ta358 = st;
  __auto_type _ta359 = "";
  fuel = _ta349;
  mode = _ta350;
  ts = _ta351;
  pos = _ta352;
  syms = _ta353;
  vtypes = _ta354;
  counter = _ta355;
  lhs_expr = _ta356;
  lhs_ty = _ta357;
  lhs_stmts = _ta358;
  aux_s = _ta359;
  goto _tco;
    _if378 = (ExprRes){0};
  } else {
  const char* _if364 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
    _if364 = "+";
  } else {
  const char* _if363 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
    _if363 = "-";
  } else {
  const char* _if362 = {0};
  if (dirt_str_eq(mname, "wrap_mul")) {
    _if362 = "*";
  } else {
  const char* _if361 = {0};
  if (dirt_str_eq(mname, "bit_xor")) {
    _if361 = "^";
  } else {
  const char* _if360 = {0};
  if (dirt_str_eq(mname, "bit_and")) {
    _if360 = "&";
  } else {
    _if360 = "|";
  }
    _if361 = _if360;
  }
    _if362 = _if361;
  }
    _if363 = _if362;
  }
    _if364 = _if363;
  }
  __auto_type op = _if364;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " ("), cty), ")("), a0), ")))");
  uint64_t _sa365 = (uint64_t)(fuel);
  uint64_t _sb366 = (uint64_t)(1ULL);
  __auto_type _ta367 = ((_sa365 < _sb366) ? (uint64_t)0 : (uint64_t)(_sa365 - _sb366));
  __auto_type _ta368 = 11ULL;
  __auto_type _ta369 = ts;
  __auto_type _ta370 = (ar).pos;
  __auto_type _ta371 = syms;
  __auto_type _ta372 = vtypes;
  __auto_type _ta373 = (ar).counter;
  __auto_type _ta374 = call;
  __auto_type _ta375 = lhs_ty;
  __auto_type _ta376 = st;
  __auto_type _ta377 = "";
  fuel = _ta367;
  mode = _ta368;
  ts = _ta369;
  pos = _ta370;
  syms = _ta371;
  vtypes = _ta372;
  counter = _ta373;
  lhs_expr = _ta374;
  lhs_ty = _ta375;
  lhs_stmts = _ta376;
  aux_s = _ta377;
  goto _tco;
    _if378 = (ExprRes){0};
  }
    _if379 = _if378;
  }
    _if380 = _if379;
  }
    _if382 = _if380;
  } else {
  ExprRes _st381 = {0};
  _st381.pos = (ar).pos;
  _st381.stmts = "";
  _st381.expr = "0";
  _st381.ty = "U64";
  _st381.counter = (ar).counter;
  _st381.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("integer method '", mname), "' requires integer receiver, got '"), lhs_ty), "'"), "");
    _if382 = _st381;
  }
    _if384 = _if382;
  } else {
  ExprRes _st383 = {0};
  _st383.pos = (ar).pos;
  _st383.stmts = "";
  _st383.expr = "0";
  _st383.ty = "U64";
  _st383.counter = (ar).counter;
  _st383.err = fn_u__fmt_diag("UnknownMethod", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("unknown method '", mname), "' on '"), lhs_ty), "'"), "");
    _if384 = _st383;
  }
    _if385 = _if384;
  }
    _if386 = _if385;
  }
    _if387 = _if386;
  }
    _if388 = _if387;
  }
    _if389 = _if388;
  }
    _if390 = _if389;
  }
    _if391 = _if390;
  }
    _if392 = _if391;
  }
    _if393 = _if392;
  }
    _if394 = _if393;
  }
    _if395 = _if394;
  }
    _if396 = _if395;
  }
    _if397 = _if396;
  }
    _if398 = _if397;
  }
    _if399 = _if398;
  }
    _if400 = _if399;
  }
    _if401 = _if400;
  }
    _if415 = _if401;
  } else {
  __auto_type key = dirt_str_concat(dirt_str_concat(lhs_ty, "."), mname);
  __auto_type fty = dirt_map_get_str((syms).struct_fields, key);
  __auto_type fexpr = dirt_str_concat(dirt_str_concat(dirt_str_concat("(", lhs_expr), ")."), mname);
  uint64_t _sa402 = (uint64_t)(fuel);
  uint64_t _sb403 = (uint64_t)(1ULL);
  __auto_type _ta404 = ((_sa402 < _sb403) ? (uint64_t)0 : (uint64_t)(_sa402 - _sb403));
  __auto_type _ta405 = 11ULL;
  __auto_type _ta406 = ts;
  __auto_type _ta407 = p_after_m;
  __auto_type _ta408 = syms;
  __auto_type _ta409 = vtypes;
  __auto_type _ta410 = counter;
  __auto_type _ta411 = fexpr;
  __auto_type _ta412 = fty;
  __auto_type _ta413 = lhs_stmts;
  __auto_type _ta414 = "";
  fuel = _ta404;
  mode = _ta405;
  ts = _ta406;
  pos = _ta407;
  syms = _ta408;
  vtypes = _ta409;
  counter = _ta410;
  lhs_expr = _ta411;
  lhs_ty = _ta412;
  lhs_stmts = _ta413;
  aux_s = _ta414;
  goto _tco;
    _if415 = (ExprRes){0};
  }
    _if437 = _if415;
  } else {
  ExprRes _if436 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 28ULL)) {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _if434 = {0};
  if ((dirt_str_starts_with(lhs_ty, "Result<") == false)) {
  ExprRes _st416 = {0};
  _st416.pos = pos;
  _st416.stmts = "";
  _st416.expr = "0";
  _st416.ty = "U64";
  _st416.counter = counter;
  _st416.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("'?' requires Result<T, E>, got '", lhs_ty), "'"), "");
    _if434 = _st416;
  } else {
  ExprRes _if433 = {0};
  if ((dirt_str_starts_with(cur_ret, "Result<") == false)) {
  ExprRes _st417 = {0};
  _st417.pos = pos;
  _st417.stmts = "";
  _st417.expr = "0";
  _st417.ty = "U64";
  _st417.counter = counter;
  _st417.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("'?' requires enclosing fn to return Result<..., E>, got '", cur_ret), "'"), "");
    _if433 = _st417;
  } else {
  ExprRes _if432 = {0};
  if ((!dirt_str_eq(fn_u__res_err_ty(lhs_ty), fn_u__res_err_ty(cur_ret)))) {
  ExprRes _st418 = {0};
  _st418.pos = pos;
  _st418.stmts = "";
  _st418.expr = "0";
  _st418.ty = "U64";
  _st418.counter = counter;
  _st418.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("'?' error type '", fn_u__res_err_ty(lhs_ty)), "' does not match fn error type '"), fn_u__res_err_ty(cur_ret)), "'"), "");
    _if432 = _st418;
  } else {
  __auto_type tv = dirt_str_concat("_try", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type ev = dirt_str_concat("_terr", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type unw = dirt_map_get_str(vtypes, "$prov_unwind");
  __auto_type ok_ty = fn_u__res_ok_ty(lhs_ty);
  __auto_type try_st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, "  __auto_type "), tv), " = "), lhs_expr), ";\n"), "  if (!"), tv), ".is_ok) {\n"), unw), "    "), fn_u__c_type_of(cur_ret)), " "), ev), " = {0};\n"), "    "), ev), ".is_ok = false;\n"), "    "), ev), ".data.err = "), tv), ".data.err;\n"), "    return "), ev), ";\n  }\n");
  uint64_t _sa419 = (uint64_t)(fuel);
  uint64_t _sb420 = (uint64_t)(1ULL);
  __auto_type _ta421 = ((_sa419 < _sb420) ? (uint64_t)0 : (uint64_t)(_sa419 - _sb420));
  __auto_type _ta422 = 11ULL;
  __auto_type _ta423 = ts;
  __auto_type _ta424 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta425 = syms;
  __auto_type _ta426 = vtypes;
  __auto_type _ta427 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta428 = dirt_str_concat(tv, ".data.ok");
  __auto_type _ta429 = ok_ty;
  __auto_type _ta430 = try_st;
  __auto_type _ta431 = "";
  fuel = _ta421;
  mode = _ta422;
  ts = _ta423;
  pos = _ta424;
  syms = _ta425;
  vtypes = _ta426;
  counter = _ta427;
  lhs_expr = _ta428;
  lhs_ty = _ta429;
  lhs_stmts = _ta430;
  aux_s = _ta431;
  goto _tco;
    _if432 = (ExprRes){0};
  }
    _if433 = _if432;
  }
    _if434 = _if433;
  }
    _if436 = _if434;
  } else {
  ExprRes _st435 = {0};
  _st435.pos = pos;
  _st435.stmts = lhs_stmts;
  _st435.expr = lhs_expr;
  _st435.ty = lhs_ty;
  _st435.counter = counter;
  _st435.err = "";
    _if436 = _st435;
  }
    _if437 = _if436;
  }
    _if811 = _if437;
  } else {
  ExprRes _if810 = {0};
  if ((mode == 12ULL)) {
  ExprRes _if450 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st438 = {0};
  _st438.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st438.stmts = lhs_stmts;
  _st438.expr = lhs_expr;
  _st438.ty = lhs_ty;
  _st438.counter = counter;
  _st438.err = "";
    _if450 = _st438;
  } else {
  __auto_type ntv = dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(ntv);
  uint64_t _sa439 = (uint64_t)(fuel);
  uint64_t _sb440 = (uint64_t)(1ULL);
  __auto_type r0 = fn_u__emit_expr(((_sa439 < _sb440) ? (uint64_t)0 : (uint64_t)(_sa439 - _sb440)), 1ULL, ts, pos, syms, ntv, counter, "", "", "", "");
  ExprRes _if449 = {0};
  if ((!dirt_str_eq((r0).err, ""))) {
    _if449 = r0;
  } else {
  uint64_t _if441 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r0).pos) == 10ULL)) {
    _if441 = ((uint64_t)((uint64_t)((r0).pos) + (uint64_t)(1ULL)));
  } else {
    _if441 = (r0).pos;
  }
  __auto_type p1 = _if441;
  ExprRes _if448 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 5ULL)) {
  ExprRes _st442 = {0};
  _st442.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st442.stmts = (r0).stmts;
  _st442.expr = (r0).expr;
  _st442.ty = "";
  _st442.counter = (r0).counter;
  _st442.err = "";
    _if448 = _st442;
  } else {
  uint64_t _sa443 = (uint64_t)(fuel);
  uint64_t _sb444 = (uint64_t)(1ULL);
  __auto_type r1 = fn_u__emit_expr(((_sa443 < _sb444) ? (uint64_t)0 : (uint64_t)(_sa443 - _sb444)), 1ULL, ts, p1, syms, ntv, (r0).counter, "", "", "", "");
  ExprRes _if447 = {0};
  if ((!dirt_str_eq((r1).err, ""))) {
    _if447 = r1;
  } else {
  uint64_t _if445 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r1).pos) == 10ULL)) {
    _if445 = ((uint64_t)((uint64_t)((r1).pos) + (uint64_t)(1ULL)));
  } else {
    _if445 = (r1).pos;
  }
  __auto_type p2 = _if445;
  ExprRes _st446 = {0};
  _st446.pos = ((uint64_t)((uint64_t)(p2) + (uint64_t)(1ULL)));
  _st446.stmts = dirt_str_concat((r0).stmts, (r1).stmts);
  _st446.expr = (r0).expr;
  _st446.ty = (r1).expr;
  _st446.counter = (r1).counter;
  _st446.err = "";
    _if447 = _st446;
  }
    _if448 = _if447;
  }
    _if449 = _if448;
  }
    _if450 = _if449;
  }
    _if810 = _if450;
  } else {
  ExprRes _if809 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if470 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st451 = {0};
  _st451.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st451.stmts = lhs_stmts;
  _st451.expr = lhs_expr;
  _st451.ty = "";
  _st451.counter = counter;
  _st451.err = "";
    _if470 = _st451;
  } else {
  uint64_t _sa452 = (uint64_t)(fuel);
  uint64_t _sb453 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa452 < _sb453) ? (uint64_t)0 : (uint64_t)(_sa452 - _sb453)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if469 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if469 = ar;
  } else {
  const char* _if454 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if454 = "";
  } else {
    _if454 = ", ";
  }
  __auto_type sep = _if454;
  __auto_type next_csv = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  uint64_t _if455 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if455 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if455 = (ar).pos;
  }
  __auto_type p1 = _if455;
  uint64_t _sa456 = (uint64_t)(fuel);
  uint64_t _sb457 = (uint64_t)(1ULL);
  __auto_type _ta458 = ((_sa456 < _sb457) ? (uint64_t)0 : (uint64_t)(_sa456 - _sb457));
  __auto_type _ta459 = 13ULL;
  __auto_type _ta460 = ts;
  __auto_type _ta461 = p1;
  __auto_type _ta462 = syms;
  __auto_type _ta463 = vtypes;
  __auto_type _ta464 = (ar).counter;
  __auto_type _ta465 = next_csv;
  __auto_type _ta466 = "";
  __auto_type _ta467 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta468 = "";
  fuel = _ta458;
  mode = _ta459;
  ts = _ta460;
  pos = _ta461;
  syms = _ta462;
  vtypes = _ta463;
  counter = _ta464;
  lhs_expr = _ta465;
  lhs_ty = _ta466;
  lhs_stmts = _ta467;
  aux_s = _ta468;
  goto _tco;
    _if469 = (ExprRes){0};
  }
    _if470 = _if469;
  }
    _if809 = _if470;
  } else {
  ExprRes _if808 = {0};
  if ((mode == 16ULL)) {
  ExprRes _if490 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st471 = {0};
  _st471.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st471.stmts = dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, lhs_expr), lhs_ty), "  goto _tco;\n");
  _st471.expr = "";
  _st471.ty = "";
  _st471.counter = counter;
  _st471.err = "";
    _if490 = _st471;
  } else {
  uint64_t _sa472 = (uint64_t)(fuel);
  uint64_t _sb473 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa472 < _sb473) ? (uint64_t)0 : (uint64_t)(_sa472 - _sb473)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if489 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if489 = ar;
  } else {
  __auto_type end_c = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  __auto_type pname = dirt_str_slice(aux_s, 0ULL, end_c);
  const char* _if474 = {0};
  if ((end_c < dirt_str_len(aux_s))) {
    _if474 = dirt_str_slice(aux_s, ((uint64_t)((uint64_t)(end_c) + (uint64_t)(1ULL))), dirt_str_len(aux_s));
  } else {
    _if474 = "";
  }
  __auto_type rest_p = _if474;
  __auto_type tv = dirt_str_concat("_ta", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type ntemps = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_expr, "  __auto_type "), tv), " = "), (ar).expr), ";\n");
  __auto_type nasgns = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_ty, "  "), pname), " = "), tv), ";\n");
  uint64_t _if475 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if475 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if475 = (ar).pos;
  }
  __auto_type p1 = _if475;
  uint64_t _sa476 = (uint64_t)(fuel);
  uint64_t _sb477 = (uint64_t)(1ULL);
  __auto_type _ta478 = ((_sa476 < _sb477) ? (uint64_t)0 : (uint64_t)(_sa476 - _sb477));
  __auto_type _ta479 = 16ULL;
  __auto_type _ta480 = ts;
  __auto_type _ta481 = p1;
  __auto_type _ta482 = syms;
  __auto_type _ta483 = vtypes;
  __auto_type _ta484 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta485 = ntemps;
  __auto_type _ta486 = nasgns;
  __auto_type _ta487 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta488 = rest_p;
  fuel = _ta478;
  mode = _ta479;
  ts = _ta480;
  pos = _ta481;
  syms = _ta482;
  vtypes = _ta483;
  counter = _ta484;
  lhs_expr = _ta485;
  lhs_ty = _ta486;
  lhs_stmts = _ta487;
  aux_s = _ta488;
  goto _tco;
    _if489 = (ExprRes){0};
  }
    _if490 = _if489;
  }
    _if808 = _if490;
  } else {
  ExprRes _if807 = {0};
  if ((mode == 14ULL)) {
  ExprRes _if524 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st491 = {0};
  _st491.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st491.stmts = lhs_stmts;
  _st491.expr = lhs_expr;
  _st491.ty = "";
  _st491.counter = counter;
  _st491.err = "";
    _if524 = _st491;
  } else {
  __auto_type fname = dirt_array_get_str((ts).texts, pos);
  __auto_type p_after_f = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  ExprRes _if523 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 11ULL)) {
  uint64_t _sa492 = (uint64_t)(fuel);
  uint64_t _sb493 = (uint64_t)(1ULL);
  __auto_type fv = fn_u__emit_expr(((_sa492 < _sb493) ? (uint64_t)0 : (uint64_t)(_sa492 - _sb493)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if508 = {0};
  if ((!dirt_str_eq((fv).err, ""))) {
    _if508 = fv;
  } else {
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), (fv).expr), ";\n");
  uint64_t _if494 = {0};
  if ((dirt_array_get_u64((ts).kinds, (fv).pos) == 10ULL)) {
    _if494 = ((uint64_t)((uint64_t)((fv).pos) + (uint64_t)(1ULL)));
  } else {
    _if494 = (fv).pos;
  }
  __auto_type p1 = _if494;
  uint64_t _sa495 = (uint64_t)(fuel);
  uint64_t _sb496 = (uint64_t)(1ULL);
  __auto_type _ta497 = ((_sa495 < _sb496) ? (uint64_t)0 : (uint64_t)(_sa495 - _sb496));
  __auto_type _ta498 = 14ULL;
  __auto_type _ta499 = ts;
  __auto_type _ta500 = p1;
  __auto_type _ta501 = syms;
  __auto_type _ta502 = vtypes;
  __auto_type _ta503 = (fv).counter;
  __auto_type _ta504 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta505 = "";
  __auto_type _ta506 = dirt_str_concat(lhs_stmts, (fv).stmts);
  __auto_type _ta507 = aux_s;
  fuel = _ta497;
  mode = _ta498;
  ts = _ta499;
  pos = _ta500;
  syms = _ta501;
  vtypes = _ta502;
  counter = _ta503;
  lhs_expr = _ta504;
  lhs_ty = _ta505;
  lhs_stmts = _ta506;
  aux_s = _ta507;
  goto _tco;
    _if508 = (ExprRes){0};
  }
    _if523 = _if508;
  } else {
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), fname), ";\n");
  uint64_t _if509 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 10ULL)) {
    _if509 = ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL)));
  } else {
    _if509 = p_after_f;
  }
  __auto_type p1 = _if509;
  uint64_t _sa510 = (uint64_t)(fuel);
  uint64_t _sb511 = (uint64_t)(1ULL);
  __auto_type _ta512 = ((_sa510 < _sb511) ? (uint64_t)0 : (uint64_t)(_sa510 - _sb511));
  __auto_type _ta513 = 14ULL;
  __auto_type _ta514 = ts;
  __auto_type _ta515 = p1;
  __auto_type _ta516 = syms;
  __auto_type _ta517 = vtypes;
  __auto_type _ta518 = counter;
  __auto_type _ta519 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta520 = "";
  __auto_type _ta521 = lhs_stmts;
  __auto_type _ta522 = aux_s;
  fuel = _ta512;
  mode = _ta513;
  ts = _ta514;
  pos = _ta515;
  syms = _ta516;
  vtypes = _ta517;
  counter = _ta518;
  lhs_expr = _ta519;
  lhs_ty = _ta520;
  lhs_stmts = _ta521;
  aux_s = _ta522;
  goto _tco;
    _if523 = (ExprRes){0};
  }
    _if524 = _if523;
  }
    _if807 = _if524;
  } else {
  ExprRes _if806 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if665 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st525 = {0};
  _st525.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st525.stmts = lhs_stmts;
  _st525.expr = lhs_expr;
  _st525.ty = lhs_ty;
  _st525.counter = counter;
  _st525.err = "";
    _if665 = _st525;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  __auto_type pk = dirt_array_get_u64((ts).kinds, pos);
  __auto_type is_first = dirt_str_eq(lhs_stmts, "");
  const char* _if526 = {0};
  if (is_first) {
    _if526 = "if";
  } else {
    _if526 = "else if";
  }
  __auto_type pfx = _if526;
  ExprRes _if664 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  uint64_t _sa527 = (uint64_t)(fuel);
  uint64_t _sb528 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa527 < _sb528) ? (uint64_t)0 : (uint64_t)(_sa527 - _sb528)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if545 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if545 = br;
  } else {
  const char* _if529 = {0};
  if (is_first) {
    _if529 = "  {\n";
  } else {
    _if529 = "  else {\n";
  }
  __auto_type hdr = _if529;
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(hdr, (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if530 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if530 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if530 = (br).pos;
  }
  __auto_type p1 = _if530;
  const char* _if531 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if531 = (br).ty;
  } else {
    _if531 = lhs_ty;
  }
  __auto_type rty = _if531;
  uint64_t _sa532 = (uint64_t)(fuel);
  uint64_t _sb533 = (uint64_t)(1ULL);
  __auto_type _ta534 = ((_sa532 < _sb533) ? (uint64_t)0 : (uint64_t)(_sa532 - _sb533));
  __auto_type _ta535 = 15ULL;
  __auto_type _ta536 = ts;
  __auto_type _ta537 = p1;
  __auto_type _ta538 = syms;
  __auto_type _ta539 = vtypes;
  __auto_type _ta540 = (br).counter;
  __auto_type _ta541 = lhs_expr;
  __auto_type _ta542 = rty;
  __auto_type _ta543 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta544 = aux_s;
  fuel = _ta534;
  mode = _ta535;
  ts = _ta536;
  pos = _ta537;
  syms = _ta538;
  vtypes = _ta539;
  counter = _ta540;
  lhs_expr = _ta541;
  lhs_ty = _ta542;
  lhs_stmts = _ta543;
  aux_s = _ta544;
  goto _tco;
    _if545 = (ExprRes){0};
  }
    _if664 = _if545;
  } else {
  ExprRes _if663 = {0};
  if ((pk == 2ULL)) {
  __auto_type nval = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(p_tok)));
  uint64_t _sa546 = (uint64_t)(fuel);
  uint64_t _sb547 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa546 < _sb547) ? (uint64_t)0 : (uint64_t)(_sa546 - _sb547)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if563 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if563 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), " == "), nval), "ULL) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if548 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if548 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if548 = (br).pos;
  }
  __auto_type p1 = _if548;
  const char* _if549 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if549 = (br).ty;
  } else {
    _if549 = lhs_ty;
  }
  __auto_type rty = _if549;
  uint64_t _sa550 = (uint64_t)(fuel);
  uint64_t _sb551 = (uint64_t)(1ULL);
  __auto_type _ta552 = ((_sa550 < _sb551) ? (uint64_t)0 : (uint64_t)(_sa550 - _sb551));
  __auto_type _ta553 = 15ULL;
  __auto_type _ta554 = ts;
  __auto_type _ta555 = p1;
  __auto_type _ta556 = syms;
  __auto_type _ta557 = vtypes;
  __auto_type _ta558 = (br).counter;
  __auto_type _ta559 = lhs_expr;
  __auto_type _ta560 = rty;
  __auto_type _ta561 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta562 = aux_s;
  fuel = _ta552;
  mode = _ta553;
  ts = _ta554;
  pos = _ta555;
  syms = _ta556;
  vtypes = _ta557;
  counter = _ta558;
  lhs_expr = _ta559;
  lhs_ty = _ta560;
  lhs_stmts = _ta561;
  aux_s = _ta562;
  goto _tco;
    _if563 = (ExprRes){0};
  }
    _if663 = _if563;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type scr_ty = dirt_map_get_str(vtypes, "$scr_ty");
  ExprRes _if662 = {0};
  if (((dirt_str_eq(p_tok, "Option") && dirt_str_eq(vname, "Some")) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 4ULL))) {
  __auto_type bname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))));
  __auto_type ity = fn_u__opt_inner(scr_ty);
  __auto_type avt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(ity));
  dirt_rc_retain(avt0);
  DirtMap* _if564 = {0};
  if (fn_u__is_copy_type(ity)) {
    _if564 = dirt_map_insert(avt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if564 = avt0;
  }
  __auto_type avt = _if564;
  dirt_rc_retain(avt);
  uint64_t _sa565 = (uint64_t)(fuel);
  uint64_t _sb566 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa565 < _sb566) ? (uint64_t)0 : (uint64_t)(_sa565 - _sb566)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(7ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if582 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if582 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".is_some) {\n    __auto_type "), bname), " = "), lhs_expr), ".val;\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if567 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if567 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if567 = (br).pos;
  }
  __auto_type p1 = _if567;
  const char* _if568 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if568 = (br).ty;
  } else {
    _if568 = lhs_ty;
  }
  __auto_type rty = _if568;
  uint64_t _sa569 = (uint64_t)(fuel);
  uint64_t _sb570 = (uint64_t)(1ULL);
  __auto_type _ta571 = ((_sa569 < _sb570) ? (uint64_t)0 : (uint64_t)(_sa569 - _sb570));
  __auto_type _ta572 = 15ULL;
  __auto_type _ta573 = ts;
  __auto_type _ta574 = p1;
  __auto_type _ta575 = syms;
  __auto_type _ta576 = vtypes;
  __auto_type _ta577 = (br).counter;
  __auto_type _ta578 = lhs_expr;
  __auto_type _ta579 = rty;
  __auto_type _ta580 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta581 = aux_s;
  fuel = _ta571;
  mode = _ta572;
  ts = _ta573;
  pos = _ta574;
  syms = _ta575;
  vtypes = _ta576;
  counter = _ta577;
  lhs_expr = _ta578;
  lhs_ty = _ta579;
  lhs_stmts = _ta580;
  aux_s = _ta581;
  goto _tco;
    _if582 = (ExprRes){0};
  }
    _if662 = _if582;
  } else {
  ExprRes _if661 = {0};
  if ((dirt_str_eq(p_tok, "Option") && dirt_str_eq(vname, "None"))) {
  uint64_t _sa583 = (uint64_t)(fuel);
  uint64_t _sb584 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa583 < _sb584) ? (uint64_t)0 : (uint64_t)(_sa583 - _sb584)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if600 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if600 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " (!"), lhs_expr), ".is_some) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if585 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if585 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if585 = (br).pos;
  }
  __auto_type p1 = _if585;
  const char* _if586 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if586 = (br).ty;
  } else {
    _if586 = lhs_ty;
  }
  __auto_type rty = _if586;
  uint64_t _sa587 = (uint64_t)(fuel);
  uint64_t _sb588 = (uint64_t)(1ULL);
  __auto_type _ta589 = ((_sa587 < _sb588) ? (uint64_t)0 : (uint64_t)(_sa587 - _sb588));
  __auto_type _ta590 = 15ULL;
  __auto_type _ta591 = ts;
  __auto_type _ta592 = p1;
  __auto_type _ta593 = syms;
  __auto_type _ta594 = vtypes;
  __auto_type _ta595 = (br).counter;
  __auto_type _ta596 = lhs_expr;
  __auto_type _ta597 = rty;
  __auto_type _ta598 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta599 = aux_s;
  fuel = _ta589;
  mode = _ta590;
  ts = _ta591;
  pos = _ta592;
  syms = _ta593;
  vtypes = _ta594;
  counter = _ta595;
  lhs_expr = _ta596;
  lhs_ty = _ta597;
  lhs_stmts = _ta598;
  aux_s = _ta599;
  goto _tco;
    _if600 = (ExprRes){0};
  }
    _if661 = _if600;
  } else {
  ExprRes _if660 = {0};
  if (((dirt_str_eq(p_tok, "Result") && ((dirt_str_eq(vname, "Ok") || dirt_str_eq(vname, "Err")))) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 4ULL))) {
  __auto_type bname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))));
  __auto_type is_ok_arm = dirt_str_eq(vname, "Ok");
  const char* _if601 = {0};
  if (is_ok_arm) {
    _if601 = fn_u__res_ok_ty(scr_ty);
  } else {
    _if601 = fn_u__res_err_ty(scr_ty);
  }
  __auto_type ity = _if601;
  __auto_type avt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(ity));
  dirt_rc_retain(avt0);
  DirtMap* _if602 = {0};
  if (fn_u__is_copy_type(ity)) {
    _if602 = dirt_map_insert(avt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if602 = avt0;
  }
  __auto_type avt = _if602;
  dirt_rc_retain(avt);
  uint64_t _sa603 = (uint64_t)(fuel);
  uint64_t _sb604 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa603 < _sb604) ? (uint64_t)0 : (uint64_t)(_sa603 - _sb604)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(7ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if622 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if622 = br;
  } else {
  const char* _if605 = {0};
  if (is_ok_arm) {
    _if605 = dirt_str_concat(lhs_expr, ".is_ok");
  } else {
    _if605 = dirt_str_concat(dirt_str_concat("!", lhs_expr), ".is_ok");
  }
  __auto_type cond = _if605;
  const char* _if606 = {0};
  if (is_ok_arm) {
    _if606 = ".data.ok";
  } else {
    _if606 = ".data.err";
  }
  __auto_type fld = _if606;
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), cond), ") {\n    __auto_type "), bname), " = "), lhs_expr), fld), ";\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if607 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if607 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if607 = (br).pos;
  }
  __auto_type p1 = _if607;
  const char* _if608 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if608 = (br).ty;
  } else {
    _if608 = lhs_ty;
  }
  __auto_type rty = _if608;
  uint64_t _sa609 = (uint64_t)(fuel);
  uint64_t _sb610 = (uint64_t)(1ULL);
  __auto_type _ta611 = ((_sa609 < _sb610) ? (uint64_t)0 : (uint64_t)(_sa609 - _sb610));
  __auto_type _ta612 = 15ULL;
  __auto_type _ta613 = ts;
  __auto_type _ta614 = p1;
  __auto_type _ta615 = syms;
  __auto_type _ta616 = vtypes;
  __auto_type _ta617 = (br).counter;
  __auto_type _ta618 = lhs_expr;
  __auto_type _ta619 = rty;
  __auto_type _ta620 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta621 = aux_s;
  fuel = _ta611;
  mode = _ta612;
  ts = _ta613;
  pos = _ta614;
  syms = _ta615;
  vtypes = _ta616;
  counter = _ta617;
  lhs_expr = _ta618;
  lhs_ty = _ta619;
  lhs_stmts = _ta620;
  aux_s = _ta621;
  goto _tco;
    _if622 = (ExprRes){0};
  }
    _if660 = _if622;
  } else {
  ExprRes _if659 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 6ULL)) {
  __auto_type pr = fn_u__parse_pat_fields(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), dirt_str_concat(dirt_str_concat(p_tok, "::"), vname), lhs_expr, vname, syms, vtypes, "");
  uint64_t _sa623 = (uint64_t)(fuel);
  uint64_t _sb624 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa623 < _sb624) ? (uint64_t)0 : (uint64_t)(_sa623 - _sb624)), 1ULL, ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, counter, "", "", "", "");
  ExprRes _if640 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if640 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (pr).stmts), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if625 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if625 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if625 = (br).pos;
  }
  __auto_type p1 = _if625;
  const char* _if626 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if626 = (br).ty;
  } else {
    _if626 = lhs_ty;
  }
  __auto_type rty = _if626;
  uint64_t _sa627 = (uint64_t)(fuel);
  uint64_t _sb628 = (uint64_t)(1ULL);
  __auto_type _ta629 = ((_sa627 < _sb628) ? (uint64_t)0 : (uint64_t)(_sa627 - _sb628));
  __auto_type _ta630 = 15ULL;
  __auto_type _ta631 = ts;
  __auto_type _ta632 = p1;
  __auto_type _ta633 = syms;
  __auto_type _ta634 = vtypes;
  __auto_type _ta635 = (br).counter;
  __auto_type _ta636 = lhs_expr;
  __auto_type _ta637 = rty;
  __auto_type _ta638 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta639 = aux_s;
  fuel = _ta629;
  mode = _ta630;
  ts = _ta631;
  pos = _ta632;
  syms = _ta633;
  vtypes = _ta634;
  counter = _ta635;
  lhs_expr = _ta636;
  lhs_ty = _ta637;
  lhs_stmts = _ta638;
  aux_s = _ta639;
  goto _tco;
    _if640 = (ExprRes){0};
  }
    _if659 = _if640;
  } else {
  uint64_t _sa641 = (uint64_t)(fuel);
  uint64_t _sb642 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa641 < _sb642) ? (uint64_t)0 : (uint64_t)(_sa641 - _sb642)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if658 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if658 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if643 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if643 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if643 = (br).pos;
  }
  __auto_type p1 = _if643;
  const char* _if644 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if644 = (br).ty;
  } else {
    _if644 = lhs_ty;
  }
  __auto_type rty = _if644;
  uint64_t _sa645 = (uint64_t)(fuel);
  uint64_t _sb646 = (uint64_t)(1ULL);
  __auto_type _ta647 = ((_sa645 < _sb646) ? (uint64_t)0 : (uint64_t)(_sa645 - _sb646));
  __auto_type _ta648 = 15ULL;
  __auto_type _ta649 = ts;
  __auto_type _ta650 = p1;
  __auto_type _ta651 = syms;
  __auto_type _ta652 = vtypes;
  __auto_type _ta653 = (br).counter;
  __auto_type _ta654 = lhs_expr;
  __auto_type _ta655 = rty;
  __auto_type _ta656 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta657 = aux_s;
  fuel = _ta647;
  mode = _ta648;
  ts = _ta649;
  pos = _ta650;
  syms = _ta651;
  vtypes = _ta652;
  counter = _ta653;
  lhs_expr = _ta654;
  lhs_ty = _ta655;
  lhs_stmts = _ta656;
  aux_s = _ta657;
  goto _tco;
    _if658 = (ExprRes){0};
  }
    _if659 = _if658;
  }
    _if660 = _if659;
  }
    _if661 = _if660;
  }
    _if662 = _if661;
  }
    _if663 = _if662;
  }
    _if664 = _if663;
  }
    _if665 = _if664;
  }
    _if806 = _if665;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if805 = {0};
  if ((k == 2ULL)) {
  __auto_type canon = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  ExprRes _st666 = {0};
  _st666.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st666.stmts = "";
  _st666.expr = dirt_str_concat(canon, "ULL");
  _st666.ty = "U64";
  _st666.counter = counter;
  _st666.err = "";
    _if805 = _st666;
  } else {
  ExprRes _if804 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st667 = {0};
  _st667.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st667.stmts = "";
  _st667.expr = dirt_str_concat(dirt_str_concat("(-", num), "LL)");
  _st667.ty = "I64";
  _st667.counter = counter;
  _st667.err = "";
    _if804 = _st667;
  } else {
  ExprRes _if803 = {0};
  if ((k == 3ULL)) {
  ExprRes _st668 = {0};
  _st668.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st668.stmts = "";
  _st668.expr = txt;
  _st668.ty = "String";
  _st668.counter = counter;
  _st668.err = "";
    _if803 = _st668;
  } else {
  ExprRes _if802 = {0};
  if ((k == 4ULL)) {
  ExprRes _if676 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 5ULL)) {
  ExprRes _st669 = {0};
  _st669.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st669.stmts = "";
  _st669.expr = "0";
  _st669.ty = "Unit";
  _st669.counter = counter;
  _st669.err = "";
    _if676 = _st669;
  } else {
  uint64_t _sa670 = (uint64_t)(fuel);
  uint64_t _sb671 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_expr(((_sa670 < _sb671) ? (uint64_t)0 : (uint64_t)(_sa670 - _sb671)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if675 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if675 = ir;
  } else {
  ExprRes _if674 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st672 = {0};
  _st672.pos = (ir).pos;
  _st672.stmts = "";
  _st672.expr = "0";
  _st672.ty = "U64";
  _st672.counter = (ir).counter;
  _st672.err = "SyntaxError";
    _if674 = _st672;
  } else {
  ExprRes _st673 = {0};
  _st673.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st673.stmts = (ir).stmts;
  _st673.expr = dirt_str_concat(dirt_str_concat("(", (ir).expr), ")");
  _st673.ty = (ir).ty;
  _st673.counter = (ir).counter;
  _st673.err = "";
    _if674 = _st673;
  }
    _if675 = _if674;
  }
    _if676 = _if675;
  }
    _if802 = _if676;
  } else {
  ExprRes _if801 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa677 = (uint64_t)(fuel);
  uint64_t _sb678 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa677 < _sb678) ? (uint64_t)0 : (uint64_t)(_sa677 - _sb678)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if682 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if682 = br;
  } else {
  ExprRes _if681 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st679 = {0};
  _st679.pos = (br).pos;
  _st679.stmts = "";
  _st679.expr = "0";
  _st679.ty = "U64";
  _st679.counter = (br).counter;
  _st679.err = "SyntaxError";
    _if681 = _st679;
  } else {
  ExprRes _st680 = {0};
  _st680.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st680.stmts = (br).stmts;
  _st680.expr = (br).expr;
  _st680.ty = (br).ty;
  _st680.counter = (br).counter;
  _st680.err = "";
    _if681 = _st680;
  }
    _if682 = _if681;
  }
    _if801 = _if682;
  } else {
  ExprRes _if800 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st683 = {0};
  _st683.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st683.stmts = "";
  _st683.expr = txt;
  _st683.ty = "Bool";
  _st683.counter = counter;
  _st683.err = "";
    _if800 = _st683;
  } else {
  ExprRes _if799 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa684 = (uint64_t)(fuel);
  uint64_t _sb685 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_expr(((_sa684 < _sb685) ? (uint64_t)0 : (uint64_t)(_sa684 - _sb685)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if699 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if699 = cr;
  } else {
  ExprRes _if698 = {0};
  if ((!dirt_str_eq((cr).ty, "Bool"))) {
  ExprRes _st686 = {0};
  _st686.pos = (cr).pos;
  _st686.stmts = "";
  _st686.expr = "0";
  _st686.ty = "U64";
  _st686.counter = (cr).counter;
  _st686.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("if condition must be Bool, got '", (cr).ty), "'"), "");
    _if698 = _st686;
  } else {
  uint64_t _sa687 = (uint64_t)(fuel);
  uint64_t _sb688 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa687 < _sb688) ? (uint64_t)0 : (uint64_t)(_sa687 - _sb688)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vtypes, (cr).counter, "", "", "", "");
  ExprRes _if697 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if697 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if694 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa689 = (uint64_t)(fuel);
  uint64_t _sb690 = (uint64_t)(1ULL);
    _if694 = fn_u__emit_expr(((_sa689 < _sb690) ? (uint64_t)0 : (uint64_t)(_sa689 - _sb690)), 3ULL, ts, p_else, syms, vtypes, (tr).counter, "", "", "", "");
  } else {
  uint64_t _sa691 = (uint64_t)(fuel);
  uint64_t _sb692 = (uint64_t)(1ULL);
  __auto_type e_inner = fn_u__emit_expr(((_sa691 < _sb692) ? (uint64_t)0 : (uint64_t)(_sa691 - _sb692)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vtypes, (tr).counter, "", "", "", "");
  ExprRes _st693 = {0};
  _st693.pos = ((uint64_t)((uint64_t)((e_inner).pos) + (uint64_t)(1ULL)));
  _st693.stmts = (e_inner).stmts;
  _st693.expr = (e_inner).expr;
  _st693.ty = (e_inner).ty;
  _st693.counter = (e_inner).counter;
  _st693.err = (e_inner).err;
    _if694 = _st693;
  }
  __auto_type er = _if694;
  ExprRes _if696 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if696 = er;
  } else {
  __auto_type mvar = dirt_str_concat("_if", dirt_u64_to_str((uint64_t)((er).counter)));
  __auto_type cty = fn_u__c_type_of((tr).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((cr).stmts, "  "), cty), " "), mvar), " = {0};\n"), "  if ("), (cr).expr), ") {\n"), (tr).stmts), "    "), mvar), " = "), (tr).expr), ";\n  } else {\n"), (er).stmts), "    "), mvar), " = "), (er).expr), ";\n  }\n");
  ExprRes _st695 = {0};
  _st695.pos = (er).pos;
  _st695.stmts = code;
  _st695.expr = mvar;
  _st695.ty = (tr).ty;
  _st695.counter = ((uint64_t)((uint64_t)((er).counter) + (uint64_t)(1ULL)));
  _st695.err = "";
    _if696 = _st695;
  }
    _if697 = _if696;
  }
    _if698 = _if697;
  }
    _if699 = _if698;
  }
    _if799 = _if699;
  } else {
  ExprRes _if798 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa700 = (uint64_t)(fuel);
  uint64_t _sb701 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_expr(((_sa700 < _sb701) ? (uint64_t)0 : (uint64_t)(_sa700 - _sb701)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if712 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if712 = sr;
  } else {
  __auto_type scr_v = dirt_str_concat("_scr", dirt_u64_to_str((uint64_t)((sr).counter)));
  __auto_type out_v = dirt_str_concat("_m", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(1ULL))))));
  __auto_type mvt = dirt_map_insert(vtypes, "$scr_ty", (uint64_t)(uintptr_t)((sr).ty));
  dirt_rc_retain(mvt);
  uint64_t _sa702 = (uint64_t)(fuel);
  uint64_t _sb703 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa702 < _sb703) ? (uint64_t)0 : (uint64_t)(_sa702 - _sb703)), 15ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, mvt, ((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(2ULL))), scr_v, "", "", out_v);
  ExprRes _if711 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if711 = ar;
  } else {
  ExprRes _if710 = {0};
  if ((((fn_u__is_int_type((sr).ty) || dirt_str_eq((sr).ty, "String"))) && (dirt_str_contains((ar).stmts, "else {") == false))) {
  ExprRes _st704 = {0};
  _st704.pos = (ar).pos;
  _st704.stmts = "";
  _st704.expr = "0";
  _st704.ty = "U64";
  _st704.counter = (ar).counter;
  _st704.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, dirt_str_concat(dirt_str_concat("match on '", (sr).ty), "' requires wildcard '_' arm"), "add '_ => ...'");
    _if710 = _st704;
  } else {
  ExprRes _if709 = {0};
  if (((dirt_str_starts_with((sr).ty, "Option<") && (dirt_str_contains((ar).stmts, "else {") == false)) && (((dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(", scr_v), ".is_some)")) == false) || (dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(!", scr_v), ".is_some)")) == false))))) {
  ExprRes _st705 = {0};
  _st705.pos = (ar).pos;
  _st705.stmts = "";
  _st705.expr = "0";
  _st705.ty = "U64";
  _st705.counter = (ar).counter;
  _st705.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, "match on Option must cover Some and None", "add Option::Some(...) and Option::None");
    _if709 = _st705;
  } else {
  ExprRes _if708 = {0};
  if (((dirt_str_starts_with((sr).ty, "Result<") && (dirt_str_contains((ar).stmts, "else {") == false)) && (((dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(", scr_v), ".is_ok)")) == false) || (dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(!", scr_v), ".is_ok)")) == false))))) {
  ExprRes _st706 = {0};
  _st706.pos = (ar).pos;
  _st706.stmts = "";
  _st706.expr = "0";
  _st706.ty = "U64";
  _st706.counter = (ar).counter;
  _st706.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, "match on Result must cover Ok and Err", "add Result::Ok(...) and Result::Err(...)");
    _if708 = _st706;
  } else {
  __auto_type cty = fn_u__c_type_of((ar).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((sr).stmts, "  __auto_type "), scr_v), " = "), (sr).expr), ";\n"), "  "), cty), " "), out_v), " = {0};\n"), (ar).stmts);
  ExprRes _st707 = {0};
  _st707.pos = (ar).pos;
  _st707.stmts = code;
  _st707.expr = out_v;
  _st707.ty = (ar).ty;
  _st707.counter = (ar).counter;
  _st707.err = "";
    _if708 = _st707;
  }
    _if709 = _if708;
  }
    _if710 = _if709;
  }
    _if711 = _if710;
  }
    _if712 = _if711;
  }
    _if798 = _if712;
  } else {
  ExprRes _if797 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  __auto_type mlist = dirt_map_get_str((syms).eff_methods, ename);
  __auto_type pr = fn_u__emit_provide_setup(((uint64_t)((uint64_t)(dirt_str_len(mlist)) + (uint64_t)(2ULL))), mlist, 0ULL, ename, lname, is_ext, counter, "", "");
  ExprRes _if719 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if719 = pr;
  } else {
  __auto_type prev_unw = dirt_map_get_str(vtypes, "$prov_unwind");
  __auto_type nvt = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, dirt_str_concat("$eff:", ename), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0")), "$prov_unwind", (uint64_t)(uintptr_t)(dirt_str_concat((pr).expr, prev_unw)));
  dirt_rc_retain(nvt);
  uint64_t _sa713 = (uint64_t)(fuel);
  uint64_t _sb714 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa713 < _sb714) ? (uint64_t)0 : (uint64_t)(_sa713 - _sb714)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, (pr).counter, "", "", "", "");
  ExprRes _if718 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if718 = br;
  } else {
  ExprRes _if717 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st715 = {0};
  _st715.pos = (br).pos;
  _st715.stmts = "";
  _st715.expr = "0";
  _st715.ty = "U64";
  _st715.counter = (br).counter;
  _st715.err = "SyntaxError";
    _if717 = _st715;
  } else {
  __auto_type pv = dirt_str_concat("_prov", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((pr).stmts, (br).stmts), "  __auto_type "), pv), " = "), (br).expr), ";\n"), (pr).expr);
  ExprRes _st716 = {0};
  _st716.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st716.stmts = code;
  _st716.expr = pv;
  _st716.ty = (br).ty;
  _st716.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  _st716.err = "";
    _if717 = _st716;
  }
    _if718 = _if717;
  }
    _if719 = _if718;
  }
    _if797 = _if719;
  } else {
  ExprRes _if796 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if794 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if755 = {0};
  if ((dirt_str_eq(txt, "Array") && dirt_str_eq(vname, "new"))) {
  ExprRes _st720 = {0};
  _st720.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st720.stmts = "";
  _st720.expr = "dirt_array_new()";
  _st720.ty = "Array";
  _st720.counter = counter;
  _st720.err = "";
    _if755 = _st720;
  } else {
  ExprRes _if754 = {0};
  if ((dirt_str_eq(txt, "Map") && dirt_str_eq(vname, "new"))) {
  ExprRes _st721 = {0};
  _st721.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st721.stmts = "";
  _st721.expr = "dirt_map_new()";
  _st721.ty = "Map";
  _st721.counter = counter;
  _st721.err = "";
    _if754 = _st721;
  } else {
  ExprRes _if753 = {0};
  if ((dirt_str_eq(txt, "Bytes") && dirt_str_eq(vname, "from_str"))) {
  uint64_t _sa722 = (uint64_t)(fuel);
  uint64_t _sb723 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa722 < _sb723) ? (uint64_t)0 : (uint64_t)(_sa722 - _sb723)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st724 = {0};
  _st724.pos = (ar).pos;
  _st724.stmts = (ar).stmts;
  _st724.expr = dirt_str_concat(dirt_str_concat("dirt_bytes_from_str(", (ar).expr), ")");
  _st724.ty = "Bytes";
  _st724.counter = (ar).counter;
  _st724.err = (ar).err;
    _if753 = _st724;
  } else {
  ExprRes _if752 = {0};
  if ((dirt_str_eq(txt, "Option") && dirt_str_eq(vname, "Some"))) {
  uint64_t _sa725 = (uint64_t)(fuel);
  uint64_t _sb726 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa725 < _sb726) ? (uint64_t)0 : (uint64_t)(_sa725 - _sb726)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if729 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if729 = ar;
  } else {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  const char* _if727 = {0};
  if ((dirt_str_starts_with(cur_ret, "Option<") && fn_u__types_compat((ar).ty, fn_u__opt_inner(cur_ret)))) {
    _if727 = cur_ret;
  } else {
    _if727 = dirt_str_concat(dirt_str_concat("Option<", (ar).ty), ">");
  }
  __auto_type oty = _if727;
  __auto_type ov = dirt_str_concat("_opt", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), fn_u__c_type_of(oty)), " "), ov), " = {0}; "), ov), ".is_some = true; "), ov), ".val = "), (ar).expr), ";\n");
  ExprRes _st728 = {0};
  _st728.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st728.stmts = st;
  _st728.expr = ov;
  _st728.ty = oty;
  _st728.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st728.err = "";
    _if729 = _st728;
  }
    _if752 = _if729;
  } else {
  ExprRes _if751 = {0};
  if ((dirt_str_eq(txt, "Option") && dirt_str_eq(vname, "None"))) {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _if732 = {0};
  if ((dirt_str_starts_with(cur_ret, "Option<") == false)) {
  ExprRes _st730 = {0};
  _st730.pos = pos;
  _st730.stmts = "";
  _st730.expr = "0";
  _st730.ty = "U64";
  _st730.counter = counter;
  _st730.err = fn_u__fmt_diag("TypeMismatch", ts, pos, "Option::None requires Option<T> return context", "");
    _if732 = _st730;
  } else {
  __auto_type ov = dirt_str_concat("_opt", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", fn_u__c_type_of(cur_ret)), " "), ov), " = {0}; "), ov), ".is_some = false;\n");
  ExprRes _st731 = {0};
  _st731.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st731.stmts = st;
  _st731.expr = ov;
  _st731.ty = cur_ret;
  _st731.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st731.err = "";
    _if732 = _st731;
  }
    _if751 = _if732;
  } else {
  ExprRes _if750 = {0};
  if ((dirt_str_eq(txt, "Result") && ((dirt_str_eq(vname, "Ok") || dirt_str_eq(vname, "Err"))))) {
  uint64_t _sa733 = (uint64_t)(fuel);
  uint64_t _sb734 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa733 < _sb734) ? (uint64_t)0 : (uint64_t)(_sa733 - _sb734)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if743 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if743 = ar;
  } else {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  __auto_type is_ok_c = dirt_str_eq(vname, "Ok");
  const char* _if735 = {0};
  if (is_ok_c) {
    _if735 = fn_u__res_ok_ty(cur_ret);
  } else {
    _if735 = fn_u__res_err_ty(cur_ret);
  }
  __auto_type exp_ty = _if735;
  ExprRes _if742 = {0};
  if ((dirt_str_starts_with(cur_ret, "Result<") == false)) {
  ExprRes _st736 = {0};
  _st736.pos = pos;
  _st736.stmts = "";
  _st736.expr = "0";
  _st736.ty = "U64";
  _st736.counter = (ar).counter;
  _st736.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("Result::", vname), " requires Result<T, E> return context"), "");
    _if742 = _st736;
  } else {
  ExprRes _if741 = {0};
  if ((fn_u__types_compat((ar).ty, exp_ty) == false)) {
  ExprRes _st737 = {0};
  _st737.pos = pos;
  _st737.stmts = "";
  _st737.expr = "0";
  _st737.ty = "U64";
  _st737.counter = (ar).counter;
  _st737.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("Result::", vname), " got '"), (ar).ty), "', expected '"), exp_ty), "'"), "");
    _if741 = _st737;
  } else {
  __auto_type rv = dirt_str_concat("_res", dirt_u64_to_str((uint64_t)((ar).counter)));
  const char* _if738 = {0};
  if (is_ok_c) {
    _if738 = "true";
  } else {
    _if738 = "false";
  }
  __auto_type flg = _if738;
  const char* _if739 = {0};
  if (is_ok_c) {
    _if739 = ".data.ok";
  } else {
    _if739 = ".data.err";
  }
  __auto_type fld = _if739;
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), fn_u__c_type_of(cur_ret)), " "), rv), " = {0}; "), rv), ".is_ok = "), flg), "; "), rv), fld), " = "), (ar).expr), ";\n");
  ExprRes _st740 = {0};
  _st740.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st740.stmts = st;
  _st740.expr = rv;
  _st740.ty = cur_ret;
  _st740.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st740.err = "";
    _if741 = _st740;
  }
    _if742 = _if741;
  }
    _if743 = _if742;
  }
    _if750 = _if743;
  } else {
  ExprRes _if749 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 6ULL)) {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa744 = (uint64_t)(fuel);
  uint64_t _sb745 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa744 < _sb745) ? (uint64_t)0 : (uint64_t)(_sa744 - _sb745)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", dirt_str_concat(dirt_str_concat(ev, ".data."), vname));
  ExprRes _if747 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if747 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n"), (fr).expr);
  ExprRes _st746 = {0};
  _st746.pos = (fr).pos;
  _st746.stmts = st;
  _st746.expr = ev;
  _st746.ty = txt;
  _st746.counter = (fr).counter;
  _st746.err = "";
    _if747 = _st746;
  }
    _if749 = _if747;
  } else {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n");
  ExprRes _st748 = {0};
  _st748.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st748.stmts = st;
  _st748.expr = ev;
  _st748.ty = txt;
  _st748.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st748.err = "";
    _if749 = _st748;
  }
    _if750 = _if749;
  }
    _if751 = _if750;
  }
    _if752 = _if751;
  }
    _if753 = _if752;
  }
    _if754 = _if753;
  }
    _if755 = _if754;
  }
    _if794 = _if755;
  } else {
  ExprRes _if793 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  ExprRes _if761 = {0};
  if ((dirt_map_contains(vtypes, dirt_str_concat("$eff:", txt)) == false)) {
  ExprRes _st756 = {0};
  _st756.pos = pos;
  _st756.stmts = "";
  _st756.expr = "0";
  _st756.ty = "U64";
  _st756.counter = counter;
  _st756.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat("effect '", txt), "' not in scope"), dirt_str_concat(dirt_str_concat("add 'needs { ", txt), " }' or 'provide { ... }'"));
    _if761 = _st756;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa757 = (uint64_t)(fuel);
  uint64_t _sb758 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa757 < _sb758) ? (uint64_t)0 : (uint64_t)(_sa757 - _sb758)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if760 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if760 = ar;
  } else {
  __auto_type ptr = dirt_str_concat(dirt_str_concat(dirt_str_concat("eff__", txt), "__"), mname);
  __auto_type guard = dirt_str_concat(dirt_str_concat("  if (!", ptr), ") { fprintf(stderr, \"error: MissingProvider\\n\"); exit(1); }\n");
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  ExprRes _st759 = {0};
  _st759.pos = (ar).pos;
  _st759.stmts = dirt_str_concat((ar).stmts, guard);
  _st759.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(ptr, "("), (ar).expr), ")");
  _st759.ty = rty;
  _st759.counter = (ar).counter;
  _st759.err = "";
    _if760 = _st759;
  }
    _if761 = _if760;
  }
    _if793 = _if761;
  } else {
  ExprRes _if792 = {0};
  if ((k1 == 4ULL)) {
  ExprRes _if783 = {0};
  if (dirt_map_contains((syms).fn_ret, txt)) {
  __auto_type req_effs = dirt_map_get_str((syms).fn_needs, txt);
  __auto_type cur_fn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  ExprRes _if781 = {0};
  if ((fn_u__check_effs_allowed(((uint64_t)((uint64_t)(dirt_str_len(req_effs)) + (uint64_t)(2ULL))), req_effs, 0ULL, vtypes) == false)) {
  ExprRes _st762 = {0};
  _st762.pos = pos;
  _st762.stmts = "";
  _st762.expr = "0";
  _st762.ty = "U64";
  _st762.counter = counter;
  _st762.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("callee '", txt), "' requires effects {"), req_effs), "}"), "declare them in needs or provide");
    _if781 = _st762;
  } else {
  ExprRes _if780 = {0};
  if ((dirt_str_eq(cur_fn, txt) && (fn_u__check_sat_sub_descent(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), p0) == false))) {
  ExprRes _st763 = {0};
  _st763.pos = pos;
  _st763.stmts = "";
  _st763.expr = "0";
  _st763.ty = "U64";
  _st763.counter = counter;
  _st763.err = fn_u__fmt_diag("NonTerminatingRecursion", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("recursive call to '", txt), "' must shrink '"), p0), "' via sat_sub(k>=1)"), dirt_str_concat(dirt_str_concat("pass ", p0), ".sat_sub(1)"));
    _if780 = _st763;
  } else {
  ExprRes _if779 = {0};
  if ((dirt_str_eq(cur_fn, txt) && dirt_str_eq(dirt_map_get_str(vtypes, "$tail"), "1"))) {
  __auto_type pnames = dirt_map_get_str(vtypes, "$pnames");
  uint64_t _sa764 = (uint64_t)(fuel);
  uint64_t _sb765 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa764 < _sb765) ? (uint64_t)0 : (uint64_t)(_sa764 - _sb765)), 16ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", pnames);
  ExprRes _if773 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if773 = tr;
  } else {
  __auto_type nk = dirt_array_get_u64((ts).kinds, (tr).pos);
  ExprRes _if772 = {0};
  if ((((fn_u__binop_prec(nk) == 0ULL) && (nk != 14ULL)) && (nk != 28ULL))) {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  __auto_type zero_e = dirt_str_concat(dirt_str_concat("(", fn_u__c_type_of(rty)), "){0}");
  ExprRes _st766 = {0};
  _st766.pos = (tr).pos;
  _st766.stmts = (tr).stmts;
  _st766.expr = zero_e;
  _st766.ty = rty;
  _st766.counter = (tr).counter;
  _st766.err = "";
    _if772 = _st766;
  } else {
  uint64_t _sa767 = (uint64_t)(fuel);
  uint64_t _sb768 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa767 < _sb768) ? (uint64_t)0 : (uint64_t)(_sa767 - _sb768)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if771 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if771 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if769 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if769 = txt;
  } else {
    _if769 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if769;
  ExprRes _st770 = {0};
  _st770.pos = (ar).pos;
  _st770.stmts = (ar).stmts;
  _st770.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st770.ty = rty;
  _st770.counter = (ar).counter;
  _st770.err = "";
    _if771 = _st770;
  }
    _if772 = _if771;
  }
    _if773 = _if772;
  }
    _if779 = _if773;
  } else {
  uint64_t _sa774 = (uint64_t)(fuel);
  uint64_t _sb775 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa774 < _sb775) ? (uint64_t)0 : (uint64_t)(_sa774 - _sb775)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if778 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if778 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if776 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if776 = txt;
  } else {
    _if776 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if776;
  ExprRes _st777 = {0};
  _st777.pos = (ar).pos;
  _st777.stmts = (ar).stmts;
  _st777.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st777.ty = rty;
  _st777.counter = (ar).counter;
  _st777.err = "";
    _if778 = _st777;
  }
    _if779 = _if778;
  }
    _if780 = _if779;
  }
    _if781 = _if780;
  }
    _if783 = _if781;
  } else {
  ExprRes _st782 = {0};
  _st782.pos = pos;
  _st782.stmts = "";
  _st782.expr = "0";
  _st782.ty = "U64";
  _st782.counter = counter;
  _st782.err = fn_u__fmt_diag("UnknownFn", ts, pos, dirt_str_concat(dirt_str_concat("undefined function '", txt), "'"), "");
    _if783 = _st782;
  }
    _if792 = _if783;
  } else {
  ExprRes _if791 = {0};
  if (((k1 == 6ULL) && fn_u__is_upper(dirt_str_byte_at(txt, 0ULL)))) {
  __auto_type sv = dirt_str_concat("_st", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa784 = (uint64_t)(fuel);
  uint64_t _sb785 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa784 < _sb785) ? (uint64_t)0 : (uint64_t)(_sa784 - _sb785)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", sv);
  ExprRes _if787 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if787 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), sv), " = {0};\n"), (fr).expr);
  ExprRes _st786 = {0};
  _st786.pos = (fr).pos;
  _st786.stmts = st;
  _st786.expr = sv;
  _st786.ty = txt;
  _st786.counter = (fr).counter;
  _st786.err = "";
    _if787 = _st786;
  }
    _if791 = _if787;
  } else {
  ExprRes _if790 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  __auto_type vty = dirt_map_get_str(vtypes, txt);
  ExprRes _st788 = {0};
  _st788.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st788.stmts = "";
  _st788.expr = txt;
  _st788.ty = vty;
  _st788.counter = counter;
  _st788.err = "";
    _if790 = _st788;
  } else {
  ExprRes _st789 = {0};
  _st789.pos = pos;
  _st789.stmts = "";
  _st789.expr = "0";
  _st789.ty = "U64";
  _st789.counter = counter;
  _st789.err = fn_u__fmt_diag("UnknownVar", ts, pos, dirt_str_concat(dirt_str_concat("undefined variable '", txt), "'"), "");
    _if790 = _st789;
  }
    _if791 = _if790;
  }
    _if792 = _if791;
  }
    _if793 = _if792;
  }
    _if794 = _if793;
  }
    _if796 = _if794;
  } else {
  ExprRes _st795 = {0};
  _st795.pos = pos;
  _st795.stmts = "";
  _st795.expr = "0";
  _st795.ty = "U64";
  _st795.counter = counter;
  _st795.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected token in expression", "");
    _if796 = _st795;
  }
    _if797 = _if796;
  }
    _if798 = _if797;
  }
    _if799 = _if798;
  }
    _if800 = _if799;
  }
    _if801 = _if800;
  }
    _if802 = _if801;
  }
    _if803 = _if802;
  }
    _if804 = _if803;
  }
    _if805 = _if804;
  }
    _if806 = _if805;
  }
    _if807 = _if806;
  }
    _if808 = _if807;
  }
    _if809 = _if808;
  }
    _if810 = _if809;
  }
    _if811 = _if810;
  }
    _if812 = _if811;
  }
    _if813 = _if812;
  }
    _if814 = _if813;
  }
    _if815 = _if814;
  }
    _if816 = _if815;
  }
  return _if816;
}

static ExprRes fn_u__emit_layer_methods(uint64_t rem, TokStream ts, uint64_t pos, const char* lname, SymTables syms, const char* c_acc, const char* smt_acc) {
_tco:;
  ExprRes _if17 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ExprRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.stmts = smt_acc;
  _st1.expr = c_acc;
  _st1.ty = "";
  _st1.counter = 0ULL;
  _st1.err = "";
    _if17 = _st1;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type br = fn_u__emit_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, 1ULL, "", "", "", "");
  ExprRes _if16 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if16 = br;
  } else {
  ExprRes _if15 = {0};
  if ((fn_u__types_compat((br).ty, (tr).bty) == false)) {
  ExprRes _st2 = {0};
  _st2.pos = (br).pos;
  _st2.stmts = "";
  _st2.expr = "";
  _st2.ty = "";
  _st2.counter = 0ULL;
  _st2.err = "TypeMismatch";
    _if15 = _st2;
  } else {
  const char* _if3 = {0};
  if (dirt_str_eq((pr).c_params, "")) {
    _if3 = "void";
  } else {
    _if3 = (pr).c_params;
  }
  __auto_type ps_s = _if3;
  __auto_type mc = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("static ", (tr).cty), " layer__"), lname), "__"), mname), "("), ps_s), ") {\n"), (br).stmts), "  return "), (br).expr), ";\n}\n\n");
  __auto_type rsort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if5 = {0};
  if (((!dirt_str_eq(rsort, "")) && (!dirt_str_eq((pr).smt_params, "SKIP")))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, 0ULL, "", "", "");
  const char* _if4 = {0};
  if (dirt_str_eq((sf).err, "")) {
    _if4 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_acc, "(define-fun lm__"), lname), "__"), mname), " ("), (pr).smt_params), ") "), rsort), " "), (sf).expr), ")\n");
  } else {
    _if4 = smt_acc;
  }
    _if5 = _if4;
  } else {
    _if5 = smt_acc;
  }
  __auto_type nsmt = _if5;
  uint64_t _sa6 = (uint64_t)(rem);
  uint64_t _sb7 = (uint64_t)(1ULL);
  __auto_type _ta8 = ((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7));
  __auto_type _ta9 = ts;
  __auto_type _ta10 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  __auto_type _ta11 = lname;
  __auto_type _ta12 = syms;
  __auto_type _ta13 = dirt_str_concat(c_acc, mc);
  __auto_type _ta14 = nsmt;
  rem = _ta8;
  ts = _ta9;
  pos = _ta10;
  lname = _ta11;
  syms = _ta12;
  c_acc = _ta13;
  smt_acc = _ta14;
  goto _tco;
    _if15 = (ExprRes){0};
  }
    _if16 = _if15;
  }
    _if17 = _if16;
  }
  return _if17;
}

static CompileRes fn_u__emit_fns_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, const char* acc, const char* wasm_acc, const char* smt_fns, DirtArray* law_names, DirtArray* law_smts) {
_tco:;
  CompileRes _if124 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  CompileRes _st1 = {0};
  _st1.c_code = acc;
  _st1.wasm_code = wasm_acc;
  _st1.law_names = law_names;
  _st1.law_smts = law_smts;
  _st1.err = "";
    _if124 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  CompileRes _if123 = {0};
  if (dirt_str_eq(kw, "@")) {
  __auto_type p1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  uint64_t _if2 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 4ULL)) {
    _if2 = ((uint64_t)((uint64_t)(p1) + (uint64_t)(3ULL)));
  } else {
    _if2 = p1;
  }
  __auto_type p2 = _if2;
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = ts;
  __auto_type _ta7 = p2;
  __auto_type _ta8 = syms;
  __auto_type _ta9 = acc;
  __auto_type _ta10 = wasm_acc;
  __auto_type _ta11 = smt_fns;
  __auto_type _ta12 = law_names;
  __auto_type _ta13 = law_smts;
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  syms = _ta8;
  acc = _ta9;
  wasm_acc = _ta10;
  smt_fns = _ta11;
  law_names = _ta12;
  law_smts = _ta13;
  goto _tco;
    _if123 = (CompileRes){0};
  } else {
  CompileRes _if122 = {0};
  if (((dirt_str_eq(kw, "enum") || dirt_str_eq(kw, "struct")) || dirt_str_eq(kw, "effect"))) {
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL);
  uint64_t _sa14 = (uint64_t)(rem);
  uint64_t _sb15 = (uint64_t)(1ULL);
  __auto_type _ta16 = ((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15));
  __auto_type _ta17 = ts;
  __auto_type _ta18 = next_pos;
  __auto_type _ta19 = syms;
  __auto_type _ta20 = acc;
  __auto_type _ta21 = wasm_acc;
  __auto_type _ta22 = smt_fns;
  __auto_type _ta23 = law_names;
  __auto_type _ta24 = law_smts;
  rem = _ta16;
  ts = _ta17;
  pos = _ta18;
  syms = _ta19;
  acc = _ta20;
  wasm_acc = _ta21;
  smt_fns = _ta22;
  law_names = _ta23;
  law_smts = _ta24;
  goto _tco;
    _if122 = (CompileRes){0};
  } else {
  CompileRes _if121 = {0};
  if (dirt_str_eq(kw, "error")) {
  uint64_t _if25 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL)) {
    _if25 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if25 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_brace = _if25;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p_brace) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa26 = (uint64_t)(rem);
  uint64_t _sb27 = (uint64_t)(1ULL);
  __auto_type _ta28 = ((_sa26 < _sb27) ? (uint64_t)0 : (uint64_t)(_sa26 - _sb27));
  __auto_type _ta29 = ts;
  __auto_type _ta30 = next_pos;
  __auto_type _ta31 = syms;
  __auto_type _ta32 = acc;
  __auto_type _ta33 = wasm_acc;
  __auto_type _ta34 = smt_fns;
  __auto_type _ta35 = law_names;
  __auto_type _ta36 = law_smts;
  rem = _ta28;
  ts = _ta29;
  pos = _ta30;
  syms = _ta31;
  acc = _ta32;
  wasm_acc = _ta33;
  smt_fns = _ta34;
  law_names = _ta35;
  law_smts = _ta36;
  goto _tco;
    _if121 = (CompileRes){0};
  } else {
  CompileRes _if120 = {0};
  if (dirt_str_eq(kw, "extern")) {
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  uint64_t _sa37 = (uint64_t)(rem);
  uint64_t _sb38 = (uint64_t)(1ULL);
  __auto_type _ta39 = ((_sa37 < _sb38) ? (uint64_t)0 : (uint64_t)(_sa37 - _sb38));
  __auto_type _ta40 = ts;
  __auto_type _ta41 = next_pos;
  __auto_type _ta42 = syms;
  __auto_type _ta43 = acc;
  __auto_type _ta44 = wasm_acc;
  __auto_type _ta45 = smt_fns;
  __auto_type _ta46 = law_names;
  __auto_type _ta47 = law_smts;
  rem = _ta39;
  ts = _ta40;
  pos = _ta41;
  syms = _ta42;
  acc = _ta43;
  wasm_acc = _ta44;
  smt_fns = _ta45;
  law_names = _ta46;
  law_smts = _ta47;
  goto _tco;
    _if120 = (CompileRes){0};
  } else {
  CompileRes _if119 = {0};
  if (dirt_str_eq(kw, "layer")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type lr = fn_u__emit_layer_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), lname, syms, "", "");
  CompileRes _if60 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
  CompileRes _st48 = {0};
  _st48.c_code = "";
  _st48.wasm_code = "";
  _st48.law_names = law_names;
  _st48.law_smts = law_smts;
  _st48.err = (lr).err;
    _if60 = _st48;
  } else {
  uint64_t _sa49 = (uint64_t)(rem);
  uint64_t _sb50 = (uint64_t)(1ULL);
  __auto_type _ta51 = ((_sa49 < _sb50) ? (uint64_t)0 : (uint64_t)(_sa49 - _sb50));
  __auto_type _ta52 = ts;
  __auto_type _ta53 = (lr).pos;
  __auto_type _ta54 = syms;
  __auto_type _ta55 = dirt_str_concat(acc, (lr).expr);
  __auto_type _ta56 = wasm_acc;
  __auto_type _ta57 = dirt_str_concat(smt_fns, (lr).stmts);
  __auto_type _ta58 = law_names;
  __auto_type _ta59 = law_smts;
  rem = _ta51;
  ts = _ta52;
  pos = _ta53;
  syms = _ta54;
  acc = _ta55;
  wasm_acc = _ta56;
  smt_fns = _ta57;
  law_names = _ta58;
  law_smts = _ta59;
  goto _tco;
    _if60 = (CompileRes){0};
  }
    _if119 = _if60;
  } else {
  CompileRes _if118 = {0};
  if (dirt_str_eq(kw, "proof")) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if61 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if61 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if61 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if61;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa62 = (uint64_t)(rem);
  uint64_t _sb63 = (uint64_t)(1ULL);
  __auto_type _ta64 = ((_sa62 < _sb63) ? (uint64_t)0 : (uint64_t)(_sa62 - _sb63));
  __auto_type _ta65 = ts;
  __auto_type _ta66 = next_pos;
  __auto_type _ta67 = syms;
  __auto_type _ta68 = acc;
  __auto_type _ta69 = wasm_acc;
  __auto_type _ta70 = smt_fns;
  __auto_type _ta71 = law_names;
  __auto_type _ta72 = law_smts;
  rem = _ta64;
  ts = _ta65;
  pos = _ta66;
  syms = _ta67;
  acc = _ta68;
  wasm_acc = _ta69;
  smt_fns = _ta70;
  law_names = _ta71;
  law_smts = _ta72;
  goto _tco;
    _if118 = (CompileRes){0};
  } else {
  CompileRes _if117 = {0};
  if (dirt_str_eq(kw, "law")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if73 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if73 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if73 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if73;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  CompileRes _if89 = {0};
  if (dirt_str_eq((pr).smt_decls, "SKIP")) {
  CompileRes _st74 = {0};
  _st74.c_code = "";
  _st74.wasm_code = "";
  _st74.law_names = law_names;
  _st74.law_smts = law_smts;
  _st74.err = "SmtUnsupported";
    _if89 = _st74;
  } else {
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type sr = fn_u__emit_smt_expr(fuel, 0ULL, ts, p_brace, syms, (pr).vtypes, 0ULL, "", "", "");
  CompileRes _if88 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  CompileRes _st75 = {0};
  _st75.c_code = "";
  _st75.wasm_code = "";
  _st75.law_names = law_names;
  _st75.law_smts = law_smts;
  _st75.err = (sr).err;
    _if88 = _st75;
  } else {
  const char* _if76 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if76 = "";
  } else {
    _if76 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(declare-datatypes (", (syms).smt_sorts), ") ("), (syms).smt_ctors), "))\n");
  }
  __auto_type dt_hdr = _if76;
  __auto_type script = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(set-logic ALL)\n", dt_hdr), smt_fns), (pr).smt_decls), "(assert (not "), (sr).expr), "))\n(check-sat)\n");
  uint64_t _sa77 = (uint64_t)(rem);
  uint64_t _sb78 = (uint64_t)(1ULL);
  __auto_type _ta79 = ((_sa77 < _sb78) ? (uint64_t)0 : (uint64_t)(_sa77 - _sb78));
  __auto_type _ta80 = ts;
  __auto_type _ta81 = next_pos;
  __auto_type _ta82 = syms;
  __auto_type _ta83 = acc;
  __auto_type _ta84 = wasm_acc;
  __auto_type _ta85 = smt_fns;
  __auto_type _ta86 = dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname));
  __auto_type _ta87 = dirt_array_push(law_smts, (uint64_t)(uintptr_t)(script));
  rem = _ta79;
  ts = _ta80;
  pos = _ta81;
  syms = _ta82;
  acc = _ta83;
  wasm_acc = _ta84;
  smt_fns = _ta85;
  law_names = _ta86;
  law_smts = _ta87;
  goto _tco;
    _if88 = (CompileRes){0};
  }
    _if89 = _if88;
  }
    _if117 = _if89;
  } else {
  CompileRes _if116 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if91 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if91 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st90 = {0};
  _st90.pos = (tr).pos;
  _st90.stmts = "";
  _st90.expr = "";
  _st90.ty = "";
  _st90.counter = 0ULL;
  _st90.err = "";
    _if91 = _st90;
  }
  __auto_type nr = _if91;
  __auto_type vt0 = fn_u__insert_effs_csv(((uint64_t)((uint64_t)(dirt_str_len((nr).expr)) + (uint64_t)(2ULL))), (nr).expr, 0ULL, (pr).vtypes);
  dirt_rc_retain(vt0);
  __auto_type vt1 = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(vt0, "$cur_fn", (uint64_t)(uintptr_t)(fname)), "$p0", (uint64_t)(uintptr_t)((pr).first_param)), "$pnames", (uint64_t)(uintptr_t)((pr).param_names_csv)), "$cur_ret", (uint64_t)(uintptr_t)((tr).bty)), "$tail", (uint64_t)(uintptr_t)("1"));
  dirt_rc_retain(vt1);
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type br = fn_u__emit_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, vt1, 1ULL, "", "", "", "");
  CompileRes _if114 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
  CompileRes _st92 = {0};
  _st92.c_code = "";
  _st92.wasm_code = "";
  _st92.law_names = law_names;
  _st92.law_smts = law_smts;
  _st92.err = (br).err;
    _if114 = _st92;
  } else {
  CompileRes _if113 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  CompileRes _st93 = {0};
  _st93.c_code = "";
  _st93.wasm_code = "";
  _st93.law_names = law_names;
  _st93.law_smts = law_smts;
  _st93.err = fn_u__fmt_diag("SyntaxError", ts, (br).pos, dirt_str_concat(dirt_str_concat("expected '}' at end of fn '", fname), "'"), "");
    _if113 = _st93;
  } else {
  CompileRes _if112 = {0};
  if ((fn_u__types_compat((br).ty, (tr).bty) == false)) {
  CompileRes _st94 = {0};
  _st94.c_code = "";
  _st94.wasm_code = "";
  _st94.law_names = law_names;
  _st94.law_smts = law_smts;
  _st94.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn '", fname), "' returns '"), (br).ty), "', expected '"), (tr).bty), "'"), "");
    _if112 = _st94;
  } else {
  __auto_type is_exp = dirt_map_get_u64((syms).fn_export, fname);
  const char* _if95 = {0};
  if ((is_exp == 1ULL)) {
    _if95 = "DIRT_EXPORT ";
  } else {
    _if95 = "static ";
  }
  __auto_type vis = _if95;
  const char* _if96 = {0};
  if ((is_exp == 1ULL)) {
    _if96 = fname;
  } else {
    _if96 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if96;
  const char* _if97 = {0};
  if (dirt_str_contains((br).stmts, "goto _tco;")) {
    _if97 = "_tco:;\n";
  } else {
    _if97 = "";
  }
  __auto_type tco_lbl = _if97;
  __auto_type fn_c = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ") {\n"), tco_lbl), (br).stmts), "  return "), (br).expr), ";\n}\n\n");
  const char* _if98 = {0};
  if ((dirt_str_eq((nr).expr, "") && fn_u__is_copy_type((tr).bty))) {
    _if98 = dirt_str_concat(wasm_acc, fn_c);
  } else {
    _if98 = wasm_acc;
  }
  __auto_type nwasm = _if98;
  __auto_type ret_sort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if100 = {0};
  if (((dirt_str_eq((nr).expr, "") && (!dirt_str_eq(ret_sort, ""))) && (!dirt_str_eq((pr).smt_params, "SKIP")))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, 0ULL, "", "", "");
  const char* _if99 = {0};
  if ((dirt_str_eq((sf).err, "") && (dirt_str_contains((sf).expr, dirt_str_concat(dirt_str_concat("(fn__", fname), " ")) == false))) {
    _if99 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_fns, "(define-fun fn__"), fname), " ("), (pr).smt_params), ") "), ret_sort), " "), (sf).expr), ")\n");
  } else {
    _if99 = smt_fns;
  }
    _if100 = _if99;
  } else {
    _if100 = smt_fns;
  }
  __auto_type next_smt_fns = _if100;
  uint64_t _sa101 = (uint64_t)(rem);
  uint64_t _sb102 = (uint64_t)(1ULL);
  __auto_type _ta103 = ((_sa101 < _sb102) ? (uint64_t)0 : (uint64_t)(_sa101 - _sb102));
  __auto_type _ta104 = ts;
  __auto_type _ta105 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  __auto_type _ta106 = syms;
  __auto_type _ta107 = dirt_str_concat(acc, fn_c);
  __auto_type _ta108 = nwasm;
  __auto_type _ta109 = next_smt_fns;
  __auto_type _ta110 = law_names;
  __auto_type _ta111 = law_smts;
  rem = _ta103;
  ts = _ta104;
  pos = _ta105;
  syms = _ta106;
  acc = _ta107;
  wasm_acc = _ta108;
  smt_fns = _ta109;
  law_names = _ta110;
  law_smts = _ta111;
  goto _tco;
    _if112 = (CompileRes){0};
  }
    _if113 = _if112;
  }
    _if114 = _if113;
  }
    _if116 = _if114;
  } else {
  CompileRes _st115 = {0};
  _st115.c_code = "";
  _st115.wasm_code = "";
  _st115.law_names = law_names;
  _st115.law_smts = law_smts;
  _st115.err = "SyntaxError";
    _if116 = _st115;
  }
    _if117 = _if116;
  }
    _if118 = _if117;
  }
    _if119 = _if118;
  }
    _if120 = _if119;
  }
    _if121 = _if120;
  }
    _if122 = _if121;
  }
    _if123 = _if122;
  }
    _if124 = _if123;
  }
  return _if124;
}

static const char* fn_u__emit_c_runtime() {
  __auto_type p1 = "#define _POSIX_C_SOURCE 200809L\n#include <stdint.h>\n#include <stdbool.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdio.h>\n#include <time.h>\n#include <unistd.h>\n#include <sys/wait.h>\n#include <dlfcn.h>\n#define DIRT_EXPORT __attribute__((visibility(\"default\")))\n\n";
  __auto_type p2 = "static bool dirt_str_eq(const char* a, const char* b) {\n  if (a == b) return true;\n  if (!a || !b) return false;\n  while (*a && *b) { if (*a != *b) return false; a++; b++; }\n  return *a == *b;\n}\n";
  __auto_type p3 = "typedef void (*DirtDropFn)(void*);\ntypedef struct DirtRcHeader { uint64_t rc; uint64_t size; DirtDropFn drop; struct DirtRcHeader* prev; struct DirtRcHeader* next; } DirtRcHeader;\ntypedef struct DirtStrNode { struct DirtStrNode* next; } DirtStrNode;\nstatic DirtRcHeader* g_dirt_rc_head = NULL;\nstatic DirtStrNode* g_dirt_str_head = NULL;\nstatic bool g_dirt_cleanup_reg = false;\nstatic void dirt_rt_cleanup(void) { while (g_dirt_rc_head) { DirtRcHeader* h = g_dirt_rc_head; g_dirt_rc_head = h->next; if (h->drop) h->drop((void*)(h + 1)); free(h); } while (g_dirt_str_head) { DirtStrNode* s = g_dirt_str_head; g_dirt_str_head = s->next; free(s); } }\nstatic void dirt_ensure_cleanup(void) { if (!g_dirt_cleanup_reg) { g_dirt_cleanup_reg = true; atexit(dirt_rt_cleanup); } }\nstatic char* dirt_str_alloc(size_t size) { dirt_ensure_cleanup(); DirtStrNode* n = (DirtStrNode*)calloc(1, sizeof(DirtStrNode) + size); if (!n) abort(); n->next = g_dirt_str_head; g_dirt_str_head = n; return (char*)(n + 1); }\nstatic void* dirt_rc_alloc_drop(size_t size, DirtDropFn drop) { dirt_ensure_cleanup(); DirtRcHeader* h = (DirtRcHeader*)calloc(1, sizeof(DirtRcHeader) + size); if (!h) abort(); h->rc = 1; h->size = (uint64_t)size; h->drop = drop; h->prev = NULL; h->next = g_dirt_rc_head; if (g_dirt_rc_head) g_dirt_rc_head->prev = h; g_dirt_rc_head = h; return (void*)(h + 1); }\n";
  __auto_type p4 = "static inline void dirt_rc_retain(void* p) { if (p) ((DirtRcHeader*)p - 1)->rc++; }\nstatic inline bool dirt_rc_is_unique(void* p) { return p && ((DirtRcHeader*)p - 1)->rc == 1; }\nstatic inline void dirt_rc_release(void* p) { if (!p) return; DirtRcHeader* h = (DirtRcHeader*)p - 1; if (h->rc == 0) return; if (--h->rc == 0) { if (h->prev) h->prev->next = h->next; else g_dirt_rc_head = h->next; if (h->next) h->next->prev = h->prev; if (h->drop) h->drop(p); free(h); } }\n";
  __auto_type p5 = "typedef struct { uint64_t len; uint64_t cap; uint64_t* data; } DirtArray;\ntypedef struct { uint64_t len; uint8_t* data; } DirtBytes;\ntypedef struct { const char* key; uint64_t val; } DirtMapEntry;\ntypedef struct { uint64_t len; uint64_t cap; DirtMapEntry* entries; } DirtMap;\nstatic void dirt_array_drop(void* p) { DirtArray* a = (DirtArray*)p; if (a && a->data) { free(a->data); a->data = NULL; } }\nstatic void dirt_bytes_drop(void* p) { DirtBytes* b = (DirtBytes*)p; if (b && b->data) { free(b->data); b->data = NULL; } }\nstatic void dirt_map_drop(void* p) { DirtMap* m = (DirtMap*)p; if (m && m->entries) { free(m->entries); m->entries = NULL; } }\n";
  __auto_type p6 = "static DirtArray* dirt_array_new(void) { DirtArray* a = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); a->len = 0; a->cap = 4; a->data = (uint64_t*)calloc(4, sizeof(uint64_t)); return a; }\nstatic DirtArray* dirt_array_push(DirtArray* a, uint64_t val) { if (dirt_rc_is_unique(a)) { if (a->len >= a->cap) { a->cap = a->cap ? a->cap * 2 : 4; a->data = (uint64_t*)realloc(a->data, a->cap * sizeof(uint64_t)); } a->data[a->len++] = val; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->cap = a->len + 4; n->len = a->len + 1; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); n->data[a->len] = val; return n; }\n";
  __auto_type p7 = "static uint64_t dirt_array_len(DirtArray* a) { return a ? a->len : 0; }\nstatic uint64_t dirt_array_get_u64(DirtArray* a, uint64_t i) { return (a && i < a->len) ? a->data[i] : 0; }\nstatic const char* dirt_array_get_str(DirtArray* a, uint64_t i) { return (a && i < a->len && a->data[i]) ? (const char*)(uintptr_t)a->data[i] : \"\"; }\nstatic DirtArray* dirt_array_set(DirtArray* a, uint64_t i, uint64_t v) { if (!a) return a; if (dirt_rc_is_unique(a)) { if (i < a->len) a->data[i] = v; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->len = a->len; n->cap = a->cap; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); if (i < n->len) n->data[i] = v; return n; }\n";
  __auto_type p8 = "static DirtMap* dirt_map_new(void) { DirtMap* m = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); m->len = 0; m->cap = 8; m->entries = (DirtMapEntry*)calloc(8, sizeof(DirtMapEntry)); return m; }\nstatic DirtMap* dirt_map_insert(DirtMap* m, const char* k, uint64_t v) { if (dirt_rc_is_unique(m)) { for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) { m->entries[i].val = v; return m; } } if (m->len >= m->cap) { m->cap = m->cap ? m->cap * 2 : 8; m->entries = (DirtMapEntry*)realloc(m->entries, m->cap * sizeof(DirtMapEntry)); } m->entries[m->len].key = k; m->entries[m->len].val = v; m->len++; return m; } DirtMap* n = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); n->cap = m->len + 8; n->len = m->len; n->entries = (DirtMapEntry*)malloc(n->cap * sizeof(DirtMapEntry)); if (m->len > 0) memcpy(n->entries, m->entries, m->len * sizeof(DirtMapEntry)); for (uint64_t i = 0; i < n->len; i++) { if (dirt_str_eq(n->entries[i].key, k)) { n->entries[i].val = v; return n; } } n->entries[n->len].key = k; n->entries[n->len].val = v; n->len++; return n; }\n";
  __auto_type p9 = "static bool dirt_map_contains(DirtMap* m, const char* k) { if (!m) return false; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return true; } return false; }\nstatic uint64_t dirt_map_len(DirtMap* m) { return m ? m->len : 0; }\nstatic uint64_t dirt_map_get_u64(DirtMap* m, const char* k) { if (!m) return 0; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return m->entries[i].val; } return 0; }\nstatic const char* dirt_map_get_str(DirtMap* m, const char* k) { if (!m) return \"\"; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k) && m->entries[i].val) return (const char*)(uintptr_t)m->entries[i].val; } return \"\"; }\n";
  __auto_type p10 = "static DirtBytes* dirt_bytes_from_str(const char* s) { size_t l = s ? strlen(s) : 0; DirtBytes* b = (DirtBytes*)dirt_rc_alloc_drop(sizeof(DirtBytes), dirt_bytes_drop); b->len = (uint64_t)l; b->data = (uint8_t*)malloc(l + 1); if (l) memcpy(b->data, s, l); b->data[l] = 0; return b; }\nstatic uint64_t dirt_bytes_len(DirtBytes* b) { return b ? b->len : 0; }\nstatic uint64_t dirt_str_len(const char* s) { return s ? (uint64_t)strlen(s) : 0; }\nstatic uint64_t dirt_str_byte_at(const char* s, uint64_t i) { if (!s) return 0; size_t l = strlen(s); return i < l ? (uint64_t)(unsigned char)s[i] : 0; }\n";
  __auto_type p11 = "static const char* dirt_u64_to_str(uint64_t n) { char* buf = dirt_str_alloc(32); snprintf(buf, 32, \"%llu\", (unsigned long long)n); return buf; }\nstatic const char* dirt_str_concat(const char* a, const char* b) { size_t la = a ? strlen(a) : 0, lb = b ? strlen(b) : 0; char* r = dirt_str_alloc(la + lb + 1); if (la) memcpy(r, a, la); if (lb) memcpy(r + la, b, lb); r[la + lb] = '\\0'; return r; }\nstatic const char* dirt_str_slice(const char* s, uint64_t start, uint64_t end) { size_t l = s ? strlen(s) : 0; if (start > l) start = l; if (end > l) end = l; if (end < start) end = start; size_t n = (size_t)(end - start); char* r = dirt_str_alloc(n + 1); if (n) memcpy(r, s + start, n); r[n] = '\\0'; return r; }\n";
  __auto_type p12 = "static bool dirt_str_contains(const char* s, const char* sub) { return s && sub && strstr(s, sub) != NULL; }\nstatic bool dirt_str_starts_with(const char* s, const char* pre) { return s && pre && strncmp(s, pre, strlen(pre)) == 0; }\nstatic int g_dirt_argc = 0;\nstatic char** g_dirt_argv = NULL;\nstatic uint64_t dirt_host_arg_count(void) { return (uint64_t)g_dirt_argc; }\nstatic const char* dirt_host_arg(uint64_t idx) { return (idx < (uint64_t)g_dirt_argc && g_dirt_argv) ? g_dirt_argv[idx] : \"\"; }\nstatic bool dirt_host_println(const char* s) { printf(\"%s\\n\", s ? s : \"\"); return true; }\n";
  __auto_type p13 = "static uint64_t dirt_host_clock_now(void) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL); }\nstatic const char* dirt_host_fs_read(const char* path) { FILE* f = fopen(path, \"rb\"); if (!f) return \"\"; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); char* buf = dirt_str_alloc((size_t)(sz > 0 ? sz : 0) + 1); if (sz > 0) { size_t _rd = fread(buf, 1, (size_t)sz, f); (void)_rd; } buf[sz > 0 ? sz : 0] = '\\0'; fclose(f); return buf; }\n";
  __auto_type p14 = "static bool dirt_host_fs_write(const char* path, const char* content) { FILE* f = fopen(path, \"wb\"); if (!f) return false; size_t len = strlen(content); bool ok = fwrite(content, 1, len, f) == len; fclose(f); return ok; }\nstatic int64_t dirt_host_compile_c(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp(\"clang\", \"clang\", \"-O3\", \"-Wno-parentheses-equality\", \"-Wl,--build-id=none\", c_path, \"-o\", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }\nstatic int64_t dirt_host_compile_wasm(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp(\"clang\", \"clang\", \"--target=wasm32\", \"-O3\", \"-Wno-parentheses-equality\", \"-nostdlib\", \"-Wl,--no-entry\", \"-Wl,--export-all\", c_path, \"-o\", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }\n";
  __auto_type p15 = "static const char* dirt_host_run_z3(const char* smt_path) { if (!smt_path) return \"error\"; int pfd[2]; if (pipe(pfd) != 0) return \"error\"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return \"error\"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); close(pfd[0]); close(pfd[1]); execlp(\"z3\", \"z3\", \"-T:1\", smt_path, (char*)NULL); _exit(127); } close(pfd[1]); char buf[256]; size_t total = 0; ssize_t n = 0; while (total + 1 < sizeof(buf) && (n = read(pfd[0], buf + total, sizeof(buf) - 1 - total)) > 0) total += (size_t)n; close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); buf[total] = '\\0'; size_t ll = 0; while (ll < total && buf[ll] != '\\n' && buf[ll] != '\\r') ll++; char* r = dirt_str_alloc(ll + 1); if (ll) memcpy(r, buf, ll); r[ll] = '\\0'; return r; }\n";
  __auto_type p16 = "static const char* dirt_host_run_bin_out(const char* bin, const char* a1, const char* a2, const char* a3, const char* a4, const char* a5) { if (!bin) return \"127\\n\"; int pfd[2]; if (pipe(pfd) != 0) return \"127\\n\"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return \"127\\n\"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); dup2(pfd[1], STDERR_FILENO); close(pfd[0]); close(pfd[1]); char* argv[7]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; if (a3 && a3[0]) argv[k++] = (char*)a3; if (a4 && a4[0]) argv[k++] = (char*)a4; if (a5 && a5[0]) argv[k++] = (char*)a5; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(pfd[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(pfd[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\\0'; } close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, \"%d\\n%s\", code, acc); free(acc); return r; }\n";
  __auto_type p17 = "static const char* dirt_host_sqlite_exec(const char* db_path, const char* sql, const char* p1, const char* p2, const char* p3) { if (!db_path || !sql) return \"ERROR\"; static void* sq_lib = NULL; if (!sq_lib) sq_lib = dlopen(\"libsqlite3.so.0\", RTLD_LAZY); if (!sq_lib) sq_lib = dlopen(\"libsqlite3.so\", RTLD_LAZY); if (!sq_lib) return \"ERROR\"; typedef int (*fn_open)(const char*, void**); typedef int (*fn_close)(void*); typedef int (*fn_prep)(void*, const char*, int, void**, const char**); typedef int (*fn_bcount)(void*); typedef int (*fn_btext)(void*, int, const char*, int, void(*)(void*)); typedef int (*fn_step)(void*); typedef int (*fn_ccount)(void*); typedef const unsigned char* (*fn_ctext)(void*, int); typedef int (*fn_fin)(void*); fn_open s_open = (fn_open)dlsym(sq_lib, \"sqlite3_open\"); fn_close s_close = (fn_close)dlsym(sq_lib, \"sqlite3_close\"); fn_prep s_prep = (fn_prep)dlsym(sq_lib, \"sqlite3_prepare_v2\"); fn_bcount s_bcount = (fn_bcount)dlsym(sq_lib, \"sqlite3_bind_parameter_count\"); fn_btext s_btext = (fn_btext)dlsym(sq_lib, \"sqlite3_bind_text\"); fn_step s_step = (fn_step)dlsym(sq_lib, \"sqlite3_step\"); fn_ccount s_ccount = (fn_ccount)dlsym(sq_lib, \"sqlite3_column_count\"); fn_ctext s_ctext = (fn_ctext)dlsym(sq_lib, \"sqlite3_column_text\"); fn_fin s_fin = (fn_fin)dlsym(sq_lib, \"sqlite3_finalize\"); if (!s_open || !s_close || !s_prep || !s_bcount || !s_btext || !s_step || !s_ccount || !s_ctext || !s_fin) return \"ERROR\"; void* db = NULL; if (s_open(db_path, &db) != 0) { if (db) s_close(db); return \"ERROR\"; } void* stmt = NULL; if (s_prep(db, sql, -1, &stmt, NULL) != 0) { s_close(db); return \"ERROR\"; } int bc = s_bcount(stmt); const char* ps[3] = { p1 ? p1 : \"\", p2 ? p2 : \"\", p3 ? p3 : \"\" }; for (int i = 1; i <= bc && i <= 3; i++) s_btext(stmt, i, ps[i - 1], -1, NULL); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; int rc = 0; int rows = 0; while ((rc = s_step(stmt)) == 100) { int cc = s_ccount(stmt); if (rows > 0) { if (len + 2 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } acc[len++] = '\\n'; } for (int c = 0; c < cc; c++) { const char* t = (const char*)s_ctext(stmt, c); if (!t) t = \"\"; size_t tl = strlen(t); while (len + tl + 4 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } if (c > 0) acc[len++] = '\\t'; memcpy(acc + len, t, tl); len += tl; } acc[len] = '\\0'; rows++; } s_fin(stmt); s_close(db); if (rc != 101) { free(acc); return \"ERROR\"; } if (rows == 0) { free(acc); return \"OK\"; } char* out = dirt_str_alloc(len + 1); memcpy(out, acc, len + 1); free(acc); return out; }\n\n";
  return dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(p1, p2), p3), p4), p5), p6), p7), p8), p9), p10), p11), p12), p13), p14), p15), p16), p17);
}

static CompileRes fn_u__compile_dirt_source(const char* src) {
  __auto_type ts = fn_u__lex_source(src);
  CompileRes _if10 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  CompileRes _st1 = {0};
  _st1.c_code = "";
  _st1.wasm_code = "";
  _st1.law_names = fn_u__empty_strs();
  _st1.law_smts = fn_u__empty_strs();
  _st1.err = (ts).err;
    _if10 = _st1;
  } else {
  SymTables _st2 = {0};
  _st2.eff_ret = fn_u__empty_str_map();
  _st2.eff_methods = fn_u__empty_str_map();
  _st2.layer_eff = fn_u__empty_str_map();
  _st2.layer_extern = fn_u__empty_u64_map();
  _st2.fn_ret = fn_u__empty_str_map();
  _st2.fn_needs = fn_u__empty_str_map();
  _st2.fn_export = fn_u__empty_u64_map();
  _st2.struct_fields = fn_u__empty_str_map();
  _st2.enum_set = fn_u__empty_u64_map();
  _st2.c_types = "";
  _st2.c_effs = "";
  _st2.c_fwd = "";
  _st2.wasm_fwd = "";
  _st2.smt_sorts = "";
  _st2.smt_ctors = "";
  _st2.main_ret = "";
  _st2.err = "";
  __auto_type init_syms = _st2;
  __auto_type syms = fn_u__collect_decls_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), ts, 0ULL, init_syms, 0ULL);
  CompileRes _if9 = {0};
  if ((!dirt_str_eq((syms).err, ""))) {
  CompileRes _st3 = {0};
  _st3.c_code = "";
  _st3.wasm_code = "";
  _st3.law_names = fn_u__empty_strs();
  _st3.law_smts = fn_u__empty_strs();
  _st3.err = (syms).err;
    _if9 = _st3;
  } else {
  __auto_type fr = fn_u__emit_fns_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), ts, 0ULL, syms, "", "", "", fn_u__empty_strs(), fn_u__empty_strs());
  CompileRes _if8 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if8 = fr;
  } else {
  const char* _if6 = {0};
  if (dirt_str_eq((syms).main_ret, "String")) {
    _if6 = "int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; printf(\"%s\\n\", fn_u__main()); return 0; }\n";
  } else {
  const char* _if5 = {0};
  if (dirt_str_eq((syms).main_ret, "U64")) {
    _if5 = "int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; return (int)fn_u__main(); }\n";
  } else {
  const char* _if4 = {0};
  if ((!dirt_str_eq((syms).main_ret, ""))) {
    _if4 = "int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; (void)fn_u__main(); return 0; }\n";
  } else {
    _if4 = "";
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
  __auto_type main_c = _if6;
  __auto_type gt = fn_u__collect_generic_typedefs_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), ts, 0ULL, fn_u__empty_u64_map(), "", "");
  __auto_type full = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(fn_u__emit_c_runtime(), (gt).pre), (syms).c_types), (gt).post), (syms).c_effs), "\n"), (syms).c_fwd), "\n"), (fr).c_code), main_c);
  __auto_type wasm_hdr = "#include <stdint.h>\n#include <stdbool.h>\n#define DIRT_EXPORT __attribute__((visibility(\"default\")))\n\n";
  __auto_type wasm_full = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(wasm_hdr, (gt).pre), (syms).c_types), (gt).post), (syms).wasm_fwd), "\n"), (fr).wasm_code);
  CompileRes _st7 = {0};
  _st7.c_code = full;
  _st7.wasm_code = wasm_full;
  _st7.law_names = (fr).law_names;
  _st7.law_smts = (fr).law_smts;
  _st7.err = "";
    _if8 = _st7;
  }
    _if9 = _if8;
  }
    _if10 = _if9;
  }
  return _if10;
}

static uint64_t fn_u__verify_laws_loop(uint64_t rem, uint64_t idx, DirtArray* law_names, DirtArray* law_smts, const char* tmp_prefix, const char* db_path, const char* branch) {
_tco:;
  uint64_t _if25 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(law_names)))) {
    _if25 = 0ULL;
  } else {
  __auto_type lname = dirt_array_get_str(law_names, idx);
  __auto_type smt = dirt_array_get_str(law_smts, idx);
  __auto_type sh = fn_u__content_hash(smt);
  const char* _if1 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Sqlite__exec(db_path, "SELECT status FROM verdicts WHERE branch = ?1 AND law_name = ?2 AND hash = ?3", branch, lname, sh);
  } else {
    _if1 = "";
  }
  __auto_type cached = _if1;
  uint64_t _if24 = {0};
  if (dirt_str_eq(cached, "pass")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _c = eff__Io__println(dirt_str_concat(dirt_str_concat("law_cached: ", lname), ",z3"));
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta6 = law_names;
  __auto_type _ta7 = law_smts;
  __auto_type _ta8 = tmp_prefix;
  __auto_type _ta9 = db_path;
  __auto_type _ta10 = branch;
  rem = _ta4;
  idx = _ta5;
  law_names = _ta6;
  law_smts = _ta7;
  tmp_prefix = _ta8;
  db_path = _ta9;
  branch = _ta10;
  goto _tco;
    _if24 = (uint64_t){0};
  } else {
  __auto_type smt_path = dirt_str_concat(dirt_str_concat(dirt_str_concat(tmp_prefix, "_"), dirt_u64_to_str((uint64_t)(idx))), ".smt2");
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if23 = {0};
  if ((eff__Fs__write_file(smt_path, smt) == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if23 = 3ULL;
  } else {
  if (!eff__Process__run_z3) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_z3(smt_path);
  uint64_t _if22 = {0};
  if (dirt_str_eq(res, "unsat")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("law_pass: ", lname), ",z3"));
  const char* _if11 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if11 = eff__Sqlite__exec(db_path, "INSERT OR REPLACE INTO verdicts(branch, law_name, hash, status) VALUES (?1, ?2, ?3, 'pass')", branch, lname, sh);
  } else {
    _if11 = "OK";
  }
  __auto_type _u = _if11;
  uint64_t _sa12 = (uint64_t)(rem);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type _ta14 = ((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13));
  __auto_type _ta15 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta16 = law_names;
  __auto_type _ta17 = law_smts;
  __auto_type _ta18 = tmp_prefix;
  __auto_type _ta19 = db_path;
  __auto_type _ta20 = branch;
  rem = _ta14;
  idx = _ta15;
  law_names = _ta16;
  law_smts = _ta17;
  tmp_prefix = _ta18;
  db_path = _ta19;
  branch = _ta20;
  goto _tco;
    _if22 = (uint64_t){0};
  } else {
  const char* _if21 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if21 = eff__Sqlite__exec(db_path, "INSERT OR REPLACE INTO verdicts(branch, law_name, hash, status) VALUES (?1, ?2, ?3, 'fail')", branch, lname, sh);
  } else {
    _if21 = "OK";
  }
  __auto_type _u = _if21;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: LawFalsified (", lname), ")"));
    _if22 = 6ULL;
  }
    _if23 = _if22;
  }
    _if24 = _if23;
  }
    _if25 = _if24;
  }
  return _if25;
}

static uint64_t fn_u__compile_file(const char* src, const char* out_path) {
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if5 = {0};
  if (dirt_str_starts_with((cr).err, "CommentsForbidden")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if5 = 2ULL;
  } else {
  uint64_t _if4 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if4 = 5ULL;
  } else {
  __auto_type vrc = fn_u__verify_laws_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, out_path, "", "");
  uint64_t _if3 = {0};
  if ((vrc != 0ULL)) {
    _if3 = vrc;
  } else {
  __auto_type c_path = dirt_str_concat(out_path, ".c");
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if2 = {0};
  if (eff__Fs__write_file(c_path, (cr).c_code)) {
  if (!eff__Process__compile_c) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rc = eff__Process__compile_c(c_path, out_path);
  uint64_t _if1 = {0};
  if ((rc == 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _ok = eff__Io__println("compiled_by_dirtc: ok");
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if1 = 4ULL;
  }
    _if2 = _if1;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if2 = 3ULL;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
  return _if5;
}

static SplitRes fn_u__split_decls_loop(uint64_t rem, const char* src, TokStream ts, uint64_t pos, uint64_t attr_start, bool has_attr, DirtArray* names, DirtArray* kinds, DirtArray* srcs, DirtArray* tstarts, DirtArray* tends, DirtMap* name_set) {
_tco:;
  SplitRes _if47 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  SplitRes _st1 = {0};
  _st1.names = names;
  _st1.kinds = kinds;
  _st1.srcs = srcs;
  _st1.tstarts = tstarts;
  _st1.tends = tends;
  _st1.name_set = name_set;
  _st1.err = "";
    _if47 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SplitRes _if46 = {0};
  if (dirt_str_eq(kw, "@")) {
  __auto_type p1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  uint64_t _if2 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 4ULL)) {
    _if2 = ((uint64_t)((uint64_t)(p1) + (uint64_t)(3ULL)));
  } else {
    _if2 = p1;
  }
  __auto_type p2 = _if2;
  uint64_t _if3 = {0};
  if (has_attr) {
    _if3 = attr_start;
  } else {
    _if3 = pos;
  }
  __auto_type as0 = _if3;
  uint64_t _sa4 = (uint64_t)(rem);
  uint64_t _sb5 = (uint64_t)(1ULL);
  __auto_type _ta6 = ((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5));
  __auto_type _ta7 = src;
  __auto_type _ta8 = ts;
  __auto_type _ta9 = p2;
  __auto_type _ta10 = as0;
  __auto_type _ta11 = true;
  __auto_type _ta12 = names;
  __auto_type _ta13 = kinds;
  __auto_type _ta14 = srcs;
  __auto_type _ta15 = tstarts;
  __auto_type _ta16 = tends;
  __auto_type _ta17 = name_set;
  rem = _ta6;
  src = _ta7;
  ts = _ta8;
  pos = _ta9;
  attr_start = _ta10;
  has_attr = _ta11;
  names = _ta12;
  kinds = _ta13;
  srcs = _ta14;
  tstarts = _ta15;
  tends = _ta16;
  name_set = _ta17;
  goto _tco;
    _if46 = (SplitRes){0};
  } else {
  uint64_t _if18 = {0};
  if (has_attr) {
    _if18 = attr_start;
  } else {
    _if18 = pos;
  }
  __auto_type st_tok = _if18;
  const char* _if19 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if19 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  } else {
    _if19 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  }
  __auto_type dname = _if19;
  uint64_t _if29 = {0};
  if (((dirt_str_eq(kw, "enum") || dirt_str_eq(kw, "struct")) || dirt_str_eq(kw, "effect"))) {
    _if29 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL);
  } else {
  uint64_t _if28 = {0};
  if (dirt_str_eq(kw, "error")) {
  uint64_t _if20 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL)) {
    _if20 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if20 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type pb = _if20;
    _if28 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pb) + (uint64_t)(1ULL))), 1ULL);
  } else {
  uint64_t _if27 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if27 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  } else {
  uint64_t _if26 = {0};
  if (dirt_str_eq(kw, "layer")) {
    _if26 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), 1ULL);
  } else {
  uint64_t _if25 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
  uint64_t _if21 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if21 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if21 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type pb = _if21;
    _if25 = fn_u__skip_braced(rem, ts, pb, 1ULL);
  } else {
  uint64_t _if24 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if23 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if23 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st22 = {0};
  _st22.pos = (tr).pos;
  _st22.stmts = "";
  _st22.expr = "";
  _st22.ty = "";
  _st22.counter = 0ULL;
  _st22.err = "";
    _if23 = _st22;
  }
  __auto_type nr = _if23;
    _if24 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), 1ULL);
  } else {
    _if24 = 0ULL;
  }
    _if25 = _if24;
  }
    _if26 = _if25;
  }
    _if27 = _if26;
  }
    _if28 = _if27;
  }
    _if29 = _if28;
  }
  __auto_type next_pos = _if29;
  SplitRes _if45 = {0};
  if ((next_pos == 0ULL)) {
  SplitRes _st30 = {0};
  _st30.names = names;
  _st30.kinds = kinds;
  _st30.srcs = srcs;
  _st30.tstarts = tstarts;
  _st30.tends = tends;
  _st30.name_set = name_set;
  _st30.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected declaration in split", "");
    _if45 = _st30;
  } else {
  __auto_type b0 = dirt_array_get_u64((ts).offsets, st_tok);
  __auto_type b1 = dirt_array_get_u64((ts).offsets, next_pos);
  __auto_type dsrc = dirt_str_slice(src, b0, b1);
  uint64_t _sa31 = (uint64_t)(rem);
  uint64_t _sb32 = (uint64_t)(1ULL);
  __auto_type _ta33 = ((_sa31 < _sb32) ? (uint64_t)0 : (uint64_t)(_sa31 - _sb32));
  __auto_type _ta34 = src;
  __auto_type _ta35 = ts;
  __auto_type _ta36 = next_pos;
  __auto_type _ta37 = 0ULL;
  __auto_type _ta38 = false;
  __auto_type _ta39 = dirt_array_push(names, (uint64_t)(uintptr_t)(dname));
  __auto_type _ta40 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(kw));
  __auto_type _ta41 = dirt_array_push(srcs, (uint64_t)(uintptr_t)(dsrc));
  __auto_type _ta42 = dirt_array_push(tstarts, (uint64_t)(uintptr_t)(st_tok));
  __auto_type _ta43 = dirt_array_push(tends, (uint64_t)(uintptr_t)(next_pos));
  __auto_type _ta44 = dirt_map_insert(name_set, dname, (uint64_t)(uintptr_t)(1ULL));
  rem = _ta33;
  src = _ta34;
  ts = _ta35;
  pos = _ta36;
  attr_start = _ta37;
  has_attr = _ta38;
  names = _ta39;
  kinds = _ta40;
  srcs = _ta41;
  tstarts = _ta42;
  tends = _ta43;
  name_set = _ta44;
  goto _tco;
    _if45 = (SplitRes){0};
  }
    _if46 = _if45;
  }
    _if47 = _if46;
  }
  return _if47;
}

static uint64_t fn_u__index_def_deps_loop(uint64_t rem, const char* db, const char* branch, const char* dname, TokStream ts, uint64_t pos, uint64_t end_pos, DirtMap* name_set, DirtMap* seen) {
_tco:;
  uint64_t _if24 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if24 = 0ULL;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  uint64_t _if23 = {0};
  if (((((k == 1ULL) && (!dirt_str_eq(txt, dname))) && dirt_map_contains(name_set, txt)) && (dirt_map_contains(seen, txt) == false))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _i = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO def_deps(branch, def_name, dep_name) VALUES (?1, ?2, ?3)", branch, dname, txt);
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = db;
  __auto_type _ta5 = branch;
  __auto_type _ta6 = dname;
  __auto_type _ta7 = ts;
  __auto_type _ta8 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta9 = end_pos;
  __auto_type _ta10 = name_set;
  __auto_type _ta11 = dirt_map_insert(seen, txt, (uint64_t)(uintptr_t)(1ULL));
  rem = _ta3;
  db = _ta4;
  branch = _ta5;
  dname = _ta6;
  ts = _ta7;
  pos = _ta8;
  end_pos = _ta9;
  name_set = _ta10;
  seen = _ta11;
  goto _tco;
    _if23 = (uint64_t){0};
  } else {
  uint64_t _sa12 = (uint64_t)(rem);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type _ta14 = ((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13));
  __auto_type _ta15 = db;
  __auto_type _ta16 = branch;
  __auto_type _ta17 = dname;
  __auto_type _ta18 = ts;
  __auto_type _ta19 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta20 = end_pos;
  __auto_type _ta21 = name_set;
  __auto_type _ta22 = seen;
  rem = _ta14;
  db = _ta15;
  branch = _ta16;
  dname = _ta17;
  ts = _ta18;
  pos = _ta19;
  end_pos = _ta20;
  name_set = _ta21;
  seen = _ta22;
  goto _tco;
    _if23 = (uint64_t){0};
  }
    _if24 = _if23;
  }
  return _if24;
}

static uint64_t fn_u__store_split_defs_loop(uint64_t rem, uint64_t idx, const char* db, const char* branch, TokStream ts, SplitRes sr) {
_tco:;
  uint64_t _if11 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len((sr).names)))) {
    _if11 = 0ULL;
  } else {
  __auto_type dname = dirt_array_get_str((sr).names, idx);
  __auto_type dkind = dirt_array_get_str((sr).kinds, idx);
  __auto_type dsrc = dirt_array_get_str((sr).srcs, idx);
  __auto_type dh = fn_u__content_hash(dsrc);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r1 = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO defs(branch, name, kind, hash, ord, src) VALUES (?1, ?2, ?3, '', 0, '')", branch, dname, dkind);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r2a = eff__Sqlite__exec(db, "UPDATE defs SET hash = ?1 WHERE branch = ?2 AND name = ?3", dh, branch, dname);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r2b = eff__Sqlite__exec(db, "UPDATE defs SET ord = CAST(?1 AS INTEGER) WHERE branch = ?2 AND name = ?3", dirt_u64_to_str((uint64_t)(idx)), branch, dname);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r3 = eff__Sqlite__exec(db, "UPDATE defs SET src = ?1 WHERE branch = ?2 AND name = ?3", dsrc, branch, dname);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _dd = eff__Sqlite__exec(db, "DELETE FROM def_deps WHERE branch = ?1 AND def_name = ?2", branch, dname, "");
  __auto_type t0 = dirt_array_get_u64((sr).tstarts, idx);
  __auto_type t1 = dirt_array_get_u64((sr).tends, idx);
  uint64_t _sa1 = (uint64_t)(t1);
  uint64_t _sb2 = (uint64_t)(t0);
  __auto_type _ix = fn_u__index_def_deps_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), db, branch, dname, ts, t0, t1, (sr).name_set, fn_u__empty_u64_map());
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta7 = db;
  __auto_type _ta8 = branch;
  __auto_type _ta9 = ts;
  __auto_type _ta10 = sr;
  rem = _ta5;
  idx = _ta6;
  db = _ta7;
  branch = _ta8;
  ts = _ta9;
  sr = _ta10;
  goto _tco;
    _if11 = (uint64_t){0};
  }
  return _if11;
}

static uint64_t fn_u__db_init(const char* db) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _wal = eff__Sqlite__exec(db, "PRAGMA journal_mode=WAL", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r1 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS defs (branch TEXT NOT NULL, name TEXT NOT NULL, kind TEXT NOT NULL DEFAULT 'module', hash TEXT NOT NULL, ord INTEGER NOT NULL DEFAULT 0, src TEXT NOT NULL, PRIMARY KEY (branch, name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r1b = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS def_deps (branch TEXT NOT NULL, def_name TEXT NOT NULL, dep_name TEXT NOT NULL, PRIMARY KEY (branch, def_name, dep_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS verdicts (branch TEXT NOT NULL, law_name TEXT NOT NULL, hash TEXT NOT NULL DEFAULT '', status TEXT NOT NULL, PRIMARY KEY (branch, law_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r3 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS branches (name TEXT PRIMARY KEY)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r4 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS snapshots (id INTEGER PRIMARY KEY AUTOINCREMENT, branch TEXT NOT NULL, action TEXT NOT NULL, detail TEXT NOT NULL)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r5 = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES ('main')", "", "", "");
  uint64_t _if1 = {0};
  if ((((((dirt_str_starts_with(r1, "ERROR") || dirt_str_starts_with(r1b, "ERROR")) || dirt_str_starts_with(r2, "ERROR")) || dirt_str_starts_with(r3, "ERROR")) || dirt_str_starts_with(r4, "ERROR")) || dirt_str_starts_with(r5, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbInitFailed");
    _if1 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat("initialized: ", db));
    _if1 = 0ULL;
  }
  return _if1;
}

static uint64_t fn_u__db_tee_batch(const char* db, const char* branch, const char* file_path) {
  uint64_t _if4 = {0};
  if (dirt_str_eq(branch, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if4 = 7ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(file_path);
  __auto_type ts = fn_u__lex_source(src);
  uint64_t _if3 = {0};
  if (dirt_str_starts_with((ts).err, "CommentsForbidden")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if3 = 2ULL;
  } else {
  uint64_t _if2 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if2 = 5ULL;
  } else {
  __auto_type sr = fn_u__split_decls_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), src, ts, 0ULL, 0ULL, false, fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_u64s(), fn_u__empty_u64s(), fn_u__empty_u64_map());
  uint64_t _if1 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (sr).err));
    _if1 = 5ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _b = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES (?1)", branch, "", "");
  __auto_type _st = fn_u__store_split_defs_loop(((uint64_t)((uint64_t)(dirt_array_len((sr).names)) + (uint64_t)(1ULL))), 0ULL, db, branch, ts, sr);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _sn = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'tee-batch', ?2)", branch, dirt_str_concat(dirt_u64_to_str((uint64_t)(dirt_array_len((sr).names))), " defs"), "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("stored_batch: ", branch), " ("), dirt_u64_to_str((uint64_t)(dirt_array_len((sr).names)))), " defs)"));
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
  return _if4;
}

static uint64_t fn_u__db_tee(const char* db, const char* branch, const char* name, const char* file_path) {
  uint64_t _if4 = {0};
  if (dirt_str_eq(branch, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if4 = 7ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(file_path);
  __auto_type ts = fn_u__lex_source(src);
  uint64_t _if3 = {0};
  if (dirt_str_starts_with((ts).err, "CommentsForbidden")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if3 = 2ULL;
  } else {
  uint64_t _if2 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if2 = 5ULL;
  } else {
  __auto_type h = fn_u__content_hash(src);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _b = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES (?1)", branch, "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO defs(branch, name, kind, hash, ord, src) VALUES (?1, ?2, 'module', ?3, 0, '')", branch, name, h);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2 = eff__Sqlite__exec(db, "UPDATE defs SET src = ?1 WHERE branch = ?2 AND name = ?3", src, branch, name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _s = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'tee', ?2)", branch, dirt_str_concat(dirt_str_concat(name, "@"), h), "");
  uint64_t _if1 = {0};
  if ((dirt_str_starts_with(r, "ERROR") || dirt_str_starts_with(r2, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if1 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("stored: ", branch), "/"), name), " ("), h), ")"));
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
  return _if4;
}

static uint64_t fn_u__db_mv(const char* db, const char* branch, const char* old_name, const char* new_name) {
  uint64_t _if2 = {0};
  if (dirt_str_eq(branch, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if2 = 7ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "UPDATE defs SET name = ?1 WHERE branch = ?2 AND name = ?3", new_name, branch, old_name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _d1 = eff__Sqlite__exec(db, "UPDATE def_deps SET def_name = ?1 WHERE branch = ?2 AND def_name = ?3", new_name, branch, old_name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _d2 = eff__Sqlite__exec(db, "UPDATE def_deps SET dep_name = ?1 WHERE branch = ?2 AND dep_name = ?3", new_name, branch, old_name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _s = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'mv', ?2)", branch, dirt_str_concat(dirt_str_concat(old_name, "->"), new_name), "");
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if1 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("renamed: ", old_name), " -> "), new_name));
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__db_rm(const char* db, const char* branch, const char* name) {
  uint64_t _if2 = {0};
  if (dirt_str_eq(branch, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if2 = 7ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "DELETE FROM defs WHERE branch = ?1 AND name = ?2", branch, name, "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _d = eff__Sqlite__exec(db, "DELETE FROM def_deps WHERE branch = ?1 AND (def_name = ?2 OR dep_name = ?2)", branch, name, "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _s = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'rm', ?2)", branch, name, "");
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if1 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat("removed: ", name));
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__db_deps(const char* db, const char* branch, const char* name) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "WITH RECURSIVE r(dep) AS (SELECT dep_name FROM def_deps WHERE branch = ?1 AND def_name = ?2 UNION SELECT d.dep_name FROM def_deps d JOIN r ON d.def_name = r.dep WHERE d.branch = ?1) SELECT dep FROM r ORDER BY dep", branch, name, "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
  return 0ULL;
}

static uint64_t fn_u__db_callers(const char* db, const char* branch, const char* name) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "WITH RECURSIVE r(caller) AS (SELECT def_name FROM def_deps WHERE branch = ?1 AND dep_name = ?2 UNION SELECT d.def_name FROM def_deps d JOIN r ON d.dep_name = r.caller WHERE d.branch = ?1) SELECT caller FROM r ORDER BY caller", branch, name, "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
  return 0ULL;
}

static const char* fn_u__db_load_branch_src(const char* db, const char* branch) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  return eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 ORDER BY CASE kind WHEN 'effect' THEN 1 WHEN 'extern' THEN 2 WHEN 'enum' THEN 3 WHEN 'struct' THEN 4 WHEN 'error' THEN 5 WHEN 'layer' THEN 6 WHEN 'fn' THEN 7 WHEN 'law' THEN 8 ELSE 9 END, ord, name", branch, "", "");
}

static uint64_t fn_u__db_sql(const char* db, const char* query) {
  uint64_t _if2 = {0};
  if ((((dirt_str_starts_with(query, "SELECT ") || dirt_str_starts_with(query, "select ")) || dirt_str_starts_with(query, "WITH ")) || dirt_str_starts_with(query, "with "))) {
  uint64_t _if1 = {0};
  if (dirt_str_contains(query, ";")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ReadOnlySql");
    _if1 = 7ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, query, "", "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
    _if1 = 0ULL;
  }
    _if2 = _if1;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ReadOnlySql");
    _if2 = 7ULL;
  }
  return _if2;
}

static uint64_t fn_u__db_check(const char* db, const char* branch) {
  __auto_type src = fn_u__db_load_branch_src(db, branch);
  uint64_t _if3 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if3 = 3ULL;
  } else {
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if2 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if2 = 5ULL;
  } else {
  __auto_type vrc = fn_u__verify_laws_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, dirt_str_concat(db, ".check"), db, branch);
  uint64_t _if1 = {0};
  if ((vrc != 0ULL)) {
    _if1 = vrc;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("check: ok");
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
  return _if3;
}

static uint64_t fn_u__db_merge(const char* db, const char* src_branch) {
  __auto_type crc = fn_u__db_check(db, src_branch);
  uint64_t _if2 = {0};
  if ((crc != 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: UnverifiedMerge");
    _if2 = crc;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO defs(branch, name, kind, hash, ord, src) SELECT 'main', name, kind, hash, ord, src FROM defs WHERE branch = ?1", src_branch, "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _rd = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO def_deps(branch, def_name, dep_name) SELECT 'main', def_name, dep_name FROM def_deps WHERE branch = ?1", src_branch, "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _rv = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO verdicts(branch, law_name, hash, status) SELECT 'main', law_name, hash, status FROM verdicts WHERE branch = ?1", src_branch, "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _s = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES ('main', 'merge', ?1)", src_branch, "", "");
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbMergeFailed");
    _if1 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("merged: ", src_branch), " -> main"));
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__db_build(const char* db, const char* branch, const char* out_path) {
  __auto_type src = fn_u__db_load_branch_src(db, branch);
  uint64_t _if5 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if5 = 3ULL;
  } else {
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if4 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if4 = 5ULL;
  } else {
  __auto_type vrc = fn_u__verify_laws_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, out_path, db, branch);
  uint64_t _if3 = {0};
  if ((vrc != 0ULL)) {
    _if3 = vrc;
  } else {
  __auto_type c_path = dirt_str_concat(out_path, ".c");
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if2 = {0};
  if (eff__Fs__write_file(c_path, (cr).c_code)) {
  if (!eff__Process__compile_c) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rc = eff__Process__compile_c(c_path, out_path);
  uint64_t _if1 = {0};
  if ((rc == 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _ok = eff__Io__println("compiled_by_dirtc: ok");
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if1 = 4ULL;
  }
    _if2 = _if1;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if2 = 3ULL;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
  return _if5;
}

static uint64_t fn_u__db_build_wasm(const char* db, const char* branch, const char* out_path) {
  __auto_type src = fn_u__db_load_branch_src(db, branch);
  uint64_t _if5 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if5 = 3ULL;
  } else {
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if4 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if4 = 5ULL;
  } else {
  __auto_type vrc = fn_u__verify_laws_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, out_path, db, branch);
  uint64_t _if3 = {0};
  if ((vrc != 0ULL)) {
    _if3 = vrc;
  } else {
  __auto_type c_path = dirt_str_concat(out_path, ".c");
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if2 = {0};
  if (eff__Fs__write_file(c_path, (cr).wasm_code)) {
  if (!eff__Process__compile_wasm) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rc = eff__Process__compile_wasm(c_path, out_path);
  uint64_t _if1 = {0};
  if ((rc == 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _ok = eff__Io__println("compiled_wasm_by_dirtc: ok");
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if1 = 4ULL;
  }
    _if2 = _if1;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if2 = 3ULL;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
  return _if5;
}

static uint64_t fn_u__print_guide() {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("dirt: self-hosted verified DB-native language (zero comments, Z3 laws, static capabilities)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("cli: init|branch|tee|tee-batch|ls|cat|deps|callers|mv|rm|diff|log|sql|dump|check|merge|build|build-wasm|guide");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("syntax: fn name(+x: T) -> R needs { Eff } { ... } | law f(x: T) -> { lhs == rhs }");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("rules: no // or /* comments | +x for reusable non-copy | sat_sub(k>=1) recursion | main protected");
  return 0ULL;
}

static uint64_t fn_u__run_compiler() {
  if (!eff__Args__arg_count) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type argc = eff__Args__arg_count();
  uint64_t _if24 = {0};
  if ((argc < 2ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt <in.dirt> <out.bin> | dirt guide | dirt init|branch|tee|tee-batch|ls|cat|deps|callers|mv|rm|diff|log|sql|dump|check|merge|build|build-wasm ...");
    _if24 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type cmd = eff__Args__arg(1ULL);
  uint64_t _if23 = {0};
  if (dirt_str_eq(cmd, "guide")) {
    _if23 = fn_u__print_guide();
  } else {
  uint64_t _if22 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt <cmd> <db> ...");
    _if22 = 1ULL;
  } else {
  uint64_t _if21 = {0};
  if (dirt_str_eq(cmd, "init")) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if21 = fn_u__db_init(eff__Args__arg(2ULL));
  } else {
  uint64_t _if20 = {0};
  if ((dirt_str_eq(cmd, "branch") && (argc >= 4ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sub = eff__Args__arg(2ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(3ULL);
  uint64_t _if2 = {0};
  if (dirt_str_eq(sub, "list")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "SELECT name FROM branches ORDER BY name", "", "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
    _if2 = 0ULL;
  } else {
  uint64_t _if1 = {0};
  if ((dirt_str_eq(sub, "create") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type b = eff__Args__arg(4ULL);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES (?1)", b, "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat("branch_created: ", b));
    _if1 = 0ULL;
  } else {
    _if1 = 1ULL;
  }
    _if2 = _if1;
  }
    _if20 = _if2;
  } else {
  uint64_t _if19 = {0};
  if ((dirt_str_eq(cmd, "tee") && (argc >= 6ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if19 = fn_u__db_tee(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  } else {
  uint64_t _if18 = {0};
  if ((dirt_str_eq(cmd, "tee-batch") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if18 = fn_u__db_tee_batch(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  uint64_t _if17 = {0};
  if ((dirt_str_eq(cmd, "ls") && (argc >= 4ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT name FROM defs WHERE branch = ?1 ORDER BY name", eff__Args__arg(3ULL), "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
    _if17 = 0ULL;
  } else {
  uint64_t _if16 = {0};
  if ((dirt_str_eq(cmd, "cat") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", eff__Args__arg(3ULL), eff__Args__arg(4ULL), "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(src);
    _if16 = 0ULL;
  } else {
  uint64_t _if15 = {0};
  if ((dirt_str_eq(cmd, "deps") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if15 = fn_u__db_deps(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  uint64_t _if14 = {0};
  if ((dirt_str_eq(cmd, "callers") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if14 = fn_u__db_callers(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  uint64_t _if13 = {0};
  if ((dirt_str_eq(cmd, "mv") && (argc >= 6ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if13 = fn_u__db_mv(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  } else {
  uint64_t _if12 = {0};
  if ((dirt_str_eq(cmd, "rm") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if12 = fn_u__db_rm(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  uint64_t _if11 = {0};
  if ((dirt_str_eq(cmd, "diff") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT a.name, a.hash, COALESCE(b.hash, 'MISSING') FROM defs a LEFT JOIN defs b ON a.name = b.name AND b.branch = ?2 WHERE a.branch = ?1 AND a.hash != COALESCE(b.hash, '') ORDER BY a.name", eff__Args__arg(3ULL), eff__Args__arg(4ULL), "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
    _if11 = 0ULL;
  } else {
  uint64_t _if10 = {0};
  if ((dirt_str_eq(cmd, "log") && (argc >= 3ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT id, branch, action, detail FROM snapshots ORDER BY id DESC LIMIT 20", "", "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
    _if10 = 0ULL;
  } else {
  uint64_t _if9 = {0};
  if ((dirt_str_eq(cmd, "sql") && (argc >= 4ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if9 = fn_u__db_sql(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  } else {
  uint64_t _if8 = {0};
  if ((dirt_str_eq(cmd, "dump") && (argc >= 4ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = fn_u__db_load_branch_src(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if3 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if3 = 5ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println((cr).c_code);
    _if3 = 0ULL;
  }
    _if8 = _if3;
  } else {
  uint64_t _if7 = {0};
  if ((dirt_str_eq(cmd, "check") && (argc >= 4ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if7 = fn_u__db_check(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  } else {
  uint64_t _if6 = {0};
  if ((dirt_str_eq(cmd, "merge") && (argc >= 4ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if6 = fn_u__db_merge(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  } else {
  uint64_t _if5 = {0};
  if ((dirt_str_eq(cmd, "build") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if5 = fn_u__db_build(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  uint64_t _if4 = {0};
  if ((dirt_str_eq(cmd, "build-wasm") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if4 = fn_u__db_build_wasm(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type in_path = eff__Args__arg(1ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type out_path = eff__Args__arg(2ULL);
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(in_path);
    _if4 = fn_u__compile_file(src, out_path);
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
    _if9 = _if8;
  }
    _if10 = _if9;
  }
    _if11 = _if10;
  }
    _if12 = _if11;
  }
    _if13 = _if12;
  }
    _if14 = _if13;
  }
    _if15 = _if14;
  }
    _if16 = _if15;
  }
    _if17 = _if16;
  }
    _if18 = _if17;
  }
    _if19 = _if18;
  }
    _if20 = _if19;
  }
    _if21 = _if20;
  }
    _if22 = _if21;
  }
    _if23 = _if22;
  }
    _if24 = _if23;
  }
  return _if24;
}

static uint64_t fn_u__main() {
  __auto_type _sav1 = eff__Fs__read_file;
  eff__Fs__read_file = dirt_host_fs_read;
  __auto_type _sav2 = eff__Fs__write_file;
  eff__Fs__write_file = dirt_host_fs_write;
  __auto_type _sav3 = eff__Process__compile_c;
  eff__Process__compile_c = dirt_host_compile_c;
  __auto_type _sav4 = eff__Process__compile_wasm;
  eff__Process__compile_wasm = dirt_host_compile_wasm;
  __auto_type _sav5 = eff__Process__run_z3;
  eff__Process__run_z3 = dirt_host_run_z3;
  __auto_type _sav6 = eff__Process__run_bin_out;
  eff__Process__run_bin_out = dirt_host_run_bin_out;
  __auto_type _sav7 = eff__Sqlite__exec;
  eff__Sqlite__exec = dirt_host_sqlite_exec;
  __auto_type _sav8 = eff__Args__arg_count;
  eff__Args__arg_count = dirt_host_arg_count;
  __auto_type _sav9 = eff__Args__arg;
  eff__Args__arg = dirt_host_arg;
  __auto_type _sav10 = eff__Io__println;
  eff__Io__println = dirt_host_println;
  __auto_type _prov11 = fn_u__run_compiler();
  eff__Io__println = _sav10;
  __auto_type _prov12 = _prov11;
  eff__Args__arg_count = _sav8;
  eff__Args__arg = _sav9;
  __auto_type _prov13 = _prov12;
  eff__Sqlite__exec = _sav7;
  __auto_type _prov14 = _prov13;
  eff__Process__compile_c = _sav3;
  eff__Process__compile_wasm = _sav4;
  eff__Process__run_z3 = _sav5;
  eff__Process__run_bin_out = _sav6;
  __auto_type _prov15 = _prov14;
  eff__Fs__read_file = _sav1;
  eff__Fs__write_file = _sav2;
  return _prov15;
}

int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; return (int)fn_u__main(); }
