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
static const char* dirt_host_fs_read(const char* path) { FILE* f = fopen(path, "rb"); if (!f) return ""; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); char* buf = dirt_str_alloc((size_t)(sz > 0 ? sz : 0) + 1); if (sz > 0) (void)fread(buf, 1, (size_t)sz, f); buf[sz > 0 ? sz : 0] = '\0'; fclose(f); return buf; }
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
  const char* err;
} TokStream;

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
static TokStream fn_u__lex_loop(uint64_t rem, const char* src, uint64_t pos, uint64_t line, uint64_t col, DirtArray* kinds, DirtArray* texts, DirtArray* lines, DirtArray* cols);
static TokStream fn_u__lex_source(const char* src);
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
static ExprRes fn_u__collect_enum_variants(uint64_t rem, TokStream ts, uint64_t pos, const char* ename, uint64_t idx, const char* c_acc, const char* smt_acc);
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
static uint64_t fn_u__db_init(const char* db);
static uint64_t fn_u__db_tee(const char* db, const char* branch, const char* name, const char* file_path);
static uint64_t fn_u__db_mv(const char* db, const char* branch, const char* old_name, const char* new_name);
static uint64_t fn_u__db_rm(const char* db, const char* branch, const char* name);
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

static TokStream fn_u__lex_loop(uint64_t rem, const char* src, uint64_t pos, uint64_t line, uint64_t col, DirtArray* kinds, DirtArray* texts, DirtArray* lines, DirtArray* cols) {
_tco:;
  TokStream _if201 = {0};
  if ((rem == 0ULL)) {
  TokStream _st1 = {0};
  _st1.kinds = dirt_array_push(kinds, (uint64_t)(uintptr_t)(0ULL));
  _st1.texts = dirt_array_push(texts, (uint64_t)(uintptr_t)(""));
  _st1.lines = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  _st1.cols = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  _st1.err = "";
    _if201 = _st1;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  TokStream _if200 = {0};
  if ((b == 0ULL)) {
  TokStream _st2 = {0};
  _st2.kinds = dirt_array_push(kinds, (uint64_t)(uintptr_t)(0ULL));
  _st2.texts = dirt_array_push(texts, (uint64_t)(uintptr_t)(""));
  _st2.lines = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  _st2.cols = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  _st2.err = "";
    _if200 = _st2;
  } else {
  TokStream _if199 = {0};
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
  rem = _ta5;
  src = _ta6;
  pos = _ta7;
  line = _ta8;
  col = _ta9;
  kinds = _ta10;
  texts = _ta11;
  lines = _ta12;
  cols = _ta13;
  goto _tco;
    _if199 = (TokStream){0};
  } else {
  TokStream _if198 = {0};
  if ((b == 47ULL)) {
  __auto_type b2 = dirt_str_byte_at(src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  TokStream _if16 = {0};
  if (((b2 == 47ULL) || (b2 == 42ULL))) {
  TokStream _st14 = {0};
  _st14.kinds = kinds;
  _st14.texts = texts;
  _st14.lines = lines;
  _st14.cols = cols;
  _st14.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("CommentsForbidden at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": code comments are banned (Axiom A2)");
    _if16 = _st14;
  } else {
  TokStream _st15 = {0};
  _st15.kinds = kinds;
  _st15.texts = texts;
  _st15.lines = lines;
  _st15.cols = cols;
  _st15.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("SyntaxError at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": unexpected '/'");
    _if16 = _st15;
  }
    _if198 = _if16;
  } else {
  TokStream _if197 = {0};
  if ((b == 34ULL)) {
  __auto_type end = fn_u__scan_str(rem, src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), false);
  TokStream _if31 = {0};
  if ((end == 0ULL)) {
  TokStream _st17 = {0};
  _st17.kinds = kinds;
  _st17.texts = texts;
  _st17.lines = lines;
  _st17.cols = cols;
  _st17.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("SyntaxError at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": unterminated string literal");
    _if31 = _st17;
  } else {
  __auto_type raw = dirt_str_slice(src, pos, end);
  uint64_t _sa18 = (uint64_t)(rem);
  uint64_t _sb19 = (uint64_t)(1ULL);
  uint64_t _sa24 = (uint64_t)(end);
  uint64_t _sb25 = (uint64_t)(pos);
  __auto_type _ta20 = ((_sa18 < _sb19) ? (uint64_t)0 : (uint64_t)(_sa18 - _sb19));
  __auto_type _ta21 = src;
  __auto_type _ta22 = end;
  __auto_type _ta23 = line;
  __auto_type _ta26 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa24 < _sb25) ? (uint64_t)0 : (uint64_t)(_sa24 - _sb25)))));
  __auto_type _ta27 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(3ULL));
  __auto_type _ta28 = dirt_array_push(texts, (uint64_t)(uintptr_t)(raw));
  __auto_type _ta29 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta30 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta20;
  src = _ta21;
  pos = _ta22;
  line = _ta23;
  col = _ta26;
  kinds = _ta27;
  texts = _ta28;
  lines = _ta29;
  cols = _ta30;
  goto _tco;
    _if31 = (TokStream){0};
  }
    _if197 = _if31;
  } else {
  TokStream _if196 = {0};
  if (fn_u__is_digit(b)) {
  __auto_type end = fn_u__scan_int(rem, src, pos);
  __auto_type lit = dirt_str_slice(src, pos, end);
  uint64_t _sa32 = (uint64_t)(rem);
  uint64_t _sb33 = (uint64_t)(1ULL);
  uint64_t _sa38 = (uint64_t)(end);
  uint64_t _sb39 = (uint64_t)(pos);
  __auto_type _ta34 = ((_sa32 < _sb33) ? (uint64_t)0 : (uint64_t)(_sa32 - _sb33));
  __auto_type _ta35 = src;
  __auto_type _ta36 = end;
  __auto_type _ta37 = line;
  __auto_type _ta40 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa38 < _sb39) ? (uint64_t)0 : (uint64_t)(_sa38 - _sb39)))));
  __auto_type _ta41 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(2ULL));
  __auto_type _ta42 = dirt_array_push(texts, (uint64_t)(uintptr_t)(lit));
  __auto_type _ta43 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta44 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta34;
  src = _ta35;
  pos = _ta36;
  line = _ta37;
  col = _ta40;
  kinds = _ta41;
  texts = _ta42;
  lines = _ta43;
  cols = _ta44;
  goto _tco;
    _if196 = (TokStream){0};
  } else {
  TokStream _if195 = {0};
  if (fn_u__is_ident_start(b)) {
  __auto_type end = fn_u__scan_ident(rem, src, pos);
  __auto_type id = dirt_str_slice(src, pos, end);
  uint64_t _sa45 = (uint64_t)(rem);
  uint64_t _sb46 = (uint64_t)(1ULL);
  uint64_t _sa51 = (uint64_t)(end);
  uint64_t _sb52 = (uint64_t)(pos);
  __auto_type _ta47 = ((_sa45 < _sb46) ? (uint64_t)0 : (uint64_t)(_sa45 - _sb46));
  __auto_type _ta48 = src;
  __auto_type _ta49 = end;
  __auto_type _ta50 = line;
  __auto_type _ta53 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa51 < _sb52) ? (uint64_t)0 : (uint64_t)(_sa51 - _sb52)))));
  __auto_type _ta54 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(1ULL));
  __auto_type _ta55 = dirt_array_push(texts, (uint64_t)(uintptr_t)(id));
  __auto_type _ta56 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta57 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta47;
  src = _ta48;
  pos = _ta49;
  line = _ta50;
  col = _ta53;
  kinds = _ta54;
  texts = _ta55;
  lines = _ta56;
  cols = _ta57;
  goto _tco;
    _if195 = (TokStream){0};
  } else {
  __auto_type b2 = dirt_str_byte_at(src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  TokStream _if194 = {0};
  if (((b == 58ULL) && (b2 == 58ULL))) {
  uint64_t _sa58 = (uint64_t)(rem);
  uint64_t _sb59 = (uint64_t)(1ULL);
  __auto_type _ta60 = ((_sa58 < _sb59) ? (uint64_t)0 : (uint64_t)(_sa58 - _sb59));
  __auto_type _ta61 = src;
  __auto_type _ta62 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta63 = line;
  __auto_type _ta64 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta65 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(12ULL));
  __auto_type _ta66 = dirt_array_push(texts, (uint64_t)(uintptr_t)("::"));
  __auto_type _ta67 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta68 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta60;
  src = _ta61;
  pos = _ta62;
  line = _ta63;
  col = _ta64;
  kinds = _ta65;
  texts = _ta66;
  lines = _ta67;
  cols = _ta68;
  goto _tco;
    _if194 = (TokStream){0};
  } else {
  TokStream _if193 = {0};
  if (((b == 45ULL) && (b2 == 62ULL))) {
  uint64_t _sa69 = (uint64_t)(rem);
  uint64_t _sb70 = (uint64_t)(1ULL);
  __auto_type _ta71 = ((_sa69 < _sb70) ? (uint64_t)0 : (uint64_t)(_sa69 - _sb70));
  __auto_type _ta72 = src;
  __auto_type _ta73 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta74 = line;
  __auto_type _ta75 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta76 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(15ULL));
  __auto_type _ta77 = dirt_array_push(texts, (uint64_t)(uintptr_t)("->"));
  __auto_type _ta78 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta79 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta71;
  src = _ta72;
  pos = _ta73;
  line = _ta74;
  col = _ta75;
  kinds = _ta76;
  texts = _ta77;
  lines = _ta78;
  cols = _ta79;
  goto _tco;
    _if193 = (TokStream){0};
  } else {
  TokStream _if192 = {0};
  if (((b == 61ULL) && (b2 == 62ULL))) {
  uint64_t _sa80 = (uint64_t)(rem);
  uint64_t _sb81 = (uint64_t)(1ULL);
  __auto_type _ta82 = ((_sa80 < _sb81) ? (uint64_t)0 : (uint64_t)(_sa80 - _sb81));
  __auto_type _ta83 = src;
  __auto_type _ta84 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta85 = line;
  __auto_type _ta86 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta87 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(16ULL));
  __auto_type _ta88 = dirt_array_push(texts, (uint64_t)(uintptr_t)("=>"));
  __auto_type _ta89 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta90 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta82;
  src = _ta83;
  pos = _ta84;
  line = _ta85;
  col = _ta86;
  kinds = _ta87;
  texts = _ta88;
  lines = _ta89;
  cols = _ta90;
  goto _tco;
    _if192 = (TokStream){0};
  } else {
  TokStream _if191 = {0};
  if (((b == 61ULL) && (b2 == 61ULL))) {
  uint64_t _sa91 = (uint64_t)(rem);
  uint64_t _sb92 = (uint64_t)(1ULL);
  __auto_type _ta93 = ((_sa91 < _sb92) ? (uint64_t)0 : (uint64_t)(_sa91 - _sb92));
  __auto_type _ta94 = src;
  __auto_type _ta95 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta96 = line;
  __auto_type _ta97 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta98 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(18ULL));
  __auto_type _ta99 = dirt_array_push(texts, (uint64_t)(uintptr_t)("=="));
  __auto_type _ta100 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta101 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta93;
  src = _ta94;
  pos = _ta95;
  line = _ta96;
  col = _ta97;
  kinds = _ta98;
  texts = _ta99;
  lines = _ta100;
  cols = _ta101;
  goto _tco;
    _if191 = (TokStream){0};
  } else {
  TokStream _if190 = {0};
  if (((b == 33ULL) && (b2 == 61ULL))) {
  uint64_t _sa102 = (uint64_t)(rem);
  uint64_t _sb103 = (uint64_t)(1ULL);
  __auto_type _ta104 = ((_sa102 < _sb103) ? (uint64_t)0 : (uint64_t)(_sa102 - _sb103));
  __auto_type _ta105 = src;
  __auto_type _ta106 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta107 = line;
  __auto_type _ta108 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta109 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(19ULL));
  __auto_type _ta110 = dirt_array_push(texts, (uint64_t)(uintptr_t)("!="));
  __auto_type _ta111 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta112 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta104;
  src = _ta105;
  pos = _ta106;
  line = _ta107;
  col = _ta108;
  kinds = _ta109;
  texts = _ta110;
  lines = _ta111;
  cols = _ta112;
  goto _tco;
    _if190 = (TokStream){0};
  } else {
  TokStream _if189 = {0};
  if (((b == 60ULL) && (b2 == 61ULL))) {
  uint64_t _sa113 = (uint64_t)(rem);
  uint64_t _sb114 = (uint64_t)(1ULL);
  __auto_type _ta115 = ((_sa113 < _sb114) ? (uint64_t)0 : (uint64_t)(_sa113 - _sb114));
  __auto_type _ta116 = src;
  __auto_type _ta117 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta118 = line;
  __auto_type _ta119 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta120 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(20ULL));
  __auto_type _ta121 = dirt_array_push(texts, (uint64_t)(uintptr_t)("<="));
  __auto_type _ta122 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta123 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta115;
  src = _ta116;
  pos = _ta117;
  line = _ta118;
  col = _ta119;
  kinds = _ta120;
  texts = _ta121;
  lines = _ta122;
  cols = _ta123;
  goto _tco;
    _if189 = (TokStream){0};
  } else {
  TokStream _if188 = {0};
  if (((b == 62ULL) && (b2 == 61ULL))) {
  uint64_t _sa124 = (uint64_t)(rem);
  uint64_t _sb125 = (uint64_t)(1ULL);
  __auto_type _ta126 = ((_sa124 < _sb125) ? (uint64_t)0 : (uint64_t)(_sa124 - _sb125));
  __auto_type _ta127 = src;
  __auto_type _ta128 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta129 = line;
  __auto_type _ta130 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta131 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(21ULL));
  __auto_type _ta132 = dirt_array_push(texts, (uint64_t)(uintptr_t)(">="));
  __auto_type _ta133 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta134 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta126;
  src = _ta127;
  pos = _ta128;
  line = _ta129;
  col = _ta130;
  kinds = _ta131;
  texts = _ta132;
  lines = _ta133;
  cols = _ta134;
  goto _tco;
    _if188 = (TokStream){0};
  } else {
  TokStream _if187 = {0};
  if (((b == 38ULL) && (b2 == 38ULL))) {
  uint64_t _sa135 = (uint64_t)(rem);
  uint64_t _sb136 = (uint64_t)(1ULL);
  __auto_type _ta137 = ((_sa135 < _sb136) ? (uint64_t)0 : (uint64_t)(_sa135 - _sb136));
  __auto_type _ta138 = src;
  __auto_type _ta139 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta140 = line;
  __auto_type _ta141 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta142 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(22ULL));
  __auto_type _ta143 = dirt_array_push(texts, (uint64_t)(uintptr_t)("&&"));
  __auto_type _ta144 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta145 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta137;
  src = _ta138;
  pos = _ta139;
  line = _ta140;
  col = _ta141;
  kinds = _ta142;
  texts = _ta143;
  lines = _ta144;
  cols = _ta145;
  goto _tco;
    _if187 = (TokStream){0};
  } else {
  TokStream _if186 = {0};
  if (((b == 124ULL) && (b2 == 124ULL))) {
  uint64_t _sa146 = (uint64_t)(rem);
  uint64_t _sb147 = (uint64_t)(1ULL);
  __auto_type _ta148 = ((_sa146 < _sb147) ? (uint64_t)0 : (uint64_t)(_sa146 - _sb147));
  __auto_type _ta149 = src;
  __auto_type _ta150 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta151 = line;
  __auto_type _ta152 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta153 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(23ULL));
  __auto_type _ta154 = dirt_array_push(texts, (uint64_t)(uintptr_t)("||"));
  __auto_type _ta155 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta156 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta148;
  src = _ta149;
  pos = _ta150;
  line = _ta151;
  col = _ta152;
  kinds = _ta153;
  texts = _ta154;
  lines = _ta155;
  cols = _ta156;
  goto _tco;
    _if186 = (TokStream){0};
  } else {
  uint64_t _if172 = {0};
  if ((b == 40ULL)) {
    _if172 = 4ULL;
  } else {
  uint64_t _if171 = {0};
  if ((b == 41ULL)) {
    _if171 = 5ULL;
  } else {
  uint64_t _if170 = {0};
  if ((b == 123ULL)) {
    _if170 = 6ULL;
  } else {
  uint64_t _if169 = {0};
  if ((b == 125ULL)) {
    _if169 = 7ULL;
  } else {
  uint64_t _if168 = {0};
  if ((b == 60ULL)) {
    _if168 = 8ULL;
  } else {
  uint64_t _if167 = {0};
  if ((b == 62ULL)) {
    _if167 = 9ULL;
  } else {
  uint64_t _if166 = {0};
  if ((b == 44ULL)) {
    _if166 = 10ULL;
  } else {
  uint64_t _if165 = {0};
  if ((b == 58ULL)) {
    _if165 = 11ULL;
  } else {
  uint64_t _if164 = {0};
  if ((b == 59ULL)) {
    _if164 = 13ULL;
  } else {
  uint64_t _if163 = {0};
  if ((b == 46ULL)) {
    _if163 = 14ULL;
  } else {
  uint64_t _if162 = {0};
  if ((b == 61ULL)) {
    _if162 = 17ULL;
  } else {
  uint64_t _if161 = {0};
  if ((b == 43ULL)) {
    _if161 = 24ULL;
  } else {
  uint64_t _if160 = {0};
  if ((b == 45ULL)) {
    _if160 = 25ULL;
  } else {
  uint64_t _if159 = {0};
  if ((b == 64ULL)) {
    _if159 = 26ULL;
  } else {
  uint64_t _if158 = {0};
  if ((b == 124ULL)) {
    _if158 = 27ULL;
  } else {
  uint64_t _if157 = {0};
  if ((b == 63ULL)) {
    _if157 = 28ULL;
  } else {
    _if157 = 99ULL;
  }
    _if158 = _if157;
  }
    _if159 = _if158;
  }
    _if160 = _if159;
  }
    _if161 = _if160;
  }
    _if162 = _if161;
  }
    _if163 = _if162;
  }
    _if164 = _if163;
  }
    _if165 = _if164;
  }
    _if166 = _if165;
  }
    _if167 = _if166;
  }
    _if168 = _if167;
  }
    _if169 = _if168;
  }
    _if170 = _if169;
  }
    _if171 = _if170;
  }
    _if172 = _if171;
  }
  __auto_type k = _if172;
  TokStream _if185 = {0};
  if ((k == 99ULL)) {
  TokStream _st173 = {0};
  _st173.kinds = kinds;
  _st173.texts = texts;
  _st173.lines = lines;
  _st173.cols = cols;
  _st173.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("SyntaxError at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": unexpected character");
    _if185 = _st173;
  } else {
  __auto_type ch = dirt_str_slice(src, pos, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _sa174 = (uint64_t)(rem);
  uint64_t _sb175 = (uint64_t)(1ULL);
  __auto_type _ta176 = ((_sa174 < _sb175) ? (uint64_t)0 : (uint64_t)(_sa174 - _sb175));
  __auto_type _ta177 = src;
  __auto_type _ta178 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta179 = line;
  __auto_type _ta180 = ((uint64_t)((uint64_t)(col) + (uint64_t)(1ULL)));
  __auto_type _ta181 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(k));
  __auto_type _ta182 = dirt_array_push(texts, (uint64_t)(uintptr_t)(ch));
  __auto_type _ta183 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta184 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  rem = _ta176;
  src = _ta177;
  pos = _ta178;
  line = _ta179;
  col = _ta180;
  kinds = _ta181;
  texts = _ta182;
  lines = _ta183;
  cols = _ta184;
  goto _tco;
    _if185 = (TokStream){0};
  }
    _if186 = _if185;
  }
    _if187 = _if186;
  }
    _if188 = _if187;
  }
    _if189 = _if188;
  }
    _if190 = _if189;
  }
    _if191 = _if190;
  }
    _if192 = _if191;
  }
    _if193 = _if192;
  }
    _if194 = _if193;
  }
    _if195 = _if194;
  }
    _if196 = _if195;
  }
    _if197 = _if196;
  }
    _if198 = _if197;
  }
    _if199 = _if198;
  }
    _if200 = _if199;
  }
    _if201 = _if200;
  }
  return _if201;
}

