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
  const char* err;
} TokStream;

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
static uint64_t fn_u__scan_ws(uint64_t rem, const char* src, uint64_t pos);
static uint64_t fn_u__scan_ident(uint64_t rem, const char* src, uint64_t pos);
static uint64_t fn_u__scan_int(uint64_t rem, const char* src, uint64_t pos);
static uint64_t fn_u__scan_str(uint64_t rem, const char* src, uint64_t pos, bool escaped);
static TokStream fn_u__lex_loop(uint64_t rem, const char* src, uint64_t pos, DirtArray* kinds, DirtArray* texts);
static TokStream fn_u__lex_source(const char* src);
static const char* fn_u__c_type_of(const char* bty);
static ExprRes fn_u__collect_angles(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth, const char* acc);
static uint64_t fn_u__skip_braced(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth);
static TypeRes fn_u__parse_type_ref(TokStream ts, uint64_t pos);
static ParamsRes fn_u__parse_params_loop(uint64_t rem, TokStream ts, uint64_t pos, const char* c_params, const char* c_types, const char* smt_params, const char* smt_decls, const char* first_param, DirtMap* vtypes, DirtMap* enum_set, bool first);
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
  const char* _if5 = {0};
  if ((rem == 0ULL)) {
    _if5 = acc;
  } else {
  __auto_type nib = fn_u__hex_nibble(((uint64_t)((uint64_t)(val) >> ((shift) & 63U))));
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  uint64_t _sa3 = (uint64_t)(shift);
  uint64_t _sb4 = (uint64_t)(4ULL);
    _if5 = fn_u__u64_to_hex_loop(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), val, ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), dirt_str_concat(acc, nib));
  }
  return _if5;
}

static uint64_t fn_u__fnv1a_loop(uint64_t rem, const char* s, uint64_t idx, uint64_t h) {
  uint64_t _if4 = {0};
  if ((rem == 0ULL)) {
    _if4 = h;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  uint64_t _if3 = {0};
  if ((b == 0ULL)) {
    _if3 = h;
  } else {
  __auto_type nh = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(h) ^ (uint64_t)(b)))) * (uint64_t)(1099511628211ULL)));
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = fn_u__fnv1a_loop(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), s, ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL))), nh);
  }
    _if4 = _if3;
  }
  return _if4;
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
  const char* _if3 = {0};
  if ((rem == 0ULL)) {
    _if3 = acc;
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = fn_u__repeat_char(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), ch, dirt_str_concat(acc, ch));
  }
  return _if3;
}

static uint64_t fn_u__scan_ws(uint64_t rem, const char* src, uint64_t pos) {
  uint64_t _if4 = {0};
  if ((rem == 0ULL)) {
    _if4 = pos;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  uint64_t _if3 = {0};
  if (fn_u__is_ws(b)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = fn_u__scan_ws(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  } else {
    _if3 = pos;
  }
    _if4 = _if3;
  }
  return _if4;
}

static uint64_t fn_u__scan_ident(uint64_t rem, const char* src, uint64_t pos) {
  uint64_t _if4 = {0};
  if ((rem == 0ULL)) {
    _if4 = pos;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  uint64_t _if3 = {0};
  if (fn_u__is_ident_cont(b)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = fn_u__scan_ident(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  } else {
    _if3 = pos;
  }
    _if4 = _if3;
  }
  return _if4;
}

static uint64_t fn_u__scan_int(uint64_t rem, const char* src, uint64_t pos) {
  uint64_t _if4 = {0};
  if ((rem == 0ULL)) {
    _if4 = pos;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  uint64_t _if3 = {0};
  if (fn_u__is_digit(b)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = fn_u__scan_int(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  } else {
    _if3 = pos;
  }
    _if4 = _if3;
  }
  return _if4;
}

static uint64_t fn_u__scan_str(uint64_t rem, const char* src, uint64_t pos, bool escaped) {
  uint64_t _if11 = {0};
  if ((rem == 0ULL)) {
    _if11 = 0ULL;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  uint64_t _if10 = {0};
  if ((b == 0ULL)) {
    _if10 = 0ULL;
  } else {
  uint64_t _if9 = {0};
  if (escaped) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if9 = fn_u__scan_str(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), false);
  } else {
  uint64_t _if8 = {0};
  if ((b == 92ULL)) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
    _if8 = fn_u__scan_str(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), true);
  } else {
  uint64_t _if7 = {0};
  if ((b == 34ULL)) {
    _if7 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  } else {
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
    _if7 = fn_u__scan_str(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), false);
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

static TokStream fn_u__lex_loop(uint64_t rem, const char* src, uint64_t pos, DirtArray* kinds, DirtArray* texts) {
  TokStream _if69 = {0};
  if ((rem == 0ULL)) {
  TokStream _st1 = {0};
  _st1.kinds = dirt_array_push(kinds, (uint64_t)(uintptr_t)(0ULL));
  _st1.texts = dirt_array_push(texts, (uint64_t)(uintptr_t)(""));
  _st1.err = "";
    _if69 = _st1;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  TokStream _if68 = {0};
  if ((b == 0ULL)) {
  TokStream _st2 = {0};
  _st2.kinds = dirt_array_push(kinds, (uint64_t)(uintptr_t)(0ULL));
  _st2.texts = dirt_array_push(texts, (uint64_t)(uintptr_t)(""));
  _st2.err = "";
    _if68 = _st2;
  } else {
  TokStream _if67 = {0};
  if (fn_u__is_ws(b)) {
  __auto_type end = fn_u__scan_ws(rem, src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
    _if67 = fn_u__lex_loop(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), src, end, kinds, texts);
  } else {
  TokStream _if66 = {0};
  if ((b == 47ULL)) {
  __auto_type b2 = dirt_str_byte_at(src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  TokStream _if7 = {0};
  if (((b2 == 47ULL) || (b2 == 42ULL))) {
  TokStream _st5 = {0};
  _st5.kinds = kinds;
  _st5.texts = texts;
  _st5.err = "CommentsForbidden";
    _if7 = _st5;
  } else {
  TokStream _st6 = {0};
  _st6.kinds = kinds;
  _st6.texts = texts;
  _st6.err = "SyntaxError";
    _if7 = _st6;
  }
    _if66 = _if7;
  } else {
  TokStream _if65 = {0};
  if ((b == 34ULL)) {
  __auto_type end = fn_u__scan_str(rem, src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), false);
  TokStream _if11 = {0};
  if ((end == 0ULL)) {
  TokStream _st8 = {0};
  _st8.kinds = kinds;
  _st8.texts = texts;
  _st8.err = "SyntaxError";
    _if11 = _st8;
  } else {
  __auto_type raw = dirt_str_slice(src, pos, end);
  uint64_t _sa9 = (uint64_t)(rem);
  uint64_t _sb10 = (uint64_t)(1ULL);
    _if11 = fn_u__lex_loop(((_sa9 < _sb10) ? (uint64_t)0 : (uint64_t)(_sa9 - _sb10)), src, end, dirt_array_push(kinds, (uint64_t)(uintptr_t)(3ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)(raw)));
  }
    _if65 = _if11;
  } else {
  TokStream _if64 = {0};
  if (fn_u__is_digit(b)) {
  __auto_type end = fn_u__scan_int(rem, src, pos);
  __auto_type lit = dirt_str_slice(src, pos, end);
  uint64_t _sa12 = (uint64_t)(rem);
  uint64_t _sb13 = (uint64_t)(1ULL);
    _if64 = fn_u__lex_loop(((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13)), src, end, dirt_array_push(kinds, (uint64_t)(uintptr_t)(2ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)(lit)));
  } else {
  TokStream _if63 = {0};
  if (fn_u__is_ident_start(b)) {
  __auto_type end = fn_u__scan_ident(rem, src, pos);
  __auto_type id = dirt_str_slice(src, pos, end);
  uint64_t _sa14 = (uint64_t)(rem);
  uint64_t _sb15 = (uint64_t)(1ULL);
    _if63 = fn_u__lex_loop(((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15)), src, end, dirt_array_push(kinds, (uint64_t)(uintptr_t)(1ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)(id)));
  } else {
  __auto_type b2 = dirt_str_byte_at(src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  TokStream _if62 = {0};
  if (((b == 58ULL) && (b2 == 58ULL))) {
  uint64_t _sa16 = (uint64_t)(rem);
  uint64_t _sb17 = (uint64_t)(1ULL);
    _if62 = fn_u__lex_loop(((_sa16 < _sb17) ? (uint64_t)0 : (uint64_t)(_sa16 - _sb17)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(12ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)("::")));
  } else {
  TokStream _if61 = {0};
  if (((b == 45ULL) && (b2 == 62ULL))) {
  uint64_t _sa18 = (uint64_t)(rem);
  uint64_t _sb19 = (uint64_t)(1ULL);
    _if61 = fn_u__lex_loop(((_sa18 < _sb19) ? (uint64_t)0 : (uint64_t)(_sa18 - _sb19)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(15ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)("->")));
  } else {
  TokStream _if60 = {0};
  if (((b == 61ULL) && (b2 == 62ULL))) {
  uint64_t _sa20 = (uint64_t)(rem);
  uint64_t _sb21 = (uint64_t)(1ULL);
    _if60 = fn_u__lex_loop(((_sa20 < _sb21) ? (uint64_t)0 : (uint64_t)(_sa20 - _sb21)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(16ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)("=>")));
  } else {
  TokStream _if59 = {0};
  if (((b == 61ULL) && (b2 == 61ULL))) {
  uint64_t _sa22 = (uint64_t)(rem);
  uint64_t _sb23 = (uint64_t)(1ULL);
    _if59 = fn_u__lex_loop(((_sa22 < _sb23) ? (uint64_t)0 : (uint64_t)(_sa22 - _sb23)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(18ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)("==")));
  } else {
  TokStream _if58 = {0};
  if (((b == 33ULL) && (b2 == 61ULL))) {
  uint64_t _sa24 = (uint64_t)(rem);
  uint64_t _sb25 = (uint64_t)(1ULL);
    _if58 = fn_u__lex_loop(((_sa24 < _sb25) ? (uint64_t)0 : (uint64_t)(_sa24 - _sb25)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(19ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)("!=")));
  } else {
  TokStream _if57 = {0};
  if (((b == 60ULL) && (b2 == 61ULL))) {
  uint64_t _sa26 = (uint64_t)(rem);
  uint64_t _sb27 = (uint64_t)(1ULL);
    _if57 = fn_u__lex_loop(((_sa26 < _sb27) ? (uint64_t)0 : (uint64_t)(_sa26 - _sb27)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(20ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)("<=")));
  } else {
  TokStream _if56 = {0};
  if (((b == 62ULL) && (b2 == 61ULL))) {
  uint64_t _sa28 = (uint64_t)(rem);
  uint64_t _sb29 = (uint64_t)(1ULL);
    _if56 = fn_u__lex_loop(((_sa28 < _sb29) ? (uint64_t)0 : (uint64_t)(_sa28 - _sb29)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(21ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)(">=")));
  } else {
  TokStream _if55 = {0};
  if (((b == 38ULL) && (b2 == 38ULL))) {
  uint64_t _sa30 = (uint64_t)(rem);
  uint64_t _sb31 = (uint64_t)(1ULL);
    _if55 = fn_u__lex_loop(((_sa30 < _sb31) ? (uint64_t)0 : (uint64_t)(_sa30 - _sb31)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(22ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)("&&")));
  } else {
  TokStream _if54 = {0};
  if (((b == 124ULL) && (b2 == 124ULL))) {
  uint64_t _sa32 = (uint64_t)(rem);
  uint64_t _sb33 = (uint64_t)(1ULL);
    _if54 = fn_u__lex_loop(((_sa32 < _sb33) ? (uint64_t)0 : (uint64_t)(_sa32 - _sb33)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(23ULL)), dirt_array_push(texts, (uint64_t)(uintptr_t)("||")));
  } else {
  uint64_t _if49 = {0};
  if ((b == 40ULL)) {
    _if49 = 4ULL;
  } else {
  uint64_t _if48 = {0};
  if ((b == 41ULL)) {
    _if48 = 5ULL;
  } else {
  uint64_t _if47 = {0};
  if ((b == 123ULL)) {
    _if47 = 6ULL;
  } else {
  uint64_t _if46 = {0};
  if ((b == 125ULL)) {
    _if46 = 7ULL;
  } else {
  uint64_t _if45 = {0};
  if ((b == 60ULL)) {
    _if45 = 8ULL;
  } else {
  uint64_t _if44 = {0};
  if ((b == 62ULL)) {
    _if44 = 9ULL;
  } else {
  uint64_t _if43 = {0};
  if ((b == 44ULL)) {
    _if43 = 10ULL;
  } else {
  uint64_t _if42 = {0};
  if ((b == 58ULL)) {
    _if42 = 11ULL;
  } else {
  uint64_t _if41 = {0};
  if ((b == 59ULL)) {
    _if41 = 13ULL;
  } else {
  uint64_t _if40 = {0};
  if ((b == 46ULL)) {
    _if40 = 14ULL;
  } else {
  uint64_t _if39 = {0};
  if ((b == 61ULL)) {
    _if39 = 17ULL;
  } else {
  uint64_t _if38 = {0};
  if ((b == 43ULL)) {
    _if38 = 24ULL;
  } else {
  uint64_t _if37 = {0};
  if ((b == 45ULL)) {
    _if37 = 25ULL;
  } else {
  uint64_t _if36 = {0};
  if ((b == 64ULL)) {
    _if36 = 26ULL;
  } else {
  uint64_t _if35 = {0};
  if ((b == 124ULL)) {
    _if35 = 27ULL;
  } else {
  uint64_t _if34 = {0};
  if ((b == 63ULL)) {
    _if34 = 28ULL;
  } else {
    _if34 = 99ULL;
  }
    _if35 = _if34;
  }
    _if36 = _if35;
  }
    _if37 = _if36;
  }
    _if38 = _if37;
  }
    _if39 = _if38;
  }
    _if40 = _if39;
  }
    _if41 = _if40;
  }
    _if42 = _if41;
  }
    _if43 = _if42;
  }
    _if44 = _if43;
  }
    _if45 = _if44;
  }
    _if46 = _if45;
  }
    _if47 = _if46;
  }
    _if48 = _if47;
  }
    _if49 = _if48;
  }
  __auto_type k = _if49;
  TokStream _if53 = {0};
  if ((k == 99ULL)) {
  TokStream _st50 = {0};
  _st50.kinds = kinds;
  _st50.texts = texts;
  _st50.err = "SyntaxError";
    _if53 = _st50;
  } else {
  __auto_type ch = dirt_str_slice(src, pos, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _sa51 = (uint64_t)(rem);
  uint64_t _sb52 = (uint64_t)(1ULL);
    _if53 = fn_u__lex_loop(((_sa51 < _sb52) ? (uint64_t)0 : (uint64_t)(_sa51 - _sb52)), src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_array_push(kinds, (uint64_t)(uintptr_t)(k)), dirt_array_push(texts, (uint64_t)(uintptr_t)(ch)));
  }
    _if54 = _if53;
  }
    _if55 = _if54;
  }
    _if56 = _if55;
  }
    _if57 = _if56;
  }
    _if58 = _if57;
  }
    _if59 = _if58;
  }
    _if60 = _if59;
  }
    _if61 = _if60;
  }
    _if62 = _if61;
  }
    _if63 = _if62;
  }
    _if64 = _if63;
  }
    _if65 = _if64;
  }
    _if66 = _if65;
  }
    _if67 = _if66;
  }
    _if68 = _if67;
  }
    _if69 = _if68;
  }
  return _if69;
}

static TokStream fn_u__lex_source(const char* src) {
  __auto_type lim = ((uint64_t)((uint64_t)(dirt_str_len(src)) + (uint64_t)(4ULL)));
  return fn_u__lex_loop(lim, src, 0ULL, fn_u__empty_u64s(), fn_u__empty_strs());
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
  ExprRes _if15 = {0};
  if (((rem == 0ULL) || (depth == 0ULL))) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = acc;
  _st1.ty = "";
  _st1.counter = 0ULL;
  _st1.err = "";
    _if15 = _st1;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if14 = {0};
  if ((k == 0ULL)) {
  ExprRes _st2 = {0};
  _st2.pos = pos;
  _st2.stmts = "";
  _st2.expr = acc;
  _st2.ty = "";
  _st2.counter = 0ULL;
  _st2.err = "";
    _if14 = _st2;
  } else {
  ExprRes _if13 = {0};
  if ((k == 8ULL)) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
    _if13 = fn_u__collect_angles(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL))), dirt_str_concat(acc, "<"));
  } else {
  ExprRes _if12 = {0};
  if ((k == 9ULL)) {
  uint64_t _sa5 = (uint64_t)(depth);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type nd = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  const char* _if7 = {0};
  if ((nd == 0ULL)) {
    _if7 = dirt_str_concat(acc, ">");
  } else {
    _if7 = dirt_str_concat(acc, ">");
  }
  __auto_type na = _if7;
  uint64_t _sa8 = (uint64_t)(rem);
  uint64_t _sb9 = (uint64_t)(1ULL);
    _if12 = fn_u__collect_angles(((_sa8 < _sb9) ? (uint64_t)0 : (uint64_t)(_sa8 - _sb9)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), nd, na);
  } else {
  uint64_t _sa10 = (uint64_t)(rem);
  uint64_t _sb11 = (uint64_t)(1ULL);
    _if12 = fn_u__collect_angles(((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), depth, dirt_str_concat(acc, txt));
  }
    _if13 = _if12;
  }
    _if14 = _if13;
  }
    _if15 = _if14;
  }
  return _if15;
}

static uint64_t fn_u__skip_braced(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth) {
  uint64_t _if12 = {0};
  if (((rem == 0ULL) || (depth == 0ULL))) {
    _if12 = pos;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  uint64_t _if11 = {0};
  if ((k == 0ULL)) {
    _if11 = pos;
  } else {
  uint64_t _if10 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if10 = fn_u__skip_braced(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL))));
  } else {
  uint64_t _if9 = {0};
  if ((k == 7ULL)) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  uint64_t _sa5 = (uint64_t)(depth);
  uint64_t _sb6 = (uint64_t)(1ULL);
    _if9 = fn_u__skip_braced(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)));
  } else {
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
    _if9 = fn_u__skip_braced(((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), depth);
  }
    _if10 = _if9;
  }
    _if11 = _if10;
  }
    _if12 = _if11;
  }
  return _if12;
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

static ParamsRes fn_u__parse_params_loop(uint64_t rem, TokStream ts, uint64_t pos, const char* c_params, const char* c_types, const char* smt_params, const char* smt_decls, const char* first_param, DirtMap* vtypes, DirtMap* enum_set, bool first) {
  ParamsRes _if12 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 5ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ParamsRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.c_params = c_params;
  _st1.c_types = c_types;
  _st1.smt_params = smt_params;
  _st1.smt_decls = smt_decls;
  _st1.first_param = first_param;
  _st1.vtypes = vtypes;
    _if12 = _st1;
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
    _if4 = " ";
  }
  __auto_type ssep = _if4;
  __auto_type bty = (tr).bty;
  __auto_type cty = (tr).cty;
  __auto_type np = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(c_params, sep), cty), " "), pname);
  __auto_type nt = dirt_str_concat(dirt_str_concat(c_types, sep), cty);
  __auto_type ssort = fn_u__smt_sort_of(bty, enum_set);
  const char* _if5 = {0};
  if ((dirt_str_eq(ssort, "") || dirt_str_eq(smt_params, "SKIP"))) {
    _if5 = "SKIP";
  } else {
    _if5 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_params, ssep), "(v__"), pname), " "), ssort), ")");
  }
  __auto_type nsp = _if5;
  const char* _if6 = {0};
  if ((dirt_str_eq(ssort, "") || dirt_str_eq(smt_decls, "SKIP"))) {
    _if6 = "SKIP";
  } else {
    _if6 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_decls, "(declare-const v__"), pname), " "), ssort), ")\n"), fn_u__smt_range_assert(pname, bty));
  }
  __auto_type nsd = _if6;
  __auto_type nv0 = dirt_map_insert(vtypes, pname, (uint64_t)(uintptr_t)(bty));
  dirt_rc_retain(nv0);
  DirtMap* _if7 = {0};
  if ((is_reuse || fn_u__is_copy_type(bty))) {
    _if7 = dirt_map_insert(nv0, dirt_str_concat("$reuse:", pname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if7 = nv0;
  }
  __auto_type nv = _if7;
  dirt_rc_retain(nv);
  const char* _if8 = {0};
  if (first) {
    _if8 = pname;
  } else {
    _if8 = first_param;
  }
  __auto_type fp = _if8;
  uint64_t _if9 = {0};
  if ((dirt_array_get_u64((ts).kinds, (tr).pos) == 10ULL)) {
    _if9 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL)));
  } else {
    _if9 = (tr).pos;
  }
  __auto_type p_after = _if9;
  uint64_t _sa10 = (uint64_t)(rem);
  uint64_t _sb11 = (uint64_t)(1ULL);
    _if12 = fn_u__parse_params_loop(((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11)), ts, p_after, np, nt, nsp, nsd, fp, nv, enum_set, false);
  }
  return _if12;
}

static ParamsRes fn_u__parse_params(TokStream ts, uint64_t pos, DirtMap* enum_set) {
  return fn_u__parse_params_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), "", "", "", "", "", fn_u__empty_str_map(), enum_set, true);
}

static ExprRes fn_u__parse_needs_csv(uint64_t rem, TokStream ts, uint64_t pos, const char* acc) {
  ExprRes _if6 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ExprRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.stmts = "";
  _st1.expr = acc;
  _st1.ty = "";
  _st1.counter = 0ULL;
  _st1.err = "";
    _if6 = _st1;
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
    _if6 = fn_u__parse_needs_csv(((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5)), ts, p2, dirt_str_concat(dirt_str_concat(acc, sep), ename));
  }
  return _if6;
}

static uint64_t fn_u__scan_csv_item(uint64_t rem, const char* s, uint64_t idx) {
  uint64_t _if4 = {0};
  if ((rem == 0ULL)) {
    _if4 = idx;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  uint64_t _if3 = {0};
  if (((b == 0ULL) || (b == 44ULL))) {
    _if3 = idx;
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = fn_u__scan_csv_item(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), s, ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL))));
  }
    _if4 = _if3;
  }
  return _if4;
}

static DirtMap* fn_u__insert_effs_csv(uint64_t rem, const char* csv, uint64_t idx, DirtMap* vt) {
  __auto_type clen = dirt_str_len(csv);
  DirtMap* _if4 = {0};
  if (((rem == 0ULL) || (idx >= clen))) {
    _if4 = vt;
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
    _if4 = fn_u__insert_effs_csv(((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3)), csv, ni, nvt);
  }
  return _if4;
}

static bool fn_u__check_effs_allowed(uint64_t rem, const char* csv, uint64_t idx, DirtMap* vt) {
  __auto_type clen = dirt_str_len(csv);
  bool _if5 = {0};
  if (((rem == 0ULL) || (idx >= clen))) {
    _if5 = true;
  } else {
  __auto_type end = fn_u__scan_csv_item(rem, csv, idx);
  __auto_type en = dirt_str_slice(csv, idx, end);
  bool _if4 = {0};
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
    _if4 = fn_u__check_effs_allowed(((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3)), csv, ni, vt);
  } else {
    _if4 = false;
  }
    _if5 = _if4;
  }
  return _if5;
}

static ExprRes fn_u__collect_enum_variants(uint64_t rem, TokStream ts, uint64_t pos, const char* ename, uint64_t idx, const char* c_acc, const char* smt_acc) {
  ExprRes _if6 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ExprRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.stmts = smt_acc;
  _st1.expr = c_acc;
  _st1.ty = "";
  _st1.counter = idx;
  _st1.err = "";
    _if6 = _st1;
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
    _if6 = fn_u__collect_enum_variants(((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5)), ts, p2, ename, ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL))), dirt_str_concat(c_acc, line), dirt_str_concat(smt_acc, sc));
  }
  return _if6;
}

static SymTables fn_u__collect_struct_fields(uint64_t rem, TokStream ts, uint64_t pos, const char* sname, const char* acc, DirtMap* sf) {
  SymTables _if5 = {0};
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
    _if5 = _st1;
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
    _if5 = fn_u__collect_struct_fields(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), ts, p2, sname, dirt_str_concat(acc, line), nsf);
  }
  return _if5;
}

static SymTables fn_u__collect_effect_methods(uint64_t rem, TokStream ts, uint64_t pos, const char* ename, SymTables syms, const char* mlist) {
  SymTables _if8 = {0};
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
    _if8 = _st1;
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
    _if8 = fn_u__collect_effect_methods(((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7)), ts, next_pos, ename, nsyms, nml);
  }
  return _if8;
}

static uint64_t fn_u__parse_u64_str(uint64_t rem, const char* s, uint64_t idx, uint64_t acc) {
  uint64_t _if6 = {0};
  if ((rem == 0ULL)) {
    _if6 = acc;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  uint64_t _if5 = {0};
  if (fn_u__is_digit(b)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  uint64_t _sa3 = (uint64_t)(b);
  uint64_t _sb4 = (uint64_t)(48ULL);
    _if5 = fn_u__parse_u64_str(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), s, ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL))), ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(acc) * (uint64_t)(10ULL)))) + (uint64_t)(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4))))));
  } else {
    _if5 = acc;
  }
    _if6 = _if5;
  }
  return _if6;
}

static uint64_t fn_u__str_to_u64(const char* s) {
  return fn_u__parse_u64_str(((uint64_t)((uint64_t)(dirt_str_len(s)) + (uint64_t)(1ULL))), s, 0ULL, 0ULL);
}