static TokStream fn_u__lex_source(const char* src) {
  __auto_type lim = ((uint64_t)((uint64_t)(dirt_str_len(src)) + (uint64_t)(4ULL)));
  return fn_u__lex_loop(lim, src, 0ULL, 1ULL, 1ULL, fn_u__empty_u64s(), fn_u__empty_strs(), fn_u__empty_u64s(), fn_u__empty_u64s());
}

static const char* fn_u__c_type_of(const char* bty) {
  const char* _if11 = {0};
  if (dirt_str_eq(bty, "Bool")) {
    _if11 = "bool";
  } else {
  const char* _if10 = {0};
  if (dirt_str_eq(bty, "Unit")) {
    _if10 = "uint8_t";
  } else {
  const char* _if9 = {0};
  if (dirt_str_eq(bty, "U8")) {
    _if9 = "uint8_t";
  } else {
  const char* _if8 = {0};
  if (dirt_str_eq(bty, "U32")) {
    _if8 = "uint32_t";
  } else {
  const char* _if7 = {0};
  if ((dirt_str_eq(bty, "U64") || dirt_str_eq(bty, "Nat"))) {
    _if7 = "uint64_t";
  } else {
  const char* _if6 = {0};
  if (dirt_str_eq(bty, "I64")) {
    _if6 = "int64_t";
  } else {
  const char* _if5 = {0};
  if (dirt_str_eq(bty, "String")) {
    _if5 = "const char*";
  } else {
  const char* _if4 = {0};
  if ((dirt_str_eq(bty, "Array") || dirt_str_starts_with(bty, "Array<"))) {
    _if4 = "DirtArray*";
  } else {
  const char* _if3 = {0};
  if ((dirt_str_eq(bty, "Map") || dirt_str_starts_with(bty, "Map<"))) {
    _if3 = "DirtMap*";
  } else {
  const char* _if2 = {0};
  if (dirt_str_eq(bty, "Bytes")) {
    _if2 = "DirtBytes*";
  } else {
  const char* _if1 = {0};
  if ((dirt_str_eq(bty, "Box") || dirt_str_starts_with(bty, "Box<"))) {
    _if1 = "void*";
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
  return _if11;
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

static ExprRes fn_u__collect_enum_variants(uint64_t rem, TokStream ts, uint64_t pos, const char* ename, uint64_t idx, const char* c_acc, const char* smt_acc) {
_tco:;
  ExprRes _if13 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ExprRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.stmts = smt_acc;
  _st1.expr = c_acc;
  _st1.ty = "";
  _st1.counter = idx;
  _st1.err = "";
    _if13 = _st1;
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
  __auto_type _ta9 = ename;
  __auto_type _ta10 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta11 = dirt_str_concat(c_acc, line);
  __auto_type _ta12 = dirt_str_concat(smt_acc, sc);
  rem = _ta6;
  ts = _ta7;
  pos = _ta8;
  ename = _ta9;
  idx = _ta10;
  c_acc = _ta11;
  smt_acc = _ta12;
  goto _tco;
    _if13 = (ExprRes){0};
  }
  return _if13;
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
  SymTables _if77 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if77 = syms;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SymTables _if76 = {0};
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
    _if76 = (SymTables){0};
  } else {
  SymTables _if75 = {0};
  if (dirt_str_eq(kw, "enum")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type er = fn_u__collect_enum_variants(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, 0ULL, "", "");
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef enum {\n", (er).expr), "} "), ename), "__Tag;\ntypedef struct { "), ename), "__Tag tag; } "), ename), ";\n\n");
  const char* _if10 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if10 = "";
  } else {
    _if10 = " ";
  }
  __auto_type ssep = _if10;
  __auto_type nsorts = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_sorts, ssep), "("), ename), " 0)");
  __auto_type nctors = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_ctors, ssep), "("), (er).stmts), ")");
  SymTables _st11 = {0};
  _st11.eff_ret = (syms).eff_ret;
  _st11.eff_methods = (syms).eff_methods;
  _st11.layer_eff = (syms).layer_eff;
  _st11.layer_extern = (syms).layer_extern;
  _st11.fn_ret = (syms).fn_ret;
  _st11.fn_needs = (syms).fn_needs;
  _st11.fn_export = (syms).fn_export;
  _st11.struct_fields = (syms).struct_fields;
  _st11.enum_set = dirt_map_insert((syms).enum_set, ename, (uint64_t)(uintptr_t)(1ULL));
  _st11.c_types = dirt_str_concat((syms).c_types, td);
  _st11.c_effs = (syms).c_effs;
  _st11.c_fwd = (syms).c_fwd;
  _st11.wasm_fwd = (syms).wasm_fwd;
  _st11.smt_sorts = nsorts;
  _st11.smt_ctors = nctors;
  _st11.main_ret = (syms).main_ret;
  _st11.err = "";
  __auto_type nsyms = _st11;
  uint64_t _sa12 = (uint64_t)(rem);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type _ta14 = ((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13));
  __auto_type _ta15 = ts;
  __auto_type _ta16 = (er).pos;
  __auto_type _ta17 = nsyms;
  __auto_type _ta18 = 0ULL;
  rem = _ta14;
  ts = _ta15;
  pos = _ta16;
  syms = _ta17;
  pending_exp = _ta18;
  goto _tco;
    _if75 = (SymTables){0};
  } else {
  SymTables _if74 = {0};
  if (dirt_str_eq(kw, "struct")) {
  __auto_type sname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), sname, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n", (sr).c_types), "} "), sname), ";\n\n");
  SymTables _st19 = {0};
  _st19.eff_ret = (syms).eff_ret;
  _st19.eff_methods = (syms).eff_methods;
  _st19.layer_eff = (syms).layer_eff;
  _st19.layer_extern = (syms).layer_extern;
  _st19.fn_ret = (syms).fn_ret;
  _st19.fn_needs = (syms).fn_needs;
  _st19.fn_export = (syms).fn_export;
  _st19.struct_fields = (sr).struct_fields;
  _st19.enum_set = (syms).enum_set;
  _st19.c_types = dirt_str_concat((syms).c_types, td);
  _st19.c_effs = (syms).c_effs;
  _st19.c_fwd = (syms).c_fwd;
  _st19.wasm_fwd = (syms).wasm_fwd;
  _st19.smt_sorts = (syms).smt_sorts;
  _st19.smt_ctors = (syms).smt_ctors;
  _st19.main_ret = (syms).main_ret;
  _st19.err = "";
  __auto_type nsyms = _st19;
  uint64_t _sa20 = (uint64_t)(rem);
  uint64_t _sb21 = (uint64_t)(1ULL);
  __auto_type _ta22 = ((_sa20 < _sb21) ? (uint64_t)0 : (uint64_t)(_sa20 - _sb21));
  __auto_type _ta23 = ts;
  __auto_type _ta24 = next_pos;
  __auto_type _ta25 = nsyms;
  __auto_type _ta26 = 0ULL;
  rem = _ta22;
  ts = _ta23;
  pos = _ta24;
  syms = _ta25;
  pending_exp = _ta26;
  goto _tco;
    _if74 = (SymTables){0};
  } else {
  SymTables _if73 = {0};
  if (dirt_str_eq(kw, "effect")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type res = fn_u__collect_effect_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, syms, "");
  __auto_type next_pos = fn_u__str_to_u64((res).c_fwd);
  SymTables _st27 = {0};
  _st27.eff_ret = (res).eff_ret;
  _st27.eff_methods = (res).eff_methods;
  _st27.layer_eff = (res).layer_eff;
  _st27.layer_extern = (res).layer_extern;
  _st27.fn_ret = (res).fn_ret;
  _st27.fn_needs = (res).fn_needs;
  _st27.fn_export = (res).fn_export;
  _st27.struct_fields = (res).struct_fields;
  _st27.enum_set = (res).enum_set;
  _st27.c_types = (res).c_types;
  _st27.c_effs = (res).c_effs;
  _st27.c_fwd = (syms).c_fwd;
  _st27.wasm_fwd = (syms).wasm_fwd;
  _st27.smt_sorts = (res).smt_sorts;
  _st27.smt_ctors = (res).smt_ctors;
  _st27.main_ret = (res).main_ret;
  _st27.err = "";
  __auto_type nsyms = _st27;
  uint64_t _sa28 = (uint64_t)(rem);
  uint64_t _sb29 = (uint64_t)(1ULL);
  __auto_type _ta30 = ((_sa28 < _sb29) ? (uint64_t)0 : (uint64_t)(_sa28 - _sb29));
  __auto_type _ta31 = ts;
  __auto_type _ta32 = next_pos;
  __auto_type _ta33 = nsyms;
  __auto_type _ta34 = 0ULL;
  rem = _ta30;
  ts = _ta31;
  pos = _ta32;
  syms = _ta33;
  pending_exp = _ta34;
  goto _tco;
    _if73 = (SymTables){0};
  } else {
  SymTables _if72 = {0};
  if ((dirt_str_eq(kw, "extern") || dirt_str_eq(kw, "layer"))) {
  uint64_t _if35 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if35 = 1ULL;
  } else {
    _if35 = 0ULL;
  }
  __auto_type is_ext = _if35;
  uint64_t _if36 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if36 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if36 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p0 = _if36;
  __auto_type lname = dirt_array_get_str((ts).texts, p0);
  __auto_type eff = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(2ULL))));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(4ULL))), 1ULL);
  SymTables _st37 = {0};
  _st37.eff_ret = (syms).eff_ret;
  _st37.eff_methods = (syms).eff_methods;
  _st37.layer_eff = dirt_map_insert((syms).layer_eff, lname, (uint64_t)(uintptr_t)(eff));
  _st37.layer_extern = dirt_map_insert((syms).layer_extern, lname, (uint64_t)(uintptr_t)(is_ext));
  _st37.fn_ret = (syms).fn_ret;
  _st37.fn_needs = (syms).fn_needs;
  _st37.fn_export = (syms).fn_export;
  _st37.struct_fields = (syms).struct_fields;
  _st37.enum_set = (syms).enum_set;
  _st37.c_types = (syms).c_types;
  _st37.c_effs = (syms).c_effs;
  _st37.c_fwd = (syms).c_fwd;
  _st37.wasm_fwd = (syms).wasm_fwd;
  _st37.smt_sorts = (syms).smt_sorts;
  _st37.smt_ctors = (syms).smt_ctors;
  _st37.main_ret = (syms).main_ret;
  _st37.err = "";
  __auto_type nsyms = _st37;
  uint64_t _sa38 = (uint64_t)(rem);
  uint64_t _sb39 = (uint64_t)(1ULL);
  __auto_type _ta40 = ((_sa38 < _sb39) ? (uint64_t)0 : (uint64_t)(_sa38 - _sb39));
  __auto_type _ta41 = ts;
  __auto_type _ta42 = next_pos;
  __auto_type _ta43 = nsyms;
  __auto_type _ta44 = 0ULL;
  rem = _ta40;
  ts = _ta41;
  pos = _ta42;
  syms = _ta43;
  pending_exp = _ta44;
  goto _tco;
    _if72 = (SymTables){0};
  } else {
  SymTables _if71 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  SymTables _if54 = {0};
  if ((dirt_str_eq(kw, "law") && dirt_str_eq((pr).c_params, ""))) {
  SymTables _st45 = {0};
  _st45.eff_ret = (syms).eff_ret;
  _st45.eff_methods = (syms).eff_methods;
  _st45.layer_eff = (syms).layer_eff;
  _st45.layer_extern = (syms).layer_extern;
  _st45.fn_ret = (syms).fn_ret;
  _st45.fn_needs = (syms).fn_needs;
  _st45.fn_export = (syms).fn_export;
  _st45.struct_fields = (syms).struct_fields;
  _st45.enum_set = (syms).enum_set;
  _st45.c_types = (syms).c_types;
  _st45.c_effs = (syms).c_effs;
  _st45.c_fwd = (syms).c_fwd;
  _st45.wasm_fwd = (syms).wasm_fwd;
  _st45.smt_sorts = (syms).smt_sorts;
  _st45.smt_ctors = (syms).smt_ctors;
  _st45.main_ret = (syms).main_ret;
  _st45.err = fn_u__fmt_diag("ClosedLaw", ts, pos, "law must quantify at least one parameter", "add (x: T)");
    _if54 = _st45;
  } else {
  uint64_t _if46 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if46 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if46 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if46;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa47 = (uint64_t)(rem);
  uint64_t _sb48 = (uint64_t)(1ULL);
  __auto_type _ta49 = ((_sa47 < _sb48) ? (uint64_t)0 : (uint64_t)(_sa47 - _sb48));
  __auto_type _ta50 = ts;
  __auto_type _ta51 = next_pos;
  __auto_type _ta52 = syms;
  __auto_type _ta53 = 0ULL;
  rem = _ta49;
  ts = _ta50;
  pos = _ta51;
  syms = _ta52;
  pending_exp = _ta53;
  goto _tco;
    _if54 = (SymTables){0};
  }
    _if71 = _if54;
  } else {
  SymTables _if70 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if56 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if56 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st55 = {0};
  _st55.pos = (tr).pos;
  _st55.stmts = "";
  _st55.expr = "";
  _st55.ty = "";
  _st55.counter = 0ULL;
  _st55.err = "";
    _if56 = _st55;
  }
  __auto_type nr = _if56;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), 1ULL);
  const char* _if57 = {0};
  if ((pending_exp == 1ULL)) {
    _if57 = "DIRT_EXPORT ";
  } else {
    _if57 = "static ";
  }
  __auto_type vis = _if57;
  const char* _if58 = {0};
  if ((pending_exp == 1ULL)) {
    _if58 = fname;
  } else {
    _if58 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if58;
  __auto_type fwd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ");\n");
  const char* _if59 = {0};
  if ((dirt_str_eq((nr).expr, "") && fn_u__is_copy_type((tr).bty))) {
    _if59 = dirt_str_concat((syms).wasm_fwd, fwd);
  } else {
    _if59 = (syms).wasm_fwd;
  }
  __auto_type wfwd = _if59;
  const char* _if60 = {0};
  if (dirt_str_eq(fname, "main")) {
    _if60 = (tr).bty;
  } else {
    _if60 = (syms).main_ret;
  }
  __auto_type mret = _if60;
  SymTables _st61 = {0};
  _st61.eff_ret = (syms).eff_ret;
  _st61.eff_methods = (syms).eff_methods;
  _st61.layer_eff = (syms).layer_eff;
  _st61.layer_extern = (syms).layer_extern;
  _st61.fn_ret = dirt_map_insert((syms).fn_ret, fname, (uint64_t)(uintptr_t)((tr).bty));
  _st61.fn_needs = dirt_map_insert((syms).fn_needs, fname, (uint64_t)(uintptr_t)((nr).expr));
  _st61.fn_export = dirt_map_insert((syms).fn_export, fname, (uint64_t)(uintptr_t)(pending_exp));
  _st61.struct_fields = (syms).struct_fields;
  _st61.enum_set = (syms).enum_set;
  _st61.c_types = (syms).c_types;
  _st61.c_effs = (syms).c_effs;
  _st61.c_fwd = dirt_str_concat((syms).c_fwd, fwd);
  _st61.wasm_fwd = wfwd;
  _st61.smt_sorts = (syms).smt_sorts;
  _st61.smt_ctors = (syms).smt_ctors;
  _st61.main_ret = mret;
  _st61.err = "";
  __auto_type nsyms = _st61;
  uint64_t _sa62 = (uint64_t)(rem);
  uint64_t _sb63 = (uint64_t)(1ULL);
  __auto_type _ta64 = ((_sa62 < _sb63) ? (uint64_t)0 : (uint64_t)(_sa62 - _sb63));
  __auto_type _ta65 = ts;
  __auto_type _ta66 = next_pos;
  __auto_type _ta67 = nsyms;
  __auto_type _ta68 = 0ULL;
  rem = _ta64;
  ts = _ta65;
  pos = _ta66;
  syms = _ta67;
  pending_exp = _ta68;
  goto _tco;
    _if70 = (SymTables){0};
  } else {
  SymTables _st69 = {0};
  _st69.eff_ret = (syms).eff_ret;
  _st69.eff_methods = (syms).eff_methods;
  _st69.layer_eff = (syms).layer_eff;
  _st69.layer_extern = (syms).layer_extern;
  _st69.fn_ret = (syms).fn_ret;
  _st69.fn_needs = (syms).fn_needs;
  _st69.fn_export = (syms).fn_export;
  _st69.struct_fields = (syms).struct_fields;
  _st69.enum_set = (syms).enum_set;
  _st69.c_types = (syms).c_types;
  _st69.c_effs = (syms).c_effs;
  _st69.c_fwd = (syms).c_fwd;
  _st69.wasm_fwd = (syms).wasm_fwd;
  _st69.smt_sorts = (syms).smt_sorts;
  _st69.smt_ctors = (syms).smt_ctors;
  _st69.main_ret = (syms).main_ret;
  _st69.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected top-level declaration", "expected fn, struct, enum, effect, layer, law, or proof");
    _if70 = _st69;
  }
    _if71 = _if70;
  }
    _if72 = _if71;
  }
    _if73 = _if72;
  }
    _if74 = _if73;
  }
    _if75 = _if74;
  }
    _if76 = _if75;
  }
    _if77 = _if76;
  }
  return _if77;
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
  ExprRes _if682 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "0";
  _st1.ty = "U64";
  _st1.counter = counter;
  _st1.err = "FuelExhausted";
    _if682 = _st1;
  } else {
  ExprRes _if681 = {0};
  if ((mode == 0ULL)) {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  ExprRes _if30 = {0};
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
  ExprRes _if16 = {0};
  if ((!dirt_str_eq((vr).err, ""))) {
    _if16 = vr;
  } else {
  __auto_type vty = (vr).ty;
  uint64_t _if5 = {0};
  if ((dirt_array_get_u64((ts).kinds, (vr).pos) == 13ULL)) {
    _if5 = ((uint64_t)((uint64_t)((vr).pos) + (uint64_t)(1ULL)));
  } else {
    _if5 = (vr).pos;
  }
  __auto_type p_body = _if5;
  uint64_t _if8 = {0};
  if ((is_reuse || fn_u__is_copy_type(vty))) {
    _if8 = 0ULL;
  } else {
  __auto_type end_blk = fn_u__skip_braced(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, p_body, 1ULL);
  uint64_t _sa6 = (uint64_t)(end_blk);
  uint64_t _sb7 = (uint64_t)(p_body);
    _if8 = fn_u__count_var_uses(((uint64_t)((uint64_t)(((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7))) + (uint64_t)(1ULL))), ts, p_body, end_blk, vname, 0ULL, 0ULL);
  }
  __auto_type uses = _if8;
  ExprRes _if15 = {0};
  if ((uses > 1ULL)) {
  ExprRes _st9 = {0};
  _st9.pos = p_name;
  _st9.stmts = "";
  _st9.expr = "0";
  _st9.ty = "U64";
  _st9.counter = (vr).counter;
  _st9.err = fn_u__fmt_diag("AffineMoveError", ts, p_name, dirt_str_concat(dirt_str_concat("non-copy binding '", vname), "' used more than once"), dirt_str_concat(dirt_str_concat("mark binding reusable with 'let +", vname), "'"));
    _if15 = _st9;
  } else {
  __auto_type vdecl = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((vr).stmts, "  __auto_type "), vname), " = "), (vr).expr), ";\n");
  const char* _if10 = {0};
  if ((is_reuse && (((((dirt_str_eq(vty, "Array") || dirt_str_starts_with(vty, "Array<")) || dirt_str_eq(vty, "Map")) || dirt_str_starts_with(vty, "Map<")) || dirt_str_eq(vty, "Bytes"))))) {
    _if10 = dirt_str_concat(dirt_str_concat("  dirt_rc_retain(", vname), ");\n");
  } else {
    _if10 = "";
  }
  __auto_type ret_stmt = _if10;
  __auto_type nvt0 = dirt_map_insert(vtypes, vname, (uint64_t)(uintptr_t)(vty));
  dirt_rc_retain(nvt0);
  DirtMap* _if11 = {0};
  if ((is_reuse || fn_u__is_copy_type(vty))) {
    _if11 = dirt_map_insert(nvt0, dirt_str_concat("$reuse:", vname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if11 = nvt0;
  }
  __auto_type nvt = _if11;
  dirt_rc_retain(nvt);
  uint64_t _sa12 = (uint64_t)(fuel);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13)), 0ULL, ts, p_body, syms, nvt, (vr).counter, "", "", "", "");
  ExprRes _st14 = {0};
  _st14.pos = (br).pos;
  _st14.stmts = dirt_str_concat(dirt_str_concat(vdecl, ret_stmt), (br).stmts);
  _st14.expr = (br).expr;
  _st14.ty = (br).ty;
  _st14.counter = (br).counter;
  _st14.err = (br).err;
    _if15 = _st14;
  }
    _if16 = _if15;
  }
    _if30 = _if16;
  } else {
  uint64_t _sa17 = (uint64_t)(fuel);
  uint64_t _sb18 = (uint64_t)(1ULL);
  __auto_type _ta19 = ((_sa17 < _sb18) ? (uint64_t)0 : (uint64_t)(_sa17 - _sb18));
  __auto_type _ta20 = 1ULL;
  __auto_type _ta21 = ts;
  __auto_type _ta22 = pos;
  __auto_type _ta23 = syms;
  __auto_type _ta24 = vtypes;
  __auto_type _ta25 = counter;
  __auto_type _ta26 = "";
  __auto_type _ta27 = "";
  __auto_type _ta28 = "";
  __auto_type _ta29 = "";
  fuel = _ta19;
  mode = _ta20;
  ts = _ta21;
  pos = _ta22;
  syms = _ta23;
  vtypes = _ta24;
  counter = _ta25;
  lhs_expr = _ta26;
  lhs_ty = _ta27;
  lhs_stmts = _ta28;
  aux_s = _ta29;
  goto _tco;
    _if30 = (ExprRes){0};
  }
    _if681 = _if30;
  } else {
  ExprRes _if680 = {0};
  if ((mode == 1ULL)) {
  uint64_t _sa31 = (uint64_t)(fuel);
  uint64_t _sb32 = (uint64_t)(1ULL);
  __auto_type lr = fn_u__emit_expr(((_sa31 < _sb32) ? (uint64_t)0 : (uint64_t)(_sa31 - _sb32)), 2ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if46 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
    _if46 = lr;
  } else {
  uint64_t _sa33 = (uint64_t)(fuel);
  uint64_t _sb34 = (uint64_t)(1ULL);
  __auto_type _ta35 = ((_sa33 < _sb34) ? (uint64_t)0 : (uint64_t)(_sa33 - _sb34));
  __auto_type _ta36 = 10ULL;
  __auto_type _ta37 = ts;
  __auto_type _ta38 = (lr).pos;
  __auto_type _ta39 = syms;
  __auto_type _ta40 = vtypes;
  __auto_type _ta41 = (lr).counter;
  __auto_type _ta42 = (lr).expr;
  __auto_type _ta43 = (lr).ty;
  __auto_type _ta44 = (lr).stmts;
  __auto_type _ta45 = "1";
  fuel = _ta35;
  mode = _ta36;
  ts = _ta37;
  pos = _ta38;
  syms = _ta39;
  vtypes = _ta40;
  counter = _ta41;
  lhs_expr = _ta42;
  lhs_ty = _ta43;
  lhs_stmts = _ta44;
  aux_s = _ta45;
  goto _tco;
    _if46 = (ExprRes){0};
  }
    _if680 = _if46;
  } else {
  ExprRes _if679 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if70 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa47 = (uint64_t)(fuel);
  uint64_t _sb48 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_expr(((_sa47 < _sb48) ? (uint64_t)0 : (uint64_t)(_sa47 - _sb48)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if68 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if68 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa49 = (uint64_t)(fuel);
  uint64_t _sb50 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_expr(((_sa49 < _sb50) ? (uint64_t)0 : (uint64_t)(_sa49 - _sb50)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, (rr).stmts, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if67 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if67 = rr2;
  } else {
  ExprRes _if66 = {0};
  if (fn_u__check_binop_ok(k, lhs_ty, (rr2).ty)) {
  __auto_type is_en = (dirt_map_contains((syms).enum_set, lhs_ty) || dirt_map_contains((syms).enum_set, (rr2).ty));
  __auto_type comb = fn_u__emit_binop_c(k, lhs_expr, lhs_ty, (rr2).expr, (rr2).ty, is_en);
  const char* _if51 = {0};
  if ((k == 24ULL)) {
    _if51 = "U64";
  } else {
    _if51 = "Bool";
  }
  __auto_type rty = _if51;
  uint64_t _sa52 = (uint64_t)(fuel);
  uint64_t _sb53 = (uint64_t)(1ULL);
  __auto_type _ta54 = ((_sa52 < _sb53) ? (uint64_t)0 : (uint64_t)(_sa52 - _sb53));
  __auto_type _ta55 = 10ULL;
  __auto_type _ta56 = ts;
  __auto_type _ta57 = (rr2).pos;
  __auto_type _ta58 = syms;
  __auto_type _ta59 = vtypes;
  __auto_type _ta60 = (rr2).counter;
  __auto_type _ta61 = comb;
  __auto_type _ta62 = rty;
  __auto_type _ta63 = dirt_str_concat(lhs_stmts, (rr2).stmts);
  __auto_type _ta64 = aux_s;
  fuel = _ta54;
  mode = _ta55;
  ts = _ta56;
  pos = _ta57;
  syms = _ta58;
  vtypes = _ta59;
  counter = _ta60;
  lhs_expr = _ta61;
  lhs_ty = _ta62;
  lhs_stmts = _ta63;
  aux_s = _ta64;
  goto _tco;
    _if66 = (ExprRes){0};
  } else {
  ExprRes _st65 = {0};
  _st65.pos = pos;
  _st65.stmts = "";
  _st65.expr = "0";
  _st65.ty = "U64";
  _st65.counter = (rr2).counter;
  _st65.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("incompatible binary operand types '", lhs_ty), "' and '"), (rr2).ty), "'"), "");
    _if66 = _st65;
  }
    _if67 = _if66;
  }
    _if68 = _if67;
  }
    _if70 = _if68;
  } else {
  ExprRes _st69 = {0};
  _st69.pos = pos;
  _st69.stmts = lhs_stmts;
  _st69.expr = lhs_expr;
  _st69.ty = lhs_ty;
  _st69.counter = counter;
  _st69.err = "";
    _if70 = _st69;
  }
    _if679 = _if70;
  } else {
  ExprRes _if678 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa71 = (uint64_t)(fuel);
  uint64_t _sb72 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_expr(((_sa71 < _sb72) ? (uint64_t)0 : (uint64_t)(_sa71 - _sb72)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if86 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if86 = pr;
  } else {
  uint64_t _sa73 = (uint64_t)(fuel);
  uint64_t _sb74 = (uint64_t)(1ULL);
  __auto_type _ta75 = ((_sa73 < _sb74) ? (uint64_t)0 : (uint64_t)(_sa73 - _sb74));
  __auto_type _ta76 = 11ULL;
  __auto_type _ta77 = ts;
  __auto_type _ta78 = (pr).pos;
  __auto_type _ta79 = syms;
  __auto_type _ta80 = vtypes;
  __auto_type _ta81 = (pr).counter;
  __auto_type _ta82 = (pr).expr;
  __auto_type _ta83 = (pr).ty;
  __auto_type _ta84 = (pr).stmts;
  __auto_type _ta85 = "";
  fuel = _ta75;
  mode = _ta76;
  ts = _ta77;
  pos = _ta78;
  syms = _ta79;
  vtypes = _ta80;
  counter = _ta81;
  lhs_expr = _ta82;
  lhs_ty = _ta83;
  lhs_stmts = _ta84;
  aux_s = _ta85;
  goto _tco;
    _if86 = (ExprRes){0};
  }
    _if678 = _if86;
  } else {
  ExprRes _if677 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if415 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if413 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  uint64_t _sa87 = (uint64_t)(fuel);
  uint64_t _sb88 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa87 < _sb88) ? (uint64_t)0 : (uint64_t)(_sa87 - _sb88)), 12ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if399 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if399 = ar;
  } else {
  __auto_type st = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type a0 = (ar).expr;
  __auto_type a1 = (ar).ty;
  ExprRes _if398 = {0};
  if (dirt_str_eq(mname, "len")) {
  const char* _if91 = {0};
  if (dirt_str_eq(lhs_ty, "String")) {
    _if91 = dirt_str_concat(dirt_str_concat("dirt_str_len(", lhs_expr), ")");
  } else {
  const char* _if90 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if90 = dirt_str_concat(dirt_str_concat("dirt_map_len(", lhs_expr), ")");
  } else {
  const char* _if89 = {0};
  if (dirt_str_eq(lhs_ty, "Bytes")) {
    _if89 = dirt_str_concat(dirt_str_concat("dirt_bytes_len(", lhs_expr), ")");
  } else {
    _if89 = dirt_str_concat(dirt_str_concat("dirt_array_len(", lhs_expr), ")");
  }
    _if90 = _if89;
  }
    _if91 = _if90;
  }
  __auto_type call = _if91;
  uint64_t _sa92 = (uint64_t)(fuel);
  uint64_t _sb93 = (uint64_t)(1ULL);
  __auto_type _ta94 = ((_sa92 < _sb93) ? (uint64_t)0 : (uint64_t)(_sa92 - _sb93));
  __auto_type _ta95 = 11ULL;
  __auto_type _ta96 = ts;
  __auto_type _ta97 = (ar).pos;
  __auto_type _ta98 = syms;
  __auto_type _ta99 = vtypes;
  __auto_type _ta100 = (ar).counter;
  __auto_type _ta101 = call;
  __auto_type _ta102 = "U64";
  __auto_type _ta103 = st;
  __auto_type _ta104 = "";
  fuel = _ta94;
  mode = _ta95;
  ts = _ta96;
  pos = _ta97;
  syms = _ta98;
  vtypes = _ta99;
  counter = _ta100;
  lhs_expr = _ta101;
  lhs_ty = _ta102;
  lhs_stmts = _ta103;
  aux_s = _ta104;
  goto _tco;
    _if398 = (ExprRes){0};
  } else {
  ExprRes _if397 = {0};
  if (dirt_str_eq(mname, "concat")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_concat(", lhs_expr), ", "), a0), ")");
  uint64_t _sa105 = (uint64_t)(fuel);
  uint64_t _sb106 = (uint64_t)(1ULL);
  __auto_type _ta107 = ((_sa105 < _sb106) ? (uint64_t)0 : (uint64_t)(_sa105 - _sb106));
  __auto_type _ta108 = 11ULL;
  __auto_type _ta109 = ts;
  __auto_type _ta110 = (ar).pos;
  __auto_type _ta111 = syms;
  __auto_type _ta112 = vtypes;
  __auto_type _ta113 = (ar).counter;
  __auto_type _ta114 = call;
  __auto_type _ta115 = "String";
  __auto_type _ta116 = st;
  __auto_type _ta117 = "";
  fuel = _ta107;
  mode = _ta108;
  ts = _ta109;
  pos = _ta110;
  syms = _ta111;
  vtypes = _ta112;
  counter = _ta113;
  lhs_expr = _ta114;
  lhs_ty = _ta115;
  lhs_stmts = _ta116;
  aux_s = _ta117;
  goto _tco;
    _if397 = (ExprRes){0};
  } else {
  ExprRes _if396 = {0};
  if (dirt_str_eq(mname, "slice")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_slice(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa118 = (uint64_t)(fuel);
  uint64_t _sb119 = (uint64_t)(1ULL);
  __auto_type _ta120 = ((_sa118 < _sb119) ? (uint64_t)0 : (uint64_t)(_sa118 - _sb119));
  __auto_type _ta121 = 11ULL;
  __auto_type _ta122 = ts;
  __auto_type _ta123 = (ar).pos;
  __auto_type _ta124 = syms;
  __auto_type _ta125 = vtypes;
  __auto_type _ta126 = (ar).counter;
  __auto_type _ta127 = call;
  __auto_type _ta128 = "String";
  __auto_type _ta129 = st;
  __auto_type _ta130 = "";
  fuel = _ta120;
  mode = _ta121;
  ts = _ta122;
  pos = _ta123;
  syms = _ta124;
  vtypes = _ta125;
  counter = _ta126;
  lhs_expr = _ta127;
  lhs_ty = _ta128;
  lhs_stmts = _ta129;
  aux_s = _ta130;
  goto _tco;
    _if396 = (ExprRes){0};
  } else {
  ExprRes _if395 = {0};
  if (dirt_str_eq(mname, "contains")) {
  const char* _if131 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if131 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_contains(", lhs_expr), ", "), a0), ")");
  } else {
    _if131 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_contains(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if131;
  uint64_t _sa132 = (uint64_t)(fuel);
  uint64_t _sb133 = (uint64_t)(1ULL);
  __auto_type _ta134 = ((_sa132 < _sb133) ? (uint64_t)0 : (uint64_t)(_sa132 - _sb133));
  __auto_type _ta135 = 11ULL;
  __auto_type _ta136 = ts;
  __auto_type _ta137 = (ar).pos;
  __auto_type _ta138 = syms;
  __auto_type _ta139 = vtypes;
  __auto_type _ta140 = (ar).counter;
  __auto_type _ta141 = call;
  __auto_type _ta142 = "Bool";
  __auto_type _ta143 = st;
  __auto_type _ta144 = "";
  fuel = _ta134;
  mode = _ta135;
  ts = _ta136;
  pos = _ta137;
  syms = _ta138;
  vtypes = _ta139;
  counter = _ta140;
  lhs_expr = _ta141;
  lhs_ty = _ta142;
  lhs_stmts = _ta143;
  aux_s = _ta144;
  goto _tco;
    _if395 = (ExprRes){0};
  } else {
  ExprRes _if394 = {0};
  if (dirt_str_eq(mname, "starts_with")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_starts_with(", lhs_expr), ", "), a0), ")");
  uint64_t _sa145 = (uint64_t)(fuel);
  uint64_t _sb146 = (uint64_t)(1ULL);
  __auto_type _ta147 = ((_sa145 < _sb146) ? (uint64_t)0 : (uint64_t)(_sa145 - _sb146));
  __auto_type _ta148 = 11ULL;
  __auto_type _ta149 = ts;
  __auto_type _ta150 = (ar).pos;
  __auto_type _ta151 = syms;
  __auto_type _ta152 = vtypes;
  __auto_type _ta153 = (ar).counter;
  __auto_type _ta154 = call;
  __auto_type _ta155 = "Bool";
  __auto_type _ta156 = st;
  __auto_type _ta157 = "";
  fuel = _ta147;
  mode = _ta148;
  ts = _ta149;
  pos = _ta150;
  syms = _ta151;
  vtypes = _ta152;
  counter = _ta153;
  lhs_expr = _ta154;
  lhs_ty = _ta155;
  lhs_stmts = _ta156;
  aux_s = _ta157;
  goto _tco;
    _if394 = (ExprRes){0};
  } else {
  ExprRes _if393 = {0};
  if (dirt_str_eq(mname, "strip_quoted")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_strip_quoted(", lhs_expr), ")");
  uint64_t _sa158 = (uint64_t)(fuel);
  uint64_t _sb159 = (uint64_t)(1ULL);
  __auto_type _ta160 = ((_sa158 < _sb159) ? (uint64_t)0 : (uint64_t)(_sa158 - _sb159));
  __auto_type _ta161 = 11ULL;
  __auto_type _ta162 = ts;
  __auto_type _ta163 = (ar).pos;
  __auto_type _ta164 = syms;
  __auto_type _ta165 = vtypes;
  __auto_type _ta166 = (ar).counter;
  __auto_type _ta167 = call;
  __auto_type _ta168 = "String";
  __auto_type _ta169 = st;
  __auto_type _ta170 = "";
  fuel = _ta160;
  mode = _ta161;
  ts = _ta162;
  pos = _ta163;
  syms = _ta164;
  vtypes = _ta165;
  counter = _ta166;
  lhs_expr = _ta167;
  lhs_ty = _ta168;
  lhs_stmts = _ta169;
  aux_s = _ta170;
  goto _tco;
    _if393 = (ExprRes){0};
  } else {
  ExprRes _if392 = {0};
  if (dirt_str_eq(mname, "is_uint")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_is_uint(", lhs_expr), ")");
  uint64_t _sa171 = (uint64_t)(fuel);
  uint64_t _sb172 = (uint64_t)(1ULL);
  __auto_type _ta173 = ((_sa171 < _sb172) ? (uint64_t)0 : (uint64_t)(_sa171 - _sb172));
  __auto_type _ta174 = 11ULL;
  __auto_type _ta175 = ts;
  __auto_type _ta176 = (ar).pos;
  __auto_type _ta177 = syms;
  __auto_type _ta178 = vtypes;
  __auto_type _ta179 = (ar).counter;
  __auto_type _ta180 = call;
  __auto_type _ta181 = "Bool";
  __auto_type _ta182 = st;
  __auto_type _ta183 = "";
  fuel = _ta173;
  mode = _ta174;
  ts = _ta175;
  pos = _ta176;
  syms = _ta177;
  vtypes = _ta178;
  counter = _ta179;
  lhs_expr = _ta180;
  lhs_ty = _ta181;
  lhs_stmts = _ta182;
  aux_s = _ta183;
  goto _tco;
    _if392 = (ExprRes){0};
  } else {
  ExprRes _if391 = {0};
  if (dirt_str_eq(mname, "extract_between")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_extract_between(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa184 = (uint64_t)(fuel);
  uint64_t _sb185 = (uint64_t)(1ULL);
  __auto_type _ta186 = ((_sa184 < _sb185) ? (uint64_t)0 : (uint64_t)(_sa184 - _sb185));
  __auto_type _ta187 = 11ULL;
  __auto_type _ta188 = ts;
  __auto_type _ta189 = (ar).pos;
  __auto_type _ta190 = syms;
  __auto_type _ta191 = vtypes;
  __auto_type _ta192 = (ar).counter;
  __auto_type _ta193 = call;
  __auto_type _ta194 = "String";
  __auto_type _ta195 = st;
  __auto_type _ta196 = "";
  fuel = _ta186;
  mode = _ta187;
  ts = _ta188;
  pos = _ta189;
  syms = _ta190;
  vtypes = _ta191;
  counter = _ta192;
  lhs_expr = _ta193;
  lhs_ty = _ta194;
  lhs_stmts = _ta195;
  aux_s = _ta196;
  goto _tco;
    _if391 = (ExprRes){0};
  } else {
  ExprRes _if390 = {0};
  if (dirt_str_eq(mname, "byte_at")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_byte_at(", lhs_expr), ", "), a0), ")");
  uint64_t _sa197 = (uint64_t)(fuel);
  uint64_t _sb198 = (uint64_t)(1ULL);
  __auto_type _ta199 = ((_sa197 < _sb198) ? (uint64_t)0 : (uint64_t)(_sa197 - _sb198));
  __auto_type _ta200 = 11ULL;
  __auto_type _ta201 = ts;
  __auto_type _ta202 = (ar).pos;
  __auto_type _ta203 = syms;
  __auto_type _ta204 = vtypes;
  __auto_type _ta205 = (ar).counter;
  __auto_type _ta206 = call;
  __auto_type _ta207 = "U64";
  __auto_type _ta208 = st;
  __auto_type _ta209 = "";
  fuel = _ta199;
  mode = _ta200;
  ts = _ta201;
  pos = _ta202;
  syms = _ta203;
  vtypes = _ta204;
  counter = _ta205;
  lhs_expr = _ta206;
  lhs_ty = _ta207;
  lhs_stmts = _ta208;
  aux_s = _ta209;
  goto _tco;
    _if390 = (ExprRes){0};
  } else {
  ExprRes _if389 = {0};
  if (dirt_str_eq(mname, "escape_c")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_escape_c(", lhs_expr), ")");
  uint64_t _sa210 = (uint64_t)(fuel);
  uint64_t _sb211 = (uint64_t)(1ULL);
  __auto_type _ta212 = ((_sa210 < _sb211) ? (uint64_t)0 : (uint64_t)(_sa210 - _sb211));
  __auto_type _ta213 = 11ULL;
  __auto_type _ta214 = ts;
  __auto_type _ta215 = (ar).pos;
  __auto_type _ta216 = syms;
  __auto_type _ta217 = vtypes;
  __auto_type _ta218 = (ar).counter;
  __auto_type _ta219 = call;
  __auto_type _ta220 = "String";
  __auto_type _ta221 = st;
  __auto_type _ta222 = "";
  fuel = _ta212;
  mode = _ta213;
  ts = _ta214;
  pos = _ta215;
  syms = _ta216;
  vtypes = _ta217;
  counter = _ta218;
  lhs_expr = _ta219;
  lhs_ty = _ta220;
  lhs_stmts = _ta221;
  aux_s = _ta222;
  goto _tco;
    _if389 = (ExprRes){0};
  } else {
  ExprRes _if388 = {0};
  if (dirt_str_eq(mname, "to_str")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_u64_to_str((uint64_t)(", lhs_expr), "))");
  uint64_t _sa223 = (uint64_t)(fuel);
  uint64_t _sb224 = (uint64_t)(1ULL);
  __auto_type _ta225 = ((_sa223 < _sb224) ? (uint64_t)0 : (uint64_t)(_sa223 - _sb224));
  __auto_type _ta226 = 11ULL;
  __auto_type _ta227 = ts;
  __auto_type _ta228 = (ar).pos;
  __auto_type _ta229 = syms;
  __auto_type _ta230 = vtypes;
  __auto_type _ta231 = (ar).counter;
  __auto_type _ta232 = call;
  __auto_type _ta233 = "String";
  __auto_type _ta234 = st;
  __auto_type _ta235 = "";
  fuel = _ta225;
  mode = _ta226;
  ts = _ta227;
  pos = _ta228;
  syms = _ta229;
  vtypes = _ta230;
  counter = _ta231;
  lhs_expr = _ta232;
  lhs_ty = _ta233;
  lhs_stmts = _ta234;
  aux_s = _ta235;
  goto _tco;
    _if388 = (ExprRes){0};
  } else {
  ExprRes _if387 = {0};
  if (dirt_str_eq(mname, "push")) {
  uint64_t _sa236 = (uint64_t)(fuel);
  uint64_t _sb237 = (uint64_t)(1ULL);
  __auto_type p_elem = fn_u__emit_expr(((_sa236 < _sb237) ? (uint64_t)0 : (uint64_t)(_sa236 - _sb237)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  const char* _if238 = {0};
  if (dirt_str_eq(lhs_ty, "Array")) {
    _if238 = dirt_str_concat(dirt_str_concat("Array<", (p_elem).ty), ">");
  } else {
    _if238 = lhs_ty;
  }
  __auto_type out_arr_ty = _if238;
  ExprRes _if253 = {0};
  if ((((!dirt_str_eq(lhs_ty, "Array")) && (!dirt_str_eq(lhs_ty, dirt_str_concat(dirt_str_concat("Array<", (p_elem).ty), ">")))) && (((dirt_str_eq(lhs_ty, "Array<U64>") && fn_u__is_int_type((p_elem).ty))) == false))) {
  ExprRes _st239 = {0};
  _st239.pos = (ar).pos;
  _st239.stmts = "";
  _st239.expr = "0";
  _st239.ty = "U64";
  _st239.counter = (ar).counter;
  _st239.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("push element type '", (p_elem).ty), "' does not match '"), lhs_ty), "'"), "");
    _if253 = _st239;
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_push(", lhs_expr), ", (uint64_t)(uintptr_t)("), a0), "))");
  uint64_t _sa240 = (uint64_t)(fuel);
  uint64_t _sb241 = (uint64_t)(1ULL);
  __auto_type _ta242 = ((_sa240 < _sb241) ? (uint64_t)0 : (uint64_t)(_sa240 - _sb241));
  __auto_type _ta243 = 11ULL;
  __auto_type _ta244 = ts;
  __auto_type _ta245 = (ar).pos;
  __auto_type _ta246 = syms;
  __auto_type _ta247 = vtypes;
  __auto_type _ta248 = (ar).counter;
  __auto_type _ta249 = call;
  __auto_type _ta250 = out_arr_ty;
  __auto_type _ta251 = st;
  __auto_type _ta252 = "";
  fuel = _ta242;
  mode = _ta243;
  ts = _ta244;
  pos = _ta245;
  syms = _ta246;
  vtypes = _ta247;
  counter = _ta248;
  lhs_expr = _ta249;
  lhs_ty = _ta250;
  lhs_stmts = _ta251;
  aux_s = _ta252;
  goto _tco;
    _if253 = (ExprRes){0};
  }
    _if387 = _if253;
  } else {
  ExprRes _if386 = {0};
  if (dirt_str_eq(mname, "set")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_set(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa254 = (uint64_t)(fuel);
  uint64_t _sb255 = (uint64_t)(1ULL);
  __auto_type _ta256 = ((_sa254 < _sb255) ? (uint64_t)0 : (uint64_t)(_sa254 - _sb255));
  __auto_type _ta257 = 11ULL;
  __auto_type _ta258 = ts;
  __auto_type _ta259 = (ar).pos;
  __auto_type _ta260 = syms;
  __auto_type _ta261 = vtypes;
  __auto_type _ta262 = (ar).counter;
  __auto_type _ta263 = call;
  __auto_type _ta264 = lhs_ty;
  __auto_type _ta265 = st;
  __auto_type _ta266 = "";
  fuel = _ta256;
  mode = _ta257;
  ts = _ta258;
  pos = _ta259;
  syms = _ta260;
  vtypes = _ta261;
  counter = _ta262;
  lhs_expr = _ta263;
  lhs_ty = _ta264;
  lhs_stmts = _ta265;
  aux_s = _ta266;
  goto _tco;
    _if386 = (ExprRes){0};
  } else {
  ExprRes _if385 = {0};
  if (dirt_str_eq(mname, "insert")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_insert(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa267 = (uint64_t)(fuel);
  uint64_t _sb268 = (uint64_t)(1ULL);
  __auto_type _ta269 = ((_sa267 < _sb268) ? (uint64_t)0 : (uint64_t)(_sa267 - _sb268));
  __auto_type _ta270 = 11ULL;
  __auto_type _ta271 = ts;
  __auto_type _ta272 = (ar).pos;
  __auto_type _ta273 = syms;
  __auto_type _ta274 = vtypes;
  __auto_type _ta275 = (ar).counter;
  __auto_type _ta276 = call;
  __auto_type _ta277 = lhs_ty;
  __auto_type _ta278 = st;
  __auto_type _ta279 = "";
  fuel = _ta269;
  mode = _ta270;
  ts = _ta271;
  pos = _ta272;
  syms = _ta273;
  vtypes = _ta274;
  counter = _ta275;
  lhs_expr = _ta276;
  lhs_ty = _ta277;
  lhs_stmts = _ta278;
  aux_s = _ta279;
  goto _tco;
    _if385 = (ExprRes){0};
  } else {
  ExprRes _if384 = {0};
  if (dirt_str_eq(mname, "get_u64")) {
  ExprRes _if295 = {0};
  if ((dirt_str_eq(lhs_ty, "Array<String>") || dirt_str_eq(lhs_ty, "Map<String,String>"))) {
  ExprRes _st280 = {0};
  _st280.pos = (ar).pos;
  _st280.stmts = "";
  _st280.expr = "0";
  _st280.ty = "U64";
  _st280.counter = (ar).counter;
  _st280.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_u64 called on String collection '", lhs_ty), "'"), "use get_str");
    _if295 = _st280;
  } else {
  const char* _if281 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if281 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_u64(", lhs_expr), ", "), a0), ")");
  } else {
    _if281 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_u64(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if281;
  uint64_t _sa282 = (uint64_t)(fuel);
  uint64_t _sb283 = (uint64_t)(1ULL);
  __auto_type _ta284 = ((_sa282 < _sb283) ? (uint64_t)0 : (uint64_t)(_sa282 - _sb283));
  __auto_type _ta285 = 11ULL;
  __auto_type _ta286 = ts;
  __auto_type _ta287 = (ar).pos;
  __auto_type _ta288 = syms;
  __auto_type _ta289 = vtypes;
  __auto_type _ta290 = (ar).counter;
  __auto_type _ta291 = call;
  __auto_type _ta292 = "U64";
  __auto_type _ta293 = st;
  __auto_type _ta294 = "";
  fuel = _ta284;
  mode = _ta285;
  ts = _ta286;
  pos = _ta287;
  syms = _ta288;
  vtypes = _ta289;
  counter = _ta290;
  lhs_expr = _ta291;
  lhs_ty = _ta292;
  lhs_stmts = _ta293;
  aux_s = _ta294;
  goto _tco;
    _if295 = (ExprRes){0};
  }
    _if384 = _if295;
  } else {
  ExprRes _if383 = {0};
  if (dirt_str_eq(mname, "get_str")) {
  ExprRes _if311 = {0};
  if ((((dirt_str_eq(lhs_ty, "Array<U64>") || dirt_str_eq(lhs_ty, "Array<U32>")) || dirt_str_eq(lhs_ty, "Array<U8>")) || dirt_str_eq(lhs_ty, "Map<String,U64>"))) {
  ExprRes _st296 = {0};
  _st296.pos = (ar).pos;
  _st296.stmts = "";
  _st296.expr = "0";
  _st296.ty = "U64";
  _st296.counter = (ar).counter;
  _st296.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_str called on integer collection '", lhs_ty), "'"), "use get_u64");
    _if311 = _st296;
  } else {
  const char* _if297 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if297 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_str(", lhs_expr), ", "), a0), ")");
  } else {
    _if297 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if297;
  uint64_t _sa298 = (uint64_t)(fuel);
  uint64_t _sb299 = (uint64_t)(1ULL);
  __auto_type _ta300 = ((_sa298 < _sb299) ? (uint64_t)0 : (uint64_t)(_sa298 - _sb299));
  __auto_type _ta301 = 11ULL;
  __auto_type _ta302 = ts;
  __auto_type _ta303 = (ar).pos;
  __auto_type _ta304 = syms;
  __auto_type _ta305 = vtypes;
  __auto_type _ta306 = (ar).counter;
  __auto_type _ta307 = call;
  __auto_type _ta308 = "String";
  __auto_type _ta309 = st;
  __auto_type _ta310 = "";
  fuel = _ta300;
  mode = _ta301;
  ts = _ta302;
  pos = _ta303;
  syms = _ta304;
  vtypes = _ta305;
  counter = _ta306;
  lhs_expr = _ta307;
  lhs_ty = _ta308;
  lhs_stmts = _ta309;
  aux_s = _ta310;
  goto _tco;
    _if311 = (ExprRes){0};
  }
    _if383 = _if311;
  } else {
  ExprRes _if382 = {0};
  if ((((((((((dirt_str_eq(mname, "wrap_add") || dirt_str_eq(mname, "wrap_sub")) || dirt_str_eq(mname, "wrap_mul")) || dirt_str_eq(mname, "sat_add")) || dirt_str_eq(mname, "sat_sub")) || dirt_str_eq(mname, "bit_xor")) || dirt_str_eq(mname, "bit_and")) || dirt_str_eq(mname, "bit_or")) || dirt_str_eq(mname, "shl")) || dirt_str_eq(mname, "shr"))) {
  ExprRes _if380 = {0};
  if (fn_u__is_int_type(lhs_ty)) {
  const char* _if313 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if313 = "uint8_t";
  } else {
  const char* _if312 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if312 = "uint32_t";
  } else {
    _if312 = "uint64_t";
  }
    _if313 = _if312;
  }
  __auto_type cty = _if313;
  const char* _if315 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if315 = "UINT8_MAX";
  } else {
  const char* _if314 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if314 = "UINT32_MAX";
  } else {
    _if314 = "UINT64_MAX";
  }
    _if315 = _if314;
  }
  __auto_type max_lit = _if315;
  const char* _if317 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if317 = "7U";
  } else {
  const char* _if316 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if316 = "31U";
  } else {
    _if316 = "63U";
  }
    _if317 = _if316;
  }
  __auto_type smask = _if317;
  ExprRes _if378 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " < "), vb), ") ? ("), cty), ")0 : ("), cty), ")("), va), " - "), vb), "))");
  uint64_t _sa318 = (uint64_t)(fuel);
  uint64_t _sb319 = (uint64_t)(1ULL);
  __auto_type _ta320 = ((_sa318 < _sb319) ? (uint64_t)0 : (uint64_t)(_sa318 - _sb319));
  __auto_type _ta321 = 11ULL;
  __auto_type _ta322 = ts;
  __auto_type _ta323 = (ar).pos;
  __auto_type _ta324 = syms;
  __auto_type _ta325 = vtypes;
  __auto_type _ta326 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta327 = call;
  __auto_type _ta328 = lhs_ty;
  __auto_type _ta329 = dirt_str_concat(st, mat);
  __auto_type _ta330 = "";
  fuel = _ta320;
  mode = _ta321;
  ts = _ta322;
  pos = _ta323;
  syms = _ta324;
  vtypes = _ta325;
  counter = _ta326;
  lhs_expr = _ta327;
  lhs_ty = _ta328;
  lhs_stmts = _ta329;
  aux_s = _ta330;
  goto _tco;
    _if378 = (ExprRes){0};
  } else {
  ExprRes _if377 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " > ("), cty), ")("), max_lit), " - "), vb), ")) ? ("), cty), ")"), max_lit), " : ("), cty), ")("), va), " + "), vb), "))");
  uint64_t _sa331 = (uint64_t)(fuel);
  uint64_t _sb332 = (uint64_t)(1ULL);
  __auto_type _ta333 = ((_sa331 < _sb332) ? (uint64_t)0 : (uint64_t)(_sa331 - _sb332));
  __auto_type _ta334 = 11ULL;
  __auto_type _ta335 = ts;
  __auto_type _ta336 = (ar).pos;
  __auto_type _ta337 = syms;
  __auto_type _ta338 = vtypes;
  __auto_type _ta339 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta340 = call;
  __auto_type _ta341 = lhs_ty;
  __auto_type _ta342 = dirt_str_concat(st, mat);
  __auto_type _ta343 = "";
  fuel = _ta333;
  mode = _ta334;
  ts = _ta335;
  pos = _ta336;
  syms = _ta337;
  vtypes = _ta338;
  counter = _ta339;
  lhs_expr = _ta340;
  lhs_ty = _ta341;
  lhs_stmts = _ta342;
  aux_s = _ta343;
  goto _tco;
    _if377 = (ExprRes){0};
  } else {
  ExprRes _if376 = {0};
  if ((dirt_str_eq(mname, "shl") || dirt_str_eq(mname, "shr"))) {
  const char* _if344 = {0};
  if (dirt_str_eq(mname, "shl")) {
    _if344 = "<<";
  } else {
    _if344 = ">>";
  }
  __auto_type op = _if344;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " (("), a0), ") & "), smask), ")))");
  uint64_t _sa345 = (uint64_t)(fuel);
  uint64_t _sb346 = (uint64_t)(1ULL);
  __auto_type _ta347 = ((_sa345 < _sb346) ? (uint64_t)0 : (uint64_t)(_sa345 - _sb346));
  __auto_type _ta348 = 11ULL;
  __auto_type _ta349 = ts;
  __auto_type _ta350 = (ar).pos;
  __auto_type _ta351 = syms;
  __auto_type _ta352 = vtypes;
  __auto_type _ta353 = (ar).counter;
  __auto_type _ta354 = call;
  __auto_type _ta355 = lhs_ty;
  __auto_type _ta356 = st;
  __auto_type _ta357 = "";
  fuel = _ta347;
  mode = _ta348;
  ts = _ta349;
  pos = _ta350;
  syms = _ta351;
  vtypes = _ta352;
  counter = _ta353;
  lhs_expr = _ta354;
  lhs_ty = _ta355;
  lhs_stmts = _ta356;
  aux_s = _ta357;
  goto _tco;
    _if376 = (ExprRes){0};
  } else {
  const char* _if362 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
    _if362 = "+";
  } else {
  const char* _if361 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
    _if361 = "-";
  } else {
  const char* _if360 = {0};
  if (dirt_str_eq(mname, "wrap_mul")) {
    _if360 = "*";
  } else {
  const char* _if359 = {0};
  if (dirt_str_eq(mname, "bit_xor")) {
    _if359 = "^";
  } else {
  const char* _if358 = {0};
  if (dirt_str_eq(mname, "bit_and")) {
    _if358 = "&";
  } else {
    _if358 = "|";
  }
    _if359 = _if358;
  }
    _if360 = _if359;
  }
    _if361 = _if360;
  }
    _if362 = _if361;
  }
  __auto_type op = _if362;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " ("), cty), ")("), a0), ")))");
  uint64_t _sa363 = (uint64_t)(fuel);
  uint64_t _sb364 = (uint64_t)(1ULL);
  __auto_type _ta365 = ((_sa363 < _sb364) ? (uint64_t)0 : (uint64_t)(_sa363 - _sb364));
  __auto_type _ta366 = 11ULL;
  __auto_type _ta367 = ts;
  __auto_type _ta368 = (ar).pos;
  __auto_type _ta369 = syms;
  __auto_type _ta370 = vtypes;
  __auto_type _ta371 = (ar).counter;
  __auto_type _ta372 = call;
  __auto_type _ta373 = lhs_ty;
  __auto_type _ta374 = st;
  __auto_type _ta375 = "";
  fuel = _ta365;
  mode = _ta366;
  ts = _ta367;
  pos = _ta368;
  syms = _ta369;
  vtypes = _ta370;
  counter = _ta371;
  lhs_expr = _ta372;
  lhs_ty = _ta373;
  lhs_stmts = _ta374;
  aux_s = _ta375;
  goto _tco;
    _if376 = (ExprRes){0};
  }
    _if377 = _if376;
  }
    _if378 = _if377;
  }
    _if380 = _if378;
  } else {
  ExprRes _st379 = {0};
  _st379.pos = (ar).pos;
  _st379.stmts = "";
  _st379.expr = "0";
  _st379.ty = "U64";
  _st379.counter = (ar).counter;
  _st379.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("integer method '", mname), "' requires integer receiver, got '"), lhs_ty), "'"), "");
    _if380 = _st379;
  }
    _if382 = _if380;
  } else {
  ExprRes _st381 = {0};
  _st381.pos = (ar).pos;
  _st381.stmts = "";
  _st381.expr = "0";
  _st381.ty = "U64";
  _st381.counter = (ar).counter;
  _st381.err = fn_u__fmt_diag("UnknownMethod", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("unknown method '", mname), "' on '"), lhs_ty), "'"), "");
    _if382 = _st381;
  }
    _if383 = _if382;
  }
    _if384 = _if383;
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
    _if413 = _if399;
  } else {
  __auto_type key = dirt_str_concat(dirt_str_concat(lhs_ty, "."), mname);
  __auto_type fty = dirt_map_get_str((syms).struct_fields, key);
  __auto_type fexpr = dirt_str_concat(dirt_str_concat(dirt_str_concat("(", lhs_expr), ")."), mname);
  uint64_t _sa400 = (uint64_t)(fuel);
  uint64_t _sb401 = (uint64_t)(1ULL);
  __auto_type _ta402 = ((_sa400 < _sb401) ? (uint64_t)0 : (uint64_t)(_sa400 - _sb401));
  __auto_type _ta403 = 11ULL;
  __auto_type _ta404 = ts;
  __auto_type _ta405 = p_after_m;
  __auto_type _ta406 = syms;
  __auto_type _ta407 = vtypes;
  __auto_type _ta408 = counter;
  __auto_type _ta409 = fexpr;
  __auto_type _ta410 = fty;
  __auto_type _ta411 = lhs_stmts;
  __auto_type _ta412 = "";
  fuel = _ta402;
  mode = _ta403;
  ts = _ta404;
  pos = _ta405;
  syms = _ta406;
  vtypes = _ta407;
  counter = _ta408;
  lhs_expr = _ta409;
  lhs_ty = _ta410;
  lhs_stmts = _ta411;
  aux_s = _ta412;
  goto _tco;
    _if413 = (ExprRes){0};
  }
    _if415 = _if413;
  } else {
  ExprRes _st414 = {0};
  _st414.pos = pos;
  _st414.stmts = lhs_stmts;
  _st414.expr = lhs_expr;
  _st414.ty = lhs_ty;
  _st414.counter = counter;
  _st414.err = "";
    _if415 = _st414;
  }
    _if677 = _if415;
  } else {
  ExprRes _if676 = {0};
  if ((mode == 12ULL)) {
  ExprRes _if428 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st416 = {0};
  _st416.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st416.stmts = lhs_stmts;
  _st416.expr = lhs_expr;
  _st416.ty = lhs_ty;
  _st416.counter = counter;
  _st416.err = "";
    _if428 = _st416;
  } else {
  __auto_type ntv = dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(ntv);
  uint64_t _sa417 = (uint64_t)(fuel);
  uint64_t _sb418 = (uint64_t)(1ULL);
  __auto_type r0 = fn_u__emit_expr(((_sa417 < _sb418) ? (uint64_t)0 : (uint64_t)(_sa417 - _sb418)), 1ULL, ts, pos, syms, ntv, counter, "", "", "", "");
  ExprRes _if427 = {0};
  if ((!dirt_str_eq((r0).err, ""))) {
    _if427 = r0;
  } else {
  uint64_t _if419 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r0).pos) == 10ULL)) {
    _if419 = ((uint64_t)((uint64_t)((r0).pos) + (uint64_t)(1ULL)));
  } else {
    _if419 = (r0).pos;
  }
  __auto_type p1 = _if419;
  ExprRes _if426 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 5ULL)) {
  ExprRes _st420 = {0};
  _st420.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st420.stmts = (r0).stmts;
  _st420.expr = (r0).expr;
  _st420.ty = "";
  _st420.counter = (r0).counter;
  _st420.err = "";
    _if426 = _st420;
  } else {
  uint64_t _sa421 = (uint64_t)(fuel);
  uint64_t _sb422 = (uint64_t)(1ULL);
  __auto_type r1 = fn_u__emit_expr(((_sa421 < _sb422) ? (uint64_t)0 : (uint64_t)(_sa421 - _sb422)), 1ULL, ts, p1, syms, ntv, (r0).counter, "", "", "", "");
  ExprRes _if425 = {0};
  if ((!dirt_str_eq((r1).err, ""))) {
    _if425 = r1;
  } else {
  uint64_t _if423 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r1).pos) == 10ULL)) {
    _if423 = ((uint64_t)((uint64_t)((r1).pos) + (uint64_t)(1ULL)));
  } else {
    _if423 = (r1).pos;
  }
  __auto_type p2 = _if423;
  ExprRes _st424 = {0};
  _st424.pos = ((uint64_t)((uint64_t)(p2) + (uint64_t)(1ULL)));
  _st424.stmts = dirt_str_concat((r0).stmts, (r1).stmts);
  _st424.expr = (r0).expr;
  _st424.ty = (r1).expr;
  _st424.counter = (r1).counter;
  _st424.err = "";
    _if425 = _st424;
  }
    _if426 = _if425;
  }
    _if427 = _if426;
  }
    _if428 = _if427;
  }
    _if676 = _if428;
  } else {
  ExprRes _if675 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if448 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st429 = {0};
  _st429.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st429.stmts = lhs_stmts;
  _st429.expr = lhs_expr;
  _st429.ty = "";
  _st429.counter = counter;
  _st429.err = "";
    _if448 = _st429;
  } else {
  uint64_t _sa430 = (uint64_t)(fuel);
  uint64_t _sb431 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa430 < _sb431) ? (uint64_t)0 : (uint64_t)(_sa430 - _sb431)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if447 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if447 = ar;
  } else {
  const char* _if432 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if432 = "";
  } else {
    _if432 = ", ";
  }
  __auto_type sep = _if432;
  __auto_type next_csv = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  uint64_t _if433 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if433 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if433 = (ar).pos;
  }
  __auto_type p1 = _if433;
  uint64_t _sa434 = (uint64_t)(fuel);
  uint64_t _sb435 = (uint64_t)(1ULL);
  __auto_type _ta436 = ((_sa434 < _sb435) ? (uint64_t)0 : (uint64_t)(_sa434 - _sb435));
  __auto_type _ta437 = 13ULL;
  __auto_type _ta438 = ts;
  __auto_type _ta439 = p1;
  __auto_type _ta440 = syms;
  __auto_type _ta441 = vtypes;
  __auto_type _ta442 = (ar).counter;
  __auto_type _ta443 = next_csv;
  __auto_type _ta444 = "";
  __auto_type _ta445 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta446 = "";
  fuel = _ta436;
  mode = _ta437;
  ts = _ta438;
  pos = _ta439;
  syms = _ta440;
  vtypes = _ta441;
  counter = _ta442;
  lhs_expr = _ta443;
  lhs_ty = _ta444;
  lhs_stmts = _ta445;
  aux_s = _ta446;
  goto _tco;
    _if447 = (ExprRes){0};
  }
    _if448 = _if447;
  }
    _if675 = _if448;
  } else {
  ExprRes _if674 = {0};
  if ((mode == 16ULL)) {
  ExprRes _if468 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st449 = {0};
  _st449.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st449.stmts = dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, lhs_expr), lhs_ty), "  goto _tco;\n");
  _st449.expr = "";
  _st449.ty = "";
  _st449.counter = counter;
  _st449.err = "";
    _if468 = _st449;
  } else {
  uint64_t _sa450 = (uint64_t)(fuel);
  uint64_t _sb451 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa450 < _sb451) ? (uint64_t)0 : (uint64_t)(_sa450 - _sb451)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if467 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if467 = ar;
  } else {
  __auto_type end_c = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  __auto_type pname = dirt_str_slice(aux_s, 0ULL, end_c);
  const char* _if452 = {0};
  if ((end_c < dirt_str_len(aux_s))) {
    _if452 = dirt_str_slice(aux_s, ((uint64_t)((uint64_t)(end_c) + (uint64_t)(1ULL))), dirt_str_len(aux_s));
  } else {
    _if452 = "";
  }
  __auto_type rest_p = _if452;
  __auto_type tv = dirt_str_concat("_ta", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type ntemps = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_expr, "  __auto_type "), tv), " = "), (ar).expr), ";\n");
  __auto_type nasgns = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_ty, "  "), pname), " = "), tv), ";\n");
  uint64_t _if453 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if453 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if453 = (ar).pos;
  }
  __auto_type p1 = _if453;
  uint64_t _sa454 = (uint64_t)(fuel);
  uint64_t _sb455 = (uint64_t)(1ULL);
  __auto_type _ta456 = ((_sa454 < _sb455) ? (uint64_t)0 : (uint64_t)(_sa454 - _sb455));
  __auto_type _ta457 = 16ULL;
  __auto_type _ta458 = ts;
  __auto_type _ta459 = p1;
  __auto_type _ta460 = syms;
  __auto_type _ta461 = vtypes;
  __auto_type _ta462 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta463 = ntemps;
  __auto_type _ta464 = nasgns;
  __auto_type _ta465 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta466 = rest_p;
  fuel = _ta456;
  mode = _ta457;
  ts = _ta458;
  pos = _ta459;
  syms = _ta460;
  vtypes = _ta461;
  counter = _ta462;
  lhs_expr = _ta463;
  lhs_ty = _ta464;
  lhs_stmts = _ta465;
  aux_s = _ta466;
  goto _tco;
    _if467 = (ExprRes){0};
  }
    _if468 = _if467;
  }
    _if674 = _if468;
  } else {
  ExprRes _if673 = {0};
  if ((mode == 14ULL)) {
  ExprRes _if502 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st469 = {0};
  _st469.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st469.stmts = lhs_stmts;
  _st469.expr = lhs_expr;
  _st469.ty = "";
  _st469.counter = counter;
  _st469.err = "";
    _if502 = _st469;
  } else {
  __auto_type fname = dirt_array_get_str((ts).texts, pos);
  __auto_type p_after_f = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  ExprRes _if501 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 11ULL)) {
  uint64_t _sa470 = (uint64_t)(fuel);
  uint64_t _sb471 = (uint64_t)(1ULL);
  __auto_type fv = fn_u__emit_expr(((_sa470 < _sb471) ? (uint64_t)0 : (uint64_t)(_sa470 - _sb471)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if486 = {0};
  if ((!dirt_str_eq((fv).err, ""))) {
    _if486 = fv;
  } else {
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), (fv).expr), ";\n");
  uint64_t _if472 = {0};
  if ((dirt_array_get_u64((ts).kinds, (fv).pos) == 10ULL)) {
    _if472 = ((uint64_t)((uint64_t)((fv).pos) + (uint64_t)(1ULL)));
  } else {
    _if472 = (fv).pos;
  }
  __auto_type p1 = _if472;
  uint64_t _sa473 = (uint64_t)(fuel);
  uint64_t _sb474 = (uint64_t)(1ULL);
  __auto_type _ta475 = ((_sa473 < _sb474) ? (uint64_t)0 : (uint64_t)(_sa473 - _sb474));
  __auto_type _ta476 = 14ULL;
  __auto_type _ta477 = ts;
  __auto_type _ta478 = p1;
  __auto_type _ta479 = syms;
  __auto_type _ta480 = vtypes;
  __auto_type _ta481 = (fv).counter;
  __auto_type _ta482 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta483 = "";
  __auto_type _ta484 = dirt_str_concat(lhs_stmts, (fv).stmts);
  __auto_type _ta485 = aux_s;
  fuel = _ta475;
  mode = _ta476;
  ts = _ta477;
  pos = _ta478;
  syms = _ta479;
  vtypes = _ta480;
  counter = _ta481;
  lhs_expr = _ta482;
  lhs_ty = _ta483;
  lhs_stmts = _ta484;
  aux_s = _ta485;
  goto _tco;
    _if486 = (ExprRes){0};
  }
    _if501 = _if486;
  } else {
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), fname), ";\n");
  uint64_t _if487 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 10ULL)) {
    _if487 = ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL)));
  } else {
    _if487 = p_after_f;
  }
  __auto_type p1 = _if487;
  uint64_t _sa488 = (uint64_t)(fuel);
  uint64_t _sb489 = (uint64_t)(1ULL);
  __auto_type _ta490 = ((_sa488 < _sb489) ? (uint64_t)0 : (uint64_t)(_sa488 - _sb489));
  __auto_type _ta491 = 14ULL;
  __auto_type _ta492 = ts;
  __auto_type _ta493 = p1;
  __auto_type _ta494 = syms;
  __auto_type _ta495 = vtypes;
  __auto_type _ta496 = counter;
  __auto_type _ta497 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta498 = "";
  __auto_type _ta499 = lhs_stmts;
  __auto_type _ta500 = aux_s;
  fuel = _ta490;
  mode = _ta491;
  ts = _ta492;
  pos = _ta493;
  syms = _ta494;
  vtypes = _ta495;
  counter = _ta496;
  lhs_expr = _ta497;
  lhs_ty = _ta498;
  lhs_stmts = _ta499;
  aux_s = _ta500;
  goto _tco;
    _if501 = (ExprRes){0};
  }
    _if502 = _if501;
  }
    _if673 = _if502;
  } else {
  ExprRes _if672 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if562 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st503 = {0};
  _st503.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st503.stmts = lhs_stmts;
  _st503.expr = lhs_expr;
  _st503.ty = lhs_ty;
  _st503.counter = counter;
  _st503.err = "";
    _if562 = _st503;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  __auto_type pk = dirt_array_get_u64((ts).kinds, pos);
  __auto_type is_first = dirt_str_eq(lhs_stmts, "");
  const char* _if504 = {0};
  if (is_first) {
    _if504 = "if";
  } else {
    _if504 = "else if";
  }
  __auto_type pfx = _if504;
  ExprRes _if561 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  uint64_t _sa505 = (uint64_t)(fuel);
  uint64_t _sb506 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa505 < _sb506) ? (uint64_t)0 : (uint64_t)(_sa505 - _sb506)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if523 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if523 = br;
  } else {
  const char* _if507 = {0};
  if (is_first) {
    _if507 = "  {\n";
  } else {
    _if507 = "  else {\n";
  }
  __auto_type hdr = _if507;
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(hdr, (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if508 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if508 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if508 = (br).pos;
  }
  __auto_type p1 = _if508;
  const char* _if509 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if509 = (br).ty;
  } else {
    _if509 = lhs_ty;
  }
  __auto_type rty = _if509;
  uint64_t _sa510 = (uint64_t)(fuel);
  uint64_t _sb511 = (uint64_t)(1ULL);
  __auto_type _ta512 = ((_sa510 < _sb511) ? (uint64_t)0 : (uint64_t)(_sa510 - _sb511));
  __auto_type _ta513 = 15ULL;
  __auto_type _ta514 = ts;
  __auto_type _ta515 = p1;
  __auto_type _ta516 = syms;
  __auto_type _ta517 = vtypes;
  __auto_type _ta518 = (br).counter;
  __auto_type _ta519 = lhs_expr;
  __auto_type _ta520 = rty;
  __auto_type _ta521 = dirt_str_concat(lhs_stmts, arm);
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
    _if561 = _if523;
  } else {
  ExprRes _if560 = {0};
  if ((pk == 2ULL)) {
  __auto_type nval = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(p_tok)));
  uint64_t _sa524 = (uint64_t)(fuel);
  uint64_t _sb525 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa524 < _sb525) ? (uint64_t)0 : (uint64_t)(_sa524 - _sb525)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if541 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if541 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), " == "), nval), "ULL) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if526 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if526 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if526 = (br).pos;
  }
  __auto_type p1 = _if526;
  const char* _if527 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if527 = (br).ty;
  } else {
    _if527 = lhs_ty;
  }
  __auto_type rty = _if527;
  uint64_t _sa528 = (uint64_t)(fuel);
  uint64_t _sb529 = (uint64_t)(1ULL);
  __auto_type _ta530 = ((_sa528 < _sb529) ? (uint64_t)0 : (uint64_t)(_sa528 - _sb529));
  __auto_type _ta531 = 15ULL;
  __auto_type _ta532 = ts;
  __auto_type _ta533 = p1;
  __auto_type _ta534 = syms;
  __auto_type _ta535 = vtypes;
  __auto_type _ta536 = (br).counter;
  __auto_type _ta537 = lhs_expr;
  __auto_type _ta538 = rty;
  __auto_type _ta539 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta540 = aux_s;
  fuel = _ta530;
  mode = _ta531;
  ts = _ta532;
  pos = _ta533;
  syms = _ta534;
  vtypes = _ta535;
  counter = _ta536;
  lhs_expr = _ta537;
  lhs_ty = _ta538;
  lhs_stmts = _ta539;
  aux_s = _ta540;
  goto _tco;
    _if541 = (ExprRes){0};
  }
    _if560 = _if541;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa542 = (uint64_t)(fuel);
  uint64_t _sb543 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa542 < _sb543) ? (uint64_t)0 : (uint64_t)(_sa542 - _sb543)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if559 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if559 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if544 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if544 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if544 = (br).pos;
  }
  __auto_type p1 = _if544;
  const char* _if545 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if545 = (br).ty;
  } else {
    _if545 = lhs_ty;
  }
  __auto_type rty = _if545;
  uint64_t _sa546 = (uint64_t)(fuel);
  uint64_t _sb547 = (uint64_t)(1ULL);
  __auto_type _ta548 = ((_sa546 < _sb547) ? (uint64_t)0 : (uint64_t)(_sa546 - _sb547));
  __auto_type _ta549 = 15ULL;
  __auto_type _ta550 = ts;
  __auto_type _ta551 = p1;
  __auto_type _ta552 = syms;
  __auto_type _ta553 = vtypes;
  __auto_type _ta554 = (br).counter;
  __auto_type _ta555 = lhs_expr;
  __auto_type _ta556 = rty;
  __auto_type _ta557 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta558 = aux_s;
  fuel = _ta548;
  mode = _ta549;
  ts = _ta550;
  pos = _ta551;
  syms = _ta552;
  vtypes = _ta553;
  counter = _ta554;
  lhs_expr = _ta555;
  lhs_ty = _ta556;
  lhs_stmts = _ta557;
  aux_s = _ta558;
  goto _tco;
    _if559 = (ExprRes){0};
  }
    _if560 = _if559;
  }
    _if561 = _if560;
  }
    _if562 = _if561;
  }
    _if672 = _if562;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if671 = {0};
  if ((k == 2ULL)) {
  __auto_type canon = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  ExprRes _st563 = {0};
  _st563.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st563.stmts = "";
  _st563.expr = dirt_str_concat(canon, "ULL");
  _st563.ty = "U64";
  _st563.counter = counter;
  _st563.err = "";
    _if671 = _st563;
  } else {
  ExprRes _if670 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st564 = {0};
  _st564.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st564.stmts = "";
  _st564.expr = dirt_str_concat(dirt_str_concat("(-", num), "LL)");
  _st564.ty = "I64";
  _st564.counter = counter;
  _st564.err = "";
    _if670 = _st564;
  } else {
  ExprRes _if669 = {0};
  if ((k == 3ULL)) {
  ExprRes _st565 = {0};
  _st565.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st565.stmts = "";
  _st565.expr = txt;
  _st565.ty = "String";
  _st565.counter = counter;
  _st565.err = "";
    _if669 = _st565;
  } else {
  ExprRes _if668 = {0};
  if ((k == 4ULL)) {
  ExprRes _if573 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 5ULL)) {
  ExprRes _st566 = {0};
  _st566.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st566.stmts = "";
  _st566.expr = "0";
  _st566.ty = "Unit";
  _st566.counter = counter;
  _st566.err = "";
    _if573 = _st566;
  } else {
  uint64_t _sa567 = (uint64_t)(fuel);
  uint64_t _sb568 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_expr(((_sa567 < _sb568) ? (uint64_t)0 : (uint64_t)(_sa567 - _sb568)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if572 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if572 = ir;
  } else {
  ExprRes _if571 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st569 = {0};
  _st569.pos = (ir).pos;
  _st569.stmts = "";
  _st569.expr = "0";
  _st569.ty = "U64";
  _st569.counter = (ir).counter;
  _st569.err = "SyntaxError";
    _if571 = _st569;
  } else {
  ExprRes _st570 = {0};
  _st570.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st570.stmts = (ir).stmts;
  _st570.expr = dirt_str_concat(dirt_str_concat("(", (ir).expr), ")");
  _st570.ty = (ir).ty;
  _st570.counter = (ir).counter;
  _st570.err = "";
    _if571 = _st570;
  }
    _if572 = _if571;
  }
    _if573 = _if572;
  }
    _if668 = _if573;
  } else {
  ExprRes _if667 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa574 = (uint64_t)(fuel);
  uint64_t _sb575 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa574 < _sb575) ? (uint64_t)0 : (uint64_t)(_sa574 - _sb575)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if579 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if579 = br;
  } else {
  ExprRes _if578 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st576 = {0};
  _st576.pos = (br).pos;
  _st576.stmts = "";
  _st576.expr = "0";
  _st576.ty = "U64";
  _st576.counter = (br).counter;
  _st576.err = "SyntaxError";
    _if578 = _st576;
  } else {
  ExprRes _st577 = {0};
  _st577.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st577.stmts = (br).stmts;
  _st577.expr = (br).expr;
  _st577.ty = (br).ty;
  _st577.counter = (br).counter;
  _st577.err = "";
    _if578 = _st577;
  }
    _if579 = _if578;
  }
    _if667 = _if579;
  } else {
  ExprRes _if666 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st580 = {0};
  _st580.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st580.stmts = "";
  _st580.expr = txt;
  _st580.ty = "Bool";
  _st580.counter = counter;
  _st580.err = "";
    _if666 = _st580;
  } else {
  ExprRes _if665 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa581 = (uint64_t)(fuel);
  uint64_t _sb582 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_expr(((_sa581 < _sb582) ? (uint64_t)0 : (uint64_t)(_sa581 - _sb582)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if596 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if596 = cr;
  } else {
  ExprRes _if595 = {0};
  if ((!dirt_str_eq((cr).ty, "Bool"))) {
  ExprRes _st583 = {0};
  _st583.pos = (cr).pos;
  _st583.stmts = "";
  _st583.expr = "0";
  _st583.ty = "U64";
  _st583.counter = (cr).counter;
  _st583.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("if condition must be Bool, got '", (cr).ty), "'"), "");
    _if595 = _st583;
  } else {
  uint64_t _sa584 = (uint64_t)(fuel);
  uint64_t _sb585 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa584 < _sb585) ? (uint64_t)0 : (uint64_t)(_sa584 - _sb585)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vtypes, (cr).counter, "", "", "", "");
  ExprRes _if594 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if594 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if591 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa586 = (uint64_t)(fuel);
  uint64_t _sb587 = (uint64_t)(1ULL);
    _if591 = fn_u__emit_expr(((_sa586 < _sb587) ? (uint64_t)0 : (uint64_t)(_sa586 - _sb587)), 3ULL, ts, p_else, syms, vtypes, (tr).counter, "", "", "", "");
  } else {
  uint64_t _sa588 = (uint64_t)(fuel);
  uint64_t _sb589 = (uint64_t)(1ULL);
  __auto_type e_inner = fn_u__emit_expr(((_sa588 < _sb589) ? (uint64_t)0 : (uint64_t)(_sa588 - _sb589)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vtypes, (tr).counter, "", "", "", "");
  ExprRes _st590 = {0};
  _st590.pos = ((uint64_t)((uint64_t)((e_inner).pos) + (uint64_t)(1ULL)));
  _st590.stmts = (e_inner).stmts;
  _st590.expr = (e_inner).expr;
  _st590.ty = (e_inner).ty;
  _st590.counter = (e_inner).counter;
  _st590.err = (e_inner).err;
    _if591 = _st590;
  }
  __auto_type er = _if591;
  ExprRes _if593 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if593 = er;
  } else {
  __auto_type mvar = dirt_str_concat("_if", dirt_u64_to_str((uint64_t)((er).counter)));
  __auto_type cty = fn_u__c_type_of((tr).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((cr).stmts, "  "), cty), " "), mvar), " = {0};\n"), "  if ("), (cr).expr), ") {\n"), (tr).stmts), "    "), mvar), " = "), (tr).expr), ";\n  } else {\n"), (er).stmts), "    "), mvar), " = "), (er).expr), ";\n  }\n");
  ExprRes _st592 = {0};
  _st592.pos = (er).pos;
  _st592.stmts = code;
  _st592.expr = mvar;
  _st592.ty = (tr).ty;
  _st592.counter = ((uint64_t)((uint64_t)((er).counter) + (uint64_t)(1ULL)));
  _st592.err = "";
    _if593 = _st592;
  }
    _if594 = _if593;
  }
    _if595 = _if594;
  }
    _if596 = _if595;
  }
    _if665 = _if596;
  } else {
  ExprRes _if664 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa597 = (uint64_t)(fuel);
  uint64_t _sb598 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_expr(((_sa597 < _sb598) ? (uint64_t)0 : (uint64_t)(_sa597 - _sb598)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if605 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if605 = sr;
  } else {
  __auto_type scr_v = dirt_str_concat("_scr", dirt_u64_to_str((uint64_t)((sr).counter)));
  __auto_type out_v = dirt_str_concat("_m", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(1ULL))))));
  uint64_t _sa599 = (uint64_t)(fuel);
  uint64_t _sb600 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa599 < _sb600) ? (uint64_t)0 : (uint64_t)(_sa599 - _sb600)), 15ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, vtypes, ((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(2ULL))), scr_v, "", "", out_v);
  ExprRes _if604 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if604 = ar;
  } else {
  ExprRes _if603 = {0};
  if ((((fn_u__is_int_type((sr).ty) || dirt_str_eq((sr).ty, "String"))) && (dirt_str_contains((ar).stmts, "else {") == false))) {
  ExprRes _st601 = {0};
  _st601.pos = (ar).pos;
  _st601.stmts = "";
  _st601.expr = "0";
  _st601.ty = "U64";
  _st601.counter = (ar).counter;
  _st601.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, dirt_str_concat(dirt_str_concat("match on '", (sr).ty), "' requires wildcard '_' arm"), "add '_ => ...'");
    _if603 = _st601;
  } else {
  __auto_type cty = fn_u__c_type_of((ar).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((sr).stmts, "  __auto_type "), scr_v), " = "), (sr).expr), ";\n"), "  "), cty), " "), out_v), " = {0};\n"), (ar).stmts);
  ExprRes _st602 = {0};
  _st602.pos = (ar).pos;
  _st602.stmts = code;
  _st602.expr = out_v;
  _st602.ty = (ar).ty;
  _st602.counter = (ar).counter;
  _st602.err = "";
    _if603 = _st602;
  }
    _if604 = _if603;
  }
    _if605 = _if604;
  }
    _if664 = _if605;
  } else {
  ExprRes _if663 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  __auto_type mlist = dirt_map_get_str((syms).eff_methods, ename);
  __auto_type pr = fn_u__emit_provide_setup(((uint64_t)((uint64_t)(dirt_str_len(mlist)) + (uint64_t)(2ULL))), mlist, 0ULL, ename, lname, is_ext, counter, "", "");
  ExprRes _if612 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if612 = pr;
  } else {
  __auto_type nvt = dirt_map_insert(dirt_map_insert(vtypes, dirt_str_concat("$eff:", ename), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(nvt);
  uint64_t _sa606 = (uint64_t)(fuel);
  uint64_t _sb607 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa606 < _sb607) ? (uint64_t)0 : (uint64_t)(_sa606 - _sb607)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, (pr).counter, "", "", "", "");
  ExprRes _if611 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if611 = br;
  } else {
  ExprRes _if610 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st608 = {0};
  _st608.pos = (br).pos;
  _st608.stmts = "";
  _st608.expr = "0";
  _st608.ty = "U64";
  _st608.counter = (br).counter;
  _st608.err = "SyntaxError";
    _if610 = _st608;
  } else {
  __auto_type pv = dirt_str_concat("_prov", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((pr).stmts, (br).stmts), "  __auto_type "), pv), " = "), (br).expr), ";\n"), (pr).expr);
  ExprRes _st609 = {0};
  _st609.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st609.stmts = code;
  _st609.expr = pv;
  _st609.ty = (br).ty;
  _st609.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  _st609.err = "";
    _if610 = _st609;
  }
    _if611 = _if610;
  }
    _if612 = _if611;
  }
    _if663 = _if612;
  } else {
  ExprRes _if662 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if660 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if621 = {0};
  if ((dirt_str_eq(txt, "Array") && dirt_str_eq(vname, "new"))) {
  ExprRes _st613 = {0};
  _st613.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st613.stmts = "";
  _st613.expr = "dirt_array_new()";
  _st613.ty = "Array";
  _st613.counter = counter;
  _st613.err = "";
    _if621 = _st613;
  } else {
  ExprRes _if620 = {0};
  if ((dirt_str_eq(txt, "Map") && dirt_str_eq(vname, "new"))) {
  ExprRes _st614 = {0};
  _st614.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st614.stmts = "";
  _st614.expr = "dirt_map_new()";
  _st614.ty = "Map";
  _st614.counter = counter;
  _st614.err = "";
    _if620 = _st614;
  } else {
  ExprRes _if619 = {0};
  if ((dirt_str_eq(txt, "Bytes") && dirt_str_eq(vname, "from_str"))) {
  uint64_t _sa615 = (uint64_t)(fuel);
  uint64_t _sb616 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa615 < _sb616) ? (uint64_t)0 : (uint64_t)(_sa615 - _sb616)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st617 = {0};
  _st617.pos = (ar).pos;
  _st617.stmts = (ar).stmts;
  _st617.expr = dirt_str_concat(dirt_str_concat("dirt_bytes_from_str(", (ar).expr), ")");
  _st617.ty = "Bytes";
  _st617.counter = (ar).counter;
  _st617.err = (ar).err;
    _if619 = _st617;
  } else {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n");
  ExprRes _st618 = {0};
  _st618.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st618.stmts = st;
  _st618.expr = ev;
  _st618.ty = txt;
  _st618.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st618.err = "";
    _if619 = _st618;
  }
    _if620 = _if619;
  }
    _if621 = _if620;
  }
    _if660 = _if621;
  } else {
  ExprRes _if659 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  ExprRes _if627 = {0};
  if ((dirt_map_contains(vtypes, dirt_str_concat("$eff:", txt)) == false)) {
  ExprRes _st622 = {0};
  _st622.pos = pos;
  _st622.stmts = "";
  _st622.expr = "0";
  _st622.ty = "U64";
  _st622.counter = counter;
  _st622.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat("effect '", txt), "' not in scope"), dirt_str_concat(dirt_str_concat("add 'needs { ", txt), " }' or 'provide { ... }'"));
    _if627 = _st622;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa623 = (uint64_t)(fuel);
  uint64_t _sb624 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa623 < _sb624) ? (uint64_t)0 : (uint64_t)(_sa623 - _sb624)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if626 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if626 = ar;
  } else {
  __auto_type ptr = dirt_str_concat(dirt_str_concat(dirt_str_concat("eff__", txt), "__"), mname);
  __auto_type guard = dirt_str_concat(dirt_str_concat("  if (!", ptr), ") { fprintf(stderr, \"error: MissingProvider\\n\"); exit(1); }\n");
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  ExprRes _st625 = {0};
  _st625.pos = (ar).pos;
  _st625.stmts = dirt_str_concat((ar).stmts, guard);
  _st625.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(ptr, "("), (ar).expr), ")");
  _st625.ty = rty;
  _st625.counter = (ar).counter;
  _st625.err = "";
    _if626 = _st625;
  }
    _if627 = _if626;
  }
    _if659 = _if627;
  } else {
  ExprRes _if658 = {0};
  if ((k1 == 4ULL)) {
  ExprRes _if649 = {0};
  if (dirt_map_contains((syms).fn_ret, txt)) {
  __auto_type req_effs = dirt_map_get_str((syms).fn_needs, txt);
  __auto_type cur_fn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  ExprRes _if647 = {0};
  if ((fn_u__check_effs_allowed(((uint64_t)((uint64_t)(dirt_str_len(req_effs)) + (uint64_t)(2ULL))), req_effs, 0ULL, vtypes) == false)) {
  ExprRes _st628 = {0};
  _st628.pos = pos;
  _st628.stmts = "";
  _st628.expr = "0";
  _st628.ty = "U64";
  _st628.counter = counter;
  _st628.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("callee '", txt), "' requires effects {"), req_effs), "}"), "declare them in needs or provide");
    _if647 = _st628;
  } else {
  ExprRes _if646 = {0};
  if ((dirt_str_eq(cur_fn, txt) && (fn_u__check_sat_sub_descent(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), p0) == false))) {
  ExprRes _st629 = {0};
  _st629.pos = pos;
  _st629.stmts = "";
  _st629.expr = "0";
  _st629.ty = "U64";
  _st629.counter = counter;
  _st629.err = fn_u__fmt_diag("NonTerminatingRecursion", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("recursive call to '", txt), "' must shrink '"), p0), "' via sat_sub(k>=1)"), dirt_str_concat(dirt_str_concat("pass ", p0), ".sat_sub(1)"));
    _if646 = _st629;
  } else {
  ExprRes _if645 = {0};
  if ((dirt_str_eq(cur_fn, txt) && dirt_str_eq(dirt_map_get_str(vtypes, "$tail"), "1"))) {
  __auto_type pnames = dirt_map_get_str(vtypes, "$pnames");
  uint64_t _sa630 = (uint64_t)(fuel);
  uint64_t _sb631 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa630 < _sb631) ? (uint64_t)0 : (uint64_t)(_sa630 - _sb631)), 16ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", pnames);
  ExprRes _if639 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if639 = tr;
  } else {
  __auto_type nk = dirt_array_get_u64((ts).kinds, (tr).pos);
  ExprRes _if638 = {0};
  if ((((fn_u__binop_prec(nk) == 0ULL) && (nk != 14ULL)) && (nk != 28ULL))) {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  __auto_type zero_e = dirt_str_concat(dirt_str_concat("(", fn_u__c_type_of(rty)), "){0}");
  ExprRes _st632 = {0};
  _st632.pos = (tr).pos;
  _st632.stmts = (tr).stmts;
  _st632.expr = zero_e;
  _st632.ty = rty;
  _st632.counter = (tr).counter;
  _st632.err = "";
    _if638 = _st632;
  } else {
  uint64_t _sa633 = (uint64_t)(fuel);
  uint64_t _sb634 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa633 < _sb634) ? (uint64_t)0 : (uint64_t)(_sa633 - _sb634)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if637 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if637 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if635 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if635 = txt;
  } else {
    _if635 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if635;
  ExprRes _st636 = {0};
  _st636.pos = (ar).pos;
  _st636.stmts = (ar).stmts;
  _st636.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st636.ty = rty;
  _st636.counter = (ar).counter;
  _st636.err = "";
    _if637 = _st636;
  }
    _if638 = _if637;
  }
    _if639 = _if638;
  }
    _if645 = _if639;
  } else {
  uint64_t _sa640 = (uint64_t)(fuel);
  uint64_t _sb641 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa640 < _sb641) ? (uint64_t)0 : (uint64_t)(_sa640 - _sb641)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if644 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if644 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if642 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if642 = txt;
  } else {
    _if642 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if642;
  ExprRes _st643 = {0};
  _st643.pos = (ar).pos;
  _st643.stmts = (ar).stmts;
  _st643.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st643.ty = rty;
  _st643.counter = (ar).counter;
  _st643.err = "";
    _if644 = _st643;
  }
    _if645 = _if644;
  }
    _if646 = _if645;
  }
    _if647 = _if646;
  }
    _if649 = _if647;
  } else {
  ExprRes _st648 = {0};
  _st648.pos = pos;
  _st648.stmts = "";
  _st648.expr = "0";
  _st648.ty = "U64";
  _st648.counter = counter;
  _st648.err = fn_u__fmt_diag("UnknownFn", ts, pos, dirt_str_concat(dirt_str_concat("undefined function '", txt), "'"), "");
    _if649 = _st648;
  }
    _if658 = _if649;
  } else {
  ExprRes _if657 = {0};
  if (((k1 == 6ULL) && fn_u__is_upper(dirt_str_byte_at(txt, 0ULL)))) {
  __auto_type sv = dirt_str_concat("_st", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa650 = (uint64_t)(fuel);
  uint64_t _sb651 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa650 < _sb651) ? (uint64_t)0 : (uint64_t)(_sa650 - _sb651)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", sv);
  ExprRes _if653 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if653 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), sv), " = {0};\n"), (fr).expr);
  ExprRes _st652 = {0};
  _st652.pos = (fr).pos;
  _st652.stmts = st;
  _st652.expr = sv;
  _st652.ty = txt;
  _st652.counter = (fr).counter;
  _st652.err = "";
    _if653 = _st652;
  }
    _if657 = _if653;
  } else {
  ExprRes _if656 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  __auto_type vty = dirt_map_get_str(vtypes, txt);
  ExprRes _st654 = {0};
  _st654.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st654.stmts = "";
  _st654.expr = txt;
  _st654.ty = vty;
  _st654.counter = counter;
  _st654.err = "";
    _if656 = _st654;
  } else {
  ExprRes _st655 = {0};
  _st655.pos = pos;
  _st655.stmts = "";
  _st655.expr = "0";
  _st655.ty = "U64";
  _st655.counter = counter;
  _st655.err = fn_u__fmt_diag("UnknownVar", ts, pos, dirt_str_concat(dirt_str_concat("undefined variable '", txt), "'"), "");
    _if656 = _st655;
  }
    _if657 = _if656;
  }
    _if658 = _if657;
  }
    _if659 = _if658;
  }
    _if660 = _if659;
  }
    _if662 = _if660;
  } else {
  ExprRes _st661 = {0};
  _st661.pos = pos;
  _st661.stmts = "";
  _st661.expr = "0";
  _st661.ty = "U64";
  _st661.counter = counter;
  _st661.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected token in expression", "");
    _if662 = _st661;
  }
    _if663 = _if662;
  }
    _if664 = _if663;
  }
    _if665 = _if664;
  }
    _if666 = _if665;
  }
    _if667 = _if666;
  }
    _if668 = _if667;
  }
    _if669 = _if668;
  }
    _if670 = _if669;
  }
    _if671 = _if670;
  }
    _if672 = _if671;
  }
    _if673 = _if672;
  }
    _if674 = _if673;
  }
    _if675 = _if674;
  }
    _if676 = _if675;
  }
    _if677 = _if676;
  }
    _if678 = _if677;
  }
    _if679 = _if678;
  }
    _if680 = _if679;
  }
    _if681 = _if680;
  }
    _if682 = _if681;
  }
  return _if682;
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
  CompileRes _if111 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  CompileRes _st1 = {0};
  _st1.c_code = acc;
  _st1.wasm_code = wasm_acc;
  _st1.law_names = law_names;
  _st1.law_smts = law_smts;
  _st1.err = "";
    _if111 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  CompileRes _if110 = {0};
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
    _if110 = (CompileRes){0};
  } else {
  CompileRes _if109 = {0};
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
    _if109 = (CompileRes){0};
  } else {
  CompileRes _if108 = {0};
  if (dirt_str_eq(kw, "extern")) {
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  uint64_t _sa25 = (uint64_t)(rem);
  uint64_t _sb26 = (uint64_t)(1ULL);
  __auto_type _ta27 = ((_sa25 < _sb26) ? (uint64_t)0 : (uint64_t)(_sa25 - _sb26));
  __auto_type _ta28 = ts;
  __auto_type _ta29 = next_pos;
  __auto_type _ta30 = syms;
  __auto_type _ta31 = acc;
  __auto_type _ta32 = wasm_acc;
  __auto_type _ta33 = smt_fns;
  __auto_type _ta34 = law_names;
  __auto_type _ta35 = law_smts;
  rem = _ta27;
  ts = _ta28;
  pos = _ta29;
  syms = _ta30;
  acc = _ta31;
  wasm_acc = _ta32;
  smt_fns = _ta33;
  law_names = _ta34;
  law_smts = _ta35;
  goto _tco;
    _if108 = (CompileRes){0};
  } else {
  CompileRes _if107 = {0};
  if (dirt_str_eq(kw, "layer")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type lr = fn_u__emit_layer_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), lname, syms, "", "");
  CompileRes _if48 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
  CompileRes _st36 = {0};
  _st36.c_code = "";
  _st36.wasm_code = "";
  _st36.law_names = law_names;
  _st36.law_smts = law_smts;
  _st36.err = (lr).err;
    _if48 = _st36;
  } else {
  uint64_t _sa37 = (uint64_t)(rem);
  uint64_t _sb38 = (uint64_t)(1ULL);
  __auto_type _ta39 = ((_sa37 < _sb38) ? (uint64_t)0 : (uint64_t)(_sa37 - _sb38));
  __auto_type _ta40 = ts;
  __auto_type _ta41 = (lr).pos;
  __auto_type _ta42 = syms;
  __auto_type _ta43 = dirt_str_concat(acc, (lr).expr);
  __auto_type _ta44 = wasm_acc;
  __auto_type _ta45 = dirt_str_concat(smt_fns, (lr).stmts);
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
    _if48 = (CompileRes){0};
  }
    _if107 = _if48;
  } else {
  CompileRes _if106 = {0};
  if (dirt_str_eq(kw, "proof")) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if49 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if49 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if49 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if49;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa50 = (uint64_t)(rem);
  uint64_t _sb51 = (uint64_t)(1ULL);
  __auto_type _ta52 = ((_sa50 < _sb51) ? (uint64_t)0 : (uint64_t)(_sa50 - _sb51));
  __auto_type _ta53 = ts;
  __auto_type _ta54 = next_pos;
  __auto_type _ta55 = syms;
  __auto_type _ta56 = acc;
  __auto_type _ta57 = wasm_acc;
  __auto_type _ta58 = smt_fns;
  __auto_type _ta59 = law_names;
  __auto_type _ta60 = law_smts;
  rem = _ta52;
  ts = _ta53;
  pos = _ta54;
  syms = _ta55;
  acc = _ta56;
  wasm_acc = _ta57;
  smt_fns = _ta58;
  law_names = _ta59;
  law_smts = _ta60;
  goto _tco;
    _if106 = (CompileRes){0};
  } else {
  CompileRes _if105 = {0};
  if (dirt_str_eq(kw, "law")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if61 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if61 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if61 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if61;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  CompileRes _if77 = {0};
  if (dirt_str_eq((pr).smt_decls, "SKIP")) {
  CompileRes _st62 = {0};
  _st62.c_code = "";
  _st62.wasm_code = "";
  _st62.law_names = law_names;
  _st62.law_smts = law_smts;
  _st62.err = "SmtUnsupported";
    _if77 = _st62;
  } else {
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type sr = fn_u__emit_smt_expr(fuel, 0ULL, ts, p_brace, syms, (pr).vtypes, 0ULL, "", "", "");
  CompileRes _if76 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  CompileRes _st63 = {0};
  _st63.c_code = "";
  _st63.wasm_code = "";
  _st63.law_names = law_names;
  _st63.law_smts = law_smts;
  _st63.err = (sr).err;
    _if76 = _st63;
  } else {
  const char* _if64 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if64 = "";
  } else {
    _if64 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(declare-datatypes (", (syms).smt_sorts), ") ("), (syms).smt_ctors), "))\n");
  }
  __auto_type dt_hdr = _if64;
  __auto_type script = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(set-logic ALL)\n", dt_hdr), smt_fns), (pr).smt_decls), "(assert (not "), (sr).expr), "))\n(check-sat)\n");
  uint64_t _sa65 = (uint64_t)(rem);
  uint64_t _sb66 = (uint64_t)(1ULL);
  __auto_type _ta67 = ((_sa65 < _sb66) ? (uint64_t)0 : (uint64_t)(_sa65 - _sb66));
  __auto_type _ta68 = ts;
  __auto_type _ta69 = next_pos;
  __auto_type _ta70 = syms;
  __auto_type _ta71 = acc;
  __auto_type _ta72 = wasm_acc;
  __auto_type _ta73 = smt_fns;
  __auto_type _ta74 = dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname));
  __auto_type _ta75 = dirt_array_push(law_smts, (uint64_t)(uintptr_t)(script));
  rem = _ta67;
  ts = _ta68;
  pos = _ta69;
  syms = _ta70;
  acc = _ta71;
  wasm_acc = _ta72;
  smt_fns = _ta73;
  law_names = _ta74;
  law_smts = _ta75;
  goto _tco;
    _if76 = (CompileRes){0};
  }
    _if77 = _if76;
  }
    _if105 = _if77;
  } else {
  CompileRes _if104 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if79 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if79 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st78 = {0};
  _st78.pos = (tr).pos;
  _st78.stmts = "";
  _st78.expr = "";
  _st78.ty = "";
  _st78.counter = 0ULL;
  _st78.err = "";
    _if79 = _st78;
  }
  __auto_type nr = _if79;
  __auto_type vt0 = fn_u__insert_effs_csv(((uint64_t)((uint64_t)(dirt_str_len((nr).expr)) + (uint64_t)(2ULL))), (nr).expr, 0ULL, (pr).vtypes);
  dirt_rc_retain(vt0);
  __auto_type vt1 = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(vt0, "$cur_fn", (uint64_t)(uintptr_t)(fname)), "$p0", (uint64_t)(uintptr_t)((pr).first_param)), "$pnames", (uint64_t)(uintptr_t)((pr).param_names_csv)), "$cur_ret", (uint64_t)(uintptr_t)((tr).bty)), "$tail", (uint64_t)(uintptr_t)("1"));
  dirt_rc_retain(vt1);
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type br = fn_u__emit_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, vt1, 1ULL, "", "", "", "");
  CompileRes _if102 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
  CompileRes _st80 = {0};
  _st80.c_code = "";
  _st80.wasm_code = "";
  _st80.law_names = law_names;
  _st80.law_smts = law_smts;
  _st80.err = (br).err;
    _if102 = _st80;
  } else {
  CompileRes _if101 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  CompileRes _st81 = {0};
  _st81.c_code = "";
  _st81.wasm_code = "";
  _st81.law_names = law_names;
  _st81.law_smts = law_smts;
  _st81.err = fn_u__fmt_diag("SyntaxError", ts, (br).pos, dirt_str_concat(dirt_str_concat("expected '}' at end of fn '", fname), "'"), "");
    _if101 = _st81;
  } else {
  CompileRes _if100 = {0};
  if ((fn_u__types_compat((br).ty, (tr).bty) == false)) {
  CompileRes _st82 = {0};
  _st82.c_code = "";
  _st82.wasm_code = "";
  _st82.law_names = law_names;
  _st82.law_smts = law_smts;
  _st82.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn '", fname), "' returns '"), (br).ty), "', expected '"), (tr).bty), "'"), "");
    _if100 = _st82;
  } else {
  __auto_type is_exp = dirt_map_get_u64((syms).fn_export, fname);
  const char* _if83 = {0};
  if ((is_exp == 1ULL)) {
    _if83 = "DIRT_EXPORT ";
  } else {
    _if83 = "static ";
  }
  __auto_type vis = _if83;
  const char* _if84 = {0};
  if ((is_exp == 1ULL)) {
    _if84 = fname;
  } else {
    _if84 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if84;
  const char* _if85 = {0};
  if (dirt_str_contains((br).stmts, "goto _tco;")) {
    _if85 = "_tco:;\n";
  } else {
    _if85 = "";
  }
  __auto_type tco_lbl = _if85;
  __auto_type fn_c = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ") {\n"), tco_lbl), (br).stmts), "  return "), (br).expr), ";\n}\n\n");
  const char* _if86 = {0};
  if ((dirt_str_eq((nr).expr, "") && fn_u__is_copy_type((tr).bty))) {
    _if86 = dirt_str_concat(wasm_acc, fn_c);
  } else {
    _if86 = wasm_acc;
  }
  __auto_type nwasm = _if86;
  __auto_type ret_sort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if88 = {0};
  if (((dirt_str_eq((nr).expr, "") && (!dirt_str_eq(ret_sort, ""))) && (!dirt_str_eq((pr).smt_params, "SKIP")))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, 0ULL, "", "", "");
  const char* _if87 = {0};
  if ((dirt_str_eq((sf).err, "") && (dirt_str_contains((sf).expr, dirt_str_concat(dirt_str_concat("(fn__", fname), " ")) == false))) {
    _if87 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_fns, "(define-fun fn__"), fname), " ("), (pr).smt_params), ") "), ret_sort), " "), (sf).expr), ")\n");
  } else {
    _if87 = smt_fns;
  }
    _if88 = _if87;
  } else {
    _if88 = smt_fns;
  }
  __auto_type next_smt_fns = _if88;
  uint64_t _sa89 = (uint64_t)(rem);
  uint64_t _sb90 = (uint64_t)(1ULL);
  __auto_type _ta91 = ((_sa89 < _sb90) ? (uint64_t)0 : (uint64_t)(_sa89 - _sb90));
  __auto_type _ta92 = ts;
  __auto_type _ta93 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  __auto_type _ta94 = syms;
  __auto_type _ta95 = dirt_str_concat(acc, fn_c);
  __auto_type _ta96 = nwasm;
  __auto_type _ta97 = next_smt_fns;
  __auto_type _ta98 = law_names;
  __auto_type _ta99 = law_smts;
  rem = _ta91;
  ts = _ta92;
  pos = _ta93;
  syms = _ta94;
  acc = _ta95;
  wasm_acc = _ta96;
  smt_fns = _ta97;
  law_names = _ta98;
  law_smts = _ta99;
  goto _tco;
    _if100 = (CompileRes){0};
  }
    _if101 = _if100;
  }
    _if102 = _if101;
  }
    _if104 = _if102;
  } else {
  CompileRes _st103 = {0};
  _st103.c_code = "";
  _st103.wasm_code = "";
  _st103.law_names = law_names;
  _st103.law_smts = law_smts;
  _st103.err = "SyntaxError";
    _if104 = _st103;
  }
    _if105 = _if104;
  }
    _if106 = _if105;
  }
    _if107 = _if106;
  }
    _if108 = _if107;
  }
    _if109 = _if108;
  }
    _if110 = _if109;
  }
    _if111 = _if110;
  }
  return _if111;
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
  __auto_type p13 = "static uint64_t dirt_host_clock_now(void) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL); }\nstatic const char* dirt_host_fs_read(const char* path) { FILE* f = fopen(path, \"rb\"); if (!f) return \"\"; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); char* buf = dirt_str_alloc((size_t)(sz > 0 ? sz : 0) + 1); if (sz > 0) (void)fread(buf, 1, (size_t)sz, f); buf[sz > 0 ? sz : 0] = '\\0'; fclose(f); return buf; }\n";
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
  __auto_type full = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(fn_u__emit_c_runtime(), (syms).c_types), (syms).c_effs), "\n"), (syms).c_fwd), "\n"), (fr).c_code), main_c);
  __auto_type wasm_hdr = "#include <stdint.h>\n#include <stdbool.h>\n#define DIRT_EXPORT __attribute__((visibility(\"default\")))\n\n";
  __auto_type wasm_full = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(wasm_hdr, (syms).c_types), (syms).wasm_fwd), "\n"), (fr).wasm_code);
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
  uint64_t _if14 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(law_names)))) {
    _if14 = 0ULL;
  } else {
  __auto_type lname = dirt_array_get_str(law_names, idx);
  __auto_type smt = dirt_array_get_str(law_smts, idx);
  __auto_type smt_path = dirt_str_concat(dirt_str_concat(dirt_str_concat(tmp_prefix, "_"), dirt_u64_to_str((uint64_t)(idx))), ".smt2");
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if13 = {0};
  if ((eff__Fs__write_file(smt_path, smt) == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if13 = 3ULL;
  } else {
  if (!eff__Process__run_z3) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_z3(smt_path);
  uint64_t _if12 = {0};
  if (dirt_str_eq(res, "unsat")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("law_pass: ", lname), ",z3"));
  const char* _if1 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Sqlite__exec(db_path, "INSERT OR REPLACE INTO verdicts(branch, law_name, status) VALUES (?1, ?2, ?3)", branch, lname, "pass");
  } else {
    _if1 = "OK";
  }
  __auto_type _u = _if1;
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
    _if12 = (uint64_t){0};
  } else {
  const char* _if11 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if11 = eff__Sqlite__exec(db_path, "INSERT OR REPLACE INTO verdicts(branch, law_name, status) VALUES (?1, ?2, ?3)", branch, lname, "fail");
  } else {
    _if11 = "OK";
  }
  __auto_type _u = _if11;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: LawFalsified (", lname), ")"));
    _if12 = 6ULL;
  }
    _if13 = _if12;
  }
    _if14 = _if13;
  }
  return _if14;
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