static SymTables fn_u__collect_decls_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, uint64_t pending_exp) {
  SymTables _if42 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if42 = syms;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SymTables _if41 = {0};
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
    _if41 = fn_u__collect_decls_loop(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), ts, p2, syms, nexp);
  } else {
  SymTables _if40 = {0};
  if (dirt_str_eq(kw, "enum")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type er = fn_u__collect_enum_variants(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, 0ULL, "", "");
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef enum {\n", (er).expr), "} "), ename), "__Tag;\ntypedef struct { "), ename), "__Tag tag; } "), ename), ";\n\n");
  const char* _if5 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if5 = "";
  } else {
    _if5 = " ";
  }
  __auto_type ssep = _if5;
  __auto_type nsorts = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_sorts, ssep), "("), ename), " 0)");
  __auto_type nctors = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_ctors, ssep), "("), (er).stmts), ")");
  SymTables _st6 = {0};
  _st6.eff_ret = (syms).eff_ret;
  _st6.eff_methods = (syms).eff_methods;
  _st6.layer_eff = (syms).layer_eff;
  _st6.layer_extern = (syms).layer_extern;
  _st6.fn_ret = (syms).fn_ret;
  _st6.fn_needs = (syms).fn_needs;
  _st6.fn_export = (syms).fn_export;
  _st6.struct_fields = (syms).struct_fields;
  _st6.enum_set = dirt_map_insert((syms).enum_set, ename, (uint64_t)(uintptr_t)(1ULL));
  _st6.c_types = dirt_str_concat((syms).c_types, td);
  _st6.c_effs = (syms).c_effs;
  _st6.c_fwd = (syms).c_fwd;
  _st6.wasm_fwd = (syms).wasm_fwd;
  _st6.smt_sorts = nsorts;
  _st6.smt_ctors = nctors;
  _st6.main_ret = (syms).main_ret;
  _st6.err = "";
  __auto_type nsyms = _st6;
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
    _if40 = fn_u__collect_decls_loop(((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8)), ts, (er).pos, nsyms, 0ULL);
  } else {
  SymTables _if39 = {0};
  if (dirt_str_eq(kw, "struct")) {
  __auto_type sname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), sname, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n", (sr).c_types), "} "), sname), ";\n\n");
  SymTables _st9 = {0};
  _st9.eff_ret = (syms).eff_ret;
  _st9.eff_methods = (syms).eff_methods;
  _st9.layer_eff = (syms).layer_eff;
  _st9.layer_extern = (syms).layer_extern;
  _st9.fn_ret = (syms).fn_ret;
  _st9.fn_needs = (syms).fn_needs;
  _st9.fn_export = (syms).fn_export;
  _st9.struct_fields = (sr).struct_fields;
  _st9.enum_set = (syms).enum_set;
  _st9.c_types = dirt_str_concat((syms).c_types, td);
  _st9.c_effs = (syms).c_effs;
  _st9.c_fwd = (syms).c_fwd;
  _st9.wasm_fwd = (syms).wasm_fwd;
  _st9.smt_sorts = (syms).smt_sorts;
  _st9.smt_ctors = (syms).smt_ctors;
  _st9.main_ret = (syms).main_ret;
  _st9.err = "";
  __auto_type nsyms = _st9;
  uint64_t _sa10 = (uint64_t)(rem);
  uint64_t _sb11 = (uint64_t)(1ULL);
    _if39 = fn_u__collect_decls_loop(((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11)), ts, next_pos, nsyms, 0ULL);
  } else {
  SymTables _if38 = {0};
  if (dirt_str_eq(kw, "effect")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type res = fn_u__collect_effect_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, syms, "");
  __auto_type next_pos = fn_u__str_to_u64((res).c_fwd);
  SymTables _st12 = {0};
  _st12.eff_ret = (res).eff_ret;
  _st12.eff_methods = (res).eff_methods;
  _st12.layer_eff = (res).layer_eff;
  _st12.layer_extern = (res).layer_extern;
  _st12.fn_ret = (res).fn_ret;
  _st12.fn_needs = (res).fn_needs;
  _st12.fn_export = (res).fn_export;
  _st12.struct_fields = (res).struct_fields;
  _st12.enum_set = (res).enum_set;
  _st12.c_types = (res).c_types;
  _st12.c_effs = (res).c_effs;
  _st12.c_fwd = (syms).c_fwd;
  _st12.wasm_fwd = (syms).wasm_fwd;
  _st12.smt_sorts = (res).smt_sorts;
  _st12.smt_ctors = (res).smt_ctors;
  _st12.main_ret = (res).main_ret;
  _st12.err = "";
  __auto_type nsyms = _st12;
  uint64_t _sa13 = (uint64_t)(rem);
  uint64_t _sb14 = (uint64_t)(1ULL);
    _if38 = fn_u__collect_decls_loop(((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14)), ts, next_pos, nsyms, 0ULL);
  } else {
  SymTables _if37 = {0};
  if ((dirt_str_eq(kw, "extern") || dirt_str_eq(kw, "layer"))) {
  uint64_t _if15 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if15 = 1ULL;
  } else {
    _if15 = 0ULL;
  }
  __auto_type is_ext = _if15;
  uint64_t _if16 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if16 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if16 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p0 = _if16;
  __auto_type lname = dirt_array_get_str((ts).texts, p0);
  __auto_type eff = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(2ULL))));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(4ULL))), 1ULL);
  SymTables _st17 = {0};
  _st17.eff_ret = (syms).eff_ret;
  _st17.eff_methods = (syms).eff_methods;
  _st17.layer_eff = dirt_map_insert((syms).layer_eff, lname, (uint64_t)(uintptr_t)(eff));
  _st17.layer_extern = dirt_map_insert((syms).layer_extern, lname, (uint64_t)(uintptr_t)(is_ext));
  _st17.fn_ret = (syms).fn_ret;
  _st17.fn_needs = (syms).fn_needs;
  _st17.fn_export = (syms).fn_export;
  _st17.struct_fields = (syms).struct_fields;
  _st17.enum_set = (syms).enum_set;
  _st17.c_types = (syms).c_types;
  _st17.c_effs = (syms).c_effs;
  _st17.c_fwd = (syms).c_fwd;
  _st17.wasm_fwd = (syms).wasm_fwd;
  _st17.smt_sorts = (syms).smt_sorts;
  _st17.smt_ctors = (syms).smt_ctors;
  _st17.main_ret = (syms).main_ret;
  _st17.err = "";
  __auto_type nsyms = _st17;
  uint64_t _sa18 = (uint64_t)(rem);
  uint64_t _sb19 = (uint64_t)(1ULL);
    _if37 = fn_u__collect_decls_loop(((_sa18 < _sb19) ? (uint64_t)0 : (uint64_t)(_sa18 - _sb19)), ts, next_pos, nsyms, 0ULL);
  } else {
  SymTables _if36 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  SymTables _if24 = {0};
  if ((dirt_str_eq(kw, "law") && dirt_str_eq((pr).c_params, ""))) {
  SymTables _st20 = {0};
  _st20.eff_ret = (syms).eff_ret;
  _st20.eff_methods = (syms).eff_methods;
  _st20.layer_eff = (syms).layer_eff;
  _st20.layer_extern = (syms).layer_extern;
  _st20.fn_ret = (syms).fn_ret;
  _st20.fn_needs = (syms).fn_needs;
  _st20.fn_export = (syms).fn_export;
  _st20.struct_fields = (syms).struct_fields;
  _st20.enum_set = (syms).enum_set;
  _st20.c_types = (syms).c_types;
  _st20.c_effs = (syms).c_effs;
  _st20.c_fwd = (syms).c_fwd;
  _st20.wasm_fwd = (syms).wasm_fwd;
  _st20.smt_sorts = (syms).smt_sorts;
  _st20.smt_ctors = (syms).smt_ctors;
  _st20.main_ret = (syms).main_ret;
  _st20.err = "ClosedLaw";
    _if24 = _st20;
  } else {
  uint64_t _if21 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if21 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if21 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if21;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa22 = (uint64_t)(rem);
  uint64_t _sb23 = (uint64_t)(1ULL);
    _if24 = fn_u__collect_decls_loop(((_sa22 < _sb23) ? (uint64_t)0 : (uint64_t)(_sa22 - _sb23)), ts, next_pos, syms, 0ULL);
  }
    _if36 = _if24;
  } else {
  SymTables _if35 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if26 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if26 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st25 = {0};
  _st25.pos = (tr).pos;
  _st25.stmts = "";
  _st25.expr = "";
  _st25.ty = "";
  _st25.counter = 0ULL;
  _st25.err = "";
    _if26 = _st25;
  }
  __auto_type nr = _if26;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), 1ULL);
  const char* _if27 = {0};
  if ((pending_exp == 1ULL)) {
    _if27 = "DIRT_EXPORT ";
  } else {
    _if27 = "static ";
  }
  __auto_type vis = _if27;
  const char* _if28 = {0};
  if ((pending_exp == 1ULL)) {
    _if28 = fname;
  } else {
    _if28 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if28;
  __auto_type fwd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ");\n");
  const char* _if29 = {0};
  if ((dirt_str_eq((nr).expr, "") && fn_u__is_copy_type((tr).bty))) {
    _if29 = dirt_str_concat((syms).wasm_fwd, fwd);
  } else {
    _if29 = (syms).wasm_fwd;
  }
  __auto_type wfwd = _if29;
  const char* _if30 = {0};
  if (dirt_str_eq(fname, "main")) {
    _if30 = (tr).bty;
  } else {
    _if30 = (syms).main_ret;
  }
  __auto_type mret = _if30;
  SymTables _st31 = {0};
  _st31.eff_ret = (syms).eff_ret;
  _st31.eff_methods = (syms).eff_methods;
  _st31.layer_eff = (syms).layer_eff;
  _st31.layer_extern = (syms).layer_extern;
  _st31.fn_ret = dirt_map_insert((syms).fn_ret, fname, (uint64_t)(uintptr_t)((tr).bty));
  _st31.fn_needs = dirt_map_insert((syms).fn_needs, fname, (uint64_t)(uintptr_t)((nr).expr));
  _st31.fn_export = dirt_map_insert((syms).fn_export, fname, (uint64_t)(uintptr_t)(pending_exp));
  _st31.struct_fields = (syms).struct_fields;
  _st31.enum_set = (syms).enum_set;
  _st31.c_types = (syms).c_types;
  _st31.c_effs = (syms).c_effs;
  _st31.c_fwd = dirt_str_concat((syms).c_fwd, fwd);
  _st31.wasm_fwd = wfwd;
  _st31.smt_sorts = (syms).smt_sorts;
  _st31.smt_ctors = (syms).smt_ctors;
  _st31.main_ret = mret;
  _st31.err = "";
  __auto_type nsyms = _st31;
  uint64_t _sa32 = (uint64_t)(rem);
  uint64_t _sb33 = (uint64_t)(1ULL);
    _if35 = fn_u__collect_decls_loop(((_sa32 < _sb33) ? (uint64_t)0 : (uint64_t)(_sa32 - _sb33)), ts, next_pos, nsyms, 0ULL);
  } else {
  SymTables _st34 = {0};
  _st34.eff_ret = (syms).eff_ret;
  _st34.eff_methods = (syms).eff_methods;
  _st34.layer_eff = (syms).layer_eff;
  _st34.layer_extern = (syms).layer_extern;
  _st34.fn_ret = (syms).fn_ret;
  _st34.fn_needs = (syms).fn_needs;
  _st34.fn_export = (syms).fn_export;
  _st34.struct_fields = (syms).struct_fields;
  _st34.enum_set = (syms).enum_set;
  _st34.c_types = (syms).c_types;
  _st34.c_effs = (syms).c_effs;
  _st34.c_fwd = (syms).c_fwd;
  _st34.wasm_fwd = (syms).wasm_fwd;
  _st34.smt_sorts = (syms).smt_sorts;
  _st34.smt_ctors = (syms).smt_ctors;
  _st34.main_ret = (syms).main_ret;
  _st34.err = "SyntaxError";
    _if35 = _st34;
  }
    _if36 = _if35;
  }
    _if37 = _if36;
  }
    _if38 = _if37;
  }
    _if39 = _if38;
  }
    _if40 = _if39;
  }
    _if41 = _if40;
  }
    _if42 = _if41;
  }
  return _if42;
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
  __auto_type mlen = dirt_str_len(mlist);
  ExprRes _if8 = {0};
  if (((rem == 0ULL) || (idx >= mlen))) {
  ExprRes _st1 = {0};
  _st1.pos = 0ULL;
  _st1.stmts = setup_acc;
  _st1.expr = restore_acc;
  _st1.ty = "";
  _st1.counter = counter;
  _st1.err = "";
    _if8 = _st1;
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
  ExprRes _if7 = {0};
  if (dirt_str_eq(hfn, "NULL")) {
  ExprRes _st3 = {0};
  _st3.pos = 0ULL;
  _st3.stmts = "";
  _st3.expr = "";
  _st3.ty = "";
  _st3.counter = counter;
  _st3.err = "UnknownExternOp";
    _if7 = _st3;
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
    _if7 = fn_u__emit_provide_setup(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)), mlist, next_i, ename, lname, is_ext, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), dirt_str_concat(setup_acc, s1), dirt_str_concat(restore_acc, r1));
  }
    _if8 = _if7;
  }
  return _if8;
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
  uint64_t _if25 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if25 = count;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  uint64_t _if24 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if24 = fn_u__count_var_uses(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, vname, count, ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL))));
  } else {
  uint64_t _if23 = {0};
  if ((k == 7ULL)) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  uint64_t _sa5 = (uint64_t)(depth);
  uint64_t _sb6 = (uint64_t)(1ULL);
    _if23 = fn_u__count_var_uses(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, vname, count, ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)));
  } else {
  uint64_t _if22 = {0};
  if (((depth == 0ULL) && dirt_str_eq(txt, "let"))) {
  uint64_t _if7 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 24ULL)) {
    _if7 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if7 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_n = _if7;
  uint64_t _if10 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_n), vname)) {
    _if10 = count;
  } else {
  uint64_t _sa8 = (uint64_t)(rem);
  uint64_t _sb9 = (uint64_t)(1ULL);
    _if10 = fn_u__count_var_uses(((_sa8 < _sb9) ? (uint64_t)0 : (uint64_t)(_sa8 - _sb9)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, vname, count, depth);
  }
    _if22 = _if10;
  } else {
  uint64_t _if21 = {0};
  if ((((depth == 0ULL) && (k == 1ULL)) && dirt_str_eq(txt, vname))) {
  uint64_t _if13 = {0};
  if ((pos > 0ULL)) {
  uint64_t _sa11 = (uint64_t)(pos);
  uint64_t _sb12 = (uint64_t)(1ULL);
    _if13 = dirt_array_get_u64((ts).kinds, ((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12)));
  } else {
    _if13 = 0ULL;
  }
  __auto_type prev_k = _if13;
  __auto_type next_k = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _if18 = {0};
  if (((prev_k == 14ULL) || (next_k == 11ULL))) {
  uint64_t _sa14 = (uint64_t)(rem);
  uint64_t _sb15 = (uint64_t)(1ULL);
    _if18 = fn_u__count_var_uses(((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, vname, count, depth);
  } else {
  uint64_t _sa16 = (uint64_t)(rem);
  uint64_t _sb17 = (uint64_t)(1ULL);
    _if18 = fn_u__count_var_uses(((_sa16 < _sb17) ? (uint64_t)0 : (uint64_t)(_sa16 - _sb17)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, vname, ((uint64_t)((uint64_t)(count) + (uint64_t)(1ULL))), depth);
  }
    _if21 = _if18;
  } else {
  uint64_t _sa19 = (uint64_t)(rem);
  uint64_t _sb20 = (uint64_t)(1ULL);
    _if21 = fn_u__count_var_uses(((_sa19 < _sb20) ? (uint64_t)0 : (uint64_t)(_sa19 - _sb20)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, vname, count, depth);
  }
    _if22 = _if21;
  }
    _if23 = _if22;
  }
    _if24 = _if23;
  }
    _if25 = _if24;
  }
  return _if25;
}

static ExprRes fn_u__emit_smt_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* aux_s) {
  ExprRes _if166 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "";
  _st1.ty = "";
  _st1.counter = counter;
  _st1.err = "SkipSmt";
    _if166 = _st1;
  } else {
  ExprRes _if165 = {0};
  if ((mode == 0ULL)) {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  ExprRes _if13 = {0};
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
    _if13 = _if10;
  } else {
  uint64_t _sa11 = (uint64_t)(fuel);
  uint64_t _sb12 = (uint64_t)(1ULL);
    _if13 = fn_u__emit_smt_expr(((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12)), 1ULL, ts, pos, syms, vtypes, counter, "", "", "");
  }
    _if165 = _if13;
  } else {
  ExprRes _if164 = {0};
  if ((mode == 1ULL)) {
  uint64_t _sa14 = (uint64_t)(fuel);
  uint64_t _sb15 = (uint64_t)(1ULL);
  __auto_type lr = fn_u__emit_smt_expr(((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15)), 2ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if18 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
    _if18 = lr;
  } else {
  uint64_t _sa16 = (uint64_t)(fuel);
  uint64_t _sb17 = (uint64_t)(1ULL);
    _if18 = fn_u__emit_smt_expr(((_sa16 < _sb17) ? (uint64_t)0 : (uint64_t)(_sa16 - _sb17)), 10ULL, ts, (lr).pos, syms, vtypes, (lr).counter, (lr).expr, (lr).ty, "1");
  }
    _if164 = _if18;
  } else {
  ExprRes _if163 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if29 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa19 = (uint64_t)(fuel);
  uint64_t _sb20 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_smt_expr(((_sa19 < _sb20) ? (uint64_t)0 : (uint64_t)(_sa19 - _sb20)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if27 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if27 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa21 = (uint64_t)(fuel);
  uint64_t _sb22 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_smt_expr(((_sa21 < _sb22) ? (uint64_t)0 : (uint64_t)(_sa21 - _sb22)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if26 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if26 = rr2;
  } else {
  __auto_type comb = fn_u__emit_binop_smt(k, lhs_expr, (rr2).expr);
  const char* _if23 = {0};
  if ((k == 24ULL)) {
    _if23 = "U64";
  } else {
    _if23 = "Bool";
  }
  __auto_type rty = _if23;
  uint64_t _sa24 = (uint64_t)(fuel);
  uint64_t _sb25 = (uint64_t)(1ULL);
    _if26 = fn_u__emit_smt_expr(((_sa24 < _sb25) ? (uint64_t)0 : (uint64_t)(_sa24 - _sb25)), 10ULL, ts, (rr2).pos, syms, vtypes, (rr2).counter, comb, rty, aux_s);
  }
    _if27 = _if26;
  }
    _if29 = _if27;
  } else {
  ExprRes _st28 = {0};
  _st28.pos = pos;
  _st28.stmts = "";
  _st28.expr = lhs_expr;
  _st28.ty = lhs_ty;
  _st28.counter = counter;
  _st28.err = "";
    _if29 = _st28;
  }
    _if163 = _if29;
  } else {
  ExprRes _if162 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa30 = (uint64_t)(fuel);
  uint64_t _sb31 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_smt_expr(((_sa30 < _sb31) ? (uint64_t)0 : (uint64_t)(_sa30 - _sb31)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if34 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if34 = pr;
  } else {
  uint64_t _sa32 = (uint64_t)(fuel);
  uint64_t _sb33 = (uint64_t)(1ULL);
    _if34 = fn_u__emit_smt_expr(((_sa32 < _sb33) ? (uint64_t)0 : (uint64_t)(_sa32 - _sb33)), 11ULL, ts, (pr).pos, syms, vtypes, (pr).counter, (pr).expr, (pr).ty, "");
  }
    _if162 = _if34;
  } else {
  ExprRes _if161 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if60 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if58 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  uint64_t _sa35 = (uint64_t)(fuel);
  uint64_t _sb36 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa35 < _sb36) ? (uint64_t)0 : (uint64_t)(_sa35 - _sb36)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if56 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if56 = ar;
  } else {
  ExprRes _if55 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) != 5ULL)) {
  ExprRes _st37 = {0};
  _st37.pos = (ar).pos;
  _st37.stmts = "";
  _st37.expr = "";
  _st37.ty = "";
  _st37.counter = (ar).counter;
  _st37.err = "SkipSmt";
    _if55 = _st37;
  } else {
  const char* _if39 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if39 = "256";
  } else {
  const char* _if38 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if38 = "4294967296";
  } else {
    _if38 = "18446744073709551616";
  }
    _if39 = _if38;
  }
  __auto_type modulus = _if39;
  const char* _if41 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if41 = "255";
  } else {
  const char* _if40 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if40 = "4294967295";
  } else {
    _if40 = "18446744073709551615";
  }
    _if41 = _if40;
  }
  __auto_type maxv = _if41;
  ExprRes _if54 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ ", lhs_expr), " "), (ar).expr), ") "), modulus), ")");
  uint64_t _sa42 = (uint64_t)(fuel);
  uint64_t _sb43 = (uint64_t)(1ULL);
    _if54 = fn_u__emit_smt_expr(((_sa42 < _sb43) ? (uint64_t)0 : (uint64_t)(_sa42 - _sb43)), 11ULL, ts, ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL))), syms, vtypes, (ar).counter, e, lhs_ty, "");
  } else {
  ExprRes _if53 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ (- ", lhs_expr), " "), (ar).expr), ") "), modulus), ") "), modulus), ")");
  uint64_t _sa44 = (uint64_t)(fuel);
  uint64_t _sb45 = (uint64_t)(1ULL);
    _if53 = fn_u__emit_smt_expr(((_sa44 < _sb45) ? (uint64_t)0 : (uint64_t)(_sa44 - _sb45)), 11ULL, ts, ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL))), syms, vtypes, (ar).counter, e, lhs_ty, "");
  } else {
  ExprRes _if52 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (> (+ ", lhs_expr), " "), (ar).expr), ") "), maxv), ") "), maxv), " (+ "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa46 = (uint64_t)(fuel);
  uint64_t _sb47 = (uint64_t)(1ULL);
    _if52 = fn_u__emit_smt_expr(((_sa46 < _sb47) ? (uint64_t)0 : (uint64_t)(_sa46 - _sb47)), 11ULL, ts, ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL))), syms, vtypes, (ar).counter, e, lhs_ty, "");
  } else {
  ExprRes _if51 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (< (- ", lhs_expr), " "), (ar).expr), ") 0) 0 (- "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa48 = (uint64_t)(fuel);
  uint64_t _sb49 = (uint64_t)(1ULL);
    _if51 = fn_u__emit_smt_expr(((_sa48 < _sb49) ? (uint64_t)0 : (uint64_t)(_sa48 - _sb49)), 11ULL, ts, ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL))), syms, vtypes, (ar).counter, e, lhs_ty, "");
  } else {
  ExprRes _st50 = {0};
  _st50.pos = (ar).pos;
  _st50.stmts = "";
  _st50.expr = "";
  _st50.ty = "";
  _st50.counter = (ar).counter;
  _st50.err = "SkipSmt";
    _if51 = _st50;
  }
    _if52 = _if51;
  }
    _if53 = _if52;
  }
    _if54 = _if53;
  }
    _if55 = _if54;
  }
    _if56 = _if55;
  }
    _if58 = _if56;
  } else {
  ExprRes _st57 = {0};
  _st57.pos = pos;
  _st57.stmts = "";
  _st57.expr = "";
  _st57.ty = "";
  _st57.counter = counter;
  _st57.err = "SkipSmt";
    _if58 = _st57;
  }
    _if60 = _if58;
  } else {
  ExprRes _st59 = {0};
  _st59.pos = pos;
  _st59.stmts = "";
  _st59.expr = lhs_expr;
  _st59.ty = lhs_ty;
  _st59.counter = counter;
  _st59.err = "";
    _if60 = _st59;
  }
    _if161 = _if60;
  } else {
  ExprRes _if160 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if69 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st61 = {0};
  _st61.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st61.stmts = "";
  _st61.expr = lhs_expr;
  _st61.ty = "";
  _st61.counter = counter;
  _st61.err = "";
    _if69 = _st61;
  } else {
  uint64_t _sa62 = (uint64_t)(fuel);
  uint64_t _sb63 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa62 < _sb63) ? (uint64_t)0 : (uint64_t)(_sa62 - _sb63)), 1ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if68 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if68 = ar;
  } else {
  const char* _if64 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if64 = "";
  } else {
    _if64 = " ";
  }
  __auto_type sep = _if64;
  uint64_t _if65 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if65 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if65 = (ar).pos;
  }
  __auto_type p1 = _if65;
  uint64_t _sa66 = (uint64_t)(fuel);
  uint64_t _sb67 = (uint64_t)(1ULL);
    _if68 = fn_u__emit_smt_expr(((_sa66 < _sb67) ? (uint64_t)0 : (uint64_t)(_sa66 - _sb67)), 13ULL, ts, p1, syms, vtypes, (ar).counter, dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr), "", "");
  }
    _if69 = _if68;
  }
    _if160 = _if69;
  } else {
  ExprRes _if159 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if87 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st70 = {0};
  _st70.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st70.stmts = "";
  _st70.expr = lhs_expr;
  _st70.ty = lhs_ty;
  _st70.counter = counter;
  _st70.err = "";
    _if87 = _st70;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  ExprRes _if86 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  uint64_t _sa71 = (uint64_t)(fuel);
  uint64_t _sb72 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa71 < _sb72) ? (uint64_t)0 : (uint64_t)(_sa71 - _sb72)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if76 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if76 = br;
  } else {
  uint64_t _if73 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if73 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if73 = (br).pos;
  }
  __auto_type p1 = _if73;
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  const char* _if74 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if74 = (br).ty;
  } else {
    _if74 = lhs_ty;
  }
  __auto_type rty = _if74;
  ExprRes _st75 = {0};
  _st75.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st75.stmts = "";
  _st75.expr = closed;
  _st75.ty = rty;
  _st75.counter = 0ULL;
  _st75.err = "";
    _if76 = _st75;
  }
    _if86 = _if76;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa77 = (uint64_t)(fuel);
  uint64_t _sb78 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa77 < _sb78) ? (uint64_t)0 : (uint64_t)(_sa77 - _sb78)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if85 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if85 = br;
  } else {
  uint64_t _if79 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if79 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if79 = (br).pos;
  }
  __auto_type p1 = _if79;
  const char* _if80 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if80 = (br).ty;
  } else {
    _if80 = lhs_ty;
  }
  __auto_type rty = _if80;
  ExprRes _if84 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 7ULL)) {
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  ExprRes _st81 = {0};
  _st81.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st81.stmts = "";
  _st81.expr = closed;
  _st81.ty = rty;
  _st81.counter = 0ULL;
  _st81.err = "";
    _if84 = _st81;
  } else {
  __auto_type cond = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(= ", aux_s), " dt__"), p_tok), "__"), vname), ")");
  __auto_type piece = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", cond), " "), (br).expr), " ");
  uint64_t _sa82 = (uint64_t)(fuel);
  uint64_t _sb83 = (uint64_t)(1ULL);
    _if84 = fn_u__emit_smt_expr(((_sa82 < _sb83) ? (uint64_t)0 : (uint64_t)(_sa82 - _sb83)), 15ULL, ts, p1, syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), dirt_str_concat(lhs_expr, piece), rty, aux_s);
  }
    _if85 = _if84;
  }
    _if86 = _if85;
  }
    _if87 = _if86;
  }
    _if159 = _if87;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if158 = {0};
  if ((k == 2ULL)) {
  ExprRes _st88 = {0};
  _st88.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st88.stmts = "";
  _st88.expr = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  _st88.ty = "U64";
  _st88.counter = counter;
  _st88.err = "";
    _if158 = _st88;
  } else {
  ExprRes _if157 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st89 = {0};
  _st89.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st89.stmts = "";
  _st89.expr = dirt_str_concat(dirt_str_concat("(- ", num), ")");
  _st89.ty = "I64";
  _st89.counter = counter;
  _st89.err = "";
    _if157 = _st89;
  } else {
  ExprRes _if156 = {0};
  if ((k == 4ULL)) {
  uint64_t _sa90 = (uint64_t)(fuel);
  uint64_t _sb91 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_smt_expr(((_sa90 < _sb91) ? (uint64_t)0 : (uint64_t)(_sa90 - _sb91)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if95 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if95 = ir;
  } else {
  ExprRes _if94 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st92 = {0};
  _st92.pos = (ir).pos;
  _st92.stmts = "";
  _st92.expr = "";
  _st92.ty = "";
  _st92.counter = (ir).counter;
  _st92.err = "SkipSmt";
    _if94 = _st92;
  } else {
  ExprRes _st93 = {0};
  _st93.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st93.stmts = "";
  _st93.expr = (ir).expr;
  _st93.ty = (ir).ty;
  _st93.counter = (ir).counter;
  _st93.err = "";
    _if94 = _st93;
  }
    _if95 = _if94;
  }
    _if156 = _if95;
  } else {
  ExprRes _if155 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa96 = (uint64_t)(fuel);
  uint64_t _sb97 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa96 < _sb97) ? (uint64_t)0 : (uint64_t)(_sa96 - _sb97)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if101 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if101 = br;
  } else {
  ExprRes _if100 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st98 = {0};
  _st98.pos = (br).pos;
  _st98.stmts = "";
  _st98.expr = "";
  _st98.ty = "";
  _st98.counter = (br).counter;
  _st98.err = "SkipSmt";
    _if100 = _st98;
  } else {
  ExprRes _st99 = {0};
  _st99.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st99.stmts = "";
  _st99.expr = (br).expr;
  _st99.ty = (br).ty;
  _st99.counter = (br).counter;
  _st99.err = "";
    _if100 = _st99;
  }
    _if101 = _if100;
  }
    _if155 = _if101;
  } else {
  ExprRes _if154 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st102 = {0};
  _st102.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st102.stmts = "";
  _st102.expr = txt;
  _st102.ty = "Bool";
  _st102.counter = counter;
  _st102.err = "";
    _if154 = _st102;
  } else {
  ExprRes _if153 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa103 = (uint64_t)(fuel);
  uint64_t _sb104 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_smt_expr(((_sa103 < _sb104) ? (uint64_t)0 : (uint64_t)(_sa103 - _sb104)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if116 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if116 = cr;
  } else {
  uint64_t _sa105 = (uint64_t)(fuel);
  uint64_t _sb106 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_smt_expr(((_sa105 < _sb106) ? (uint64_t)0 : (uint64_t)(_sa105 - _sb106)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vtypes, (cr).counter, "", "", "");
  ExprRes _if115 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if115 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if112 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa107 = (uint64_t)(fuel);
  uint64_t _sb108 = (uint64_t)(1ULL);
    _if112 = fn_u__emit_smt_expr(((_sa107 < _sb108) ? (uint64_t)0 : (uint64_t)(_sa107 - _sb108)), 3ULL, ts, p_else, syms, vtypes, (tr).counter, "", "", "");
  } else {
  uint64_t _sa109 = (uint64_t)(fuel);
  uint64_t _sb110 = (uint64_t)(1ULL);
  __auto_type ei = fn_u__emit_smt_expr(((_sa109 < _sb110) ? (uint64_t)0 : (uint64_t)(_sa109 - _sb110)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vtypes, (tr).counter, "", "", "");
  ExprRes _st111 = {0};
  _st111.pos = ((uint64_t)((uint64_t)((ei).pos) + (uint64_t)(1ULL)));
  _st111.stmts = "";
  _st111.expr = (ei).expr;
  _st111.ty = (ei).ty;
  _st111.counter = (ei).counter;
  _st111.err = (ei).err;
    _if112 = _st111;
  }
  __auto_type er = _if112;
  ExprRes _if114 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if114 = er;
  } else {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", (cr).expr), " "), (tr).expr), " "), (er).expr), ")");
  ExprRes _st113 = {0};
  _st113.pos = (er).pos;
  _st113.stmts = "";
  _st113.expr = e;
  _st113.ty = (tr).ty;
  _st113.counter = (er).counter;
  _st113.err = "";
    _if114 = _st113;
  }
    _if115 = _if114;
  }
    _if116 = _if115;
  }
    _if153 = _if116;
  } else {
  ExprRes _if152 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa117 = (uint64_t)(fuel);
  uint64_t _sb118 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_smt_expr(((_sa117 < _sb118) ? (uint64_t)0 : (uint64_t)(_sa117 - _sb118)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if121 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if121 = sr;
  } else {
  uint64_t _sa119 = (uint64_t)(fuel);
  uint64_t _sb120 = (uint64_t)(1ULL);
    _if121 = fn_u__emit_smt_expr(((_sa119 < _sb120) ? (uint64_t)0 : (uint64_t)(_sa119 - _sb120)), 15ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, vtypes, 0ULL, "", "", (sr).expr);
  }
    _if152 = _if121;
  } else {
  ExprRes _if151 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  ExprRes _if127 = {0};
  if ((is_ext == 1ULL)) {
  ExprRes _st122 = {0};
  _st122.pos = pos;
  _st122.stmts = "";
  _st122.expr = "";
  _st122.ty = "";
  _st122.counter = counter;
  _st122.err = "ExternLayerInPure";
    _if127 = _st122;
  } else {
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type nvt = dirt_map_insert(vtypes, dirt_str_concat("$layer:", ename), (uint64_t)(uintptr_t)(lname));
  dirt_rc_retain(nvt);
  uint64_t _sa123 = (uint64_t)(fuel);
  uint64_t _sb124 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa123 < _sb124) ? (uint64_t)0 : (uint64_t)(_sa123 - _sb124)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, counter, "", "", "");
  ExprRes _if126 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if126 = br;
  } else {
  ExprRes _st125 = {0};
  _st125.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st125.stmts = "";
  _st125.expr = (br).expr;
  _st125.ty = (br).ty;
  _st125.counter = (br).counter;
  _st125.err = "";
    _if126 = _st125;
  }
    _if127 = _if126;
  }
    _if151 = _if127;
  } else {
  ExprRes _if150 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if148 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if130 = {0};
  if (dirt_map_contains((syms).enum_set, txt)) {
  ExprRes _st128 = {0};
  _st128.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st128.stmts = "";
  _st128.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat("dt__", txt), "__"), vname);
  _st128.ty = txt;
  _st128.counter = counter;
  _st128.err = "";
    _if130 = _st128;
  } else {
  ExprRes _st129 = {0};
  _st129.pos = pos;
  _st129.stmts = "";
  _st129.expr = "";
  _st129.ty = "";
  _st129.counter = counter;
  _st129.err = "SkipSmt";
    _if130 = _st129;
  }
    _if148 = _if130;
  } else {
  ExprRes _if147 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  __auto_type lname = dirt_map_get_str(vtypes, dirt_str_concat("$layer:", txt));
  ExprRes _if137 = {0};
  if (dirt_str_eq(lname, "")) {
  ExprRes _st131 = {0};
  _st131.pos = pos;
  _st131.stmts = "";
  _st131.expr = "";
  _st131.ty = "";
  _st131.counter = counter;
  _st131.err = "SkipSmt";
    _if137 = _st131;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa132 = (uint64_t)(fuel);
  uint64_t _sb133 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa132 < _sb133) ? (uint64_t)0 : (uint64_t)(_sa132 - _sb133)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if136 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if136 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  __auto_type sym = dirt_str_concat(dirt_str_concat(dirt_str_concat("lm__", lname), "__"), mname);
  const char* _if134 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if134 = sym;
  } else {
    _if134 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(", sym), " "), (ar).expr), ")");
  }
  __auto_type e = _if134;
  ExprRes _st135 = {0};
  _st135.pos = (ar).pos;
  _st135.stmts = "";
  _st135.expr = e;
  _st135.ty = rty;
  _st135.counter = (ar).counter;
  _st135.err = "";
    _if136 = _st135;
  }
    _if137 = _if136;
  }
    _if147 = _if137;
  } else {
  ExprRes _if146 = {0};
  if (((k1 == 4ULL) && dirt_map_contains((syms).fn_ret, txt))) {
  uint64_t _sa138 = (uint64_t)(fuel);
  uint64_t _sb139 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa138 < _sb139) ? (uint64_t)0 : (uint64_t)(_sa138 - _sb139)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if142 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if142 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if140 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if140 = dirt_str_concat("fn__", txt);
  } else {
    _if140 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(fn__", txt), " "), (ar).expr), ")");
  }
  __auto_type e = _if140;
  ExprRes _st141 = {0};
  _st141.pos = (ar).pos;
  _st141.stmts = "";
  _st141.expr = e;
  _st141.ty = rty;
  _st141.counter = (ar).counter;
  _st141.err = "";
    _if142 = _st141;
  }
    _if146 = _if142;
  } else {
  ExprRes _if145 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  ExprRes _st143 = {0};
  _st143.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st143.stmts = "";
  _st143.expr = dirt_str_concat("v__", txt);
  _st143.ty = dirt_map_get_str(vtypes, txt);
  _st143.counter = counter;
  _st143.err = "";
    _if145 = _st143;
  } else {
  ExprRes _st144 = {0};
  _st144.pos = pos;
  _st144.stmts = "";
  _st144.expr = "";
  _st144.ty = "";
  _st144.counter = counter;
  _st144.err = "SkipSmt";
    _if145 = _st144;
  }
    _if146 = _if145;
  }
    _if147 = _if146;
  }
    _if148 = _if147;
  }
    _if150 = _if148;
  } else {
  ExprRes _st149 = {0};
  _st149.pos = pos;
  _st149.stmts = "";
  _st149.expr = "";
  _st149.ty = "";
  _st149.counter = counter;
  _st149.err = "SkipSmt";
    _if150 = _st149;
  }
    _if151 = _if150;
  }
    _if152 = _if151;
  }
    _if153 = _if152;
  }
    _if154 = _if153;
  }
    _if155 = _if154;
  }
    _if156 = _if155;
  }
    _if157 = _if156;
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
  return _if166;
}