static uint64_t fn_u__db_init(const char* db) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r1 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS defs (branch TEXT NOT NULL, name TEXT NOT NULL, hash TEXT NOT NULL, src TEXT NOT NULL, PRIMARY KEY (branch, name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS verdicts (branch TEXT NOT NULL, law_name TEXT NOT NULL, status TEXT NOT NULL, PRIMARY KEY (branch, law_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r3 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS branches (name TEXT PRIMARY KEY)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r4 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS snapshots (id INTEGER PRIMARY KEY AUTOINCREMENT, branch TEXT NOT NULL, action TEXT NOT NULL, detail TEXT NOT NULL)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r5 = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES ('main')", "", "", "");
  uint64_t _if1 = {0};
  if (((((dirt_str_starts_with(r1, "ERROR") || dirt_str_starts_with(r2, "ERROR")) || dirt_str_starts_with(r3, "ERROR")) || dirt_str_starts_with(r4, "ERROR")) || dirt_str_starts_with(r5, "ERROR"))) {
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
  __auto_type r = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO defs(branch, name, hash, src) VALUES (?1, ?2, ?3, '')", branch, name, h);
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

static uint64_t fn_u__db_sql(const char* db, const char* query) {
  uint64_t _if2 = {0};
  if ((dirt_str_starts_with(query, "SELECT ") || dirt_str_starts_with(query, "select "))) {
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
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 ORDER BY name", branch, "", "");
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
  __auto_type r = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO defs(branch, name, hash, src) SELECT 'main', name, hash, src FROM defs WHERE branch = ?1", src_branch, "", "");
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
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 ORDER BY name", branch, "", "");
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if1 = 3ULL;
  } else {
    _if1 = fn_u__compile_file(src, out_path);
  }
  return _if1;
}

static uint64_t fn_u__db_build_wasm(const char* db, const char* branch, const char* out_path) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 ORDER BY name", branch, "", "");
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
  __auto_type _2 = eff__Io__println("cli: init|branch|tee|ls|cat|mv|rm|diff|log|sql|dump|check|merge|build|build-wasm|guide");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("syntax: fn name(+x: T) -> R needs { Eff } { ... } | law f(x: T) -> { lhs == rhs }");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("rules: no // or /* comments | +x for reusable non-copy | sat_sub(k>=1) recursion | main protected");
  return 0ULL;
}

static uint64_t fn_u__run_compiler() {
  if (!eff__Args__arg_count) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type argc = eff__Args__arg_count();
  uint64_t _if21 = {0};
  if ((argc < 2ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt <in.dirt> <out.bin> | dirt guide | dirt init|branch|tee|ls|cat|mv|rm|diff|log|sql|dump|check|merge|build|build-wasm ...");
    _if21 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type cmd = eff__Args__arg(1ULL);
  uint64_t _if20 = {0};
  if (dirt_str_eq(cmd, "guide")) {
    _if20 = fn_u__print_guide();
  } else {
  uint64_t _if19 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt <cmd> <db> ...");
    _if19 = 1ULL;
  } else {
  uint64_t _if18 = {0};
  if (dirt_str_eq(cmd, "init")) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if18 = fn_u__db_init(eff__Args__arg(2ULL));
  } else {
  uint64_t _if17 = {0};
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
    _if17 = _if2;
  } else {
  uint64_t _if16 = {0};
  if ((dirt_str_eq(cmd, "tee") && (argc >= 6ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if16 = fn_u__db_tee(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  } else {
  uint64_t _if15 = {0};
  if ((dirt_str_eq(cmd, "ls") && (argc >= 4ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT name FROM defs WHERE branch = ?1 ORDER BY name", eff__Args__arg(3ULL), "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
    _if15 = 0ULL;
  } else {
  uint64_t _if14 = {0};
  if ((dirt_str_eq(cmd, "cat") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", eff__Args__arg(3ULL), eff__Args__arg(4ULL), "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(src);
    _if14 = 0ULL;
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
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT src FROM defs WHERE branch = ?1 ORDER BY name", eff__Args__arg(3ULL), "", "");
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
  return _if21;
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