static ExprRes fn_u__emit_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* lhs_stmts, const char* aux_s) {
  ExprRes _if309 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "0";
  _st1.ty = "U64";
  _st1.counter = counter;
  _st1.err = "FuelExhausted";
    _if309 = _st1;
  } else {
  ExprRes _if308 = {0};
  if ((mode == 0ULL)) {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  ExprRes _if19 = {0};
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
  __auto_type vr = fn_u__emit_expr(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), 1ULL, ts, ((uint64_t)((uint64_t)(p_name) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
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
  _st9.err = "AffineMoveError";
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
    _if19 = _if16;
  } else {
  uint64_t _sa17 = (uint64_t)(fuel);
  uint64_t _sb18 = (uint64_t)(1ULL);
    _if19 = fn_u__emit_expr(((_sa17 < _sb18) ? (uint64_t)0 : (uint64_t)(_sa17 - _sb18)), 1ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  }
    _if308 = _if19;
  } else {
  ExprRes _if307 = {0};
  if ((mode == 1ULL)) {
  uint64_t _sa20 = (uint64_t)(fuel);
  uint64_t _sb21 = (uint64_t)(1ULL);
  __auto_type lr = fn_u__emit_expr(((_sa20 < _sb21) ? (uint64_t)0 : (uint64_t)(_sa20 - _sb21)), 2ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if24 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
    _if24 = lr;
  } else {
  uint64_t _sa22 = (uint64_t)(fuel);
  uint64_t _sb23 = (uint64_t)(1ULL);
    _if24 = fn_u__emit_expr(((_sa22 < _sb23) ? (uint64_t)0 : (uint64_t)(_sa22 - _sb23)), 10ULL, ts, (lr).pos, syms, vtypes, (lr).counter, (lr).expr, (lr).ty, (lr).stmts, "1");
  }
    _if307 = _if24;
  } else {
  ExprRes _if306 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if37 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa25 = (uint64_t)(fuel);
  uint64_t _sb26 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_expr(((_sa25 < _sb26) ? (uint64_t)0 : (uint64_t)(_sa25 - _sb26)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if35 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if35 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa27 = (uint64_t)(fuel);
  uint64_t _sb28 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_expr(((_sa27 < _sb28) ? (uint64_t)0 : (uint64_t)(_sa27 - _sb28)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, (rr).stmts, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if34 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if34 = rr2;
  } else {
  ExprRes _if33 = {0};
  if (fn_u__check_binop_ok(k, lhs_ty, (rr2).ty)) {
  __auto_type is_en = (dirt_map_contains((syms).enum_set, lhs_ty) || dirt_map_contains((syms).enum_set, (rr2).ty));
  __auto_type comb = fn_u__emit_binop_c(k, lhs_expr, lhs_ty, (rr2).expr, (rr2).ty, is_en);
  const char* _if29 = {0};
  if ((k == 24ULL)) {
    _if29 = "U64";
  } else {
    _if29 = "Bool";
  }
  __auto_type rty = _if29;
  uint64_t _sa30 = (uint64_t)(fuel);
  uint64_t _sb31 = (uint64_t)(1ULL);
    _if33 = fn_u__emit_expr(((_sa30 < _sb31) ? (uint64_t)0 : (uint64_t)(_sa30 - _sb31)), 10ULL, ts, (rr2).pos, syms, vtypes, (rr2).counter, comb, rty, dirt_str_concat(lhs_stmts, (rr2).stmts), aux_s);
  } else {
  ExprRes _st32 = {0};
  _st32.pos = pos;
  _st32.stmts = "";
  _st32.expr = "0";
  _st32.ty = "U64";
  _st32.counter = (rr2).counter;
  _st32.err = "TypeMismatch";
    _if33 = _st32;
  }
    _if34 = _if33;
  }
    _if35 = _if34;
  }
    _if37 = _if35;
  } else {
  ExprRes _st36 = {0};
  _st36.pos = pos;
  _st36.stmts = lhs_stmts;
  _st36.expr = lhs_expr;
  _st36.ty = lhs_ty;
  _st36.counter = counter;
  _st36.err = "";
    _if37 = _st36;
  }
    _if306 = _if37;
  } else {
  ExprRes _if305 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa38 = (uint64_t)(fuel);
  uint64_t _sb39 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_expr(((_sa38 < _sb39) ? (uint64_t)0 : (uint64_t)(_sa38 - _sb39)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if42 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if42 = pr;
  } else {
  uint64_t _sa40 = (uint64_t)(fuel);
  uint64_t _sb41 = (uint64_t)(1ULL);
    _if42 = fn_u__emit_expr(((_sa40 < _sb41) ? (uint64_t)0 : (uint64_t)(_sa40 - _sb41)), 11ULL, ts, (pr).pos, syms, vtypes, (pr).counter, (pr).expr, (pr).ty, (pr).stmts, "");
  }
    _if305 = _if42;
  } else {
  ExprRes _if304 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if140 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if138 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  uint64_t _sa43 = (uint64_t)(fuel);
  uint64_t _sb44 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa43 < _sb44) ? (uint64_t)0 : (uint64_t)(_sa43 - _sb44)), 12ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if135 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if135 = ar;
  } else {
  __auto_type st = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type a0 = (ar).expr;
  __auto_type a1 = (ar).ty;
  ExprRes _if134 = {0};
  if (dirt_str_eq(mname, "len")) {
  const char* _if47 = {0};
  if (dirt_str_eq(lhs_ty, "String")) {
    _if47 = dirt_str_concat(dirt_str_concat("dirt_str_len(", lhs_expr), ")");
  } else {
  const char* _if46 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if46 = dirt_str_concat(dirt_str_concat("dirt_map_len(", lhs_expr), ")");
  } else {
  const char* _if45 = {0};
  if (dirt_str_eq(lhs_ty, "Bytes")) {
    _if45 = dirt_str_concat(dirt_str_concat("dirt_bytes_len(", lhs_expr), ")");
  } else {
    _if45 = dirt_str_concat(dirt_str_concat("dirt_array_len(", lhs_expr), ")");
  }
    _if46 = _if45;
  }
    _if47 = _if46;
  }
  __auto_type call = _if47;
  uint64_t _sa48 = (uint64_t)(fuel);
  uint64_t _sb49 = (uint64_t)(1ULL);
    _if134 = fn_u__emit_expr(((_sa48 < _sb49) ? (uint64_t)0 : (uint64_t)(_sa48 - _sb49)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "U64", st, "");
  } else {
  ExprRes _if133 = {0};
  if (dirt_str_eq(mname, "concat")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_concat(", lhs_expr), ", "), a0), ")");
  uint64_t _sa50 = (uint64_t)(fuel);
  uint64_t _sb51 = (uint64_t)(1ULL);
    _if133 = fn_u__emit_expr(((_sa50 < _sb51) ? (uint64_t)0 : (uint64_t)(_sa50 - _sb51)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "String", st, "");
  } else {
  ExprRes _if132 = {0};
  if (dirt_str_eq(mname, "slice")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_slice(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa52 = (uint64_t)(fuel);
  uint64_t _sb53 = (uint64_t)(1ULL);
    _if132 = fn_u__emit_expr(((_sa52 < _sb53) ? (uint64_t)0 : (uint64_t)(_sa52 - _sb53)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "String", st, "");
  } else {
  ExprRes _if131 = {0};
  if (dirt_str_eq(mname, "contains")) {
  const char* _if54 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if54 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_contains(", lhs_expr), ", "), a0), ")");
  } else {
    _if54 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_contains(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if54;
  uint64_t _sa55 = (uint64_t)(fuel);
  uint64_t _sb56 = (uint64_t)(1ULL);
    _if131 = fn_u__emit_expr(((_sa55 < _sb56) ? (uint64_t)0 : (uint64_t)(_sa55 - _sb56)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "Bool", st, "");
  } else {
  ExprRes _if130 = {0};
  if (dirt_str_eq(mname, "starts_with")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_starts_with(", lhs_expr), ", "), a0), ")");
  uint64_t _sa57 = (uint64_t)(fuel);
  uint64_t _sb58 = (uint64_t)(1ULL);
    _if130 = fn_u__emit_expr(((_sa57 < _sb58) ? (uint64_t)0 : (uint64_t)(_sa57 - _sb58)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "Bool", st, "");
  } else {
  ExprRes _if129 = {0};
  if (dirt_str_eq(mname, "strip_quoted")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_strip_quoted(", lhs_expr), ")");
  uint64_t _sa59 = (uint64_t)(fuel);
  uint64_t _sb60 = (uint64_t)(1ULL);
    _if129 = fn_u__emit_expr(((_sa59 < _sb60) ? (uint64_t)0 : (uint64_t)(_sa59 - _sb60)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "String", st, "");
  } else {
  ExprRes _if128 = {0};
  if (dirt_str_eq(mname, "is_uint")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_is_uint(", lhs_expr), ")");
  uint64_t _sa61 = (uint64_t)(fuel);
  uint64_t _sb62 = (uint64_t)(1ULL);
    _if128 = fn_u__emit_expr(((_sa61 < _sb62) ? (uint64_t)0 : (uint64_t)(_sa61 - _sb62)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "Bool", st, "");
  } else {
  ExprRes _if127 = {0};
  if (dirt_str_eq(mname, "extract_between")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_extract_between(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa63 = (uint64_t)(fuel);
  uint64_t _sb64 = (uint64_t)(1ULL);
    _if127 = fn_u__emit_expr(((_sa63 < _sb64) ? (uint64_t)0 : (uint64_t)(_sa63 - _sb64)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "String", st, "");
  } else {
  ExprRes _if126 = {0};
  if (dirt_str_eq(mname, "byte_at")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_byte_at(", lhs_expr), ", "), a0), ")");
  uint64_t _sa65 = (uint64_t)(fuel);
  uint64_t _sb66 = (uint64_t)(1ULL);
    _if126 = fn_u__emit_expr(((_sa65 < _sb66) ? (uint64_t)0 : (uint64_t)(_sa65 - _sb66)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "U64", st, "");
  } else {
  ExprRes _if125 = {0};
  if (dirt_str_eq(mname, "escape_c")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_escape_c(", lhs_expr), ")");
  uint64_t _sa67 = (uint64_t)(fuel);
  uint64_t _sb68 = (uint64_t)(1ULL);
    _if125 = fn_u__emit_expr(((_sa67 < _sb68) ? (uint64_t)0 : (uint64_t)(_sa67 - _sb68)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "String", st, "");
  } else {
  ExprRes _if124 = {0};
  if (dirt_str_eq(mname, "to_str")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_u64_to_str((uint64_t)(", lhs_expr), "))");
  uint64_t _sa69 = (uint64_t)(fuel);
  uint64_t _sb70 = (uint64_t)(1ULL);
    _if124 = fn_u__emit_expr(((_sa69 < _sb70) ? (uint64_t)0 : (uint64_t)(_sa69 - _sb70)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "String", st, "");
  } else {
  ExprRes _if123 = {0};
  if (dirt_str_eq(mname, "push")) {
  uint64_t _sa71 = (uint64_t)(fuel);
  uint64_t _sb72 = (uint64_t)(1ULL);
  __auto_type p_elem = fn_u__emit_expr(((_sa71 < _sb72) ? (uint64_t)0 : (uint64_t)(_sa71 - _sb72)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  const char* _if73 = {0};
  if (dirt_str_eq(lhs_ty, "Array")) {
    _if73 = dirt_str_concat(dirt_str_concat("Array<", (p_elem).ty), ">");
  } else {
    _if73 = lhs_ty;
  }
  __auto_type out_arr_ty = _if73;
  ExprRes _if77 = {0};
  if ((((!dirt_str_eq(lhs_ty, "Array")) && (!dirt_str_eq(lhs_ty, dirt_str_concat(dirt_str_concat("Array<", (p_elem).ty), ">")))) && (((dirt_str_eq(lhs_ty, "Array<U64>") && fn_u__is_int_type((p_elem).ty))) == false))) {
  ExprRes _st74 = {0};
  _st74.pos = (ar).pos;
  _st74.stmts = "";
  _st74.expr = "0";
  _st74.ty = "U64";
  _st74.counter = (ar).counter;
  _st74.err = "TypeMismatch";
    _if77 = _st74;
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_push(", lhs_expr), ", (uint64_t)(uintptr_t)("), a0), "))");
  uint64_t _sa75 = (uint64_t)(fuel);
  uint64_t _sb76 = (uint64_t)(1ULL);
    _if77 = fn_u__emit_expr(((_sa75 < _sb76) ? (uint64_t)0 : (uint64_t)(_sa75 - _sb76)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, out_arr_ty, st, "");
  }
    _if123 = _if77;
  } else {
  ExprRes _if122 = {0};
  if (dirt_str_eq(mname, "set")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_set(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa78 = (uint64_t)(fuel);
  uint64_t _sb79 = (uint64_t)(1ULL);
    _if122 = fn_u__emit_expr(((_sa78 < _sb79) ? (uint64_t)0 : (uint64_t)(_sa78 - _sb79)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, lhs_ty, st, "");
  } else {
  ExprRes _if121 = {0};
  if (dirt_str_eq(mname, "insert")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_insert(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa80 = (uint64_t)(fuel);
  uint64_t _sb81 = (uint64_t)(1ULL);
    _if121 = fn_u__emit_expr(((_sa80 < _sb81) ? (uint64_t)0 : (uint64_t)(_sa80 - _sb81)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, lhs_ty, st, "");
  } else {
  ExprRes _if120 = {0};
  if (dirt_str_eq(mname, "get_u64")) {
  ExprRes _if86 = {0};
  if ((dirt_str_eq(lhs_ty, "Array<String>") || dirt_str_eq(lhs_ty, "Map<String,String>"))) {
  ExprRes _st82 = {0};
  _st82.pos = (ar).pos;
  _st82.stmts = "";
  _st82.expr = "0";
  _st82.ty = "U64";
  _st82.counter = (ar).counter;
  _st82.err = "TypeMismatch";
    _if86 = _st82;
  } else {
  const char* _if83 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if83 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_u64(", lhs_expr), ", "), a0), ")");
  } else {
    _if83 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_u64(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if83;
  uint64_t _sa84 = (uint64_t)(fuel);
  uint64_t _sb85 = (uint64_t)(1ULL);
    _if86 = fn_u__emit_expr(((_sa84 < _sb85) ? (uint64_t)0 : (uint64_t)(_sa84 - _sb85)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "U64", st, "");
  }
    _if120 = _if86;
  } else {
  ExprRes _if119 = {0};
  if (dirt_str_eq(mname, "get_str")) {
  ExprRes _if91 = {0};
  if ((((dirt_str_eq(lhs_ty, "Array<U64>") || dirt_str_eq(lhs_ty, "Array<U32>")) || dirt_str_eq(lhs_ty, "Array<U8>")) || dirt_str_eq(lhs_ty, "Map<String,U64>"))) {
  ExprRes _st87 = {0};
  _st87.pos = (ar).pos;
  _st87.stmts = "";
  _st87.expr = "0";
  _st87.ty = "U64";
  _st87.counter = (ar).counter;
  _st87.err = "TypeMismatch";
    _if91 = _st87;
  } else {
  const char* _if88 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if88 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_str(", lhs_expr), ", "), a0), ")");
  } else {
    _if88 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if88;
  uint64_t _sa89 = (uint64_t)(fuel);
  uint64_t _sb90 = (uint64_t)(1ULL);
    _if91 = fn_u__emit_expr(((_sa89 < _sb90) ? (uint64_t)0 : (uint64_t)(_sa89 - _sb90)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, "String", st, "");
  }
    _if119 = _if91;
  } else {
  ExprRes _if118 = {0};
  if ((((((((((dirt_str_eq(mname, "wrap_add") || dirt_str_eq(mname, "wrap_sub")) || dirt_str_eq(mname, "wrap_mul")) || dirt_str_eq(mname, "sat_add")) || dirt_str_eq(mname, "sat_sub")) || dirt_str_eq(mname, "bit_xor")) || dirt_str_eq(mname, "bit_and")) || dirt_str_eq(mname, "bit_or")) || dirt_str_eq(mname, "shl")) || dirt_str_eq(mname, "shr"))) {
  ExprRes _if116 = {0};
  if (fn_u__is_int_type(lhs_ty)) {
  const char* _if93 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if93 = "uint8_t";
  } else {
  const char* _if92 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if92 = "uint32_t";
  } else {
    _if92 = "uint64_t";
  }
    _if93 = _if92;
  }
  __auto_type cty = _if93;
  const char* _if95 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if95 = "UINT8_MAX";
  } else {
  const char* _if94 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if94 = "UINT32_MAX";
  } else {
    _if94 = "UINT64_MAX";
  }
    _if95 = _if94;
  }
  __auto_type max_lit = _if95;
  const char* _if97 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if97 = "7U";
  } else {
  const char* _if96 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if96 = "31U";
  } else {
    _if96 = "63U";
  }
    _if97 = _if96;
  }
  __auto_type smask = _if97;
  ExprRes _if114 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " < "), vb), ") ? ("), cty), ")0 : ("), cty), ")("), va), " - "), vb), "))");
  uint64_t _sa98 = (uint64_t)(fuel);
  uint64_t _sb99 = (uint64_t)(1ULL);
    _if114 = fn_u__emit_expr(((_sa98 < _sb99) ? (uint64_t)0 : (uint64_t)(_sa98 - _sb99)), 11ULL, ts, (ar).pos, syms, vtypes, ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL))), call, lhs_ty, dirt_str_concat(st, mat), "");
  } else {
  ExprRes _if113 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " > ("), cty), ")("), max_lit), " - "), vb), ")) ? ("), cty), ")"), max_lit), " : ("), cty), ")("), va), " + "), vb), "))");
  uint64_t _sa100 = (uint64_t)(fuel);
  uint64_t _sb101 = (uint64_t)(1ULL);
    _if113 = fn_u__emit_expr(((_sa100 < _sb101) ? (uint64_t)0 : (uint64_t)(_sa100 - _sb101)), 11ULL, ts, (ar).pos, syms, vtypes, ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL))), call, lhs_ty, dirt_str_concat(st, mat), "");
  } else {
  ExprRes _if112 = {0};
  if ((dirt_str_eq(mname, "shl") || dirt_str_eq(mname, "shr"))) {
  const char* _if102 = {0};
  if (dirt_str_eq(mname, "shl")) {
    _if102 = "<<";
  } else {
    _if102 = ">>";
  }
  __auto_type op = _if102;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " (("), a0), ") & "), smask), ")))");
  uint64_t _sa103 = (uint64_t)(fuel);
  uint64_t _sb104 = (uint64_t)(1ULL);
    _if112 = fn_u__emit_expr(((_sa103 < _sb104) ? (uint64_t)0 : (uint64_t)(_sa103 - _sb104)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, lhs_ty, st, "");
  } else {
  const char* _if109 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
    _if109 = "+";
  } else {
  const char* _if108 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
    _if108 = "-";
  } else {
  const char* _if107 = {0};
  if (dirt_str_eq(mname, "wrap_mul")) {
    _if107 = "*";
  } else {
  const char* _if106 = {0};
  if (dirt_str_eq(mname, "bit_xor")) {
    _if106 = "^";
  } else {
  const char* _if105 = {0};
  if (dirt_str_eq(mname, "bit_and")) {
    _if105 = "&";
  } else {
    _if105 = "|";
  }
    _if106 = _if105;
  }
    _if107 = _if106;
  }
    _if108 = _if107;
  }
    _if109 = _if108;
  }
  __auto_type op = _if109;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " ("), cty), ")("), a0), ")))");
  uint64_t _sa110 = (uint64_t)(fuel);
  uint64_t _sb111 = (uint64_t)(1ULL);
    _if112 = fn_u__emit_expr(((_sa110 < _sb111) ? (uint64_t)0 : (uint64_t)(_sa110 - _sb111)), 11ULL, ts, (ar).pos, syms, vtypes, (ar).counter, call, lhs_ty, st, "");
  }
    _if113 = _if112;
  }
    _if114 = _if113;
  }
    _if116 = _if114;
  } else {
  ExprRes _st115 = {0};
  _st115.pos = (ar).pos;
  _st115.stmts = "";
  _st115.expr = "0";
  _st115.ty = "U64";
  _st115.counter = (ar).counter;
  _st115.err = "TypeMismatch";
    _if116 = _st115;
  }
    _if118 = _if116;
  } else {
  ExprRes _st117 = {0};
  _st117.pos = (ar).pos;
  _st117.stmts = "";
  _st117.expr = "0";
  _st117.ty = "U64";
  _st117.counter = (ar).counter;
  _st117.err = "UnknownMethod";
    _if118 = _st117;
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
    _if125 = _if124;
  }
    _if126 = _if125;
  }
    _if127 = _if126;
  }
    _if128 = _if127;
  }
    _if129 = _if128;
  }
    _if130 = _if129;
  }
    _if131 = _if130;
  }
    _if132 = _if131;
  }
    _if133 = _if132;
  }
    _if134 = _if133;
  }
    _if135 = _if134;
  }
    _if138 = _if135;
  } else {
  __auto_type key = dirt_str_concat(dirt_str_concat(lhs_ty, "."), mname);
  __auto_type fty = dirt_map_get_str((syms).struct_fields, key);
  __auto_type fexpr = dirt_str_concat(dirt_str_concat(dirt_str_concat("(", lhs_expr), ")."), mname);
  uint64_t _sa136 = (uint64_t)(fuel);
  uint64_t _sb137 = (uint64_t)(1ULL);
    _if138 = fn_u__emit_expr(((_sa136 < _sb137) ? (uint64_t)0 : (uint64_t)(_sa136 - _sb137)), 11ULL, ts, p_after_m, syms, vtypes, counter, fexpr, fty, lhs_stmts, "");
  }
    _if140 = _if138;
  } else {
  ExprRes _st139 = {0};
  _st139.pos = pos;
  _st139.stmts = lhs_stmts;
  _st139.expr = lhs_expr;
  _st139.ty = lhs_ty;
  _st139.counter = counter;
  _st139.err = "";
    _if140 = _st139;
  }
    _if304 = _if140;
  } else {
  ExprRes _if303 = {0};
  if ((mode == 12ULL)) {
  ExprRes _if153 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st141 = {0};
  _st141.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st141.stmts = lhs_stmts;
  _st141.expr = lhs_expr;
  _st141.ty = lhs_ty;
  _st141.counter = counter;
  _st141.err = "";
    _if153 = _st141;
  } else {
  uint64_t _sa142 = (uint64_t)(fuel);
  uint64_t _sb143 = (uint64_t)(1ULL);
  __auto_type r0 = fn_u__emit_expr(((_sa142 < _sb143) ? (uint64_t)0 : (uint64_t)(_sa142 - _sb143)), 1ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if152 = {0};
  if ((!dirt_str_eq((r0).err, ""))) {
    _if152 = r0;
  } else {
  uint64_t _if144 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r0).pos) == 10ULL)) {
    _if144 = ((uint64_t)((uint64_t)((r0).pos) + (uint64_t)(1ULL)));
  } else {
    _if144 = (r0).pos;
  }
  __auto_type p1 = _if144;
  ExprRes _if151 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 5ULL)) {
  ExprRes _st145 = {0};
  _st145.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st145.stmts = (r0).stmts;
  _st145.expr = (r0).expr;
  _st145.ty = "";
  _st145.counter = (r0).counter;
  _st145.err = "";
    _if151 = _st145;
  } else {
  uint64_t _sa146 = (uint64_t)(fuel);
  uint64_t _sb147 = (uint64_t)(1ULL);
  __auto_type r1 = fn_u__emit_expr(((_sa146 < _sb147) ? (uint64_t)0 : (uint64_t)(_sa146 - _sb147)), 1ULL, ts, p1, syms, vtypes, (r0).counter, "", "", "", "");
  ExprRes _if150 = {0};
  if ((!dirt_str_eq((r1).err, ""))) {
    _if150 = r1;
  } else {
  uint64_t _if148 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r1).pos) == 10ULL)) {
    _if148 = ((uint64_t)((uint64_t)((r1).pos) + (uint64_t)(1ULL)));
  } else {
    _if148 = (r1).pos;
  }
  __auto_type p2 = _if148;
  ExprRes _st149 = {0};
  _st149.pos = ((uint64_t)((uint64_t)(p2) + (uint64_t)(1ULL)));
  _st149.stmts = dirt_str_concat((r0).stmts, (r1).stmts);
  _st149.expr = (r0).expr;
  _st149.ty = (r1).expr;
  _st149.counter = (r1).counter;
  _st149.err = "";
    _if150 = _st149;
  }
    _if151 = _if150;
  }
    _if152 = _if151;
  }
    _if153 = _if152;
  }
    _if303 = _if153;
  } else {
  ExprRes _if302 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if162 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st154 = {0};
  _st154.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st154.stmts = lhs_stmts;
  _st154.expr = lhs_expr;
  _st154.ty = "";
  _st154.counter = counter;
  _st154.err = "";
    _if162 = _st154;
  } else {
  uint64_t _sa155 = (uint64_t)(fuel);
  uint64_t _sb156 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa155 < _sb156) ? (uint64_t)0 : (uint64_t)(_sa155 - _sb156)), 1ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if161 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if161 = ar;
  } else {
  const char* _if157 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if157 = "";
  } else {
    _if157 = ", ";
  }
  __auto_type sep = _if157;
  __auto_type next_csv = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  uint64_t _if158 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if158 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if158 = (ar).pos;
  }
  __auto_type p1 = _if158;
  uint64_t _sa159 = (uint64_t)(fuel);
  uint64_t _sb160 = (uint64_t)(1ULL);
    _if161 = fn_u__emit_expr(((_sa159 < _sb160) ? (uint64_t)0 : (uint64_t)(_sa159 - _sb160)), 13ULL, ts, p1, syms, vtypes, (ar).counter, next_csv, "", dirt_str_concat(lhs_stmts, (ar).stmts), "");
  }
    _if162 = _if161;
  }
    _if302 = _if162;
  } else {
  ExprRes _if301 = {0};
  if ((mode == 14ULL)) {
  ExprRes _if174 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st163 = {0};
  _st163.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st163.stmts = lhs_stmts;
  _st163.expr = lhs_expr;
  _st163.ty = "";
  _st163.counter = counter;
  _st163.err = "";
    _if174 = _st163;
  } else {
  __auto_type fname = dirt_array_get_str((ts).texts, pos);
  __auto_type p_after_f = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  ExprRes _if173 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 11ULL)) {
  uint64_t _sa164 = (uint64_t)(fuel);
  uint64_t _sb165 = (uint64_t)(1ULL);
  __auto_type fv = fn_u__emit_expr(((_sa164 < _sb165) ? (uint64_t)0 : (uint64_t)(_sa164 - _sb165)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if169 = {0};
  if ((!dirt_str_eq((fv).err, ""))) {
    _if169 = fv;
  } else {
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), (fv).expr), ";\n");
  uint64_t _if166 = {0};
  if ((dirt_array_get_u64((ts).kinds, (fv).pos) == 10ULL)) {
    _if166 = ((uint64_t)((uint64_t)((fv).pos) + (uint64_t)(1ULL)));
  } else {
    _if166 = (fv).pos;
  }
  __auto_type p1 = _if166;
  uint64_t _sa167 = (uint64_t)(fuel);
  uint64_t _sb168 = (uint64_t)(1ULL);
    _if169 = fn_u__emit_expr(((_sa167 < _sb168) ? (uint64_t)0 : (uint64_t)(_sa167 - _sb168)), 14ULL, ts, p1, syms, vtypes, (fv).counter, dirt_str_concat(lhs_expr, asgn), "", dirt_str_concat(lhs_stmts, (fv).stmts), aux_s);
  }
    _if173 = _if169;
  } else {
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), fname), ";\n");
  uint64_t _if170 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 10ULL)) {
    _if170 = ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL)));
  } else {
    _if170 = p_after_f;
  }
  __auto_type p1 = _if170;
  uint64_t _sa171 = (uint64_t)(fuel);
  uint64_t _sb172 = (uint64_t)(1ULL);
    _if173 = fn_u__emit_expr(((_sa171 < _sb172) ? (uint64_t)0 : (uint64_t)(_sa171 - _sb172)), 14ULL, ts, p1, syms, vtypes, counter, dirt_str_concat(lhs_expr, asgn), "", lhs_stmts, aux_s);
  }
    _if174 = _if173;
  }
    _if301 = _if174;
  } else {
  ExprRes _if300 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if201 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st175 = {0};
  _st175.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st175.stmts = lhs_stmts;
  _st175.expr = lhs_expr;
  _st175.ty = lhs_ty;
  _st175.counter = counter;
  _st175.err = "";
    _if201 = _st175;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  __auto_type pk = dirt_array_get_u64((ts).kinds, pos);
  __auto_type is_first = dirt_str_eq(lhs_stmts, "");
  const char* _if176 = {0};
  if (is_first) {
    _if176 = "if";
  } else {
    _if176 = "else if";
  }
  __auto_type pfx = _if176;
  ExprRes _if200 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  uint64_t _sa177 = (uint64_t)(fuel);
  uint64_t _sb178 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa177 < _sb178) ? (uint64_t)0 : (uint64_t)(_sa177 - _sb178)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if184 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if184 = br;
  } else {
  const char* _if179 = {0};
  if (is_first) {
    _if179 = "  {\n";
  } else {
    _if179 = "  else {\n";
  }
  __auto_type hdr = _if179;
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(hdr, (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if180 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if180 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if180 = (br).pos;
  }
  __auto_type p1 = _if180;
  const char* _if181 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if181 = (br).ty;
  } else {
    _if181 = lhs_ty;
  }
  __auto_type rty = _if181;
  uint64_t _sa182 = (uint64_t)(fuel);
  uint64_t _sb183 = (uint64_t)(1ULL);
    _if184 = fn_u__emit_expr(((_sa182 < _sb183) ? (uint64_t)0 : (uint64_t)(_sa182 - _sb183)), 15ULL, ts, p1, syms, vtypes, (br).counter, lhs_expr, rty, dirt_str_concat(lhs_stmts, arm), aux_s);
  }
    _if200 = _if184;
  } else {
  ExprRes _if199 = {0};
  if ((pk == 2ULL)) {
  __auto_type nval = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(p_tok)));
  uint64_t _sa185 = (uint64_t)(fuel);
  uint64_t _sb186 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa185 < _sb186) ? (uint64_t)0 : (uint64_t)(_sa185 - _sb186)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if191 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if191 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), " == "), nval), "ULL) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if187 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if187 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if187 = (br).pos;
  }
  __auto_type p1 = _if187;
  const char* _if188 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if188 = (br).ty;
  } else {
    _if188 = lhs_ty;
  }
  __auto_type rty = _if188;
  uint64_t _sa189 = (uint64_t)(fuel);
  uint64_t _sb190 = (uint64_t)(1ULL);
    _if191 = fn_u__emit_expr(((_sa189 < _sb190) ? (uint64_t)0 : (uint64_t)(_sa189 - _sb190)), 15ULL, ts, p1, syms, vtypes, (br).counter, lhs_expr, rty, dirt_str_concat(lhs_stmts, arm), aux_s);
  }
    _if199 = _if191;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa192 = (uint64_t)(fuel);
  uint64_t _sb193 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa192 < _sb193) ? (uint64_t)0 : (uint64_t)(_sa192 - _sb193)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if198 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if198 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if194 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if194 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if194 = (br).pos;
  }
  __auto_type p1 = _if194;
  const char* _if195 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if195 = (br).ty;
  } else {
    _if195 = lhs_ty;
  }
  __auto_type rty = _if195;
  uint64_t _sa196 = (uint64_t)(fuel);
  uint64_t _sb197 = (uint64_t)(1ULL);
    _if198 = fn_u__emit_expr(((_sa196 < _sb197) ? (uint64_t)0 : (uint64_t)(_sa196 - _sb197)), 15ULL, ts, p1, syms, vtypes, (br).counter, lhs_expr, rty, dirt_str_concat(lhs_stmts, arm), aux_s);
  }
    _if199 = _if198;
  }
    _if200 = _if199;
  }
    _if201 = _if200;
  }
    _if300 = _if201;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if299 = {0};
  if ((k == 2ULL)) {
  __auto_type canon = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  ExprRes _st202 = {0};
  _st202.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st202.stmts = "";
  _st202.expr = dirt_str_concat(canon, "ULL");
  _st202.ty = "U64";
  _st202.counter = counter;
  _st202.err = "";
    _if299 = _st202;
  } else {
  ExprRes _if298 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st203 = {0};
  _st203.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st203.stmts = "";
  _st203.expr = dirt_str_concat(dirt_str_concat("(-", num), "LL)");
  _st203.ty = "I64";
  _st203.counter = counter;
  _st203.err = "";
    _if298 = _st203;
  } else {
  ExprRes _if297 = {0};
  if ((k == 3ULL)) {
  ExprRes _st204 = {0};
  _st204.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st204.stmts = "";
  _st204.expr = txt;
  _st204.ty = "String";
  _st204.counter = counter;
  _st204.err = "";
    _if297 = _st204;
  } else {
  ExprRes _if296 = {0};
  if ((k == 4ULL)) {
  ExprRes _if212 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 5ULL)) {
  ExprRes _st205 = {0};
  _st205.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st205.stmts = "";
  _st205.expr = "0";
  _st205.ty = "Unit";
  _st205.counter = counter;
  _st205.err = "";
    _if212 = _st205;
  } else {
  uint64_t _sa206 = (uint64_t)(fuel);
  uint64_t _sb207 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_expr(((_sa206 < _sb207) ? (uint64_t)0 : (uint64_t)(_sa206 - _sb207)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if211 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if211 = ir;
  } else {
  ExprRes _if210 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st208 = {0};
  _st208.pos = (ir).pos;
  _st208.stmts = "";
  _st208.expr = "0";
  _st208.ty = "U64";
  _st208.counter = (ir).counter;
  _st208.err = "SyntaxError";
    _if210 = _st208;
  } else {
  ExprRes _st209 = {0};
  _st209.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st209.stmts = (ir).stmts;
  _st209.expr = dirt_str_concat(dirt_str_concat("(", (ir).expr), ")");
  _st209.ty = (ir).ty;
  _st209.counter = (ir).counter;
  _st209.err = "";
    _if210 = _st209;
  }
    _if211 = _if210;
  }
    _if212 = _if211;
  }
    _if296 = _if212;
  } else {
  ExprRes _if295 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa213 = (uint64_t)(fuel);
  uint64_t _sb214 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa213 < _sb214) ? (uint64_t)0 : (uint64_t)(_sa213 - _sb214)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if218 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if218 = br;
  } else {
  ExprRes _if217 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st215 = {0};
  _st215.pos = (br).pos;
  _st215.stmts = "";
  _st215.expr = "0";
  _st215.ty = "U64";
  _st215.counter = (br).counter;
  _st215.err = "SyntaxError";
    _if217 = _st215;
  } else {
  ExprRes _st216 = {0};
  _st216.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st216.stmts = (br).stmts;
  _st216.expr = (br).expr;
  _st216.ty = (br).ty;
  _st216.counter = (br).counter;
  _st216.err = "";
    _if217 = _st216;
  }
    _if218 = _if217;
  }
    _if295 = _if218;
  } else {
  ExprRes _if294 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st219 = {0};
  _st219.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st219.stmts = "";
  _st219.expr = txt;
  _st219.ty = "Bool";
  _st219.counter = counter;
  _st219.err = "";
    _if294 = _st219;
  } else {
  ExprRes _if293 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa220 = (uint64_t)(fuel);
  uint64_t _sb221 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_expr(((_sa220 < _sb221) ? (uint64_t)0 : (uint64_t)(_sa220 - _sb221)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if235 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if235 = cr;
  } else {
  ExprRes _if234 = {0};
  if ((!dirt_str_eq((cr).ty, "Bool"))) {
  ExprRes _st222 = {0};
  _st222.pos = (cr).pos;
  _st222.stmts = "";
  _st222.expr = "0";
  _st222.ty = "U64";
  _st222.counter = (cr).counter;
  _st222.err = "TypeMismatch";
    _if234 = _st222;
  } else {
  uint64_t _sa223 = (uint64_t)(fuel);
  uint64_t _sb224 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa223 < _sb224) ? (uint64_t)0 : (uint64_t)(_sa223 - _sb224)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vtypes, (cr).counter, "", "", "", "");
  ExprRes _if233 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if233 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if230 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa225 = (uint64_t)(fuel);
  uint64_t _sb226 = (uint64_t)(1ULL);
    _if230 = fn_u__emit_expr(((_sa225 < _sb226) ? (uint64_t)0 : (uint64_t)(_sa225 - _sb226)), 3ULL, ts, p_else, syms, vtypes, (tr).counter, "", "", "", "");
  } else {
  uint64_t _sa227 = (uint64_t)(fuel);
  uint64_t _sb228 = (uint64_t)(1ULL);
  __auto_type e_inner = fn_u__emit_expr(((_sa227 < _sb228) ? (uint64_t)0 : (uint64_t)(_sa227 - _sb228)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vtypes, (tr).counter, "", "", "", "");
  ExprRes _st229 = {0};
  _st229.pos = ((uint64_t)((uint64_t)((e_inner).pos) + (uint64_t)(1ULL)));
  _st229.stmts = (e_inner).stmts;
  _st229.expr = (e_inner).expr;
  _st229.ty = (e_inner).ty;
  _st229.counter = (e_inner).counter;
  _st229.err = (e_inner).err;
    _if230 = _st229;
  }
  __auto_type er = _if230;
  ExprRes _if232 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if232 = er;
  } else {
  __auto_type mvar = dirt_str_concat("_if", dirt_u64_to_str((uint64_t)((er).counter)));
  __auto_type cty = fn_u__c_type_of((tr).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((cr).stmts, "  "), cty), " "), mvar), " = {0};\n"), "  if ("), (cr).expr), ") {\n"), (tr).stmts), "    "), mvar), " = "), (tr).expr), ";\n  } else {\n"), (er).stmts), "    "), mvar), " = "), (er).expr), ";\n  }\n");
  ExprRes _st231 = {0};
  _st231.pos = (er).pos;
  _st231.stmts = code;
  _st231.expr = mvar;
  _st231.ty = (tr).ty;
  _st231.counter = ((uint64_t)((uint64_t)((er).counter) + (uint64_t)(1ULL)));
  _st231.err = "";
    _if232 = _st231;
  }
    _if233 = _if232;
  }
    _if234 = _if233;
  }
    _if235 = _if234;
  }
    _if293 = _if235;
  } else {
  ExprRes _if292 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa236 = (uint64_t)(fuel);
  uint64_t _sb237 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_expr(((_sa236 < _sb237) ? (uint64_t)0 : (uint64_t)(_sa236 - _sb237)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if244 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if244 = sr;
  } else {
  __auto_type scr_v = dirt_str_concat("_scr", dirt_u64_to_str((uint64_t)((sr).counter)));
  __auto_type out_v = dirt_str_concat("_m", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(1ULL))))));
  uint64_t _sa238 = (uint64_t)(fuel);
  uint64_t _sb239 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa238 < _sb239) ? (uint64_t)0 : (uint64_t)(_sa238 - _sb239)), 15ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, vtypes, ((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(2ULL))), scr_v, "", "", out_v);
  ExprRes _if243 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if243 = ar;
  } else {
  ExprRes _if242 = {0};
  if ((((fn_u__is_int_type((sr).ty) || dirt_str_eq((sr).ty, "String"))) && (dirt_str_contains((ar).stmts, "else {") == false))) {
  ExprRes _st240 = {0};
  _st240.pos = (ar).pos;
  _st240.stmts = "";
  _st240.expr = "0";
  _st240.ty = "U64";
  _st240.counter = (ar).counter;
  _st240.err = "NonExhaustiveMatch";
    _if242 = _st240;
  } else {
  __auto_type cty = fn_u__c_type_of((ar).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((sr).stmts, "  __auto_type "), scr_v), " = "), (sr).expr), ";\n"), "  "), cty), " "), out_v), " = {0};\n"), (ar).stmts);
  ExprRes _st241 = {0};
  _st241.pos = (ar).pos;
  _st241.stmts = code;
  _st241.expr = out_v;
  _st241.ty = (ar).ty;
  _st241.counter = (ar).counter;
  _st241.err = "";
    _if242 = _st241;
  }
    _if243 = _if242;
  }
    _if244 = _if243;
  }
    _if292 = _if244;
  } else {
  ExprRes _if291 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  __auto_type mlist = dirt_map_get_str((syms).eff_methods, ename);
  __auto_type pr = fn_u__emit_provide_setup(((uint64_t)((uint64_t)(dirt_str_len(mlist)) + (uint64_t)(2ULL))), mlist, 0ULL, ename, lname, is_ext, counter, "", "");
  ExprRes _if251 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if251 = pr;
  } else {
  __auto_type nvt = dirt_map_insert(vtypes, dirt_str_concat("$eff:", ename), (uint64_t)(uintptr_t)("1"));
  dirt_rc_retain(nvt);
  uint64_t _sa245 = (uint64_t)(fuel);
  uint64_t _sb246 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa245 < _sb246) ? (uint64_t)0 : (uint64_t)(_sa245 - _sb246)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, (pr).counter, "", "", "", "");
  ExprRes _if250 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if250 = br;
  } else {
  ExprRes _if249 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st247 = {0};
  _st247.pos = (br).pos;
  _st247.stmts = "";
  _st247.expr = "0";
  _st247.ty = "U64";
  _st247.counter = (br).counter;
  _st247.err = "SyntaxError";
    _if249 = _st247;
  } else {
  __auto_type pv = dirt_str_concat("_prov", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((pr).stmts, (br).stmts), "  __auto_type "), pv), " = "), (br).expr), ";\n"), (pr).expr);
  ExprRes _st248 = {0};
  _st248.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st248.stmts = code;
  _st248.expr = pv;
  _st248.ty = (br).ty;
  _st248.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  _st248.err = "";
    _if249 = _st248;
  }
    _if250 = _if249;
  }
    _if251 = _if250;
  }
    _if291 = _if251;
  } else {
  ExprRes _if290 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if288 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if260 = {0};
  if ((dirt_str_eq(txt, "Array") && dirt_str_eq(vname, "new"))) {
  ExprRes _st252 = {0};
  _st252.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st252.stmts = "";
  _st252.expr = "dirt_array_new()";
  _st252.ty = "Array";
  _st252.counter = counter;
  _st252.err = "";
    _if260 = _st252;
  } else {
  ExprRes _if259 = {0};
  if ((dirt_str_eq(txt, "Map") && dirt_str_eq(vname, "new"))) {
  ExprRes _st253 = {0};
  _st253.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st253.stmts = "";
  _st253.expr = "dirt_map_new()";
  _st253.ty = "Map";
  _st253.counter = counter;
  _st253.err = "";
    _if259 = _st253;
  } else {
  ExprRes _if258 = {0};
  if ((dirt_str_eq(txt, "Bytes") && dirt_str_eq(vname, "from_str"))) {
  uint64_t _sa254 = (uint64_t)(fuel);
  uint64_t _sb255 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa254 < _sb255) ? (uint64_t)0 : (uint64_t)(_sa254 - _sb255)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st256 = {0};
  _st256.pos = (ar).pos;
  _st256.stmts = (ar).stmts;
  _st256.expr = dirt_str_concat(dirt_str_concat("dirt_bytes_from_str(", (ar).expr), ")");
  _st256.ty = "Bytes";
  _st256.counter = (ar).counter;
  _st256.err = (ar).err;
    _if258 = _st256;
  } else {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n");
  ExprRes _st257 = {0};
  _st257.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st257.stmts = st;
  _st257.expr = ev;
  _st257.ty = txt;
  _st257.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st257.err = "";
    _if258 = _st257;
  }
    _if259 = _if258;
  }
    _if260 = _if259;
  }
    _if288 = _if260;
  } else {
  ExprRes _if287 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  ExprRes _if266 = {0};
  if ((dirt_map_contains(vtypes, dirt_str_concat("$eff:", txt)) == false)) {
  ExprRes _st261 = {0};
  _st261.pos = pos;
  _st261.stmts = "";
  _st261.expr = "0";
  _st261.ty = "U64";
  _st261.counter = counter;
  _st261.err = "MissingCapability";
    _if266 = _st261;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa262 = (uint64_t)(fuel);
  uint64_t _sb263 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa262 < _sb263) ? (uint64_t)0 : (uint64_t)(_sa262 - _sb263)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if265 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if265 = ar;
  } else {
  __auto_type ptr = dirt_str_concat(dirt_str_concat(dirt_str_concat("eff__", txt), "__"), mname);
  __auto_type guard = dirt_str_concat(dirt_str_concat("  if (!", ptr), ") { fprintf(stderr, \"error: MissingProvider\\n\"); exit(1); }\n");
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  ExprRes _st264 = {0};
  _st264.pos = (ar).pos;
  _st264.stmts = dirt_str_concat((ar).stmts, guard);
  _st264.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(ptr, "("), (ar).expr), ")");
  _st264.ty = rty;
  _st264.counter = (ar).counter;
  _st264.err = "";
    _if265 = _st264;
  }
    _if266 = _if265;
  }
    _if287 = _if266;
  } else {
  ExprRes _if286 = {0};
  if ((k1 == 4ULL)) {
  ExprRes _if277 = {0};
  if (dirt_map_contains((syms).fn_ret, txt)) {
  __auto_type req_effs = dirt_map_get_str((syms).fn_needs, txt);
  __auto_type cur_fn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  ExprRes _if275 = {0};
  if ((fn_u__check_effs_allowed(((uint64_t)((uint64_t)(dirt_str_len(req_effs)) + (uint64_t)(2ULL))), req_effs, 0ULL, vtypes) == false)) {
  ExprRes _st267 = {0};
  _st267.pos = pos;
  _st267.stmts = "";
  _st267.expr = "0";
  _st267.ty = "U64";
  _st267.counter = counter;
  _st267.err = "MissingCapability";
    _if275 = _st267;
  } else {
  ExprRes _if274 = {0};
  if ((dirt_str_eq(cur_fn, txt) && (fn_u__check_sat_sub_descent(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), p0) == false))) {
  ExprRes _st268 = {0};
  _st268.pos = pos;
  _st268.stmts = "";
  _st268.expr = "0";
  _st268.ty = "U64";
  _st268.counter = counter;
  _st268.err = "NonTerminatingRecursion";
    _if274 = _st268;
  } else {
  uint64_t _sa269 = (uint64_t)(fuel);
  uint64_t _sb270 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa269 < _sb270) ? (uint64_t)0 : (uint64_t)(_sa269 - _sb270)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if273 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if273 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if271 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if271 = txt;
  } else {
    _if271 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if271;
  ExprRes _st272 = {0};
  _st272.pos = (ar).pos;
  _st272.stmts = (ar).stmts;
  _st272.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st272.ty = rty;
  _st272.counter = (ar).counter;
  _st272.err = "";
    _if273 = _st272;
  }
    _if274 = _if273;
  }
    _if275 = _if274;
  }
    _if277 = _if275;
  } else {
  ExprRes _st276 = {0};
  _st276.pos = pos;
  _st276.stmts = "";
  _st276.expr = "0";
  _st276.ty = "U64";
  _st276.counter = counter;
  _st276.err = "UnknownFn";
    _if277 = _st276;
  }
    _if286 = _if277;
  } else {
  ExprRes _if285 = {0};
  if (((k1 == 6ULL) && fn_u__is_upper(dirt_str_byte_at(txt, 0ULL)))) {
  __auto_type sv = dirt_str_concat("_st", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa278 = (uint64_t)(fuel);
  uint64_t _sb279 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa278 < _sb279) ? (uint64_t)0 : (uint64_t)(_sa278 - _sb279)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", sv);
  ExprRes _if281 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if281 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), sv), " = {0};\n"), (fr).expr);
  ExprRes _st280 = {0};
  _st280.pos = (fr).pos;
  _st280.stmts = st;
  _st280.expr = sv;
  _st280.ty = txt;
  _st280.counter = (fr).counter;
  _st280.err = "";
    _if281 = _st280;
  }
    _if285 = _if281;
  } else {
  ExprRes _if284 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  __auto_type vty = dirt_map_get_str(vtypes, txt);
  ExprRes _st282 = {0};
  _st282.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st282.stmts = "";
  _st282.expr = txt;
  _st282.ty = vty;
  _st282.counter = counter;
  _st282.err = "";
    _if284 = _st282;
  } else {
  ExprRes _st283 = {0};
  _st283.pos = pos;
  _st283.stmts = "";
  _st283.expr = "0";
  _st283.ty = "U64";
  _st283.counter = counter;
  _st283.err = "UnknownVar";
    _if284 = _st283;
  }
    _if285 = _if284;
  }
    _if286 = _if285;
  }
    _if287 = _if286;
  }
    _if288 = _if287;
  }
    _if290 = _if288;
  } else {
  ExprRes _st289 = {0};
  _st289.pos = pos;
  _st289.stmts = "";
  _st289.expr = "0";
  _st289.ty = "U64";
  _st289.counter = counter;
  _st289.err = "SyntaxError";
    _if290 = _st289;
  }
    _if291 = _if290;
  }
    _if292 = _if291;
  }
    _if293 = _if292;
  }
    _if294 = _if293;
  }
    _if295 = _if294;
  }
    _if296 = _if295;
  }
    _if297 = _if296;
  }
    _if298 = _if297;
  }
    _if299 = _if298;
  }
    _if300 = _if299;
  }
    _if301 = _if300;
  }
    _if302 = _if301;
  }
    _if303 = _if302;
  }
    _if304 = _if303;
  }
    _if305 = _if304;
  }
    _if306 = _if305;
  }
    _if307 = _if306;
  }
    _if308 = _if307;
  }
    _if309 = _if308;
  }
  return _if309;
}

static ExprRes fn_u__emit_layer_methods(uint64_t rem, TokStream ts, uint64_t pos, const char* lname, SymTables syms, const char* c_acc, const char* smt_acc) {
  ExprRes _if10 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ExprRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.stmts = smt_acc;
  _st1.expr = c_acc;
  _st1.ty = "";
  _st1.counter = 0ULL;
  _st1.err = "";
    _if10 = _st1;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type br = fn_u__emit_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, 1ULL, "", "", "", "");
  ExprRes _if9 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if9 = br;
  } else {
  ExprRes _if8 = {0};
  if ((fn_u__types_compat((br).ty, (tr).bty) == false)) {
  ExprRes _st2 = {0};
  _st2.pos = (br).pos;
  _st2.stmts = "";
  _st2.expr = "";
  _st2.ty = "";
  _st2.counter = 0ULL;
  _st2.err = "TypeMismatch";
    _if8 = _st2;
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
    _if8 = fn_u__emit_layer_methods(((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7)), ts, ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL))), lname, syms, dirt_str_concat(c_acc, mc), nsmt);
  }
    _if9 = _if8;
  }
    _if10 = _if9;
  }
  return _if10;
}

static CompileRes fn_u__emit_fns_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, const char* acc, const char* wasm_acc, const char* smt_fns, DirtArray* law_names, DirtArray* law_smts) {
  CompileRes _if47 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  CompileRes _st1 = {0};
  _st1.c_code = acc;
  _st1.wasm_code = wasm_acc;
  _st1.law_names = law_names;
  _st1.law_smts = law_smts;
  _st1.err = "";
    _if47 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  CompileRes _if46 = {0};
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
    _if46 = fn_u__emit_fns_loop(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), ts, p2, syms, acc, wasm_acc, smt_fns, law_names, law_smts);
  } else {
  CompileRes _if45 = {0};
  if (((dirt_str_eq(kw, "enum") || dirt_str_eq(kw, "struct")) || dirt_str_eq(kw, "effect"))) {
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL);
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
    _if45 = fn_u__emit_fns_loop(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)), ts, next_pos, syms, acc, wasm_acc, smt_fns, law_names, law_smts);
  } else {
  CompileRes _if44 = {0};
  if (dirt_str_eq(kw, "extern")) {
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
    _if44 = fn_u__emit_fns_loop(((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8)), ts, next_pos, syms, acc, wasm_acc, smt_fns, law_names, law_smts);
  } else {
  CompileRes _if43 = {0};
  if (dirt_str_eq(kw, "layer")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type lr = fn_u__emit_layer_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), lname, syms, "", "");
  CompileRes _if12 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
  CompileRes _st9 = {0};
  _st9.c_code = "";
  _st9.wasm_code = "";
  _st9.law_names = law_names;
  _st9.law_smts = law_smts;
  _st9.err = (lr).err;
    _if12 = _st9;
  } else {
  uint64_t _sa10 = (uint64_t)(rem);
  uint64_t _sb11 = (uint64_t)(1ULL);
    _if12 = fn_u__emit_fns_loop(((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11)), ts, (lr).pos, syms, dirt_str_concat(acc, (lr).expr), wasm_acc, dirt_str_concat(smt_fns, (lr).stmts), law_names, law_smts);
  }
    _if43 = _if12;
  } else {
  CompileRes _if42 = {0};
  if (dirt_str_eq(kw, "proof")) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if13 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if13 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if13 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if13;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa14 = (uint64_t)(rem);
  uint64_t _sb15 = (uint64_t)(1ULL);
    _if42 = fn_u__emit_fns_loop(((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15)), ts, next_pos, syms, acc, wasm_acc, smt_fns, law_names, law_smts);
  } else {
  CompileRes _if41 = {0};
  if (dirt_str_eq(kw, "law")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if16 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if16 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if16 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if16;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  CompileRes _if23 = {0};
  if (dirt_str_eq((pr).smt_decls, "SKIP")) {
  CompileRes _st17 = {0};
  _st17.c_code = "";
  _st17.wasm_code = "";
  _st17.law_names = law_names;
  _st17.law_smts = law_smts;
  _st17.err = "SmtUnsupported";
    _if23 = _st17;
  } else {
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type sr = fn_u__emit_smt_expr(fuel, 0ULL, ts, p_brace, syms, (pr).vtypes, 0ULL, "", "", "");
  CompileRes _if22 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  CompileRes _st18 = {0};
  _st18.c_code = "";
  _st18.wasm_code = "";
  _st18.law_names = law_names;
  _st18.law_smts = law_smts;
  _st18.err = (sr).err;
    _if22 = _st18;
  } else {
  const char* _if19 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if19 = "";
  } else {
    _if19 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(declare-datatypes (", (syms).smt_sorts), ") ("), (syms).smt_ctors), "))\n");
  }
  __auto_type dt_hdr = _if19;
  __auto_type script = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(set-logic ALL)\n", dt_hdr), smt_fns), (pr).smt_decls), "(assert (not "), (sr).expr), "))\n(check-sat)\n");
  uint64_t _sa20 = (uint64_t)(rem);
  uint64_t _sb21 = (uint64_t)(1ULL);
    _if22 = fn_u__emit_fns_loop(((_sa20 < _sb21) ? (uint64_t)0 : (uint64_t)(_sa20 - _sb21)), ts, next_pos, syms, acc, wasm_acc, smt_fns, dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname)), dirt_array_push(law_smts, (uint64_t)(uintptr_t)(script)));
  }
    _if23 = _if22;
  }
    _if41 = _if23;
  } else {
  CompileRes _if40 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if25 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if25 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st24 = {0};
  _st24.pos = (tr).pos;
  _st24.stmts = "";
  _st24.expr = "";
  _st24.ty = "";
  _st24.counter = 0ULL;
  _st24.err = "";
    _if25 = _st24;
  }
  __auto_type nr = _if25;
  __auto_type vt0 = fn_u__insert_effs_csv(((uint64_t)((uint64_t)(dirt_str_len((nr).expr)) + (uint64_t)(2ULL))), (nr).expr, 0ULL, (pr).vtypes);
  dirt_rc_retain(vt0);
  __auto_type vt1 = dirt_map_insert(dirt_map_insert(vt0, "$cur_fn", (uint64_t)(uintptr_t)(fname)), "$p0", (uint64_t)(uintptr_t)((pr).first_param));
  dirt_rc_retain(vt1);
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type br = fn_u__emit_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, vt1, 1ULL, "", "", "", "");
  CompileRes _if38 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
  CompileRes _st26 = {0};
  _st26.c_code = "";
  _st26.wasm_code = "";
  _st26.law_names = law_names;
  _st26.law_smts = law_smts;
  _st26.err = (br).err;
    _if38 = _st26;
  } else {
  CompileRes _if37 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  CompileRes _st27 = {0};
  _st27.c_code = "";
  _st27.wasm_code = "";
  _st27.law_names = law_names;
  _st27.law_smts = law_smts;
  _st27.err = "SyntaxError";
    _if37 = _st27;
  } else {
  CompileRes _if36 = {0};
  if ((fn_u__types_compat((br).ty, (tr).bty) == false)) {
  CompileRes _st28 = {0};
  _st28.c_code = "";
  _st28.wasm_code = "";
  _st28.law_names = law_names;
  _st28.law_smts = law_smts;
  _st28.err = "TypeMismatch";
    _if36 = _st28;
  } else {
  __auto_type is_exp = dirt_map_get_u64((syms).fn_export, fname);
  const char* _if29 = {0};
  if ((is_exp == 1ULL)) {
    _if29 = "DIRT_EXPORT ";
  } else {
    _if29 = "static ";
  }
  __auto_type vis = _if29;
  const char* _if30 = {0};
  if ((is_exp == 1ULL)) {
    _if30 = fname;
  } else {
    _if30 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if30;
  __auto_type fn_c = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ") {\n"), (br).stmts), "  return "), (br).expr), ";\n}\n\n");
  const char* _if31 = {0};
  if ((dirt_str_eq((nr).expr, "") && fn_u__is_copy_type((tr).bty))) {
    _if31 = dirt_str_concat(wasm_acc, fn_c);
  } else {
    _if31 = wasm_acc;
  }
  __auto_type nwasm = _if31;
  __auto_type ret_sort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if33 = {0};
  if (((dirt_str_eq((nr).expr, "") && (!dirt_str_eq(ret_sort, ""))) && (!dirt_str_eq((pr).smt_params, "SKIP")))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, 0ULL, "", "", "");
  const char* _if32 = {0};
  if ((dirt_str_eq((sf).err, "") && (dirt_str_contains((sf).expr, dirt_str_concat(dirt_str_concat("(fn__", fname), " ")) == false))) {
    _if32 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_fns, "(define-fun fn__"), fname), " ("), (pr).smt_params), ") "), ret_sort), " "), (sf).expr), ")\n");
  } else {
    _if32 = smt_fns;
  }
    _if33 = _if32;
  } else {
    _if33 = smt_fns;
  }
  __auto_type next_smt_fns = _if33;
  uint64_t _sa34 = (uint64_t)(rem);
  uint64_t _sb35 = (uint64_t)(1ULL);
    _if36 = fn_u__emit_fns_loop(((_sa34 < _sb35) ? (uint64_t)0 : (uint64_t)(_sa34 - _sb35)), ts, ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL))), syms, dirt_str_concat(acc, fn_c), nwasm, next_smt_fns, law_names, law_smts);
  }
    _if37 = _if36;
  }
    _if38 = _if37;
  }
    _if40 = _if38;
  } else {
  CompileRes _st39 = {0};
  _st39.c_code = "";
  _st39.wasm_code = "";
  _st39.law_names = law_names;
  _st39.law_smts = law_smts;
  _st39.err = "SyntaxError";
    _if40 = _st39;
  }
    _if41 = _if40;
  }
    _if42 = _if41;
  }
    _if43 = _if42;
  }
    _if44 = _if43;
  }
    _if45 = _if44;
  }
    _if46 = _if45;
  }
    _if47 = _if46;
  }
  return _if47;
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
  uint64_t _if7 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(law_names)))) {
    _if7 = 0ULL;
  } else {
  __auto_type lname = dirt_array_get_str(law_names, idx);
  __auto_type smt = dirt_array_get_str(law_smts, idx);
  __auto_type smt_path = dirt_str_concat(dirt_str_concat(dirt_str_concat(tmp_prefix, "_"), dirt_u64_to_str((uint64_t)(idx))), ".smt2");
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if6 = {0};
  if ((eff__Fs__write_file(smt_path, smt) == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if6 = 3ULL;
  } else {
  if (!eff__Process__run_z3) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_z3(smt_path);
  uint64_t _if5 = {0};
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
    _if5 = fn_u__verify_laws_loop(((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3)), ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL))), law_names, law_smts, tmp_prefix, db_path, branch);
  } else {
  const char* _if4 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if4 = eff__Sqlite__exec(db_path, "INSERT OR REPLACE INTO verdicts(branch, law_name, status) VALUES (?1, ?2, ?3)", branch, lname, "fail");
  } else {
    _if4 = "OK";
  }
  __auto_type _u = _if4;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: LawFalsified (", lname), ")"));
    _if5 = 6ULL;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
  return _if7;
}

static uint64_t fn_u__compile_file(const char* src, const char* out_path) {
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if5 = {0};
  if (dirt_str_eq((cr).err, "CommentsForbidden")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CommentsForbidden");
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
  if (dirt_str_eq((ts).err, "CommentsForbidden")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CommentsForbidden");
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
