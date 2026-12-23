#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/file.h>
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
static uint64_t g_dirt_alloc_count = 0;
static uint64_t g_dirt_free_count = 0;
static uint64_t g_dirt_reuse_count = 0;
static void dirt_rt_cleanup(void) { while (g_dirt_rc_head) { DirtRcHeader* h = g_dirt_rc_head; g_dirt_rc_head = h->next; if (h->drop) h->drop((void*)(h + 1)); free(h); } while (g_dirt_str_head) { DirtStrNode* s = g_dirt_str_head; g_dirt_str_head = s->next; free(s); } }
static void dirt_ensure_cleanup(void) { if (!g_dirt_cleanup_reg) { g_dirt_cleanup_reg = true; atexit(dirt_rt_cleanup); } }
static char* dirt_str_alloc(size_t size) { dirt_ensure_cleanup(); DirtStrNode* n = (DirtStrNode*)calloc(1, sizeof(DirtStrNode) + size); if (!n) abort(); n->next = g_dirt_str_head; g_dirt_str_head = n; return (char*)(n + 1); }
static void* dirt_rc_alloc_drop(size_t size, DirtDropFn drop) { dirt_ensure_cleanup(); g_dirt_alloc_count++; DirtRcHeader* h = (DirtRcHeader*)calloc(1, sizeof(DirtRcHeader) + size); if (!h) abort(); h->rc = 1; h->size = (uint64_t)size; h->drop = drop; h->prev = NULL; h->next = g_dirt_rc_head; if (g_dirt_rc_head) g_dirt_rc_head->prev = h; g_dirt_rc_head = h; return (void*)(h + 1); }
static inline void dirt_rc_retain(void* p) { if (p) ((DirtRcHeader*)p - 1)->rc++; }
static inline bool dirt_rc_is_unique(void* p) { return p && ((DirtRcHeader*)p - 1)->rc == 1; }
static inline void dirt_rc_release(void* p) { if (!p) return; DirtRcHeader* h = (DirtRcHeader*)p - 1; if (h->rc == 0) return; if (--h->rc == 0) { g_dirt_free_count++; if (h->prev) h->prev->next = h->next; else g_dirt_rc_head = h->next; if (h->next) h->next->prev = h->prev; if (h->drop) h->drop(p); free(h); } }
typedef struct { uint64_t len; uint64_t cap; uint64_t* data; } DirtArray;
typedef struct { uint64_t len; uint8_t* data; } DirtBytes;
typedef struct { const char* key; uint64_t val; } DirtMapEntry;
typedef struct { uint64_t len; uint64_t cap; DirtMapEntry* entries; } DirtMap;
static void dirt_array_drop(void* p) { DirtArray* a = (DirtArray*)p; if (a && a->data) { free(a->data); a->data = NULL; } }
static void dirt_bytes_drop(void* p) { DirtBytes* b = (DirtBytes*)p; if (b && b->data) { free(b->data); b->data = NULL; } }
static void dirt_map_drop(void* p) { DirtMap* m = (DirtMap*)p; if (m && m->entries) { free(m->entries); m->entries = NULL; } }
static DirtArray* dirt_array_new(void) { DirtArray* a = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); a->len = 0; a->cap = 4; a->data = (uint64_t*)calloc(4, sizeof(uint64_t)); return a; }
static DirtArray* dirt_array_push(DirtArray* a, uint64_t val) { if (dirt_rc_is_unique(a)) { g_dirt_reuse_count++; if (a->len >= a->cap) { a->cap = a->cap ? a->cap * 2 : 4; a->data = (uint64_t*)realloc(a->data, a->cap * sizeof(uint64_t)); } a->data[a->len++] = val; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->cap = a->len + 4; n->len = a->len + 1; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); n->data[a->len] = val; return n; }
static uint64_t dirt_array_len(DirtArray* a) { return a ? a->len : 0; }
static uint64_t dirt_array_get_u64(DirtArray* a, uint64_t i) { return (a && i < a->len) ? a->data[i] : 0; }
static const char* dirt_array_get_str(DirtArray* a, uint64_t i) { return (a && i < a->len && a->data[i]) ? (const char*)(uintptr_t)a->data[i] : ""; }
static DirtArray* dirt_array_set(DirtArray* a, uint64_t i, uint64_t v) { if (!a) return a; if (dirt_rc_is_unique(a)) { g_dirt_reuse_count++; if (i < a->len) a->data[i] = v; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->len = a->len; n->cap = a->cap; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); if (i < n->len) n->data[i] = v; return n; }
static DirtMap* dirt_map_new(void) { DirtMap* m = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); m->len = 0; m->cap = 8; m->entries = (DirtMapEntry*)calloc(8, sizeof(DirtMapEntry)); return m; }
static DirtMap* dirt_map_insert(DirtMap* m, const char* k, uint64_t v) { if (dirt_rc_is_unique(m)) { g_dirt_reuse_count++; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) { m->entries[i].val = v; return m; } } if (m->len >= m->cap) { m->cap = m->cap ? m->cap * 2 : 8; m->entries = (DirtMapEntry*)realloc(m->entries, m->cap * sizeof(DirtMapEntry)); } m->entries[m->len].key = k; m->entries[m->len].val = v; m->len++; return m; } DirtMap* n = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); n->cap = m->len + 8; n->len = m->len; n->entries = (DirtMapEntry*)malloc(n->cap * sizeof(DirtMapEntry)); if (m->len > 0) memcpy(n->entries, m->entries, m->len * sizeof(DirtMapEntry)); for (uint64_t i = 0; i < n->len; i++) { if (dirt_str_eq(n->entries[i].key, k)) { n->entries[i].val = v; return n; } } n->entries[n->len].key = k; n->entries[n->len].val = v; n->len++; return n; }
static bool dirt_map_contains(DirtMap* m, const char* k) { if (!m) return false; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return true; } return false; }
static uint64_t dirt_map_len(DirtMap* m) { return m ? m->len : 0; }
static uint64_t dirt_map_get_u64(DirtMap* m, const char* k) { if (!m) return 0; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return m->entries[i].val; } return 0; }
static const char* dirt_map_get_str(DirtMap* m, const char* k) { if (!m) return ""; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k) && m->entries[i].val) return (const char*)(uintptr_t)m->entries[i].val; } return ""; }
static DirtBytes* dirt_bytes_from_str(const char* s) { size_t l = s ? strlen(s) : 0; DirtBytes* b = (DirtBytes*)dirt_rc_alloc_drop(sizeof(DirtBytes), dirt_bytes_drop); b->len = (uint64_t)l; b->data = (uint8_t*)malloc(l + 1); if (l) memcpy(b->data, s, l); b->data[l] = 0; return b; }
static uint64_t dirt_bytes_len(DirtBytes* b) { return b ? b->len : 0; }
static uint64_t dirt_str_len(const char* s) { return s ? (uint64_t)strlen(s) : 0; }
static uint64_t dirt_str_byte_at(const char* s, uint64_t i) { if (!s) return 0; size_t l = strlen(s); return i < l ? (uint64_t)(unsigned char)s[i] : 0; }
static const char* dirt_u64_to_str(uint64_t n) { char* buf = dirt_str_alloc(32); snprintf(buf, 32, "%llu", (unsigned long long)n); return buf; }
static bool dirt_f64_eq_bits(double a, double b) { uint64_t ba = 0, bb = 0; memcpy(&ba, &a, 8); memcpy(&bb, &b, 8); return ba == bb; }
static const char* dirt_f64_to_str(double d) { char* buf = dirt_str_alloc(64); snprintf(buf, 64, "%.17g", d); return buf; }
static const char* dirt_str_concat(const char* a, const char* b) { size_t la = a ? strlen(a) : 0, lb = b ? strlen(b) : 0; char* r = dirt_str_alloc(la + lb + 1); if (la) memcpy(r, a, la); if (lb) memcpy(r + la, b, lb); r[la + lb] = '\0'; return r; }
static const char* dirt_str_slice(const char* s, uint64_t start, uint64_t end) { size_t l = s ? strlen(s) : 0; if (start > l) start = l; if (end > l) end = l; if (end < start) end = start; size_t n = (size_t)(end - start); char* r = dirt_str_alloc(n + 1); if (n) memcpy(r, s + start, n); r[n] = '\0'; return r; }
static bool dirt_str_contains(const char* s, const char* sub) { return s && sub && strstr(s, sub) != NULL; }
static bool dirt_str_starts_with(const char* s, const char* pre) { return s && pre && strncmp(s, pre, strlen(pre)) == 0; }
static const char* dirt_str_json_escape(const char* s) { if (!s) return ""; size_t l = strlen(s); char* r = dirt_str_alloc(l * 2 + 2); size_t j = 0; for (size_t i = 0; i < l; i++) { unsigned char c = (unsigned char)s[i]; if (c == '"') { r[j++] = '\\'; r[j++] = '"'; } else if (c == '\\') { r[j++] = '\\'; r[j++] = '\\'; } else if (c == '\n') { r[j++] = '\\'; r[j++] = 'n'; } else if (c == '\r') { r[j++] = '\\'; r[j++] = 'r'; } else if (c == '\t') { r[j++] = '\\'; r[j++] = 't'; } else if (c >= 32) { r[j++] = (char)c; } } r[j] = '\0'; return r; }
static int g_dirt_argc = 0;
static char** g_dirt_argv = NULL;
static uint64_t dirt_host_arg_count(void) { return (uint64_t)g_dirt_argc; }
static const char* dirt_host_arg(uint64_t idx) { return (idx < (uint64_t)g_dirt_argc && g_dirt_argv) ? g_dirt_argv[idx] : ""; }
static bool dirt_host_println(const char* s) { printf("%s\n", s ? s : ""); fflush(stdout); return true; }
static const char* dirt_host_read_line(void) { size_t cap = 4096, len = 0; char* buf = (char*)malloc(cap); if (!buf) abort(); int c = 0; while ((c = fgetc(stdin)) != EOF) { if (c == '\n') break; if (len + 2 >= cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) abort(); } buf[len++] = (char)c; } if (c == EOF && len == 0) { free(buf); return "__EOF__"; } while (len > 0 && buf[len - 1] == '\r') len--; buf[len] = '\0'; char* r = dirt_str_alloc(len + 1); memcpy(r, buf, len + 1); free(buf); return r; }
static uint64_t dirt_host_clock_now(void) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL); }
static const char* dirt_host_fs_read(const char* path) { FILE* f = fopen(path, "rb"); if (!f) return ""; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); char* buf = dirt_str_alloc((size_t)(sz > 0 ? sz : 0) + 1); if (sz > 0) { size_t _rd = fread(buf, 1, (size_t)sz, f); (void)_rd; } buf[sz > 0 ? sz : 0] = '\0'; fclose(f); return buf; }
static bool dirt_host_fs_write(const char* path, const char* content) { FILE* f = fopen(path, "wb"); if (!f) return false; size_t len = strlen(content); bool ok = fwrite(content, 1, len, f) == len; fclose(f); return ok; }
static int64_t dirt_host_compile_c(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp("clang", "clang", "-O3", "-Wno-parentheses-equality", "-Wl,--build-id=none", c_path, "-o", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }
static int64_t dirt_host_compile_wasm(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp("clang", "clang", "--target=wasm32", "-O3", "-Wno-parentheses-equality", "-nostdlib", "-Wl,--no-entry", "-Wl,--export-all", c_path, "-o", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }
static uint64_t g_dirt_z3_seq = 0;
static const char* dirt_host_run_z3(const char* smt_in) { if (!smt_in) return "error"; char tmp_buf[128]; const char* path = smt_in; bool is_tmp = false; if (smt_in[0] == '(') { snprintf(tmp_buf, sizeof(tmp_buf), "/tmp/dirt_z3_%ld_%llu.smt2", (long)getpid(), (unsigned long long)(++g_dirt_z3_seq)); FILE* f = fopen(tmp_buf, "wb"); if (!f) return "error"; size_t sl = strlen(smt_in); bool ok = fwrite(smt_in, 1, sl, f) == sl; fclose(f); if (!ok) { unlink(tmp_buf); return "error"; } path = tmp_buf; is_tmp = true; } int pfd[2]; if (pipe(pfd) != 0) { if (is_tmp) unlink(path); return "error"; } pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); if (is_tmp) unlink(path); return "error"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); close(pfd[0]); close(pfd[1]); execlp("z3", "z3", "-T:1", path, (char*)NULL); _exit(127); } close(pfd[1]); char buf[256]; size_t total = 0; ssize_t n = 0; while (total + 1 < sizeof(buf) && (n = read(pfd[0], buf + total, sizeof(buf) - 1 - total)) > 0) total += (size_t)n; close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); if (is_tmp) unlink(path); buf[total] = '\0'; size_t ll = 0; while (ll < total && buf[ll] != '\n' && buf[ll] != '\r') ll++; char* r = dirt_str_alloc(ll + 1); if (ll) memcpy(r, buf, ll); r[ll] = '\0'; return r; }
static const char* dirt_host_run_bin_out(const char* bin, const char* a1, const char* a2, const char* a3, const char* a4, const char* a5) { if (!bin) return "127\n"; int pfd[2]; if (pipe(pfd) != 0) return "127\n"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return "127\n"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); dup2(pfd[1], STDERR_FILENO); close(pfd[0]); close(pfd[1]); char* argv[7]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; if (a3 && a3[0]) argv[k++] = (char*)a3; if (a4 && a4[0]) argv[k++] = (char*)a4; if (a5 && a5[0]) argv[k++] = (char*)a5; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(pfd[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(pfd[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\0'; } close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, "%d\n%s", code, acc); free(acc); return r; }
static const char* dirt_host_run_bin_stdin(const char* bin, const char* a1, const char* a2, const char* inp) { if (!bin) return "127\n"; int in_p[2], out_p[2]; if (pipe(in_p) != 0) return "127\n"; if (pipe(out_p) != 0) { close(in_p[0]); close(in_p[1]); return "127\n"; } pid_t pid = fork(); if (pid < 0) { close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); return "127\n"; } if (pid == 0) { dup2(in_p[0], STDIN_FILENO); dup2(out_p[1], STDOUT_FILENO); dup2(out_p[1], STDERR_FILENO); close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); char* argv[4]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(in_p[0]); close(out_p[1]); if (inp && inp[0]) { size_t il = strlen(inp); ssize_t _w = write(in_p[1], inp, il); (void)_w; } close(in_p[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(out_p[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\0'; } close(out_p[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, "%d\n%s", code, acc); free(acc); return r; }
static int dirt_exec_argv(char* const argv[]) { pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execvp(argv[0], argv); _exit(127); } int st = 0; if (waitpid(pid, &st, 0) < 0) return 1; return WIFEXITED(st) ? WEXITSTATUS(st) : 1; }
static int64_t dirt_host_git_mirror(const char* path, const char* msg, const char* remote, const char* branch) { if (!path || !path[0] || !remote || !remote[0] || !branch || !branch[0]) return 1; const char* sl = strrchr(path, '/'); const char* dir = "."; const char* file = path; char* dbuf = NULL; if (sl) { size_t dl = (size_t)(sl - path); dbuf = (char*)malloc(dl + 2); if (!dbuf) return 1; if (dl == 0) { dbuf[0] = '/'; dbuf[1] = '\0'; } else { memcpy(dbuf, path, dl); dbuf[dl] = '\0'; } dir = dbuf; file = sl + 1; } size_t lplen = strlen(dir) + 32; char* lpath = (char*)malloc(lplen); int lfd = -1; if (lpath) { snprintf(lpath, lplen, "%s/.git/dirt-mirror.lock", dir); lfd = open(lpath, O_CREAT | O_RDWR, 0600); if (lfd >= 0) (void)flock(lfd, LOCK_EX); free(lpath); } int64_t out_rc = 0; char* a1[] = { (char*)"git", (char*)"-C", (char*)dir, (char*)"add", (char*)"--", (char*)file, NULL }; if (dirt_exec_argv(a1) != 0) { out_rc = 2; } else { char* a2[] = { (char*)"git", (char*)"-C", (char*)dir, (char*)"diff", (char*)"--cached", (char*)"--quiet", (char*)"--", (char*)file, NULL }; int drc = dirt_exec_argv(a2); if (drc == 1) { char* a3[] = { (char*)"git", (char*)"-C", (char*)dir, (char*)"commit", (char*)"-m", (char*)(msg && msg[0] ? msg : "dirt: merge main"), (char*)"--", (char*)file, NULL }; if (dirt_exec_argv(a3) != 0) out_rc = 3; } else if (drc != 0) { out_rc = 3; } if (out_rc == 0) { size_t bl = strlen(branch); char* refspec = (char*)malloc(bl + 16); if (!refspec) { out_rc = 4; } else { snprintf(refspec, bl + 16, "HEAD:%s", branch); char* a4[] = { (char*)"git", (char*)"-C", (char*)dir, (char*)"push", (char*)remote, refspec, NULL }; int prc = dirt_exec_argv(a4); free(refspec); if (prc != 0) out_rc = 4; } } } if (lfd >= 0) { (void)flock(lfd, LOCK_UN); close(lfd); } free(dbuf); return out_rc; }
static const char* dirt_host_sqlite_exec(const char* db_path, const char* sql, const char* p1, const char* p2, const char* p3) { if (!db_path || !sql) return "ERROR"; static void* sq_lib = NULL; if (!sq_lib) sq_lib = dlopen("libsqlite3.so.0", RTLD_LAZY); if (!sq_lib) sq_lib = dlopen("libsqlite3.so", RTLD_LAZY); if (!sq_lib) return "ERROR"; typedef int (*fn_open)(const char*, void**); typedef int (*fn_close)(void*); typedef int (*fn_busy)(void*, int); typedef int (*fn_exec)(void*, const char*, void*, void*, char**); typedef int (*fn_prep)(void*, const char*, int, void**, const char**); typedef int (*fn_bcount)(void*); typedef int (*fn_btext)(void*, int, const char*, int, void(*)(void*)); typedef int (*fn_step)(void*); typedef int (*fn_ccount)(void*); typedef const unsigned char* (*fn_ctext)(void*, int); typedef int (*fn_fin)(void*); fn_open s_open = (fn_open)dlsym(sq_lib, "sqlite3_open"); fn_close s_close = (fn_close)dlsym(sq_lib, "sqlite3_close"); fn_busy s_busy = (fn_busy)dlsym(sq_lib, "sqlite3_busy_timeout"); fn_exec s_exec = (fn_exec)dlsym(sq_lib, "sqlite3_exec"); fn_prep s_prep = (fn_prep)dlsym(sq_lib, "sqlite3_prepare_v2"); fn_bcount s_bcount = (fn_bcount)dlsym(sq_lib, "sqlite3_bind_parameter_count"); fn_btext s_btext = (fn_btext)dlsym(sq_lib, "sqlite3_bind_text"); fn_step s_step = (fn_step)dlsym(sq_lib, "sqlite3_step"); fn_ccount s_ccount = (fn_ccount)dlsym(sq_lib, "sqlite3_column_count"); fn_ctext s_ctext = (fn_ctext)dlsym(sq_lib, "sqlite3_column_text"); fn_fin s_fin = (fn_fin)dlsym(sq_lib, "sqlite3_finalize"); if (!s_open || !s_close || !s_prep || !s_bcount || !s_btext || !s_step || !s_ccount || !s_ctext || !s_fin) return "ERROR"; void* db = NULL; if (s_open(db_path, &db) != 0) { if (db) s_close(db); return "ERROR"; } if (s_busy) s_busy(db, 5000); const char* ps[3] = { p1 ? p1 : "", p2 ? p2 : "", p3 ? p3 : "" }; if (strncmp(sql, "TX:", 3) == 0) { if (!s_exec || s_exec(db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != 0) { s_close(db); return "ERROR"; } const char* cur = sql + 3; bool tx_ok = true; while (*cur && tx_ok) { while (*cur == ' ' || *cur == '\n' || *cur == '\t' || *cur == ';') cur++; if (!*cur) break; const char* semi = strchr(cur, ';'); size_t slen = semi ? (size_t)(semi - cur) : strlen(cur); char* one = (char*)malloc(slen + 1); memcpy(one, cur, slen); one[slen] = '\0'; void* st = NULL; if (s_prep(db, one, -1, &st, NULL) != 0) { free(one); tx_ok = false; break; } int bc = s_bcount(st); for (int i = 1; i <= bc && i <= 3; i++) s_btext(st, i, ps[i - 1], -1, NULL); int r = 0; while ((r = s_step(st)) == 100) {} s_fin(st); free(one); if (r != 101) { tx_ok = false; break; } cur = semi ? semi + 1 : cur + slen; } if (tx_ok) { if (s_exec(db, "COMMIT;", NULL, NULL, NULL) != 0) { (void)s_exec(db, "ROLLBACK;", NULL, NULL, NULL); tx_ok = false; } } else { (void)s_exec(db, "ROLLBACK;", NULL, NULL, NULL); } s_close(db); return tx_ok ? "OK" : "ERROR"; } void* stmt = NULL; if (s_prep(db, sql, -1, &stmt, NULL) != 0) { s_close(db); return "ERROR"; } int bc = s_bcount(stmt); for (int i = 1; i <= bc && i <= 3; i++) s_btext(stmt, i, ps[i - 1], -1, NULL); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; int rc = 0; int rows = 0; while ((rc = s_step(stmt)) == 100) { int cc = s_ccount(stmt); if (rows > 0) { if (len + 2 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } acc[len++] = '\n'; } for (int c = 0; c < cc; c++) { const char* t = (const char*)s_ctext(stmt, c); if (!t) t = ""; size_t tl = strlen(t); while (len + tl + 4 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } if (c > 0) acc[len++] = '\t'; memcpy(acc + len, t, tl); len += tl; } acc[len] = '\0'; rows++; } s_fin(stmt); s_close(db); if (rc != 101) { free(acc); return "ERROR"; } if (rows == 0) { free(acc); return "OK"; } char* out = dirt_str_alloc(len + 1); memcpy(out, acc, len + 1); free(acc); return out; }

typedef struct { bool is_some; uint8_t val; } Opt__U8;
typedef struct { bool is_some; uint32_t val; } Opt__U32;
typedef struct { bool is_some; uint64_t val; } Opt__U64;
typedef struct { bool is_some; int64_t val; } Opt__I64;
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
  DirtMap* struct_fields;
  const char* err;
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
static int64_t (*eff__Process__git_mirror)(const char*, const char*, const char*, const char*) = NULL;
static const char* (*eff__Sqlite__exec)(const char*, const char*, const char*, const char*, const char*) = NULL;
static uint64_t (*eff__Args__arg_count)(void) = NULL;
static const char* (*eff__Args__arg)(uint64_t) = NULL;
static bool (*eff__Io__println)(const char*) = NULL;
static const char* (*eff__Io__read_line)(void) = NULL;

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
static bool fn_u__is_screaming_loop(uint64_t rem, const char* s, uint64_t idx);
static bool fn_u__is_screaming_snake(const char* s);
static bool fn_u__is_valid_error_root(const char* r);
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
static const char* fn_u__box_inner(const char* bty);
static const char* fn_u__arr_inner(const char* bty);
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
static DirtMap* fn_u__build_tparam_map(uint64_t rem, const char* pcsv, uint64_t pi, const char* acsv, uint64_t ai, DirtMap* acc);
static const char* fn_u__subst_type_name(uint64_t rem, const char* bty, DirtMap* tmap);
static SymTables fn_u__collect_gstruct_fields(uint64_t rem, TokStream ts, uint64_t pos, const char* inst_name, DirtMap* tmap, const char* acc, DirtMap* sf);
static GenTypesRes fn_u__collect_generic_typedefs_loop(uint64_t rem, TokStream ts, uint64_t pos, DirtMap* seen, const char* pre, const char* post, DirtMap* sf);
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
static uint64_t fn_u__trim_ws_end(uint64_t rem, const char* s, uint64_t end);
static SplitRes fn_u__split_decls_loop(uint64_t rem, const char* src, TokStream ts, uint64_t pos, uint64_t attr_start, bool has_attr, DirtArray* names, DirtArray* kinds, DirtArray* srcs, DirtArray* tstarts, DirtArray* tends, DirtMap* name_set);
static uint64_t fn_u__index_def_deps_loop(uint64_t rem, const char* db, const char* branch, const char* dname, TokStream ts, uint64_t pos, uint64_t end_pos, DirtMap* name_set, DirtMap* seen);
static uint64_t fn_u__store_split_defs_loop(uint64_t rem, uint64_t idx, const char* db, const char* branch, TokStream ts, SplitRes sr);
static uint64_t fn_u__db_init(const char* db);
static uint64_t fn_u__db_tee_batch(const char* db, const char* branch, const char* file_path);
static uint64_t fn_u__db_tee(const char* db, const char* branch, const char* name, const char* file_path);
static uint64_t fn_u__db_mv(const char* db, const char* branch, const char* old_name, const char* new_name);
static uint64_t fn_u__db_rm(const char* db, const char* branch, const char* name);
static uint64_t fn_u__print_sql_rows(const char* rows);
static uint64_t fn_u__db_branch_create(const char* db, const char* b);
static uint64_t fn_u__db_deps(const char* db, const char* branch, const char* name);
static uint64_t fn_u__db_callers(const char* db, const char* branch, const char* name);
static const char* fn_u__db_load_branch_src(const char* db, const char* branch);
static uint64_t fn_u__db_sql(const char* db, const char* query);
static uint64_t fn_u__db_check(const char* db, const char* branch);
static uint64_t fn_u__db_export(const char* db, const char* branch, const char* out_path);
static uint64_t fn_u__db_remote_set(const char* db, const char* export_path, const char* git_remote, const char* git_branch);
static uint64_t fn_u__db_push_mirror(const char* db, const char* commit_msg);
static uint64_t fn_u__db_merge(const char* db, const char* src_branch, bool do_push);
static uint64_t fn_u__db_build(const char* db, const char* branch, const char* out_path);
static uint64_t fn_u__db_build_wasm(const char* db, const char* branch, const char* out_path);
static uint64_t fn_u__find_tok_kind(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t target_k);
static uint64_t fn_u__find_arm_end(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t depth);
static const char* fn_u__mutate_fn_body(uint64_t rem, const char* src, TokStream ts, uint64_t pos, uint64_t end_pos);
static const char* fn_u__find_and_mutate_fn(uint64_t rem, const char* src, TokStream ts, uint64_t pos, const char* target_fn);
static uint64_t fn_u__verify_laws_quiet_loop(uint64_t rem, uint64_t idx, DirtArray* law_names, DirtArray* law_smts, const char* tmp_prefix, const char* db_path, const char* branch);
static uint64_t fn_u__db_mutate(const char* db, const char* branch, const char* fn_name);
static uint64_t fn_u__skip_json_ws(uint64_t rem, const char* s, uint64_t idx);
static uint64_t fn_u__find_sub_loop(uint64_t rem, const char* s, const char* pat, uint64_t idx);
static uint64_t fn_u__find_json_val_start(const char* line, const char* key);
static const char* fn_u__extract_json_id(const char* line);
static const char* fn_u__extract_json_str(const char* line, const char* key);
static const char* fn_u__mcp_tool_call(const char* db, const char* line);
static uint64_t fn_u__mcp_handle_line(const char* db, const char* line);
static uint64_t fn_u__mcp_loop(uint64_t rem, const char* db);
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
  return (((dirt_str_eq(t, "Bool") || dirt_str_eq(t, "Unit")) || dirt_str_eq(t, "F64")) || fn_u__is_int_type(t));
}

static bool fn_u__is_screaming_loop(uint64_t rem, const char* s, uint64_t idx) {
_tco:;
  bool _if7 = {0};
  if (((rem == 0ULL) || (idx >= dirt_str_len(s)))) {
    _if7 = true;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  bool _if6 = {0};
  if (((fn_u__is_upper(b) || fn_u__is_digit(b)) || (b == 95ULL))) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = s;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  rem = _ta3;
  s = _ta4;
  idx = _ta5;
  goto _tco;
    _if6 = (bool){0};
  } else {
    _if6 = false;
  }
    _if7 = _if6;
  }
  return _if7;
}

static bool fn_u__is_screaming_snake(const char* s) {
  return (((dirt_str_len(s) > 0ULL) && fn_u__is_upper(dirt_str_byte_at(s, 0ULL))) && fn_u__is_screaming_loop(((uint64_t)((uint64_t)(dirt_str_len(s)) + (uint64_t)(1ULL))), s, 0ULL));
}

static bool fn_u__is_valid_error_root(const char* r) {
  return (((((((((((dirt_str_eq(r, "NotFound") || dirt_str_eq(r, "AlreadyExists")) || dirt_str_eq(r, "InvalidInput")) || dirt_str_eq(r, "PermissionDenied")) || dirt_str_eq(r, "Unauthenticated")) || dirt_str_eq(r, "Conflict")) || dirt_str_eq(r, "Exhausted")) || dirt_str_eq(r, "Timeout")) || dirt_str_eq(r, "Unavailable")) || dirt_str_eq(r, "IoFailed")) || dirt_str_eq(r, "Corrupted")) || dirt_str_eq(r, "Root"));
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
  TokStream _if257 = {0};
  if ((rem == 0ULL)) {
  TokStream _st1 = {0};
  _st1.kinds = dirt_array_push(kinds, (uint64_t)(uintptr_t)(0ULL));
  _st1.texts = dirt_array_push(texts, (uint64_t)(uintptr_t)(""));
  _st1.lines = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  _st1.cols = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  _st1.offsets = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  _st1.err = "";
    _if257 = _st1;
  } else {
  __auto_type b = dirt_str_byte_at(src, pos);
  TokStream _if256 = {0};
  if ((b == 0ULL)) {
  TokStream _st2 = {0};
  _st2.kinds = dirt_array_push(kinds, (uint64_t)(uintptr_t)(0ULL));
  _st2.texts = dirt_array_push(texts, (uint64_t)(uintptr_t)(""));
  _st2.lines = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  _st2.cols = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  _st2.offsets = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  _st2.err = "";
    _if256 = _st2;
  } else {
  TokStream _if255 = {0};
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
    _if255 = (TokStream){0};
  } else {
  TokStream _if254 = {0};
  if ((b == 47ULL)) {
  __auto_type b2 = dirt_str_byte_at(src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  TokStream _if28 = {0};
  if (((b2 == 47ULL) || (b2 == 42ULL))) {
  TokStream _st15 = {0};
  _st15.kinds = kinds;
  _st15.texts = texts;
  _st15.lines = lines;
  _st15.cols = cols;
  _st15.offsets = offsets;
  _st15.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("CommentsForbidden at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": code comments are banned (Axiom A2)");
    _if28 = _st15;
  } else {
  uint64_t _sa16 = (uint64_t)(rem);
  uint64_t _sb17 = (uint64_t)(1ULL);
  __auto_type _ta18 = ((_sa16 < _sb17) ? (uint64_t)0 : (uint64_t)(_sa16 - _sb17));
  __auto_type _ta19 = src;
  __auto_type _ta20 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta21 = line;
  __auto_type _ta22 = ((uint64_t)((uint64_t)(col) + (uint64_t)(1ULL)));
  __auto_type _ta23 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(31ULL));
  __auto_type _ta24 = dirt_array_push(texts, (uint64_t)(uintptr_t)("/"));
  __auto_type _ta25 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta26 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta27 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta18;
  src = _ta19;
  pos = _ta20;
  line = _ta21;
  col = _ta22;
  kinds = _ta23;
  texts = _ta24;
  lines = _ta25;
  cols = _ta26;
  offsets = _ta27;
  goto _tco;
    _if28 = (TokStream){0};
  }
    _if254 = _if28;
  } else {
  TokStream _if253 = {0};
  if ((b == 34ULL)) {
  __auto_type end = fn_u__scan_str(rem, src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), false);
  TokStream _if44 = {0};
  if ((end == 0ULL)) {
  TokStream _st29 = {0};
  _st29.kinds = kinds;
  _st29.texts = texts;
  _st29.lines = lines;
  _st29.cols = cols;
  _st29.offsets = offsets;
  _st29.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("SyntaxError at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": unterminated string literal");
    _if44 = _st29;
  } else {
  __auto_type raw = dirt_str_slice(src, pos, end);
  uint64_t _sa30 = (uint64_t)(rem);
  uint64_t _sb31 = (uint64_t)(1ULL);
  uint64_t _sa36 = (uint64_t)(end);
  uint64_t _sb37 = (uint64_t)(pos);
  __auto_type _ta32 = ((_sa30 < _sb31) ? (uint64_t)0 : (uint64_t)(_sa30 - _sb31));
  __auto_type _ta33 = src;
  __auto_type _ta34 = end;
  __auto_type _ta35 = line;
  __auto_type _ta38 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa36 < _sb37) ? (uint64_t)0 : (uint64_t)(_sa36 - _sb37)))));
  __auto_type _ta39 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(3ULL));
  __auto_type _ta40 = dirt_array_push(texts, (uint64_t)(uintptr_t)(raw));
  __auto_type _ta41 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta42 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta43 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta32;
  src = _ta33;
  pos = _ta34;
  line = _ta35;
  col = _ta38;
  kinds = _ta39;
  texts = _ta40;
  lines = _ta41;
  cols = _ta42;
  offsets = _ta43;
  goto _tco;
    _if44 = (TokStream){0};
  }
    _if253 = _if44;
  } else {
  TokStream _if252 = {0};
  if (fn_u__is_digit(b)) {
  __auto_type end = fn_u__scan_int(rem, src, pos);
  TokStream _if73 = {0};
  if (((dirt_str_byte_at(src, end) == 46ULL) && fn_u__is_digit(dirt_str_byte_at(src, ((uint64_t)((uint64_t)(end) + (uint64_t)(1ULL))))))) {
  __auto_type fend = fn_u__scan_int(rem, src, ((uint64_t)((uint64_t)(end) + (uint64_t)(1ULL))));
  __auto_type flit = dirt_str_slice(src, pos, fend);
  uint64_t _sa45 = (uint64_t)(rem);
  uint64_t _sb46 = (uint64_t)(1ULL);
  uint64_t _sa51 = (uint64_t)(fend);
  uint64_t _sb52 = (uint64_t)(pos);
  __auto_type _ta47 = ((_sa45 < _sb46) ? (uint64_t)0 : (uint64_t)(_sa45 - _sb46));
  __auto_type _ta48 = src;
  __auto_type _ta49 = fend;
  __auto_type _ta50 = line;
  __auto_type _ta53 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa51 < _sb52) ? (uint64_t)0 : (uint64_t)(_sa51 - _sb52)))));
  __auto_type _ta54 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(34ULL));
  __auto_type _ta55 = dirt_array_push(texts, (uint64_t)(uintptr_t)(flit));
  __auto_type _ta56 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta57 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta58 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta47;
  src = _ta48;
  pos = _ta49;
  line = _ta50;
  col = _ta53;
  kinds = _ta54;
  texts = _ta55;
  lines = _ta56;
  cols = _ta57;
  offsets = _ta58;
  goto _tco;
    _if73 = (TokStream){0};
  } else {
  __auto_type lit = dirt_str_slice(src, pos, end);
  uint64_t _sa59 = (uint64_t)(rem);
  uint64_t _sb60 = (uint64_t)(1ULL);
  uint64_t _sa65 = (uint64_t)(end);
  uint64_t _sb66 = (uint64_t)(pos);
  __auto_type _ta61 = ((_sa59 < _sb60) ? (uint64_t)0 : (uint64_t)(_sa59 - _sb60));
  __auto_type _ta62 = src;
  __auto_type _ta63 = end;
  __auto_type _ta64 = line;
  __auto_type _ta67 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa65 < _sb66) ? (uint64_t)0 : (uint64_t)(_sa65 - _sb66)))));
  __auto_type _ta68 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(2ULL));
  __auto_type _ta69 = dirt_array_push(texts, (uint64_t)(uintptr_t)(lit));
  __auto_type _ta70 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta71 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta72 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta61;
  src = _ta62;
  pos = _ta63;
  line = _ta64;
  col = _ta67;
  kinds = _ta68;
  texts = _ta69;
  lines = _ta70;
  cols = _ta71;
  offsets = _ta72;
  goto _tco;
    _if73 = (TokStream){0};
  }
    _if252 = _if73;
  } else {
  TokStream _if251 = {0};
  if (fn_u__is_ident_start(b)) {
  __auto_type end = fn_u__scan_ident(rem, src, pos);
  __auto_type id = dirt_str_slice(src, pos, end);
  uint64_t _sa74 = (uint64_t)(rem);
  uint64_t _sb75 = (uint64_t)(1ULL);
  uint64_t _sa80 = (uint64_t)(end);
  uint64_t _sb81 = (uint64_t)(pos);
  __auto_type _ta76 = ((_sa74 < _sb75) ? (uint64_t)0 : (uint64_t)(_sa74 - _sb75));
  __auto_type _ta77 = src;
  __auto_type _ta78 = end;
  __auto_type _ta79 = line;
  __auto_type _ta82 = ((uint64_t)((uint64_t)(col) + (uint64_t)(((_sa80 < _sb81) ? (uint64_t)0 : (uint64_t)(_sa80 - _sb81)))));
  __auto_type _ta83 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(1ULL));
  __auto_type _ta84 = dirt_array_push(texts, (uint64_t)(uintptr_t)(id));
  __auto_type _ta85 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta86 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta87 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta76;
  src = _ta77;
  pos = _ta78;
  line = _ta79;
  col = _ta82;
  kinds = _ta83;
  texts = _ta84;
  lines = _ta85;
  cols = _ta86;
  offsets = _ta87;
  goto _tco;
    _if251 = (TokStream){0};
  } else {
  __auto_type b2 = dirt_str_byte_at(src, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  TokStream _if250 = {0};
  if (((b == 58ULL) && (b2 == 58ULL))) {
  uint64_t _sa88 = (uint64_t)(rem);
  uint64_t _sb89 = (uint64_t)(1ULL);
  __auto_type _ta90 = ((_sa88 < _sb89) ? (uint64_t)0 : (uint64_t)(_sa88 - _sb89));
  __auto_type _ta91 = src;
  __auto_type _ta92 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta93 = line;
  __auto_type _ta94 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta95 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(12ULL));
  __auto_type _ta96 = dirt_array_push(texts, (uint64_t)(uintptr_t)("::"));
  __auto_type _ta97 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta98 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta99 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta90;
  src = _ta91;
  pos = _ta92;
  line = _ta93;
  col = _ta94;
  kinds = _ta95;
  texts = _ta96;
  lines = _ta97;
  cols = _ta98;
  offsets = _ta99;
  goto _tco;
    _if250 = (TokStream){0};
  } else {
  TokStream _if249 = {0};
  if (((b == 46ULL) && (b2 == 46ULL))) {
  uint64_t _sa100 = (uint64_t)(rem);
  uint64_t _sb101 = (uint64_t)(1ULL);
  __auto_type _ta102 = ((_sa100 < _sb101) ? (uint64_t)0 : (uint64_t)(_sa100 - _sb101));
  __auto_type _ta103 = src;
  __auto_type _ta104 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta105 = line;
  __auto_type _ta106 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta107 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(33ULL));
  __auto_type _ta108 = dirt_array_push(texts, (uint64_t)(uintptr_t)(".."));
  __auto_type _ta109 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta110 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta111 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta102;
  src = _ta103;
  pos = _ta104;
  line = _ta105;
  col = _ta106;
  kinds = _ta107;
  texts = _ta108;
  lines = _ta109;
  cols = _ta110;
  offsets = _ta111;
  goto _tco;
    _if249 = (TokStream){0};
  } else {
  TokStream _if248 = {0};
  if (((b == 45ULL) && (b2 == 62ULL))) {
  uint64_t _sa112 = (uint64_t)(rem);
  uint64_t _sb113 = (uint64_t)(1ULL);
  __auto_type _ta114 = ((_sa112 < _sb113) ? (uint64_t)0 : (uint64_t)(_sa112 - _sb113));
  __auto_type _ta115 = src;
  __auto_type _ta116 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta117 = line;
  __auto_type _ta118 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta119 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(15ULL));
  __auto_type _ta120 = dirt_array_push(texts, (uint64_t)(uintptr_t)("->"));
  __auto_type _ta121 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta122 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta123 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta114;
  src = _ta115;
  pos = _ta116;
  line = _ta117;
  col = _ta118;
  kinds = _ta119;
  texts = _ta120;
  lines = _ta121;
  cols = _ta122;
  offsets = _ta123;
  goto _tco;
    _if248 = (TokStream){0};
  } else {
  TokStream _if247 = {0};
  if (((b == 61ULL) && (b2 == 62ULL))) {
  uint64_t _sa124 = (uint64_t)(rem);
  uint64_t _sb125 = (uint64_t)(1ULL);
  __auto_type _ta126 = ((_sa124 < _sb125) ? (uint64_t)0 : (uint64_t)(_sa124 - _sb125));
  __auto_type _ta127 = src;
  __auto_type _ta128 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta129 = line;
  __auto_type _ta130 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta131 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(16ULL));
  __auto_type _ta132 = dirt_array_push(texts, (uint64_t)(uintptr_t)("=>"));
  __auto_type _ta133 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta134 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta135 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta126;
  src = _ta127;
  pos = _ta128;
  line = _ta129;
  col = _ta130;
  kinds = _ta131;
  texts = _ta132;
  lines = _ta133;
  cols = _ta134;
  offsets = _ta135;
  goto _tco;
    _if247 = (TokStream){0};
  } else {
  TokStream _if246 = {0};
  if (((b == 61ULL) && (b2 == 61ULL))) {
  uint64_t _sa136 = (uint64_t)(rem);
  uint64_t _sb137 = (uint64_t)(1ULL);
  __auto_type _ta138 = ((_sa136 < _sb137) ? (uint64_t)0 : (uint64_t)(_sa136 - _sb137));
  __auto_type _ta139 = src;
  __auto_type _ta140 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta141 = line;
  __auto_type _ta142 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta143 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(18ULL));
  __auto_type _ta144 = dirt_array_push(texts, (uint64_t)(uintptr_t)("=="));
  __auto_type _ta145 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta146 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta147 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta138;
  src = _ta139;
  pos = _ta140;
  line = _ta141;
  col = _ta142;
  kinds = _ta143;
  texts = _ta144;
  lines = _ta145;
  cols = _ta146;
  offsets = _ta147;
  goto _tco;
    _if246 = (TokStream){0};
  } else {
  TokStream _if245 = {0};
  if (((b == 33ULL) && (b2 == 61ULL))) {
  uint64_t _sa148 = (uint64_t)(rem);
  uint64_t _sb149 = (uint64_t)(1ULL);
  __auto_type _ta150 = ((_sa148 < _sb149) ? (uint64_t)0 : (uint64_t)(_sa148 - _sb149));
  __auto_type _ta151 = src;
  __auto_type _ta152 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta153 = line;
  __auto_type _ta154 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta155 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(19ULL));
  __auto_type _ta156 = dirt_array_push(texts, (uint64_t)(uintptr_t)("!="));
  __auto_type _ta157 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta158 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta159 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta150;
  src = _ta151;
  pos = _ta152;
  line = _ta153;
  col = _ta154;
  kinds = _ta155;
  texts = _ta156;
  lines = _ta157;
  cols = _ta158;
  offsets = _ta159;
  goto _tco;
    _if245 = (TokStream){0};
  } else {
  TokStream _if244 = {0};
  if (((b == 60ULL) && (b2 == 61ULL))) {
  uint64_t _sa160 = (uint64_t)(rem);
  uint64_t _sb161 = (uint64_t)(1ULL);
  __auto_type _ta162 = ((_sa160 < _sb161) ? (uint64_t)0 : (uint64_t)(_sa160 - _sb161));
  __auto_type _ta163 = src;
  __auto_type _ta164 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta165 = line;
  __auto_type _ta166 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta167 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(20ULL));
  __auto_type _ta168 = dirt_array_push(texts, (uint64_t)(uintptr_t)("<="));
  __auto_type _ta169 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta170 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta171 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta162;
  src = _ta163;
  pos = _ta164;
  line = _ta165;
  col = _ta166;
  kinds = _ta167;
  texts = _ta168;
  lines = _ta169;
  cols = _ta170;
  offsets = _ta171;
  goto _tco;
    _if244 = (TokStream){0};
  } else {
  TokStream _if243 = {0};
  if (((b == 62ULL) && (b2 == 61ULL))) {
  uint64_t _sa172 = (uint64_t)(rem);
  uint64_t _sb173 = (uint64_t)(1ULL);
  __auto_type _ta174 = ((_sa172 < _sb173) ? (uint64_t)0 : (uint64_t)(_sa172 - _sb173));
  __auto_type _ta175 = src;
  __auto_type _ta176 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta177 = line;
  __auto_type _ta178 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta179 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(21ULL));
  __auto_type _ta180 = dirt_array_push(texts, (uint64_t)(uintptr_t)(">="));
  __auto_type _ta181 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta182 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta183 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta174;
  src = _ta175;
  pos = _ta176;
  line = _ta177;
  col = _ta178;
  kinds = _ta179;
  texts = _ta180;
  lines = _ta181;
  cols = _ta182;
  offsets = _ta183;
  goto _tco;
    _if243 = (TokStream){0};
  } else {
  TokStream _if242 = {0};
  if (((b == 38ULL) && (b2 == 38ULL))) {
  uint64_t _sa184 = (uint64_t)(rem);
  uint64_t _sb185 = (uint64_t)(1ULL);
  __auto_type _ta186 = ((_sa184 < _sb185) ? (uint64_t)0 : (uint64_t)(_sa184 - _sb185));
  __auto_type _ta187 = src;
  __auto_type _ta188 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta189 = line;
  __auto_type _ta190 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta191 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(22ULL));
  __auto_type _ta192 = dirt_array_push(texts, (uint64_t)(uintptr_t)("&&"));
  __auto_type _ta193 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta194 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta195 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta186;
  src = _ta187;
  pos = _ta188;
  line = _ta189;
  col = _ta190;
  kinds = _ta191;
  texts = _ta192;
  lines = _ta193;
  cols = _ta194;
  offsets = _ta195;
  goto _tco;
    _if242 = (TokStream){0};
  } else {
  TokStream _if241 = {0};
  if (((b == 124ULL) && (b2 == 124ULL))) {
  uint64_t _sa196 = (uint64_t)(rem);
  uint64_t _sb197 = (uint64_t)(1ULL);
  __auto_type _ta198 = ((_sa196 < _sb197) ? (uint64_t)0 : (uint64_t)(_sa196 - _sb197));
  __auto_type _ta199 = src;
  __auto_type _ta200 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  __auto_type _ta201 = line;
  __auto_type _ta202 = ((uint64_t)((uint64_t)(col) + (uint64_t)(2ULL)));
  __auto_type _ta203 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(23ULL));
  __auto_type _ta204 = dirt_array_push(texts, (uint64_t)(uintptr_t)("||"));
  __auto_type _ta205 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta206 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta207 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta198;
  src = _ta199;
  pos = _ta200;
  line = _ta201;
  col = _ta202;
  kinds = _ta203;
  texts = _ta204;
  lines = _ta205;
  cols = _ta206;
  offsets = _ta207;
  goto _tco;
    _if241 = (TokStream){0};
  } else {
  uint64_t _if226 = {0};
  if ((b == 40ULL)) {
    _if226 = 4ULL;
  } else {
  uint64_t _if225 = {0};
  if ((b == 41ULL)) {
    _if225 = 5ULL;
  } else {
  uint64_t _if224 = {0};
  if ((b == 123ULL)) {
    _if224 = 6ULL;
  } else {
  uint64_t _if223 = {0};
  if ((b == 125ULL)) {
    _if223 = 7ULL;
  } else {
  uint64_t _if222 = {0};
  if ((b == 60ULL)) {
    _if222 = 8ULL;
  } else {
  uint64_t _if221 = {0};
  if ((b == 62ULL)) {
    _if221 = 9ULL;
  } else {
  uint64_t _if220 = {0};
  if ((b == 44ULL)) {
    _if220 = 10ULL;
  } else {
  uint64_t _if219 = {0};
  if ((b == 58ULL)) {
    _if219 = 11ULL;
  } else {
  uint64_t _if218 = {0};
  if ((b == 59ULL)) {
    _if218 = 13ULL;
  } else {
  uint64_t _if217 = {0};
  if ((b == 46ULL)) {
    _if217 = 14ULL;
  } else {
  uint64_t _if216 = {0};
  if ((b == 61ULL)) {
    _if216 = 17ULL;
  } else {
  uint64_t _if215 = {0};
  if ((b == 43ULL)) {
    _if215 = 24ULL;
  } else {
  uint64_t _if214 = {0};
  if ((b == 45ULL)) {
    _if214 = 25ULL;
  } else {
  uint64_t _if213 = {0};
  if ((b == 64ULL)) {
    _if213 = 26ULL;
  } else {
  uint64_t _if212 = {0};
  if ((b == 124ULL)) {
    _if212 = 27ULL;
  } else {
  uint64_t _if211 = {0};
  if ((b == 63ULL)) {
    _if211 = 28ULL;
  } else {
  uint64_t _if210 = {0};
  if ((b == 33ULL)) {
    _if210 = 29ULL;
  } else {
  uint64_t _if209 = {0};
  if ((b == 42ULL)) {
    _if209 = 30ULL;
  } else {
  uint64_t _if208 = {0};
  if ((b == 37ULL)) {
    _if208 = 32ULL;
  } else {
    _if208 = 99ULL;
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
    _if216 = _if215;
  }
    _if217 = _if216;
  }
    _if218 = _if217;
  }
    _if219 = _if218;
  }
    _if220 = _if219;
  }
    _if221 = _if220;
  }
    _if222 = _if221;
  }
    _if223 = _if222;
  }
    _if224 = _if223;
  }
    _if225 = _if224;
  }
    _if226 = _if225;
  }
  __auto_type k = _if226;
  TokStream _if240 = {0};
  if ((k == 99ULL)) {
  TokStream _st227 = {0};
  _st227.kinds = kinds;
  _st227.texts = texts;
  _st227.lines = lines;
  _st227.cols = cols;
  _st227.offsets = offsets;
  _st227.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("SyntaxError at ", dirt_u64_to_str((uint64_t)(line))), ":"), dirt_u64_to_str((uint64_t)(col))), ": unexpected character");
    _if240 = _st227;
  } else {
  __auto_type ch = dirt_str_slice(src, pos, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _sa228 = (uint64_t)(rem);
  uint64_t _sb229 = (uint64_t)(1ULL);
  __auto_type _ta230 = ((_sa228 < _sb229) ? (uint64_t)0 : (uint64_t)(_sa228 - _sb229));
  __auto_type _ta231 = src;
  __auto_type _ta232 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta233 = line;
  __auto_type _ta234 = ((uint64_t)((uint64_t)(col) + (uint64_t)(1ULL)));
  __auto_type _ta235 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(k));
  __auto_type _ta236 = dirt_array_push(texts, (uint64_t)(uintptr_t)(ch));
  __auto_type _ta237 = dirt_array_push(lines, (uint64_t)(uintptr_t)(line));
  __auto_type _ta238 = dirt_array_push(cols, (uint64_t)(uintptr_t)(col));
  __auto_type _ta239 = dirt_array_push(offsets, (uint64_t)(uintptr_t)(pos));
  rem = _ta230;
  src = _ta231;
  pos = _ta232;
  line = _ta233;
  col = _ta234;
  kinds = _ta235;
  texts = _ta236;
  lines = _ta237;
  cols = _ta238;
  offsets = _ta239;
  goto _tco;
    _if240 = (TokStream){0};
  }
    _if241 = _if240;
  }
    _if242 = _if241;
  }
    _if243 = _if242;
  }
    _if244 = _if243;
  }
    _if245 = _if244;
  }
    _if246 = _if245;
  }
    _if247 = _if246;
  }
    _if248 = _if247;
  }
    _if249 = _if248;
  }
    _if250 = _if249;
  }
    _if251 = _if250;
  }
    _if252 = _if251;
  }
    _if253 = _if252;
  }
    _if254 = _if253;
  }
    _if255 = _if254;
  }
    _if256 = _if255;
  }
    _if257 = _if256;
  }
  return _if257;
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

static const char* fn_u__box_inner(const char* bty) {
  const char* _if3 = {0};
  if ((dirt_str_starts_with(bty, "Box<") && (dirt_str_len(bty) > 5ULL))) {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(bty));
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = dirt_str_slice(bty, 4ULL, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
  } else {
    _if3 = "U64";
  }
  return _if3;
}

static const char* fn_u__arr_inner(const char* bty) {
  const char* _if3 = {0};
  if ((dirt_str_starts_with(bty, "Array<") && (dirt_str_len(bty) > 7ULL))) {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(bty));
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = dirt_str_slice(bty, 6ULL, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
  } else {
    _if3 = "U64";
  }
  return _if3;
}

static const char* fn_u__c_type_of(const char* bty) {
  const char* _if15 = {0};
  if (dirt_str_eq(bty, "Bool")) {
    _if15 = "bool";
  } else {
  const char* _if14 = {0};
  if (dirt_str_eq(bty, "Unit")) {
    _if14 = "uint8_t";
  } else {
  const char* _if13 = {0};
  if (dirt_str_eq(bty, "U8")) {
    _if13 = "uint8_t";
  } else {
  const char* _if12 = {0};
  if (dirt_str_eq(bty, "U32")) {
    _if12 = "uint32_t";
  } else {
  const char* _if11 = {0};
  if ((dirt_str_eq(bty, "U64") || dirt_str_eq(bty, "Nat"))) {
    _if11 = "uint64_t";
  } else {
  const char* _if10 = {0};
  if (dirt_str_eq(bty, "I64")) {
    _if10 = "int64_t";
  } else {
  const char* _if9 = {0};
  if (dirt_str_eq(bty, "F64")) {
    _if9 = "double";
  } else {
  const char* _if8 = {0};
  if (dirt_str_eq(bty, "String")) {
    _if8 = "const char*";
  } else {
  const char* _if7 = {0};
  if ((dirt_str_eq(bty, "Array") || dirt_str_starts_with(bty, "Array<"))) {
    _if7 = "DirtArray*";
  } else {
  const char* _if6 = {0};
  if ((dirt_str_eq(bty, "Map") || dirt_str_starts_with(bty, "Map<"))) {
    _if6 = "DirtMap*";
  } else {
  const char* _if5 = {0};
  if (dirt_str_eq(bty, "Bytes")) {
    _if5 = "DirtBytes*";
  } else {
  const char* _if4 = {0};
  if ((dirt_str_eq(bty, "Box") || dirt_str_starts_with(bty, "Box<"))) {
    _if4 = "void*";
  } else {
  const char* _if3 = {0};
  if (dirt_str_starts_with(bty, "Option<")) {
    _if3 = dirt_str_concat("Opt__", fn_u__mangle_type_name(fn_u__opt_inner(bty)));
  } else {
  const char* _if2 = {0};
  if (dirt_str_starts_with(bty, "Result<")) {
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat("Res__", fn_u__mangle_type_name(fn_u__res_ok_ty(bty))), "__"), fn_u__mangle_type_name(fn_u__res_err_ty(bty)));
  } else {
  const char* _if1 = {0};
  if (dirt_str_contains(bty, "<")) {
    _if1 = fn_u__mangle_type_name(bty);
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
    _if14 = _if13;
  }
    _if15 = _if14;
  }
  return _if15;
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

static DirtMap* fn_u__build_tparam_map(uint64_t rem, const char* pcsv, uint64_t pi, const char* acsv, uint64_t ai, DirtMap* acc) {
_tco:;
  DirtMap* _if11 = {0};
  if ((((rem == 0ULL) || (pi >= dirt_str_len(pcsv))) || (ai >= dirt_str_len(acsv)))) {
    _if11 = acc;
  } else {
  __auto_type pe = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len(pcsv)) + (uint64_t)(2ULL))), pcsv, pi);
  __auto_type ae = fn_u__find_top_comma(((uint64_t)((uint64_t)(dirt_str_len(acsv)) + (uint64_t)(2ULL))), acsv, ai, 0ULL);
  __auto_type pn = dirt_str_slice(pcsv, pi, pe);
  __auto_type an = dirt_str_slice(acsv, ai, ae);
  uint64_t _if1 = {0};
  if ((pe < dirt_str_len(pcsv))) {
    _if1 = ((uint64_t)((uint64_t)(pe) + (uint64_t)(1ULL)));
  } else {
    _if1 = dirt_str_len(pcsv);
  }
  __auto_type npi = _if1;
  uint64_t _if2 = {0};
  if ((ae < dirt_str_len(acsv))) {
    _if2 = ((uint64_t)((uint64_t)(ae) + (uint64_t)(1ULL)));
  } else {
    _if2 = dirt_str_len(acsv);
  }
  __auto_type nai = _if2;
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = pcsv;
  __auto_type _ta7 = npi;
  __auto_type _ta8 = acsv;
  __auto_type _ta9 = nai;
  __auto_type _ta10 = dirt_map_insert(acc, pn, (uint64_t)(uintptr_t)(an));
  rem = _ta5;
  pcsv = _ta6;
  pi = _ta7;
  acsv = _ta8;
  ai = _ta9;
  acc = _ta10;
  goto _tco;
    _if11 = (DirtMap*){0};
  }
  return _if11;
}

static const char* fn_u__subst_type_name(uint64_t rem, const char* bty, DirtMap* tmap) {
  const char* _if16 = {0};
  if ((rem == 0ULL)) {
    _if16 = bty;
  } else {
  const char* _if15 = {0};
  if (dirt_map_contains(tmap, bty)) {
    _if15 = dirt_map_get_str(tmap, bty);
  } else {
  const char* _if14 = {0};
  if (dirt_str_starts_with(bty, "Option<")) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if14 = dirt_str_concat(dirt_str_concat("Option<", fn_u__subst_type_name(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), fn_u__opt_inner(bty), tmap)), ">");
  } else {
  const char* _if13 = {0};
  if (dirt_str_starts_with(bty, "Box<")) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
    _if13 = dirt_str_concat(dirt_str_concat("Box<", fn_u__subst_type_name(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), fn_u__box_inner(bty), tmap)), ">");
  } else {
  const char* _if12 = {0};
  if (dirt_str_starts_with(bty, "Array<")) {
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
    _if12 = dirt_str_concat(dirt_str_concat("Array<", fn_u__subst_type_name(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)), fn_u__arr_inner(bty), tmap)), ">");
  } else {
  const char* _if11 = {0};
  if (dirt_str_starts_with(bty, "Result<")) {
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
  uint64_t _sa9 = (uint64_t)(rem);
  uint64_t _sb10 = (uint64_t)(1ULL);
    _if11 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("Result<", fn_u__subst_type_name(((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8)), fn_u__res_ok_ty(bty), tmap)), ","), fn_u__subst_type_name(((_sa9 < _sb10) ? (uint64_t)0 : (uint64_t)(_sa9 - _sb10)), fn_u__res_err_ty(bty), tmap)), ">");
  } else {
    _if11 = bty;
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
  return _if16;
}

static SymTables fn_u__collect_gstruct_fields(uint64_t rem, TokStream ts, uint64_t pos, const char* inst_name, DirtMap* tmap, const char* acc, DirtMap* sf) {
_tco:;
  SymTables _if12 = {0};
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
    _if12 = _st1;
  } else {
  __auto_type fname = dirt_array_get_str((ts).texts, pos);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type sbty = fn_u__subst_type_name(16ULL, (tr).bty, tmap);
  __auto_type scty = fn_u__c_type_of(sbty);
  __auto_type key = dirt_str_concat(dirt_str_concat(inst_name, "."), fname);
  __auto_type nsf = dirt_map_insert(sf, key, (uint64_t)(uintptr_t)(sbty));
  dirt_rc_retain(nsf);
  __auto_type line = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", scty), " "), fname), ";\n");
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
  __auto_type _ta8 = inst_name;
  __auto_type _ta9 = tmap;
  __auto_type _ta10 = dirt_str_concat(acc, line);
  __auto_type _ta11 = nsf;
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  inst_name = _ta8;
  tmap = _ta9;
  acc = _ta10;
  sf = _ta11;
  goto _tco;
    _if12 = (SymTables){0};
  }
  return _if12;
}

static GenTypesRes fn_u__collect_generic_typedefs_loop(uint64_t rem, TokStream ts, uint64_t pos, DirtMap* seen, const char* pre, const char* post, DirtMap* sf) {
_tco:;
  GenTypesRes _if98 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  GenTypesRes _st1 = {0};
  _st1.pre = pre;
  _st1.post = post;
  _st1.struct_fields = sf;
  _st1.err = "";
    _if98 = _st1;
  } else {
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  GenTypesRes _if97 = {0};
  if ((((dirt_str_eq(txt, "Option") || dirt_str_eq(txt, "Result"))) && (k1 == 8ULL))) {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  GenTypesRes _if52 = {0};
  if ((dirt_str_eq(txt, "Result") && dirt_str_eq(fn_u__res_err_ty((tr).bty), "String"))) {
  GenTypesRes _st2 = {0};
  _st2.pre = "";
  _st2.post = "";
  _st2.struct_fields = sf;
  _st2.err = fn_u__fmt_diag("StringErrorForbidden", ts, pos, "bare String error forbidden in Result<T, String> (Axiom A4)", "define a typed 'error Name : Root { ... }'");
    _if52 = _st2;
  } else {
  GenTypesRes _if51 = {0};
  if (dirt_map_contains(seen, (tr).cty)) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = ts;
  __auto_type _ta7 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta8 = seen;
  __auto_type _ta9 = pre;
  __auto_type _ta10 = post;
  __auto_type _ta11 = sf;
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  seen = _ta8;
  pre = _ta9;
  post = _ta10;
  sf = _ta11;
  goto _tco;
    _if51 = (GenTypesRes){0};
  } else {
  __auto_type nseen = dirt_map_insert(seen, (tr).cty, (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(nseen);
  GenTypesRes _if50 = {0};
  if (dirt_str_eq(txt, "Option")) {
  __auto_type inner = fn_u__opt_inner((tr).bty);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct { bool is_some; ", fn_u__c_type_of(inner)), " val; } "), (tr).cty), ";\n");
  GenTypesRes _if30 = {0};
  if (fn_u__is_builtin_c_type(inner)) {
  uint64_t _sa12 = (uint64_t)(rem);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type _ta14 = ((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13));
  __auto_type _ta15 = ts;
  __auto_type _ta16 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta17 = nseen;
  __auto_type _ta18 = dirt_str_concat(pre, td);
  __auto_type _ta19 = post;
  __auto_type _ta20 = sf;
  rem = _ta14;
  ts = _ta15;
  pos = _ta16;
  seen = _ta17;
  pre = _ta18;
  post = _ta19;
  sf = _ta20;
  goto _tco;
    _if30 = (GenTypesRes){0};
  } else {
  uint64_t _sa21 = (uint64_t)(rem);
  uint64_t _sb22 = (uint64_t)(1ULL);
  __auto_type _ta23 = ((_sa21 < _sb22) ? (uint64_t)0 : (uint64_t)(_sa21 - _sb22));
  __auto_type _ta24 = ts;
  __auto_type _ta25 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta26 = nseen;
  __auto_type _ta27 = pre;
  __auto_type _ta28 = dirt_str_concat(post, td);
  __auto_type _ta29 = sf;
  rem = _ta23;
  ts = _ta24;
  pos = _ta25;
  seen = _ta26;
  pre = _ta27;
  post = _ta28;
  sf = _ta29;
  goto _tco;
    _if30 = (GenTypesRes){0};
  }
    _if50 = _if30;
  } else {
  __auto_type ok_t = fn_u__res_ok_ty((tr).bty);
  __auto_type err_t = fn_u__res_err_ty((tr).bty);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct { bool is_ok; union { ", fn_u__c_type_of(ok_t)), " ok; "), fn_u__c_type_of(err_t)), " err; } data; } "), (tr).cty), ";\n");
  GenTypesRes _if49 = {0};
  if ((fn_u__is_builtin_c_type(ok_t) && fn_u__is_builtin_c_type(err_t))) {
  uint64_t _sa31 = (uint64_t)(rem);
  uint64_t _sb32 = (uint64_t)(1ULL);
  __auto_type _ta33 = ((_sa31 < _sb32) ? (uint64_t)0 : (uint64_t)(_sa31 - _sb32));
  __auto_type _ta34 = ts;
  __auto_type _ta35 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta36 = nseen;
  __auto_type _ta37 = dirt_str_concat(pre, td);
  __auto_type _ta38 = post;
  __auto_type _ta39 = sf;
  rem = _ta33;
  ts = _ta34;
  pos = _ta35;
  seen = _ta36;
  pre = _ta37;
  post = _ta38;
  sf = _ta39;
  goto _tco;
    _if49 = (GenTypesRes){0};
  } else {
  uint64_t _sa40 = (uint64_t)(rem);
  uint64_t _sb41 = (uint64_t)(1ULL);
  __auto_type _ta42 = ((_sa40 < _sb41) ? (uint64_t)0 : (uint64_t)(_sa40 - _sb41));
  __auto_type _ta43 = ts;
  __auto_type _ta44 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta45 = nseen;
  __auto_type _ta46 = pre;
  __auto_type _ta47 = dirt_str_concat(post, td);
  __auto_type _ta48 = sf;
  rem = _ta42;
  ts = _ta43;
  pos = _ta44;
  seen = _ta45;
  pre = _ta46;
  post = _ta47;
  sf = _ta48;
  goto _tco;
    _if49 = (GenTypesRes){0};
  }
    _if50 = _if49;
  }
    _if51 = _if50;
  }
    _if52 = _if51;
  }
    _if97 = _if52;
  } else {
  GenTypesRes _if96 = {0};
  if (((k1 == 8ULL) && dirt_map_contains(sf, dirt_str_concat("$gstruct_pos:", txt)))) {
  const char* _if55 = {0};
  if ((pos > 0ULL)) {
  uint64_t _sa53 = (uint64_t)(pos);
  uint64_t _sb54 = (uint64_t)(1ULL);
    _if55 = dirt_array_get_str((ts).texts, ((_sa53 < _sb54) ? (uint64_t)0 : (uint64_t)(_sa53 - _sb54)));
  } else {
    _if55 = "";
  }
  __auto_type prev_txt = _if55;
  GenTypesRes _if86 = {0};
  if (dirt_str_eq(prev_txt, "struct")) {
  uint64_t _sa56 = (uint64_t)(rem);
  uint64_t _sb57 = (uint64_t)(1ULL);
  __auto_type _ta58 = ((_sa56 < _sb57) ? (uint64_t)0 : (uint64_t)(_sa56 - _sb57));
  __auto_type _ta59 = ts;
  __auto_type _ta60 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta61 = seen;
  __auto_type _ta62 = pre;
  __auto_type _ta63 = post;
  __auto_type _ta64 = sf;
  rem = _ta58;
  ts = _ta59;
  pos = _ta60;
  seen = _ta61;
  pre = _ta62;
  post = _ta63;
  sf = _ta64;
  goto _tco;
    _if86 = (GenTypesRes){0};
  } else {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  GenTypesRes _if85 = {0};
  if (dirt_map_contains(seen, (tr).cty)) {
  uint64_t _sa65 = (uint64_t)(rem);
  uint64_t _sb66 = (uint64_t)(1ULL);
  __auto_type _ta67 = ((_sa65 < _sb66) ? (uint64_t)0 : (uint64_t)(_sa65 - _sb66));
  __auto_type _ta68 = ts;
  __auto_type _ta69 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta70 = seen;
  __auto_type _ta71 = pre;
  __auto_type _ta72 = post;
  __auto_type _ta73 = sf;
  rem = _ta67;
  ts = _ta68;
  pos = _ta69;
  seen = _ta70;
  pre = _ta71;
  post = _ta72;
  sf = _ta73;
  goto _tco;
    _if85 = (GenTypesRes){0};
  } else {
  __auto_type nseen = dirt_map_insert(seen, (tr).cty, (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(nseen);
  __auto_type bpos = fn_u__str_to_u64(dirt_map_get_str(sf, dirt_str_concat("$gstruct_pos:", txt)));
  __auto_type pcsv = dirt_map_get_str(sf, dirt_str_concat("$gstruct_tparams:", txt));
  uint64_t _sa74 = (uint64_t)(dirt_str_len((tr).bty));
  uint64_t _sb75 = (uint64_t)(1ULL);
  __auto_type acsv = dirt_str_slice((tr).bty, ((uint64_t)((uint64_t)(dirt_str_len(txt)) + (uint64_t)(1ULL))), ((_sa74 < _sb75) ? (uint64_t)0 : (uint64_t)(_sa74 - _sb75)));
  __auto_type tmap = fn_u__build_tparam_map(((uint64_t)((uint64_t)(dirt_str_len(pcsv)) + (uint64_t)(2ULL))), pcsv, 0ULL, acsv, 0ULL, fn_u__empty_str_map());
  dirt_rc_retain(tmap);
  __auto_type sr = fn_u__collect_gstruct_fields(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, bpos, (tr).bty, tmap, "", sf);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n", (sr).c_types), "} "), (tr).cty), ";\n");
  uint64_t _sa76 = (uint64_t)(rem);
  uint64_t _sb77 = (uint64_t)(1ULL);
  __auto_type _ta78 = ((_sa76 < _sb77) ? (uint64_t)0 : (uint64_t)(_sa76 - _sb77));
  __auto_type _ta79 = ts;
  __auto_type _ta80 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta81 = nseen;
  __auto_type _ta82 = pre;
  __auto_type _ta83 = dirt_str_concat(post, td);
  __auto_type _ta84 = (sr).struct_fields;
  rem = _ta78;
  ts = _ta79;
  pos = _ta80;
  seen = _ta81;
  pre = _ta82;
  post = _ta83;
  sf = _ta84;
  goto _tco;
    _if85 = (GenTypesRes){0};
  }
    _if86 = _if85;
  }
    _if96 = _if86;
  } else {
  uint64_t _sa87 = (uint64_t)(rem);
  uint64_t _sb88 = (uint64_t)(1ULL);
  __auto_type _ta89 = ((_sa87 < _sb88) ? (uint64_t)0 : (uint64_t)(_sa87 - _sb88));
  __auto_type _ta90 = ts;
  __auto_type _ta91 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta92 = seen;
  __auto_type _ta93 = pre;
  __auto_type _ta94 = post;
  __auto_type _ta95 = sf;
  rem = _ta89;
  ts = _ta90;
  pos = _ta91;
  seen = _ta92;
  pre = _ta93;
  post = _ta94;
  sf = _ta95;
  goto _tco;
    _if96 = (GenTypesRes){0};
  }
    _if97 = _if96;
  }
    _if98 = _if97;
  }
  return _if98;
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
  SymTables _if121 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if121 = syms;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SymTables _if120 = {0};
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
    _if120 = (SymTables){0};
  } else {
  SymTables _if119 = {0};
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
    _if119 = (SymTables){0};
  } else {
  SymTables _if118 = {0};
  if (dirt_str_eq(kw, "const")) {
  __auto_type cname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  SymTables _if33 = {0};
  if ((fn_u__is_screaming_snake(cname) == false)) {
  SymTables _st23 = {0};
  _st23.eff_ret = (syms).eff_ret;
  _st23.eff_methods = (syms).eff_methods;
  _st23.layer_eff = (syms).layer_eff;
  _st23.layer_extern = (syms).layer_extern;
  _st23.fn_ret = (syms).fn_ret;
  _st23.fn_needs = (syms).fn_needs;
  _st23.fn_export = (syms).fn_export;
  _st23.struct_fields = (syms).struct_fields;
  _st23.enum_set = (syms).enum_set;
  _st23.c_types = (syms).c_types;
  _st23.c_effs = (syms).c_effs;
  _st23.c_fwd = (syms).c_fwd;
  _st23.wasm_fwd = (syms).wasm_fwd;
  _st23.smt_sorts = (syms).smt_sorts;
  _st23.smt_ctors = (syms).smt_ctors;
  _st23.main_ret = (syms).main_ret;
  _st23.err = fn_u__fmt_diag("NamingViolation", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat("const '", cname), "' must be SCREAMING_SNAKE_CASE"), "");
    _if33 = _st23;
  } else {
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  __auto_type p_semi = fn_u__find_tok_kind(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, (tr).pos, dirt_array_len((ts).kinds), 13ULL);
  uint64_t _if24 = {0};
  if ((p_semi == 0ULL)) {
    _if24 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  } else {
    _if24 = ((uint64_t)((uint64_t)(p_semi) + (uint64_t)(1ULL)));
  }
  __auto_type next_pos = _if24;
  SymTables _st25 = {0};
  _st25.eff_ret = (syms).eff_ret;
  _st25.eff_methods = (syms).eff_methods;
  _st25.layer_eff = (syms).layer_eff;
  _st25.layer_extern = (syms).layer_extern;
  _st25.fn_ret = (syms).fn_ret;
  _st25.fn_needs = (syms).fn_needs;
  _st25.fn_export = (syms).fn_export;
  _st25.struct_fields = dirt_map_insert((syms).struct_fields, dirt_str_concat("$const:", cname), (uint64_t)(uintptr_t)((tr).bty));
  _st25.enum_set = (syms).enum_set;
  _st25.c_types = (syms).c_types;
  _st25.c_effs = (syms).c_effs;
  _st25.c_fwd = (syms).c_fwd;
  _st25.wasm_fwd = (syms).wasm_fwd;
  _st25.smt_sorts = (syms).smt_sorts;
  _st25.smt_ctors = (syms).smt_ctors;
  _st25.main_ret = (syms).main_ret;
  _st25.err = "";
  __auto_type nsyms = _st25;
  uint64_t _sa26 = (uint64_t)(rem);
  uint64_t _sb27 = (uint64_t)(1ULL);
  __auto_type _ta28 = ((_sa26 < _sb27) ? (uint64_t)0 : (uint64_t)(_sa26 - _sb27));
  __auto_type _ta29 = ts;
  __auto_type _ta30 = next_pos;
  __auto_type _ta31 = nsyms;
  __auto_type _ta32 = 0ULL;
  rem = _ta28;
  ts = _ta29;
  pos = _ta30;
  syms = _ta31;
  pending_exp = _ta32;
  goto _tco;
    _if33 = (SymTables){0};
  }
    _if118 = _if33;
  } else {
  SymTables _if117 = {0};
  if (dirt_str_eq(kw, "error")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type has_root = (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL);
  const char* _if34 = {0};
  if (has_root) {
    _if34 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  } else {
    _if34 = "Root";
  }
  __auto_type root_name = _if34;
  SymTables _if47 = {0};
  if ((fn_u__is_upper(dirt_str_byte_at(ename, 0ULL)) == false)) {
  SymTables _st35 = {0};
  _st35.eff_ret = (syms).eff_ret;
  _st35.eff_methods = (syms).eff_methods;
  _st35.layer_eff = (syms).layer_eff;
  _st35.layer_extern = (syms).layer_extern;
  _st35.fn_ret = (syms).fn_ret;
  _st35.fn_needs = (syms).fn_needs;
  _st35.fn_export = (syms).fn_export;
  _st35.struct_fields = (syms).struct_fields;
  _st35.enum_set = (syms).enum_set;
  _st35.c_types = (syms).c_types;
  _st35.c_effs = (syms).c_effs;
  _st35.c_fwd = (syms).c_fwd;
  _st35.wasm_fwd = (syms).wasm_fwd;
  _st35.smt_sorts = (syms).smt_sorts;
  _st35.smt_ctors = (syms).smt_ctors;
  _st35.main_ret = (syms).main_ret;
  _st35.err = fn_u__fmt_diag("NamingViolation", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat("error '", ename), "' must be PascalCase"), "");
    _if47 = _st35;
  } else {
  SymTables _if46 = {0};
  if ((fn_u__is_valid_error_root(root_name) == false)) {
  SymTables _st36 = {0};
  _st36.eff_ret = (syms).eff_ret;
  _st36.eff_methods = (syms).eff_methods;
  _st36.layer_eff = (syms).layer_eff;
  _st36.layer_extern = (syms).layer_extern;
  _st36.fn_ret = (syms).fn_ret;
  _st36.fn_needs = (syms).fn_needs;
  _st36.fn_export = (syms).fn_export;
  _st36.struct_fields = (syms).struct_fields;
  _st36.enum_set = (syms).enum_set;
  _st36.c_types = (syms).c_types;
  _st36.c_effs = (syms).c_effs;
  _st36.c_fwd = (syms).c_fwd;
  _st36.wasm_fwd = (syms).wasm_fwd;
  _st36.smt_sorts = (syms).smt_sorts;
  _st36.smt_ctors = (syms).smt_ctors;
  _st36.main_ret = (syms).main_ret;
  _st36.err = fn_u__fmt_diag("UnknownErrorRoot", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), dirt_str_concat(dirt_str_concat("unknown error root '", root_name), "'"), "use NotFound|Conflict|InvalidInput|IoFailed|Timeout|...");
    _if46 = _st36;
  } else {
  uint64_t _if37 = {0};
  if (has_root) {
    _if37 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if37 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_brace = _if37;
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(p_brace) + (uint64_t)(1ULL))), ename, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n  uint32_t _trace_node;\n", (sr).c_types), "} "), ename), ";\n\n");
  SymTables _st38 = {0};
  _st38.eff_ret = (syms).eff_ret;
  _st38.eff_methods = (syms).eff_methods;
  _st38.layer_eff = (syms).layer_eff;
  _st38.layer_extern = (syms).layer_extern;
  _st38.fn_ret = (syms).fn_ret;
  _st38.fn_needs = (syms).fn_needs;
  _st38.fn_export = (syms).fn_export;
  _st38.struct_fields = dirt_map_insert((sr).struct_fields, dirt_str_concat("$err_root:", ename), (uint64_t)(uintptr_t)(root_name));
  _st38.enum_set = (syms).enum_set;
  _st38.c_types = dirt_str_concat((syms).c_types, td);
  _st38.c_effs = (syms).c_effs;
  _st38.c_fwd = (syms).c_fwd;
  _st38.wasm_fwd = (syms).wasm_fwd;
  _st38.smt_sorts = (syms).smt_sorts;
  _st38.smt_ctors = (syms).smt_ctors;
  _st38.main_ret = (syms).main_ret;
  _st38.err = "";
  __auto_type nsyms = _st38;
  uint64_t _sa39 = (uint64_t)(rem);
  uint64_t _sb40 = (uint64_t)(1ULL);
  __auto_type _ta41 = ((_sa39 < _sb40) ? (uint64_t)0 : (uint64_t)(_sa39 - _sb40));
  __auto_type _ta42 = ts;
  __auto_type _ta43 = next_pos;
  __auto_type _ta44 = nsyms;
  __auto_type _ta45 = 0ULL;
  rem = _ta41;
  ts = _ta42;
  pos = _ta43;
  syms = _ta44;
  pending_exp = _ta45;
  goto _tco;
    _if46 = (SymTables){0};
  }
    _if47 = _if46;
  }
    _if117 = _if47;
  } else {
  SymTables _if116 = {0};
  if (dirt_str_eq(kw, "struct")) {
  __auto_type sname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  SymTables _if68 = {0};
  if ((fn_u__is_upper(dirt_str_byte_at(sname, 0ULL)) == false)) {
  SymTables _st48 = {0};
  _st48.eff_ret = (syms).eff_ret;
  _st48.eff_methods = (syms).eff_methods;
  _st48.layer_eff = (syms).layer_eff;
  _st48.layer_extern = (syms).layer_extern;
  _st48.fn_ret = (syms).fn_ret;
  _st48.fn_needs = (syms).fn_needs;
  _st48.fn_export = (syms).fn_export;
  _st48.struct_fields = (syms).struct_fields;
  _st48.enum_set = (syms).enum_set;
  _st48.c_types = (syms).c_types;
  _st48.c_effs = (syms).c_effs;
  _st48.c_fwd = (syms).c_fwd;
  _st48.wasm_fwd = (syms).wasm_fwd;
  _st48.smt_sorts = (syms).smt_sorts;
  _st48.smt_ctors = (syms).smt_ctors;
  _st48.main_ret = (syms).main_ret;
  _st48.err = fn_u__fmt_diag("NamingViolation", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat("struct '", sname), "' must be PascalCase"), "");
    _if68 = _st48;
  } else {
  SymTables _if67 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
  __auto_type ar = fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<");
  uint64_t _sa49 = (uint64_t)(dirt_str_len((ar).expr));
  uint64_t _sb50 = (uint64_t)(1ULL);
  __auto_type tparams = dirt_str_slice((ar).expr, 1ULL, ((_sa49 < _sb50) ? (uint64_t)0 : (uint64_t)(_sa49 - _sb50)));
  __auto_type b_start = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, b_start, 1ULL);
  __auto_type nsf = dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$gstruct_pos:", sname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(b_start)))), dirt_str_concat("$gstruct_tparams:", sname), (uint64_t)(uintptr_t)(tparams));
  dirt_rc_retain(nsf);
  SymTables _st51 = {0};
  _st51.eff_ret = (syms).eff_ret;
  _st51.eff_methods = (syms).eff_methods;
  _st51.layer_eff = (syms).layer_eff;
  _st51.layer_extern = (syms).layer_extern;
  _st51.fn_ret = (syms).fn_ret;
  _st51.fn_needs = (syms).fn_needs;
  _st51.fn_export = (syms).fn_export;
  _st51.struct_fields = nsf;
  _st51.enum_set = (syms).enum_set;
  _st51.c_types = (syms).c_types;
  _st51.c_effs = (syms).c_effs;
  _st51.c_fwd = (syms).c_fwd;
  _st51.wasm_fwd = (syms).wasm_fwd;
  _st51.smt_sorts = (syms).smt_sorts;
  _st51.smt_ctors = (syms).smt_ctors;
  _st51.main_ret = (syms).main_ret;
  _st51.err = "";
  __auto_type nsyms = _st51;
  uint64_t _sa52 = (uint64_t)(rem);
  uint64_t _sb53 = (uint64_t)(1ULL);
  __auto_type _ta54 = ((_sa52 < _sb53) ? (uint64_t)0 : (uint64_t)(_sa52 - _sb53));
  __auto_type _ta55 = ts;
  __auto_type _ta56 = next_pos;
  __auto_type _ta57 = nsyms;
  __auto_type _ta58 = 0ULL;
  rem = _ta54;
  ts = _ta55;
  pos = _ta56;
  syms = _ta57;
  pending_exp = _ta58;
  goto _tco;
    _if67 = (SymTables){0};
  } else {
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), sname, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n", (sr).c_types), "} "), sname), ";\n\n");
  SymTables _st59 = {0};
  _st59.eff_ret = (syms).eff_ret;
  _st59.eff_methods = (syms).eff_methods;
  _st59.layer_eff = (syms).layer_eff;
  _st59.layer_extern = (syms).layer_extern;
  _st59.fn_ret = (syms).fn_ret;
  _st59.fn_needs = (syms).fn_needs;
  _st59.fn_export = (syms).fn_export;
  _st59.struct_fields = (sr).struct_fields;
  _st59.enum_set = (syms).enum_set;
  _st59.c_types = dirt_str_concat((syms).c_types, td);
  _st59.c_effs = (syms).c_effs;
  _st59.c_fwd = (syms).c_fwd;
  _st59.wasm_fwd = (syms).wasm_fwd;
  _st59.smt_sorts = (syms).smt_sorts;
  _st59.smt_ctors = (syms).smt_ctors;
  _st59.main_ret = (syms).main_ret;
  _st59.err = "";
  __auto_type nsyms = _st59;
  uint64_t _sa60 = (uint64_t)(rem);
  uint64_t _sb61 = (uint64_t)(1ULL);
  __auto_type _ta62 = ((_sa60 < _sb61) ? (uint64_t)0 : (uint64_t)(_sa60 - _sb61));
  __auto_type _ta63 = ts;
  __auto_type _ta64 = next_pos;
  __auto_type _ta65 = nsyms;
  __auto_type _ta66 = 0ULL;
  rem = _ta62;
  ts = _ta63;
  pos = _ta64;
  syms = _ta65;
  pending_exp = _ta66;
  goto _tco;
    _if67 = (SymTables){0};
  }
    _if68 = _if67;
  }
    _if116 = _if68;
  } else {
  SymTables _if115 = {0};
  if (dirt_str_eq(kw, "effect")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type res = fn_u__collect_effect_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, syms, "");
  __auto_type next_pos = fn_u__str_to_u64((res).c_fwd);
  SymTables _st69 = {0};
  _st69.eff_ret = (res).eff_ret;
  _st69.eff_methods = (res).eff_methods;
  _st69.layer_eff = (res).layer_eff;
  _st69.layer_extern = (res).layer_extern;
  _st69.fn_ret = (res).fn_ret;
  _st69.fn_needs = (res).fn_needs;
  _st69.fn_export = (res).fn_export;
  _st69.struct_fields = (res).struct_fields;
  _st69.enum_set = (res).enum_set;
  _st69.c_types = (res).c_types;
  _st69.c_effs = (res).c_effs;
  _st69.c_fwd = (syms).c_fwd;
  _st69.wasm_fwd = (syms).wasm_fwd;
  _st69.smt_sorts = (res).smt_sorts;
  _st69.smt_ctors = (res).smt_ctors;
  _st69.main_ret = (res).main_ret;
  _st69.err = "";
  __auto_type nsyms = _st69;
  uint64_t _sa70 = (uint64_t)(rem);
  uint64_t _sb71 = (uint64_t)(1ULL);
  __auto_type _ta72 = ((_sa70 < _sb71) ? (uint64_t)0 : (uint64_t)(_sa70 - _sb71));
  __auto_type _ta73 = ts;
  __auto_type _ta74 = next_pos;
  __auto_type _ta75 = nsyms;
  __auto_type _ta76 = 0ULL;
  rem = _ta72;
  ts = _ta73;
  pos = _ta74;
  syms = _ta75;
  pending_exp = _ta76;
  goto _tco;
    _if115 = (SymTables){0};
  } else {
  SymTables _if114 = {0};
  if ((dirt_str_eq(kw, "extern") || dirt_str_eq(kw, "layer"))) {
  uint64_t _if77 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if77 = 1ULL;
  } else {
    _if77 = 0ULL;
  }
  __auto_type is_ext = _if77;
  uint64_t _if78 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if78 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if78 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p0 = _if78;
  __auto_type lname = dirt_array_get_str((ts).texts, p0);
  __auto_type eff = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(2ULL))));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(4ULL))), 1ULL);
  SymTables _st79 = {0};
  _st79.eff_ret = (syms).eff_ret;
  _st79.eff_methods = (syms).eff_methods;
  _st79.layer_eff = dirt_map_insert((syms).layer_eff, lname, (uint64_t)(uintptr_t)(eff));
  _st79.layer_extern = dirt_map_insert((syms).layer_extern, lname, (uint64_t)(uintptr_t)(is_ext));
  _st79.fn_ret = (syms).fn_ret;
  _st79.fn_needs = (syms).fn_needs;
  _st79.fn_export = (syms).fn_export;
  _st79.struct_fields = (syms).struct_fields;
  _st79.enum_set = (syms).enum_set;
  _st79.c_types = (syms).c_types;
  _st79.c_effs = (syms).c_effs;
  _st79.c_fwd = (syms).c_fwd;
  _st79.wasm_fwd = (syms).wasm_fwd;
  _st79.smt_sorts = (syms).smt_sorts;
  _st79.smt_ctors = (syms).smt_ctors;
  _st79.main_ret = (syms).main_ret;
  _st79.err = "";
  __auto_type nsyms = _st79;
  uint64_t _sa80 = (uint64_t)(rem);
  uint64_t _sb81 = (uint64_t)(1ULL);
  __auto_type _ta82 = ((_sa80 < _sb81) ? (uint64_t)0 : (uint64_t)(_sa80 - _sb81));
  __auto_type _ta83 = ts;
  __auto_type _ta84 = next_pos;
  __auto_type _ta85 = nsyms;
  __auto_type _ta86 = 0ULL;
  rem = _ta82;
  ts = _ta83;
  pos = _ta84;
  syms = _ta85;
  pending_exp = _ta86;
  goto _tco;
    _if114 = (SymTables){0};
  } else {
  SymTables _if113 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  SymTables _if96 = {0};
  if ((dirt_str_eq(kw, "law") && dirt_str_eq((pr).c_params, ""))) {
  SymTables _st87 = {0};
  _st87.eff_ret = (syms).eff_ret;
  _st87.eff_methods = (syms).eff_methods;
  _st87.layer_eff = (syms).layer_eff;
  _st87.layer_extern = (syms).layer_extern;
  _st87.fn_ret = (syms).fn_ret;
  _st87.fn_needs = (syms).fn_needs;
  _st87.fn_export = (syms).fn_export;
  _st87.struct_fields = (syms).struct_fields;
  _st87.enum_set = (syms).enum_set;
  _st87.c_types = (syms).c_types;
  _st87.c_effs = (syms).c_effs;
  _st87.c_fwd = (syms).c_fwd;
  _st87.wasm_fwd = (syms).wasm_fwd;
  _st87.smt_sorts = (syms).smt_sorts;
  _st87.smt_ctors = (syms).smt_ctors;
  _st87.main_ret = (syms).main_ret;
  _st87.err = fn_u__fmt_diag("ClosedLaw", ts, pos, "law must quantify at least one parameter", "add (x: T)");
    _if96 = _st87;
  } else {
  uint64_t _if88 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if88 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if88 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if88;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa89 = (uint64_t)(rem);
  uint64_t _sb90 = (uint64_t)(1ULL);
  __auto_type _ta91 = ((_sa89 < _sb90) ? (uint64_t)0 : (uint64_t)(_sa89 - _sb90));
  __auto_type _ta92 = ts;
  __auto_type _ta93 = next_pos;
  __auto_type _ta94 = syms;
  __auto_type _ta95 = 0ULL;
  rem = _ta91;
  ts = _ta92;
  pos = _ta93;
  syms = _ta94;
  pending_exp = _ta95;
  goto _tco;
    _if96 = (SymTables){0};
  }
    _if113 = _if96;
  } else {
  SymTables _if112 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if98 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if98 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st97 = {0};
  _st97.pos = (tr).pos;
  _st97.stmts = "";
  _st97.expr = "";
  _st97.ty = "";
  _st97.counter = 0ULL;
  _st97.err = "";
    _if98 = _st97;
  }
  __auto_type nr = _if98;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), 1ULL);
  const char* _if99 = {0};
  if ((pending_exp == 1ULL)) {
    _if99 = "DIRT_EXPORT ";
  } else {
    _if99 = "static ";
  }
  __auto_type vis = _if99;
  const char* _if100 = {0};
  if ((pending_exp == 1ULL)) {
    _if100 = fname;
  } else {
    _if100 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if100;
  __auto_type fwd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ");\n");
  const char* _if101 = {0};
  if ((dirt_str_eq((nr).expr, "") && fn_u__is_copy_type((tr).bty))) {
    _if101 = dirt_str_concat((syms).wasm_fwd, fwd);
  } else {
    _if101 = (syms).wasm_fwd;
  }
  __auto_type wfwd = _if101;
  const char* _if102 = {0};
  if (dirt_str_eq(fname, "main")) {
    _if102 = (tr).bty;
  } else {
    _if102 = (syms).main_ret;
  }
  __auto_type mret = _if102;
  SymTables _st103 = {0};
  _st103.eff_ret = (syms).eff_ret;
  _st103.eff_methods = (syms).eff_methods;
  _st103.layer_eff = (syms).layer_eff;
  _st103.layer_extern = (syms).layer_extern;
  _st103.fn_ret = dirt_map_insert((syms).fn_ret, fname, (uint64_t)(uintptr_t)((tr).bty));
  _st103.fn_needs = dirt_map_insert((syms).fn_needs, fname, (uint64_t)(uintptr_t)((nr).expr));
  _st103.fn_export = dirt_map_insert((syms).fn_export, fname, (uint64_t)(uintptr_t)(pending_exp));
  _st103.struct_fields = (syms).struct_fields;
  _st103.enum_set = (syms).enum_set;
  _st103.c_types = (syms).c_types;
  _st103.c_effs = (syms).c_effs;
  _st103.c_fwd = dirt_str_concat((syms).c_fwd, fwd);
  _st103.wasm_fwd = wfwd;
  _st103.smt_sorts = (syms).smt_sorts;
  _st103.smt_ctors = (syms).smt_ctors;
  _st103.main_ret = mret;
  _st103.err = "";
  __auto_type nsyms = _st103;
  uint64_t _sa104 = (uint64_t)(rem);
  uint64_t _sb105 = (uint64_t)(1ULL);
  __auto_type _ta106 = ((_sa104 < _sb105) ? (uint64_t)0 : (uint64_t)(_sa104 - _sb105));
  __auto_type _ta107 = ts;
  __auto_type _ta108 = next_pos;
  __auto_type _ta109 = nsyms;
  __auto_type _ta110 = 0ULL;
  rem = _ta106;
  ts = _ta107;
  pos = _ta108;
  syms = _ta109;
  pending_exp = _ta110;
  goto _tco;
    _if112 = (SymTables){0};
  } else {
  SymTables _st111 = {0};
  _st111.eff_ret = (syms).eff_ret;
  _st111.eff_methods = (syms).eff_methods;
  _st111.layer_eff = (syms).layer_eff;
  _st111.layer_extern = (syms).layer_extern;
  _st111.fn_ret = (syms).fn_ret;
  _st111.fn_needs = (syms).fn_needs;
  _st111.fn_export = (syms).fn_export;
  _st111.struct_fields = (syms).struct_fields;
  _st111.enum_set = (syms).enum_set;
  _st111.c_types = (syms).c_types;
  _st111.c_effs = (syms).c_effs;
  _st111.c_fwd = (syms).c_fwd;
  _st111.wasm_fwd = (syms).wasm_fwd;
  _st111.smt_sorts = (syms).smt_sorts;
  _st111.smt_ctors = (syms).smt_ctors;
  _st111.main_ret = (syms).main_ret;
  _st111.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected top-level declaration", "expected fn, struct, enum, effect, layer, law, or proof");
    _if112 = _st111;
  }
    _if113 = _if112;
  }
    _if114 = _if113;
  }
    _if115 = _if114;
  }
    _if116 = _if115;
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
  return _if121;
}

static const char* fn_u__host_fn_for(const char* lname, const char* mname) {
  const char* _if14 = {0};
  if ((dirt_str_eq(lname, "RealFs") && dirt_str_eq(mname, "read_file"))) {
    _if14 = "dirt_host_fs_read";
  } else {
  const char* _if13 = {0};
  if ((dirt_str_eq(lname, "RealFs") && dirt_str_eq(mname, "write_file"))) {
    _if13 = "dirt_host_fs_write";
  } else {
  const char* _if12 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_c"))) {
    _if12 = "dirt_host_compile_c";
  } else {
  const char* _if11 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_wasm"))) {
    _if11 = "dirt_host_compile_wasm";
  } else {
  const char* _if10 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_z3"))) {
    _if10 = "dirt_host_run_z3";
  } else {
  const char* _if9 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_bin_out"))) {
    _if9 = "dirt_host_run_bin_out";
  } else {
  const char* _if8 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_bin_stdin"))) {
    _if8 = "dirt_host_run_bin_stdin";
  } else {
  const char* _if7 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "git_mirror"))) {
    _if7 = "dirt_host_git_mirror";
  } else {
  const char* _if6 = {0};
  if ((dirt_str_eq(lname, "RealSqlite") && dirt_str_eq(mname, "exec"))) {
    _if6 = "dirt_host_sqlite_exec";
  } else {
  const char* _if5 = {0};
  if ((dirt_str_eq(lname, "RealArgs") && dirt_str_eq(mname, "arg"))) {
    _if5 = "dirt_host_arg";
  } else {
  const char* _if4 = {0};
  if ((dirt_str_eq(lname, "RealArgs") && dirt_str_eq(mname, "arg_count"))) {
    _if4 = "dirt_host_arg_count";
  } else {
  const char* _if3 = {0};
  if ((dirt_str_eq(lname, "RealIo") && dirt_str_eq(mname, "println"))) {
    _if3 = "dirt_host_println";
  } else {
  const char* _if2 = {0};
  if ((dirt_str_eq(lname, "RealIo") && dirt_str_eq(mname, "read_line"))) {
    _if2 = "dirt_host_read_line";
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
    _if12 = _if11;
  }
    _if13 = _if12;
  }
    _if14 = _if13;
  }
  return _if14;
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
  ExprRes _if313 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "";
  _st1.ty = "";
  _st1.counter = counter;
  _st1.err = "SkipSmt";
    _if313 = _st1;
  } else {
  ExprRes _if312 = {0};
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
    _if312 = _if23;
  } else {
  ExprRes _if311 = {0};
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
    _if311 = _if38;
  } else {
  ExprRes _if310 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if61 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa39 = (uint64_t)(fuel);
  uint64_t _sb40 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_smt_expr(((_sa39 < _sb40) ? (uint64_t)0 : (uint64_t)(_sa39 - _sb40)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if59 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if59 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa41 = (uint64_t)(fuel);
  uint64_t _sb42 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_smt_expr(((_sa41 < _sb42) ? (uint64_t)0 : (uint64_t)(_sa41 - _sb42)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if58 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if58 = rr2;
  } else {
  ExprRes _if57 = {0};
  if (((((k == 18ULL) || (k == 19ULL))) && ((dirt_str_eq(lhs_ty, "F64") || dirt_str_eq((rr2).ty, "F64"))))) {
  ExprRes _st43 = {0};
  _st43.pos = pos;
  _st43.stmts = "";
  _st43.expr = "";
  _st43.ty = "";
  _st43.counter = (rr2).counter;
  _st43.err = fn_u__fmt_diag("FloatEqInLaw", ts, pos, "F64 excluded from propositional == in laws", "use F64.eq_bits");
    _if57 = _st43;
  } else {
  __auto_type comb = fn_u__emit_binop_smt(k, lhs_expr, (rr2).expr);
  const char* _if44 = {0};
  if ((k == 24ULL)) {
    _if44 = "U64";
  } else {
    _if44 = "Bool";
  }
  __auto_type rty = _if44;
  uint64_t _sa45 = (uint64_t)(fuel);
  uint64_t _sb46 = (uint64_t)(1ULL);
  __auto_type _ta47 = ((_sa45 < _sb46) ? (uint64_t)0 : (uint64_t)(_sa45 - _sb46));
  __auto_type _ta48 = 10ULL;
  __auto_type _ta49 = ts;
  __auto_type _ta50 = (rr2).pos;
  __auto_type _ta51 = syms;
  __auto_type _ta52 = vtypes;
  __auto_type _ta53 = (rr2).counter;
  __auto_type _ta54 = comb;
  __auto_type _ta55 = rty;
  __auto_type _ta56 = aux_s;
  fuel = _ta47;
  mode = _ta48;
  ts = _ta49;
  pos = _ta50;
  syms = _ta51;
  vtypes = _ta52;
  counter = _ta53;
  lhs_expr = _ta54;
  lhs_ty = _ta55;
  aux_s = _ta56;
  goto _tco;
    _if57 = (ExprRes){0};
  }
    _if58 = _if57;
  }
    _if59 = _if58;
  }
    _if61 = _if59;
  } else {
  ExprRes _st60 = {0};
  _st60.pos = pos;
  _st60.stmts = "";
  _st60.expr = lhs_expr;
  _st60.ty = lhs_ty;
  _st60.counter = counter;
  _st60.err = "";
    _if61 = _st60;
  }
    _if310 = _if61;
  } else {
  ExprRes _if309 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa62 = (uint64_t)(fuel);
  uint64_t _sb63 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_smt_expr(((_sa62 < _sb63) ? (uint64_t)0 : (uint64_t)(_sa62 - _sb63)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if76 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if76 = pr;
  } else {
  uint64_t _sa64 = (uint64_t)(fuel);
  uint64_t _sb65 = (uint64_t)(1ULL);
  __auto_type _ta66 = ((_sa64 < _sb65) ? (uint64_t)0 : (uint64_t)(_sa64 - _sb65));
  __auto_type _ta67 = 11ULL;
  __auto_type _ta68 = ts;
  __auto_type _ta69 = (pr).pos;
  __auto_type _ta70 = syms;
  __auto_type _ta71 = vtypes;
  __auto_type _ta72 = (pr).counter;
  __auto_type _ta73 = (pr).expr;
  __auto_type _ta74 = (pr).ty;
  __auto_type _ta75 = "";
  fuel = _ta66;
  mode = _ta67;
  ts = _ta68;
  pos = _ta69;
  syms = _ta70;
  vtypes = _ta71;
  counter = _ta72;
  lhs_expr = _ta73;
  lhs_ty = _ta74;
  aux_s = _ta75;
  goto _tco;
    _if76 = (ExprRes){0};
  }
    _if309 = _if76;
  } else {
  ExprRes _if308 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if168 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if166 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  uint64_t _sa77 = (uint64_t)(fuel);
  uint64_t _sb78 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa77 < _sb78) ? (uint64_t)0 : (uint64_t)(_sa77 - _sb78)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if164 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if164 = ar;
  } else {
  ExprRes _if163 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) != 5ULL)) {
  ExprRes _st79 = {0};
  _st79.pos = (ar).pos;
  _st79.stmts = "";
  _st79.expr = "";
  _st79.ty = "";
  _st79.counter = (ar).counter;
  _st79.err = "SkipSmt";
    _if163 = _st79;
  } else {
  const char* _if81 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if81 = "256";
  } else {
  const char* _if80 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if80 = "4294967296";
  } else {
    _if80 = "18446744073709551616";
  }
    _if81 = _if80;
  }
  __auto_type modulus = _if81;
  const char* _if83 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if83 = "255";
  } else {
  const char* _if82 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if82 = "4294967295";
  } else {
    _if82 = "18446744073709551615";
  }
    _if83 = _if82;
  }
  __auto_type maxv = _if83;
  ExprRes _if162 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ ", lhs_expr), " "), (ar).expr), ") "), modulus), ")");
  uint64_t _sa84 = (uint64_t)(fuel);
  uint64_t _sb85 = (uint64_t)(1ULL);
  __auto_type _ta86 = ((_sa84 < _sb85) ? (uint64_t)0 : (uint64_t)(_sa84 - _sb85));
  __auto_type _ta87 = 11ULL;
  __auto_type _ta88 = ts;
  __auto_type _ta89 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta90 = syms;
  __auto_type _ta91 = vtypes;
  __auto_type _ta92 = (ar).counter;
  __auto_type _ta93 = e;
  __auto_type _ta94 = lhs_ty;
  __auto_type _ta95 = "";
  fuel = _ta86;
  mode = _ta87;
  ts = _ta88;
  pos = _ta89;
  syms = _ta90;
  vtypes = _ta91;
  counter = _ta92;
  lhs_expr = _ta93;
  lhs_ty = _ta94;
  aux_s = _ta95;
  goto _tco;
    _if162 = (ExprRes){0};
  } else {
  ExprRes _if161 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ (- ", lhs_expr), " "), (ar).expr), ") "), modulus), ") "), modulus), ")");
  uint64_t _sa96 = (uint64_t)(fuel);
  uint64_t _sb97 = (uint64_t)(1ULL);
  __auto_type _ta98 = ((_sa96 < _sb97) ? (uint64_t)0 : (uint64_t)(_sa96 - _sb97));
  __auto_type _ta99 = 11ULL;
  __auto_type _ta100 = ts;
  __auto_type _ta101 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta102 = syms;
  __auto_type _ta103 = vtypes;
  __auto_type _ta104 = (ar).counter;
  __auto_type _ta105 = e;
  __auto_type _ta106 = lhs_ty;
  __auto_type _ta107 = "";
  fuel = _ta98;
  mode = _ta99;
  ts = _ta100;
  pos = _ta101;
  syms = _ta102;
  vtypes = _ta103;
  counter = _ta104;
  lhs_expr = _ta105;
  lhs_ty = _ta106;
  aux_s = _ta107;
  goto _tco;
    _if161 = (ExprRes){0};
  } else {
  ExprRes _if160 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (> (+ ", lhs_expr), " "), (ar).expr), ") "), maxv), ") "), maxv), " (+ "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa108 = (uint64_t)(fuel);
  uint64_t _sb109 = (uint64_t)(1ULL);
  __auto_type _ta110 = ((_sa108 < _sb109) ? (uint64_t)0 : (uint64_t)(_sa108 - _sb109));
  __auto_type _ta111 = 11ULL;
  __auto_type _ta112 = ts;
  __auto_type _ta113 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta114 = syms;
  __auto_type _ta115 = vtypes;
  __auto_type _ta116 = (ar).counter;
  __auto_type _ta117 = e;
  __auto_type _ta118 = lhs_ty;
  __auto_type _ta119 = "";
  fuel = _ta110;
  mode = _ta111;
  ts = _ta112;
  pos = _ta113;
  syms = _ta114;
  vtypes = _ta115;
  counter = _ta116;
  lhs_expr = _ta117;
  lhs_ty = _ta118;
  aux_s = _ta119;
  goto _tco;
    _if160 = (ExprRes){0};
  } else {
  ExprRes _if159 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (< (- ", lhs_expr), " "), (ar).expr), ") 0) 0 (- "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa120 = (uint64_t)(fuel);
  uint64_t _sb121 = (uint64_t)(1ULL);
  __auto_type _ta122 = ((_sa120 < _sb121) ? (uint64_t)0 : (uint64_t)(_sa120 - _sb121));
  __auto_type _ta123 = 11ULL;
  __auto_type _ta124 = ts;
  __auto_type _ta125 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta126 = syms;
  __auto_type _ta127 = vtypes;
  __auto_type _ta128 = (ar).counter;
  __auto_type _ta129 = e;
  __auto_type _ta130 = lhs_ty;
  __auto_type _ta131 = "";
  fuel = _ta122;
  mode = _ta123;
  ts = _ta124;
  pos = _ta125;
  syms = _ta126;
  vtypes = _ta127;
  counter = _ta128;
  lhs_expr = _ta129;
  lhs_ty = _ta130;
  aux_s = _ta131;
  goto _tco;
    _if159 = (ExprRes){0};
  } else {
  ExprRes _if158 = {0};
  if (dirt_str_eq(mname, "wrap_div")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (= ", (ar).expr), " 0) 0 (div "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa132 = (uint64_t)(fuel);
  uint64_t _sb133 = (uint64_t)(1ULL);
  __auto_type _ta134 = ((_sa132 < _sb133) ? (uint64_t)0 : (uint64_t)(_sa132 - _sb133));
  __auto_type _ta135 = 11ULL;
  __auto_type _ta136 = ts;
  __auto_type _ta137 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta138 = syms;
  __auto_type _ta139 = vtypes;
  __auto_type _ta140 = (ar).counter;
  __auto_type _ta141 = e;
  __auto_type _ta142 = lhs_ty;
  __auto_type _ta143 = "";
  fuel = _ta134;
  mode = _ta135;
  ts = _ta136;
  pos = _ta137;
  syms = _ta138;
  vtypes = _ta139;
  counter = _ta140;
  lhs_expr = _ta141;
  lhs_ty = _ta142;
  aux_s = _ta143;
  goto _tco;
    _if158 = (ExprRes){0};
  } else {
  ExprRes _if157 = {0};
  if (dirt_str_eq(mname, "wrap_rem")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (= ", (ar).expr), " 0) 0 (mod "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa144 = (uint64_t)(fuel);
  uint64_t _sb145 = (uint64_t)(1ULL);
  __auto_type _ta146 = ((_sa144 < _sb145) ? (uint64_t)0 : (uint64_t)(_sa144 - _sb145));
  __auto_type _ta147 = 11ULL;
  __auto_type _ta148 = ts;
  __auto_type _ta149 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta150 = syms;
  __auto_type _ta151 = vtypes;
  __auto_type _ta152 = (ar).counter;
  __auto_type _ta153 = e;
  __auto_type _ta154 = lhs_ty;
  __auto_type _ta155 = "";
  fuel = _ta146;
  mode = _ta147;
  ts = _ta148;
  pos = _ta149;
  syms = _ta150;
  vtypes = _ta151;
  counter = _ta152;
  lhs_expr = _ta153;
  lhs_ty = _ta154;
  aux_s = _ta155;
  goto _tco;
    _if157 = (ExprRes){0};
  } else {
  ExprRes _st156 = {0};
  _st156.pos = (ar).pos;
  _st156.stmts = "";
  _st156.expr = "";
  _st156.ty = "";
  _st156.counter = (ar).counter;
  _st156.err = "SkipSmt";
    _if157 = _st156;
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
    _if166 = _if164;
  } else {
  ExprRes _st165 = {0};
  _st165.pos = pos;
  _st165.stmts = "";
  _st165.expr = "";
  _st165.ty = "";
  _st165.counter = counter;
  _st165.err = "SkipSmt";
    _if166 = _st165;
  }
    _if168 = _if166;
  } else {
  ExprRes _st167 = {0};
  _st167.pos = pos;
  _st167.stmts = "";
  _st167.expr = lhs_expr;
  _st167.ty = lhs_ty;
  _st167.counter = counter;
  _st167.err = "";
    _if168 = _st167;
  }
    _if308 = _if168;
  } else {
  ExprRes _if307 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if187 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st169 = {0};
  _st169.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st169.stmts = "";
  _st169.expr = lhs_expr;
  _st169.ty = "";
  _st169.counter = counter;
  _st169.err = "";
    _if187 = _st169;
  } else {
  uint64_t _sa170 = (uint64_t)(fuel);
  uint64_t _sb171 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa170 < _sb171) ? (uint64_t)0 : (uint64_t)(_sa170 - _sb171)), 1ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if186 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if186 = ar;
  } else {
  const char* _if172 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if172 = "";
  } else {
    _if172 = " ";
  }
  __auto_type sep = _if172;
  uint64_t _if173 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if173 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if173 = (ar).pos;
  }
  __auto_type p1 = _if173;
  uint64_t _sa174 = (uint64_t)(fuel);
  uint64_t _sb175 = (uint64_t)(1ULL);
  __auto_type _ta176 = ((_sa174 < _sb175) ? (uint64_t)0 : (uint64_t)(_sa174 - _sb175));
  __auto_type _ta177 = 13ULL;
  __auto_type _ta178 = ts;
  __auto_type _ta179 = p1;
  __auto_type _ta180 = syms;
  __auto_type _ta181 = vtypes;
  __auto_type _ta182 = (ar).counter;
  __auto_type _ta183 = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  __auto_type _ta184 = "";
  __auto_type _ta185 = "";
  fuel = _ta176;
  mode = _ta177;
  ts = _ta178;
  pos = _ta179;
  syms = _ta180;
  vtypes = _ta181;
  counter = _ta182;
  lhs_expr = _ta183;
  lhs_ty = _ta184;
  aux_s = _ta185;
  goto _tco;
    _if186 = (ExprRes){0};
  }
    _if187 = _if186;
  }
    _if307 = _if187;
  } else {
  ExprRes _if306 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if215 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st188 = {0};
  _st188.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st188.stmts = "";
  _st188.expr = lhs_expr;
  _st188.ty = lhs_ty;
  _st188.counter = counter;
  _st188.err = "";
    _if215 = _st188;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  ExprRes _if214 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  uint64_t _sa189 = (uint64_t)(fuel);
  uint64_t _sb190 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa189 < _sb190) ? (uint64_t)0 : (uint64_t)(_sa189 - _sb190)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if194 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if194 = br;
  } else {
  uint64_t _if191 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if191 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if191 = (br).pos;
  }
  __auto_type p1 = _if191;
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  const char* _if192 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if192 = (br).ty;
  } else {
    _if192 = lhs_ty;
  }
  __auto_type rty = _if192;
  ExprRes _st193 = {0};
  _st193.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st193.stmts = "";
  _st193.expr = closed;
  _st193.ty = rty;
  _st193.counter = 0ULL;
  _st193.err = "";
    _if194 = _st193;
  }
    _if214 = _if194;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa195 = (uint64_t)(fuel);
  uint64_t _sb196 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa195 < _sb196) ? (uint64_t)0 : (uint64_t)(_sa195 - _sb196)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if213 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if213 = br;
  } else {
  uint64_t _if197 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if197 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if197 = (br).pos;
  }
  __auto_type p1 = _if197;
  const char* _if198 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if198 = (br).ty;
  } else {
    _if198 = lhs_ty;
  }
  __auto_type rty = _if198;
  ExprRes _if212 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 7ULL)) {
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  ExprRes _st199 = {0};
  _st199.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st199.stmts = "";
  _st199.expr = closed;
  _st199.ty = rty;
  _st199.counter = 0ULL;
  _st199.err = "";
    _if212 = _st199;
  } else {
  __auto_type cond = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(= ", aux_s), " dt__"), p_tok), "__"), vname), ")");
  __auto_type piece = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", cond), " "), (br).expr), " ");
  uint64_t _sa200 = (uint64_t)(fuel);
  uint64_t _sb201 = (uint64_t)(1ULL);
  __auto_type _ta202 = ((_sa200 < _sb201) ? (uint64_t)0 : (uint64_t)(_sa200 - _sb201));
  __auto_type _ta203 = 15ULL;
  __auto_type _ta204 = ts;
  __auto_type _ta205 = p1;
  __auto_type _ta206 = syms;
  __auto_type _ta207 = vtypes;
  __auto_type _ta208 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta209 = dirt_str_concat(lhs_expr, piece);
  __auto_type _ta210 = rty;
  __auto_type _ta211 = aux_s;
  fuel = _ta202;
  mode = _ta203;
  ts = _ta204;
  pos = _ta205;
  syms = _ta206;
  vtypes = _ta207;
  counter = _ta208;
  lhs_expr = _ta209;
  lhs_ty = _ta210;
  aux_s = _ta211;
  goto _tco;
    _if212 = (ExprRes){0};
  }
    _if213 = _if212;
  }
    _if214 = _if213;
  }
    _if215 = _if214;
  }
    _if306 = _if215;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if305 = {0};
  if ((k == 2ULL)) {
  ExprRes _st216 = {0};
  _st216.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st216.stmts = "";
  _st216.expr = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  _st216.ty = "U64";
  _st216.counter = counter;
  _st216.err = "";
    _if305 = _st216;
  } else {
  ExprRes _if304 = {0};
  if ((k == 34ULL)) {
  ExprRes _st217 = {0};
  _st217.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st217.stmts = "";
  _st217.expr = txt;
  _st217.ty = "F64";
  _st217.counter = counter;
  _st217.err = "";
    _if304 = _st217;
  } else {
  ExprRes _if303 = {0};
  if ((k == 29ULL)) {
  uint64_t _sa218 = (uint64_t)(fuel);
  uint64_t _sb219 = (uint64_t)(1ULL);
  __auto_type ur = fn_u__emit_smt_expr(((_sa218 < _sb219) ? (uint64_t)0 : (uint64_t)(_sa218 - _sb219)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if221 = {0};
  if ((!dirt_str_eq((ur).err, ""))) {
    _if221 = ur;
  } else {
  ExprRes _st220 = {0};
  _st220.pos = (ur).pos;
  _st220.stmts = "";
  _st220.expr = dirt_str_concat(dirt_str_concat("(not ", (ur).expr), ")");
  _st220.ty = "Bool";
  _st220.counter = (ur).counter;
  _st220.err = "";
    _if221 = _st220;
  }
    _if303 = _if221;
  } else {
  ExprRes _if302 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st222 = {0};
  _st222.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st222.stmts = "";
  _st222.expr = dirt_str_concat(dirt_str_concat("(- ", num), ")");
  _st222.ty = "I64";
  _st222.counter = counter;
  _st222.err = "";
    _if302 = _st222;
  } else {
  ExprRes _if301 = {0};
  if ((k == 4ULL)) {
  uint64_t _sa223 = (uint64_t)(fuel);
  uint64_t _sb224 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_smt_expr(((_sa223 < _sb224) ? (uint64_t)0 : (uint64_t)(_sa223 - _sb224)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if228 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if228 = ir;
  } else {
  ExprRes _if227 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st225 = {0};
  _st225.pos = (ir).pos;
  _st225.stmts = "";
  _st225.expr = "";
  _st225.ty = "";
  _st225.counter = (ir).counter;
  _st225.err = "SkipSmt";
    _if227 = _st225;
  } else {
  ExprRes _st226 = {0};
  _st226.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st226.stmts = "";
  _st226.expr = (ir).expr;
  _st226.ty = (ir).ty;
  _st226.counter = (ir).counter;
  _st226.err = "";
    _if227 = _st226;
  }
    _if228 = _if227;
  }
    _if301 = _if228;
  } else {
  ExprRes _if300 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa229 = (uint64_t)(fuel);
  uint64_t _sb230 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa229 < _sb230) ? (uint64_t)0 : (uint64_t)(_sa229 - _sb230)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if234 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if234 = br;
  } else {
  ExprRes _if233 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st231 = {0};
  _st231.pos = (br).pos;
  _st231.stmts = "";
  _st231.expr = "";
  _st231.ty = "";
  _st231.counter = (br).counter;
  _st231.err = "SkipSmt";
    _if233 = _st231;
  } else {
  ExprRes _st232 = {0};
  _st232.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st232.stmts = "";
  _st232.expr = (br).expr;
  _st232.ty = (br).ty;
  _st232.counter = (br).counter;
  _st232.err = "";
    _if233 = _st232;
  }
    _if234 = _if233;
  }
    _if300 = _if234;
  } else {
  ExprRes _if299 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st235 = {0};
  _st235.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st235.stmts = "";
  _st235.expr = txt;
  _st235.ty = "Bool";
  _st235.counter = counter;
  _st235.err = "";
    _if299 = _st235;
  } else {
  ExprRes _if298 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa236 = (uint64_t)(fuel);
  uint64_t _sb237 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_smt_expr(((_sa236 < _sb237) ? (uint64_t)0 : (uint64_t)(_sa236 - _sb237)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if249 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if249 = cr;
  } else {
  uint64_t _sa238 = (uint64_t)(fuel);
  uint64_t _sb239 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_smt_expr(((_sa238 < _sb239) ? (uint64_t)0 : (uint64_t)(_sa238 - _sb239)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vtypes, (cr).counter, "", "", "");
  ExprRes _if248 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if248 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if245 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa240 = (uint64_t)(fuel);
  uint64_t _sb241 = (uint64_t)(1ULL);
    _if245 = fn_u__emit_smt_expr(((_sa240 < _sb241) ? (uint64_t)0 : (uint64_t)(_sa240 - _sb241)), 3ULL, ts, p_else, syms, vtypes, (tr).counter, "", "", "");
  } else {
  uint64_t _sa242 = (uint64_t)(fuel);
  uint64_t _sb243 = (uint64_t)(1ULL);
  __auto_type ei = fn_u__emit_smt_expr(((_sa242 < _sb243) ? (uint64_t)0 : (uint64_t)(_sa242 - _sb243)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vtypes, (tr).counter, "", "", "");
  ExprRes _st244 = {0};
  _st244.pos = ((uint64_t)((uint64_t)((ei).pos) + (uint64_t)(1ULL)));
  _st244.stmts = "";
  _st244.expr = (ei).expr;
  _st244.ty = (ei).ty;
  _st244.counter = (ei).counter;
  _st244.err = (ei).err;
    _if245 = _st244;
  }
  __auto_type er = _if245;
  ExprRes _if247 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if247 = er;
  } else {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", (cr).expr), " "), (tr).expr), " "), (er).expr), ")");
  ExprRes _st246 = {0};
  _st246.pos = (er).pos;
  _st246.stmts = "";
  _st246.expr = e;
  _st246.ty = (tr).ty;
  _st246.counter = (er).counter;
  _st246.err = "";
    _if247 = _st246;
  }
    _if248 = _if247;
  }
    _if249 = _if248;
  }
    _if298 = _if249;
  } else {
  ExprRes _if297 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa250 = (uint64_t)(fuel);
  uint64_t _sb251 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_smt_expr(((_sa250 < _sb251) ? (uint64_t)0 : (uint64_t)(_sa250 - _sb251)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if264 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if264 = sr;
  } else {
  uint64_t _sa252 = (uint64_t)(fuel);
  uint64_t _sb253 = (uint64_t)(1ULL);
  __auto_type _ta254 = ((_sa252 < _sb253) ? (uint64_t)0 : (uint64_t)(_sa252 - _sb253));
  __auto_type _ta255 = 15ULL;
  __auto_type _ta256 = ts;
  __auto_type _ta257 = ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL)));
  __auto_type _ta258 = syms;
  __auto_type _ta259 = vtypes;
  __auto_type _ta260 = 0ULL;
  __auto_type _ta261 = "";
  __auto_type _ta262 = "";
  __auto_type _ta263 = (sr).expr;
  fuel = _ta254;
  mode = _ta255;
  ts = _ta256;
  pos = _ta257;
  syms = _ta258;
  vtypes = _ta259;
  counter = _ta260;
  lhs_expr = _ta261;
  lhs_ty = _ta262;
  aux_s = _ta263;
  goto _tco;
    _if264 = (ExprRes){0};
  }
    _if297 = _if264;
  } else {
  ExprRes _if296 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  ExprRes _if270 = {0};
  if ((is_ext == 1ULL)) {
  ExprRes _st265 = {0};
  _st265.pos = pos;
  _st265.stmts = "";
  _st265.expr = "";
  _st265.ty = "";
  _st265.counter = counter;
  _st265.err = "ExternLayerInPure";
    _if270 = _st265;
  } else {
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type nvt = dirt_map_insert(vtypes, dirt_str_concat("$layer:", ename), (uint64_t)(uintptr_t)(lname));
  dirt_rc_retain(nvt);
  uint64_t _sa266 = (uint64_t)(fuel);
  uint64_t _sb267 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa266 < _sb267) ? (uint64_t)0 : (uint64_t)(_sa266 - _sb267)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, counter, "", "", "");
  ExprRes _if269 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if269 = br;
  } else {
  ExprRes _st268 = {0};
  _st268.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st268.stmts = "";
  _st268.expr = (br).expr;
  _st268.ty = (br).ty;
  _st268.counter = (br).counter;
  _st268.err = "";
    _if269 = _st268;
  }
    _if270 = _if269;
  }
    _if296 = _if270;
  } else {
  ExprRes _if295 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if293 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if273 = {0};
  if (dirt_map_contains((syms).enum_set, txt)) {
  ExprRes _st271 = {0};
  _st271.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st271.stmts = "";
  _st271.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat("dt__", txt), "__"), vname);
  _st271.ty = txt;
  _st271.counter = counter;
  _st271.err = "";
    _if273 = _st271;
  } else {
  ExprRes _st272 = {0};
  _st272.pos = pos;
  _st272.stmts = "";
  _st272.expr = "";
  _st272.ty = "";
  _st272.counter = counter;
  _st272.err = "SkipSmt";
    _if273 = _st272;
  }
    _if293 = _if273;
  } else {
  ExprRes _if292 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  __auto_type lname = dirt_map_get_str(vtypes, dirt_str_concat("$layer:", txt));
  ExprRes _if280 = {0};
  if (dirt_str_eq(lname, "")) {
  ExprRes _st274 = {0};
  _st274.pos = pos;
  _st274.stmts = "";
  _st274.expr = "";
  _st274.ty = "";
  _st274.counter = counter;
  _st274.err = "SkipSmt";
    _if280 = _st274;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa275 = (uint64_t)(fuel);
  uint64_t _sb276 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa275 < _sb276) ? (uint64_t)0 : (uint64_t)(_sa275 - _sb276)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if279 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if279 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  __auto_type sym = dirt_str_concat(dirt_str_concat(dirt_str_concat("lm__", lname), "__"), mname);
  const char* _if277 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if277 = sym;
  } else {
    _if277 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(", sym), " "), (ar).expr), ")");
  }
  __auto_type e = _if277;
  ExprRes _st278 = {0};
  _st278.pos = (ar).pos;
  _st278.stmts = "";
  _st278.expr = e;
  _st278.ty = rty;
  _st278.counter = (ar).counter;
  _st278.err = "";
    _if279 = _st278;
  }
    _if280 = _if279;
  }
    _if292 = _if280;
  } else {
  ExprRes _if291 = {0};
  if (((k1 == 4ULL) && dirt_map_contains((syms).fn_ret, txt))) {
  uint64_t _sa281 = (uint64_t)(fuel);
  uint64_t _sb282 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa281 < _sb282) ? (uint64_t)0 : (uint64_t)(_sa281 - _sb282)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if285 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if285 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if283 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if283 = dirt_str_concat("fn__", txt);
  } else {
    _if283 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(fn__", txt), " "), (ar).expr), ")");
  }
  __auto_type e = _if283;
  ExprRes _st284 = {0};
  _st284.pos = (ar).pos;
  _st284.stmts = "";
  _st284.expr = e;
  _st284.ty = rty;
  _st284.counter = (ar).counter;
  _st284.err = "";
    _if285 = _st284;
  }
    _if291 = _if285;
  } else {
  ExprRes _if290 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  ExprRes _st286 = {0};
  _st286.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st286.stmts = "";
  _st286.expr = dirt_str_concat("v__", txt);
  _st286.ty = dirt_map_get_str(vtypes, txt);
  _st286.counter = counter;
  _st286.err = "";
    _if290 = _st286;
  } else {
  ExprRes _if289 = {0};
  if (dirt_map_contains((syms).struct_fields, dirt_str_concat("$const:", txt))) {
  ExprRes _st287 = {0};
  _st287.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st287.stmts = "";
  _st287.expr = dirt_str_concat("const__", txt);
  _st287.ty = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$const:", txt));
  _st287.counter = counter;
  _st287.err = "";
    _if289 = _st287;
  } else {
  ExprRes _st288 = {0};
  _st288.pos = pos;
  _st288.stmts = "";
  _st288.expr = "";
  _st288.ty = "";
  _st288.counter = counter;
  _st288.err = "SkipSmt";
    _if289 = _st288;
  }
    _if290 = _if289;
  }
    _if291 = _if290;
  }
    _if292 = _if291;
  }
    _if293 = _if292;
  }
    _if295 = _if293;
  } else {
  ExprRes _st294 = {0};
  _st294.pos = pos;
  _st294.stmts = "";
  _st294.expr = "";
  _st294.ty = "";
  _st294.counter = counter;
  _st294.err = "SkipSmt";
    _if295 = _st294;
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
    _if310 = _if309;
  }
    _if311 = _if310;
  }
    _if312 = _if311;
  }
    _if313 = _if312;
  }
  return _if313;
}

static ExprRes fn_u__emit_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* lhs_stmts, const char* aux_s) {
_tco:;
  ExprRes _if976 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "0";
  _st1.ty = "U64";
  _st1.counter = counter;
  _st1.err = "FuelExhausted";
    _if976 = _st1;
  } else {
  ExprRes _if975 = {0};
  if ((mode == 0ULL)) {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  ExprRes _if39 = {0};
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
  ExprRes _if25 = {0};
  if ((!dirt_str_eq((vr).err, ""))) {
    _if25 = vr;
  } else {
  __auto_type vty = (vr).ty;
  uint64_t _if5 = {0};
  if ((dirt_array_get_u64((ts).kinds, (vr).pos) == 13ULL)) {
    _if5 = ((uint64_t)((uint64_t)((vr).pos) + (uint64_t)(1ULL)));
  } else {
    _if5 = (vr).pos;
  }
  __auto_type p_body = _if5;
  ExprRes _if24 = {0};
  if ((dirt_str_starts_with(vname, "_") && dirt_str_starts_with(vty, "Result<"))) {
  ExprRes _st6 = {0};
  _st6.pos = p_name;
  _st6.stmts = "";
  _st6.expr = "0";
  _st6.ty = "U64";
  _st6.counter = (vr).counter;
  _st6.err = fn_u__fmt_diag("DroppedResult", ts, p_name, dirt_str_concat(dirt_str_concat("cannot discard Result '", vty), "' with '_' binding"), "handle with match or propagate with '?'");
    _if24 = _st6;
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
  ExprRes _if23 = {0};
  if ((uses > 1ULL)) {
  ExprRes _st10 = {0};
  _st10.pos = p_name;
  _st10.stmts = "";
  _st10.expr = "0";
  _st10.ty = "U64";
  _st10.counter = (vr).counter;
  _st10.err = fn_u__fmt_diag("AffineMoveError", ts, p_name, dirt_str_concat(dirt_str_concat("non-copy binding '", vname), "' used more than once"), dirt_str_concat(dirt_str_concat("mark binding reusable with 'let +", vname), "'"));
    _if23 = _st10;
  } else {
  __auto_type is_shadow = dirt_map_contains(vtypes, vname);
  const char* _if11 = {0};
  if (is_shadow) {
    _if11 = dirt_str_concat("_sh", dirt_u64_to_str((uint64_t)((vr).counter)));
  } else {
    _if11 = vname;
  }
  __auto_type cname = _if11;
  uint64_t _if12 = {0};
  if (is_shadow) {
    _if12 = ((uint64_t)((uint64_t)((vr).counter) + (uint64_t)(1ULL)));
  } else {
    _if12 = (vr).counter;
  }
  __auto_type c_next = _if12;
  __auto_type is_rc_ty = ((((dirt_str_eq(vty, "Array") || dirt_str_starts_with(vty, "Array<")) || dirt_str_eq(vty, "Map")) || dirt_str_starts_with(vty, "Map<")) || dirt_str_eq(vty, "Bytes"));
  __auto_type vdecl = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((vr).stmts, "  __auto_type "), cname), " = "), (vr).expr), ";\n");
  const char* _if13 = {0};
  if ((is_reuse && is_rc_ty)) {
    _if13 = dirt_str_concat(dirt_str_concat("  dirt_rc_retain(", cname), ");\n");
  } else {
    _if13 = "";
  }
  __auto_type ret_stmt = _if13;
  __auto_type nvt0 = dirt_map_insert(vtypes, vname, (uint64_t)(uintptr_t)(vty));
  dirt_rc_retain(nvt0);
  DirtMap* _if14 = {0};
  if (is_shadow) {
    _if14 = dirt_map_insert(nvt0, dirt_str_concat("$cvar:", vname), (uint64_t)(uintptr_t)(cname));
  } else {
    _if14 = nvt0;
  }
  __auto_type nvt1 = _if14;
  dirt_rc_retain(nvt1);
  DirtMap* _if15 = {0};
  if ((is_reuse || fn_u__is_copy_type(vty))) {
    _if15 = dirt_map_insert(nvt1, dirt_str_concat("$reuse:", vname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if15 = nvt1;
  }
  __auto_type nvt = _if15;
  dirt_rc_retain(nvt);
  uint64_t _sa16 = (uint64_t)(fuel);
  uint64_t _sb17 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa16 < _sb17) ? (uint64_t)0 : (uint64_t)(_sa16 - _sb17)), 0ULL, ts, p_body, syms, nvt, c_next, "", "", "", "");
  ExprRes _if22 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if22 = br;
  } else {
  ExprRes _if21 = {0};
  if ((((is_reuse && is_rc_ty) && fn_u__is_copy_type((br).ty)) && (dirt_str_contains((br).stmts, "goto _tco;") == false))) {
  __auto_type rv = dirt_str_concat("_rv", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type is_fresh = ((dirt_str_eq((vr).expr, "dirt_array_new()") || dirt_str_eq((vr).expr, "dirt_map_new()")) || dirt_str_starts_with((vr).expr, "dirt_bytes_from_str("));
  const char* _if18 = {0};
  if (is_fresh) {
    _if18 = dirt_str_concat(dirt_str_concat("  dirt_rc_release(", cname), ");\n");
  } else {
    _if18 = "";
  }
  __auto_type rel2 = _if18;
  __auto_type full_st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vdecl, ret_stmt), (br).stmts), "  __auto_type "), rv), " = "), (br).expr), ";\n"), "  dirt_rc_release("), cname), ");\n"), rel2);
  ExprRes _st19 = {0};
  _st19.pos = (br).pos;
  _st19.stmts = full_st;
  _st19.expr = rv;
  _st19.ty = (br).ty;
  _st19.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  _st19.err = "";
    _if21 = _st19;
  } else {
  ExprRes _st20 = {0};
  _st20.pos = (br).pos;
  _st20.stmts = dirt_str_concat(dirt_str_concat(vdecl, ret_stmt), (br).stmts);
  _st20.expr = (br).expr;
  _st20.ty = (br).ty;
  _st20.counter = (br).counter;
  _st20.err = (br).err;
    _if21 = _st20;
  }
    _if22 = _if21;
  }
    _if23 = _if22;
  }
    _if24 = _if23;
  }
    _if25 = _if24;
  }
    _if39 = _if25;
  } else {
  uint64_t _sa26 = (uint64_t)(fuel);
  uint64_t _sb27 = (uint64_t)(1ULL);
  __auto_type _ta28 = ((_sa26 < _sb27) ? (uint64_t)0 : (uint64_t)(_sa26 - _sb27));
  __auto_type _ta29 = 1ULL;
  __auto_type _ta30 = ts;
  __auto_type _ta31 = pos;
  __auto_type _ta32 = syms;
  __auto_type _ta33 = vtypes;
  __auto_type _ta34 = counter;
  __auto_type _ta35 = "";
  __auto_type _ta36 = "";
  __auto_type _ta37 = "";
  __auto_type _ta38 = "";
  fuel = _ta28;
  mode = _ta29;
  ts = _ta30;
  pos = _ta31;
  syms = _ta32;
  vtypes = _ta33;
  counter = _ta34;
  lhs_expr = _ta35;
  lhs_ty = _ta36;
  lhs_stmts = _ta37;
  aux_s = _ta38;
  goto _tco;
    _if39 = (ExprRes){0};
  }
    _if975 = _if39;
  } else {
  ExprRes _if974 = {0};
  if ((mode == 1ULL)) {
  uint64_t _sa40 = (uint64_t)(fuel);
  uint64_t _sb41 = (uint64_t)(1ULL);
  __auto_type lr = fn_u__emit_expr(((_sa40 < _sb41) ? (uint64_t)0 : (uint64_t)(_sa40 - _sb41)), 2ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if55 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
    _if55 = lr;
  } else {
  uint64_t _sa42 = (uint64_t)(fuel);
  uint64_t _sb43 = (uint64_t)(1ULL);
  __auto_type _ta44 = ((_sa42 < _sb43) ? (uint64_t)0 : (uint64_t)(_sa42 - _sb43));
  __auto_type _ta45 = 10ULL;
  __auto_type _ta46 = ts;
  __auto_type _ta47 = (lr).pos;
  __auto_type _ta48 = syms;
  __auto_type _ta49 = vtypes;
  __auto_type _ta50 = (lr).counter;
  __auto_type _ta51 = (lr).expr;
  __auto_type _ta52 = (lr).ty;
  __auto_type _ta53 = (lr).stmts;
  __auto_type _ta54 = "1";
  fuel = _ta44;
  mode = _ta45;
  ts = _ta46;
  pos = _ta47;
  syms = _ta48;
  vtypes = _ta49;
  counter = _ta50;
  lhs_expr = _ta51;
  lhs_ty = _ta52;
  lhs_stmts = _ta53;
  aux_s = _ta54;
  goto _tco;
    _if55 = (ExprRes){0};
  }
    _if974 = _if55;
  } else {
  ExprRes _if973 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if79 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa56 = (uint64_t)(fuel);
  uint64_t _sb57 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_expr(((_sa56 < _sb57) ? (uint64_t)0 : (uint64_t)(_sa56 - _sb57)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if77 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if77 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa58 = (uint64_t)(fuel);
  uint64_t _sb59 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_expr(((_sa58 < _sb59) ? (uint64_t)0 : (uint64_t)(_sa58 - _sb59)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, (rr).stmts, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if76 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if76 = rr2;
  } else {
  ExprRes _if75 = {0};
  if (fn_u__check_binop_ok(k, lhs_ty, (rr2).ty)) {
  __auto_type is_en = (dirt_map_contains((syms).enum_set, lhs_ty) || dirt_map_contains((syms).enum_set, (rr2).ty));
  __auto_type comb = fn_u__emit_binop_c(k, lhs_expr, lhs_ty, (rr2).expr, (rr2).ty, is_en);
  const char* _if60 = {0};
  if ((k == 24ULL)) {
    _if60 = "U64";
  } else {
    _if60 = "Bool";
  }
  __auto_type rty = _if60;
  uint64_t _sa61 = (uint64_t)(fuel);
  uint64_t _sb62 = (uint64_t)(1ULL);
  __auto_type _ta63 = ((_sa61 < _sb62) ? (uint64_t)0 : (uint64_t)(_sa61 - _sb62));
  __auto_type _ta64 = 10ULL;
  __auto_type _ta65 = ts;
  __auto_type _ta66 = (rr2).pos;
  __auto_type _ta67 = syms;
  __auto_type _ta68 = vtypes;
  __auto_type _ta69 = (rr2).counter;
  __auto_type _ta70 = comb;
  __auto_type _ta71 = rty;
  __auto_type _ta72 = dirt_str_concat(lhs_stmts, (rr2).stmts);
  __auto_type _ta73 = aux_s;
  fuel = _ta63;
  mode = _ta64;
  ts = _ta65;
  pos = _ta66;
  syms = _ta67;
  vtypes = _ta68;
  counter = _ta69;
  lhs_expr = _ta70;
  lhs_ty = _ta71;
  lhs_stmts = _ta72;
  aux_s = _ta73;
  goto _tco;
    _if75 = (ExprRes){0};
  } else {
  ExprRes _st74 = {0};
  _st74.pos = pos;
  _st74.stmts = "";
  _st74.expr = "0";
  _st74.ty = "U64";
  _st74.counter = (rr2).counter;
  _st74.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("incompatible binary operand types '", lhs_ty), "' and '"), (rr2).ty), "'"), "");
    _if75 = _st74;
  }
    _if76 = _if75;
  }
    _if77 = _if76;
  }
    _if79 = _if77;
  } else {
  ExprRes _st78 = {0};
  _st78.pos = pos;
  _st78.stmts = lhs_stmts;
  _st78.expr = lhs_expr;
  _st78.ty = lhs_ty;
  _st78.counter = counter;
  _st78.err = "";
    _if79 = _st78;
  }
    _if973 = _if79;
  } else {
  ExprRes _if972 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa80 = (uint64_t)(fuel);
  uint64_t _sb81 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_expr(((_sa80 < _sb81) ? (uint64_t)0 : (uint64_t)(_sa80 - _sb81)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if95 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if95 = pr;
  } else {
  uint64_t _sa82 = (uint64_t)(fuel);
  uint64_t _sb83 = (uint64_t)(1ULL);
  __auto_type _ta84 = ((_sa82 < _sb83) ? (uint64_t)0 : (uint64_t)(_sa82 - _sb83));
  __auto_type _ta85 = 11ULL;
  __auto_type _ta86 = ts;
  __auto_type _ta87 = (pr).pos;
  __auto_type _ta88 = syms;
  __auto_type _ta89 = vtypes;
  __auto_type _ta90 = (pr).counter;
  __auto_type _ta91 = (pr).expr;
  __auto_type _ta92 = (pr).ty;
  __auto_type _ta93 = (pr).stmts;
  __auto_type _ta94 = "";
  fuel = _ta84;
  mode = _ta85;
  ts = _ta86;
  pos = _ta87;
  syms = _ta88;
  vtypes = _ta89;
  counter = _ta90;
  lhs_expr = _ta91;
  lhs_ty = _ta92;
  lhs_stmts = _ta93;
  aux_s = _ta94;
  goto _tco;
    _if95 = (ExprRes){0};
  }
    _if972 = _if95;
  } else {
  ExprRes _if971 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if541 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if519 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  uint64_t _sa96 = (uint64_t)(fuel);
  uint64_t _sb97 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa96 < _sb97) ? (uint64_t)0 : (uint64_t)(_sa96 - _sb97)), 12ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if505 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if505 = ar;
  } else {
  __auto_type st = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type a0 = (ar).expr;
  __auto_type a1 = (ar).ty;
  ExprRes _if504 = {0};
  if (dirt_str_eq(mname, "len")) {
  const char* _if100 = {0};
  if (dirt_str_eq(lhs_ty, "String")) {
    _if100 = dirt_str_concat(dirt_str_concat("dirt_str_len(", lhs_expr), ")");
  } else {
  const char* _if99 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if99 = dirt_str_concat(dirt_str_concat("dirt_map_len(", lhs_expr), ")");
  } else {
  const char* _if98 = {0};
  if (dirt_str_eq(lhs_ty, "Bytes")) {
    _if98 = dirt_str_concat(dirt_str_concat("dirt_bytes_len(", lhs_expr), ")");
  } else {
    _if98 = dirt_str_concat(dirt_str_concat("dirt_array_len(", lhs_expr), ")");
  }
    _if99 = _if98;
  }
    _if100 = _if99;
  }
  __auto_type call = _if100;
  uint64_t _sa101 = (uint64_t)(fuel);
  uint64_t _sb102 = (uint64_t)(1ULL);
  __auto_type _ta103 = ((_sa101 < _sb102) ? (uint64_t)0 : (uint64_t)(_sa101 - _sb102));
  __auto_type _ta104 = 11ULL;
  __auto_type _ta105 = ts;
  __auto_type _ta106 = (ar).pos;
  __auto_type _ta107 = syms;
  __auto_type _ta108 = vtypes;
  __auto_type _ta109 = (ar).counter;
  __auto_type _ta110 = call;
  __auto_type _ta111 = "U64";
  __auto_type _ta112 = st;
  __auto_type _ta113 = "";
  fuel = _ta103;
  mode = _ta104;
  ts = _ta105;
  pos = _ta106;
  syms = _ta107;
  vtypes = _ta108;
  counter = _ta109;
  lhs_expr = _ta110;
  lhs_ty = _ta111;
  lhs_stmts = _ta112;
  aux_s = _ta113;
  goto _tco;
    _if504 = (ExprRes){0};
  } else {
  ExprRes _if503 = {0};
  if (dirt_str_eq(mname, "concat")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_concat(", lhs_expr), ", "), a0), ")");
  uint64_t _sa114 = (uint64_t)(fuel);
  uint64_t _sb115 = (uint64_t)(1ULL);
  __auto_type _ta116 = ((_sa114 < _sb115) ? (uint64_t)0 : (uint64_t)(_sa114 - _sb115));
  __auto_type _ta117 = 11ULL;
  __auto_type _ta118 = ts;
  __auto_type _ta119 = (ar).pos;
  __auto_type _ta120 = syms;
  __auto_type _ta121 = vtypes;
  __auto_type _ta122 = (ar).counter;
  __auto_type _ta123 = call;
  __auto_type _ta124 = "String";
  __auto_type _ta125 = st;
  __auto_type _ta126 = "";
  fuel = _ta116;
  mode = _ta117;
  ts = _ta118;
  pos = _ta119;
  syms = _ta120;
  vtypes = _ta121;
  counter = _ta122;
  lhs_expr = _ta123;
  lhs_ty = _ta124;
  lhs_stmts = _ta125;
  aux_s = _ta126;
  goto _tco;
    _if503 = (ExprRes){0};
  } else {
  ExprRes _if502 = {0};
  if (dirt_str_eq(mname, "slice")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_slice(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa127 = (uint64_t)(fuel);
  uint64_t _sb128 = (uint64_t)(1ULL);
  __auto_type _ta129 = ((_sa127 < _sb128) ? (uint64_t)0 : (uint64_t)(_sa127 - _sb128));
  __auto_type _ta130 = 11ULL;
  __auto_type _ta131 = ts;
  __auto_type _ta132 = (ar).pos;
  __auto_type _ta133 = syms;
  __auto_type _ta134 = vtypes;
  __auto_type _ta135 = (ar).counter;
  __auto_type _ta136 = call;
  __auto_type _ta137 = "String";
  __auto_type _ta138 = st;
  __auto_type _ta139 = "";
  fuel = _ta129;
  mode = _ta130;
  ts = _ta131;
  pos = _ta132;
  syms = _ta133;
  vtypes = _ta134;
  counter = _ta135;
  lhs_expr = _ta136;
  lhs_ty = _ta137;
  lhs_stmts = _ta138;
  aux_s = _ta139;
  goto _tco;
    _if502 = (ExprRes){0};
  } else {
  ExprRes _if501 = {0};
  if (dirt_str_eq(mname, "contains")) {
  const char* _if140 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if140 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_contains(", lhs_expr), ", "), a0), ")");
  } else {
    _if140 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_contains(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if140;
  uint64_t _sa141 = (uint64_t)(fuel);
  uint64_t _sb142 = (uint64_t)(1ULL);
  __auto_type _ta143 = ((_sa141 < _sb142) ? (uint64_t)0 : (uint64_t)(_sa141 - _sb142));
  __auto_type _ta144 = 11ULL;
  __auto_type _ta145 = ts;
  __auto_type _ta146 = (ar).pos;
  __auto_type _ta147 = syms;
  __auto_type _ta148 = vtypes;
  __auto_type _ta149 = (ar).counter;
  __auto_type _ta150 = call;
  __auto_type _ta151 = "Bool";
  __auto_type _ta152 = st;
  __auto_type _ta153 = "";
  fuel = _ta143;
  mode = _ta144;
  ts = _ta145;
  pos = _ta146;
  syms = _ta147;
  vtypes = _ta148;
  counter = _ta149;
  lhs_expr = _ta150;
  lhs_ty = _ta151;
  lhs_stmts = _ta152;
  aux_s = _ta153;
  goto _tco;
    _if501 = (ExprRes){0};
  } else {
  ExprRes _if500 = {0};
  if (dirt_str_eq(mname, "starts_with")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_starts_with(", lhs_expr), ", "), a0), ")");
  uint64_t _sa154 = (uint64_t)(fuel);
  uint64_t _sb155 = (uint64_t)(1ULL);
  __auto_type _ta156 = ((_sa154 < _sb155) ? (uint64_t)0 : (uint64_t)(_sa154 - _sb155));
  __auto_type _ta157 = 11ULL;
  __auto_type _ta158 = ts;
  __auto_type _ta159 = (ar).pos;
  __auto_type _ta160 = syms;
  __auto_type _ta161 = vtypes;
  __auto_type _ta162 = (ar).counter;
  __auto_type _ta163 = call;
  __auto_type _ta164 = "Bool";
  __auto_type _ta165 = st;
  __auto_type _ta166 = "";
  fuel = _ta156;
  mode = _ta157;
  ts = _ta158;
  pos = _ta159;
  syms = _ta160;
  vtypes = _ta161;
  counter = _ta162;
  lhs_expr = _ta163;
  lhs_ty = _ta164;
  lhs_stmts = _ta165;
  aux_s = _ta166;
  goto _tco;
    _if500 = (ExprRes){0};
  } else {
  ExprRes _if499 = {0};
  if (dirt_str_eq(mname, "strip_quoted")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_strip_quoted(", lhs_expr), ")");
  uint64_t _sa167 = (uint64_t)(fuel);
  uint64_t _sb168 = (uint64_t)(1ULL);
  __auto_type _ta169 = ((_sa167 < _sb168) ? (uint64_t)0 : (uint64_t)(_sa167 - _sb168));
  __auto_type _ta170 = 11ULL;
  __auto_type _ta171 = ts;
  __auto_type _ta172 = (ar).pos;
  __auto_type _ta173 = syms;
  __auto_type _ta174 = vtypes;
  __auto_type _ta175 = (ar).counter;
  __auto_type _ta176 = call;
  __auto_type _ta177 = "String";
  __auto_type _ta178 = st;
  __auto_type _ta179 = "";
  fuel = _ta169;
  mode = _ta170;
  ts = _ta171;
  pos = _ta172;
  syms = _ta173;
  vtypes = _ta174;
  counter = _ta175;
  lhs_expr = _ta176;
  lhs_ty = _ta177;
  lhs_stmts = _ta178;
  aux_s = _ta179;
  goto _tco;
    _if499 = (ExprRes){0};
  } else {
  ExprRes _if498 = {0};
  if (dirt_str_eq(mname, "is_uint")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_is_uint(", lhs_expr), ")");
  uint64_t _sa180 = (uint64_t)(fuel);
  uint64_t _sb181 = (uint64_t)(1ULL);
  __auto_type _ta182 = ((_sa180 < _sb181) ? (uint64_t)0 : (uint64_t)(_sa180 - _sb181));
  __auto_type _ta183 = 11ULL;
  __auto_type _ta184 = ts;
  __auto_type _ta185 = (ar).pos;
  __auto_type _ta186 = syms;
  __auto_type _ta187 = vtypes;
  __auto_type _ta188 = (ar).counter;
  __auto_type _ta189 = call;
  __auto_type _ta190 = "Bool";
  __auto_type _ta191 = st;
  __auto_type _ta192 = "";
  fuel = _ta182;
  mode = _ta183;
  ts = _ta184;
  pos = _ta185;
  syms = _ta186;
  vtypes = _ta187;
  counter = _ta188;
  lhs_expr = _ta189;
  lhs_ty = _ta190;
  lhs_stmts = _ta191;
  aux_s = _ta192;
  goto _tco;
    _if498 = (ExprRes){0};
  } else {
  ExprRes _if497 = {0};
  if (dirt_str_eq(mname, "extract_between")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_extract_between(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa193 = (uint64_t)(fuel);
  uint64_t _sb194 = (uint64_t)(1ULL);
  __auto_type _ta195 = ((_sa193 < _sb194) ? (uint64_t)0 : (uint64_t)(_sa193 - _sb194));
  __auto_type _ta196 = 11ULL;
  __auto_type _ta197 = ts;
  __auto_type _ta198 = (ar).pos;
  __auto_type _ta199 = syms;
  __auto_type _ta200 = vtypes;
  __auto_type _ta201 = (ar).counter;
  __auto_type _ta202 = call;
  __auto_type _ta203 = "String";
  __auto_type _ta204 = st;
  __auto_type _ta205 = "";
  fuel = _ta195;
  mode = _ta196;
  ts = _ta197;
  pos = _ta198;
  syms = _ta199;
  vtypes = _ta200;
  counter = _ta201;
  lhs_expr = _ta202;
  lhs_ty = _ta203;
  lhs_stmts = _ta204;
  aux_s = _ta205;
  goto _tco;
    _if497 = (ExprRes){0};
  } else {
  ExprRes _if496 = {0};
  if (dirt_str_eq(mname, "byte_at")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_byte_at(", lhs_expr), ", "), a0), ")");
  uint64_t _sa206 = (uint64_t)(fuel);
  uint64_t _sb207 = (uint64_t)(1ULL);
  __auto_type _ta208 = ((_sa206 < _sb207) ? (uint64_t)0 : (uint64_t)(_sa206 - _sb207));
  __auto_type _ta209 = 11ULL;
  __auto_type _ta210 = ts;
  __auto_type _ta211 = (ar).pos;
  __auto_type _ta212 = syms;
  __auto_type _ta213 = vtypes;
  __auto_type _ta214 = (ar).counter;
  __auto_type _ta215 = call;
  __auto_type _ta216 = "U64";
  __auto_type _ta217 = st;
  __auto_type _ta218 = "";
  fuel = _ta208;
  mode = _ta209;
  ts = _ta210;
  pos = _ta211;
  syms = _ta212;
  vtypes = _ta213;
  counter = _ta214;
  lhs_expr = _ta215;
  lhs_ty = _ta216;
  lhs_stmts = _ta217;
  aux_s = _ta218;
  goto _tco;
    _if496 = (ExprRes){0};
  } else {
  ExprRes _if495 = {0};
  if (dirt_str_eq(mname, "escape_c")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_escape_c(", lhs_expr), ")");
  uint64_t _sa219 = (uint64_t)(fuel);
  uint64_t _sb220 = (uint64_t)(1ULL);
  __auto_type _ta221 = ((_sa219 < _sb220) ? (uint64_t)0 : (uint64_t)(_sa219 - _sb220));
  __auto_type _ta222 = 11ULL;
  __auto_type _ta223 = ts;
  __auto_type _ta224 = (ar).pos;
  __auto_type _ta225 = syms;
  __auto_type _ta226 = vtypes;
  __auto_type _ta227 = (ar).counter;
  __auto_type _ta228 = call;
  __auto_type _ta229 = "String";
  __auto_type _ta230 = st;
  __auto_type _ta231 = "";
  fuel = _ta221;
  mode = _ta222;
  ts = _ta223;
  pos = _ta224;
  syms = _ta225;
  vtypes = _ta226;
  counter = _ta227;
  lhs_expr = _ta228;
  lhs_ty = _ta229;
  lhs_stmts = _ta230;
  aux_s = _ta231;
  goto _tco;
    _if495 = (ExprRes){0};
  } else {
  ExprRes _if494 = {0};
  if (dirt_str_eq(mname, "json_escape")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_json_escape(", lhs_expr), ")");
  uint64_t _sa232 = (uint64_t)(fuel);
  uint64_t _sb233 = (uint64_t)(1ULL);
  __auto_type _ta234 = ((_sa232 < _sb233) ? (uint64_t)0 : (uint64_t)(_sa232 - _sb233));
  __auto_type _ta235 = 11ULL;
  __auto_type _ta236 = ts;
  __auto_type _ta237 = (ar).pos;
  __auto_type _ta238 = syms;
  __auto_type _ta239 = vtypes;
  __auto_type _ta240 = (ar).counter;
  __auto_type _ta241 = call;
  __auto_type _ta242 = "String";
  __auto_type _ta243 = st;
  __auto_type _ta244 = "";
  fuel = _ta234;
  mode = _ta235;
  ts = _ta236;
  pos = _ta237;
  syms = _ta238;
  vtypes = _ta239;
  counter = _ta240;
  lhs_expr = _ta241;
  lhs_ty = _ta242;
  lhs_stmts = _ta243;
  aux_s = _ta244;
  goto _tco;
    _if494 = (ExprRes){0};
  } else {
  ExprRes _if493 = {0};
  if (dirt_str_eq(mname, "to_str")) {
  const char* _if245 = {0};
  if (dirt_str_eq(lhs_ty, "F64")) {
    _if245 = dirt_str_concat(dirt_str_concat("dirt_f64_to_str(", lhs_expr), ")");
  } else {
    _if245 = dirt_str_concat(dirt_str_concat("dirt_u64_to_str((uint64_t)(", lhs_expr), "))");
  }
  __auto_type call = _if245;
  uint64_t _sa246 = (uint64_t)(fuel);
  uint64_t _sb247 = (uint64_t)(1ULL);
  __auto_type _ta248 = ((_sa246 < _sb247) ? (uint64_t)0 : (uint64_t)(_sa246 - _sb247));
  __auto_type _ta249 = 11ULL;
  __auto_type _ta250 = ts;
  __auto_type _ta251 = (ar).pos;
  __auto_type _ta252 = syms;
  __auto_type _ta253 = vtypes;
  __auto_type _ta254 = (ar).counter;
  __auto_type _ta255 = call;
  __auto_type _ta256 = "String";
  __auto_type _ta257 = st;
  __auto_type _ta258 = "";
  fuel = _ta248;
  mode = _ta249;
  ts = _ta250;
  pos = _ta251;
  syms = _ta252;
  vtypes = _ta253;
  counter = _ta254;
  lhs_expr = _ta255;
  lhs_ty = _ta256;
  lhs_stmts = _ta257;
  aux_s = _ta258;
  goto _tco;
    _if493 = (ExprRes){0};
  } else {
  ExprRes _if492 = {0};
  if (dirt_str_eq(mname, "unbox")) {
  ExprRes _if273 = {0};
  if ((dirt_str_starts_with(lhs_ty, "Box<") == false)) {
  ExprRes _st259 = {0};
  _st259.pos = (ar).pos;
  _st259.stmts = "";
  _st259.expr = "0";
  _st259.ty = "U64";
  _st259.counter = (ar).counter;
  _st259.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("unbox() requires Box<T>, got '", lhs_ty), "'"), "");
    _if273 = _st259;
  } else {
  __auto_type inner = fn_u__box_inner(lhs_ty);
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(*(", fn_u__c_type_of(inner)), "*)("), lhs_expr), "))");
  uint64_t _sa260 = (uint64_t)(fuel);
  uint64_t _sb261 = (uint64_t)(1ULL);
  __auto_type _ta262 = ((_sa260 < _sb261) ? (uint64_t)0 : (uint64_t)(_sa260 - _sb261));
  __auto_type _ta263 = 11ULL;
  __auto_type _ta264 = ts;
  __auto_type _ta265 = (ar).pos;
  __auto_type _ta266 = syms;
  __auto_type _ta267 = vtypes;
  __auto_type _ta268 = (ar).counter;
  __auto_type _ta269 = call;
  __auto_type _ta270 = inner;
  __auto_type _ta271 = st;
  __auto_type _ta272 = "";
  fuel = _ta262;
  mode = _ta263;
  ts = _ta264;
  pos = _ta265;
  syms = _ta266;
  vtypes = _ta267;
  counter = _ta268;
  lhs_expr = _ta269;
  lhs_ty = _ta270;
  lhs_stmts = _ta271;
  aux_s = _ta272;
  goto _tco;
    _if273 = (ExprRes){0};
  }
    _if492 = _if273;
  } else {
  ExprRes _if491 = {0};
  if ((dirt_str_eq(lhs_ty, "F64") && (((((dirt_str_eq(mname, "add") || dirt_str_eq(mname, "sub")) || dirt_str_eq(mname, "mul")) || dirt_str_eq(mname, "div")) || dirt_str_eq(mname, "eq_bits"))))) {
  ExprRes _if303 = {0};
  if (dirt_str_eq(mname, "eq_bits")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_f64_eq_bits(", lhs_expr), ", "), a0), ")");
  uint64_t _sa274 = (uint64_t)(fuel);
  uint64_t _sb275 = (uint64_t)(1ULL);
  __auto_type _ta276 = ((_sa274 < _sb275) ? (uint64_t)0 : (uint64_t)(_sa274 - _sb275));
  __auto_type _ta277 = 11ULL;
  __auto_type _ta278 = ts;
  __auto_type _ta279 = (ar).pos;
  __auto_type _ta280 = syms;
  __auto_type _ta281 = vtypes;
  __auto_type _ta282 = (ar).counter;
  __auto_type _ta283 = call;
  __auto_type _ta284 = "Bool";
  __auto_type _ta285 = st;
  __auto_type _ta286 = "";
  fuel = _ta276;
  mode = _ta277;
  ts = _ta278;
  pos = _ta279;
  syms = _ta280;
  vtypes = _ta281;
  counter = _ta282;
  lhs_expr = _ta283;
  lhs_ty = _ta284;
  lhs_stmts = _ta285;
  aux_s = _ta286;
  goto _tco;
    _if303 = (ExprRes){0};
  } else {
  const char* _if289 = {0};
  if (dirt_str_eq(mname, "add")) {
    _if289 = "+";
  } else {
  const char* _if288 = {0};
  if (dirt_str_eq(mname, "sub")) {
    _if288 = "-";
  } else {
  const char* _if287 = {0};
  if (dirt_str_eq(mname, "mul")) {
    _if287 = "*";
  } else {
    _if287 = "/";
  }
    _if288 = _if287;
  }
    _if289 = _if288;
  }
  __auto_type op = _if289;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", lhs_expr), ") "), op), " ("), a0), "))");
  uint64_t _sa290 = (uint64_t)(fuel);
  uint64_t _sb291 = (uint64_t)(1ULL);
  __auto_type _ta292 = ((_sa290 < _sb291) ? (uint64_t)0 : (uint64_t)(_sa290 - _sb291));
  __auto_type _ta293 = 11ULL;
  __auto_type _ta294 = ts;
  __auto_type _ta295 = (ar).pos;
  __auto_type _ta296 = syms;
  __auto_type _ta297 = vtypes;
  __auto_type _ta298 = (ar).counter;
  __auto_type _ta299 = call;
  __auto_type _ta300 = "F64";
  __auto_type _ta301 = st;
  __auto_type _ta302 = "";
  fuel = _ta292;
  mode = _ta293;
  ts = _ta294;
  pos = _ta295;
  syms = _ta296;
  vtypes = _ta297;
  counter = _ta298;
  lhs_expr = _ta299;
  lhs_ty = _ta300;
  lhs_stmts = _ta301;
  aux_s = _ta302;
  goto _tco;
    _if303 = (ExprRes){0};
  }
    _if491 = _if303;
  } else {
  ExprRes _if490 = {0};
  if (dirt_str_eq(mname, "push")) {
  uint64_t _sa304 = (uint64_t)(fuel);
  uint64_t _sb305 = (uint64_t)(1ULL);
  __auto_type p_elem = fn_u__emit_expr(((_sa304 < _sb305) ? (uint64_t)0 : (uint64_t)(_sa304 - _sb305)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  const char* _if306 = {0};
  if (dirt_str_eq(lhs_ty, "Array")) {
    _if306 = dirt_str_concat(dirt_str_concat("Array<", (p_elem).ty), ">");
  } else {
    _if306 = lhs_ty;
  }
  __auto_type out_arr_ty = _if306;
  ExprRes _if321 = {0};
  if ((((!dirt_str_eq(lhs_ty, "Array")) && (!dirt_str_eq(lhs_ty, dirt_str_concat(dirt_str_concat("Array<", (p_elem).ty), ">")))) && (((dirt_str_eq(lhs_ty, "Array<U64>") && fn_u__is_int_type((p_elem).ty))) == false))) {
  ExprRes _st307 = {0};
  _st307.pos = (ar).pos;
  _st307.stmts = "";
  _st307.expr = "0";
  _st307.ty = "U64";
  _st307.counter = (ar).counter;
  _st307.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("push element type '", (p_elem).ty), "' does not match '"), lhs_ty), "'"), "");
    _if321 = _st307;
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_push(", lhs_expr), ", (uint64_t)(uintptr_t)("), a0), "))");
  uint64_t _sa308 = (uint64_t)(fuel);
  uint64_t _sb309 = (uint64_t)(1ULL);
  __auto_type _ta310 = ((_sa308 < _sb309) ? (uint64_t)0 : (uint64_t)(_sa308 - _sb309));
  __auto_type _ta311 = 11ULL;
  __auto_type _ta312 = ts;
  __auto_type _ta313 = (ar).pos;
  __auto_type _ta314 = syms;
  __auto_type _ta315 = vtypes;
  __auto_type _ta316 = (ar).counter;
  __auto_type _ta317 = call;
  __auto_type _ta318 = out_arr_ty;
  __auto_type _ta319 = st;
  __auto_type _ta320 = "";
  fuel = _ta310;
  mode = _ta311;
  ts = _ta312;
  pos = _ta313;
  syms = _ta314;
  vtypes = _ta315;
  counter = _ta316;
  lhs_expr = _ta317;
  lhs_ty = _ta318;
  lhs_stmts = _ta319;
  aux_s = _ta320;
  goto _tco;
    _if321 = (ExprRes){0};
  }
    _if490 = _if321;
  } else {
  ExprRes _if489 = {0};
  if (dirt_str_eq(mname, "set")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_set(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa322 = (uint64_t)(fuel);
  uint64_t _sb323 = (uint64_t)(1ULL);
  __auto_type _ta324 = ((_sa322 < _sb323) ? (uint64_t)0 : (uint64_t)(_sa322 - _sb323));
  __auto_type _ta325 = 11ULL;
  __auto_type _ta326 = ts;
  __auto_type _ta327 = (ar).pos;
  __auto_type _ta328 = syms;
  __auto_type _ta329 = vtypes;
  __auto_type _ta330 = (ar).counter;
  __auto_type _ta331 = call;
  __auto_type _ta332 = lhs_ty;
  __auto_type _ta333 = st;
  __auto_type _ta334 = "";
  fuel = _ta324;
  mode = _ta325;
  ts = _ta326;
  pos = _ta327;
  syms = _ta328;
  vtypes = _ta329;
  counter = _ta330;
  lhs_expr = _ta331;
  lhs_ty = _ta332;
  lhs_stmts = _ta333;
  aux_s = _ta334;
  goto _tco;
    _if489 = (ExprRes){0};
  } else {
  ExprRes _if488 = {0};
  if (dirt_str_eq(mname, "insert")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_insert(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa335 = (uint64_t)(fuel);
  uint64_t _sb336 = (uint64_t)(1ULL);
  __auto_type _ta337 = ((_sa335 < _sb336) ? (uint64_t)0 : (uint64_t)(_sa335 - _sb336));
  __auto_type _ta338 = 11ULL;
  __auto_type _ta339 = ts;
  __auto_type _ta340 = (ar).pos;
  __auto_type _ta341 = syms;
  __auto_type _ta342 = vtypes;
  __auto_type _ta343 = (ar).counter;
  __auto_type _ta344 = call;
  __auto_type _ta345 = lhs_ty;
  __auto_type _ta346 = st;
  __auto_type _ta347 = "";
  fuel = _ta337;
  mode = _ta338;
  ts = _ta339;
  pos = _ta340;
  syms = _ta341;
  vtypes = _ta342;
  counter = _ta343;
  lhs_expr = _ta344;
  lhs_ty = _ta345;
  lhs_stmts = _ta346;
  aux_s = _ta347;
  goto _tco;
    _if488 = (ExprRes){0};
  } else {
  ExprRes _if487 = {0};
  if (dirt_str_eq(mname, "get_u64")) {
  ExprRes _if363 = {0};
  if ((dirt_str_eq(lhs_ty, "Array<String>") || dirt_str_eq(lhs_ty, "Map<String,String>"))) {
  ExprRes _st348 = {0};
  _st348.pos = (ar).pos;
  _st348.stmts = "";
  _st348.expr = "0";
  _st348.ty = "U64";
  _st348.counter = (ar).counter;
  _st348.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_u64 called on String collection '", lhs_ty), "'"), "use get_str");
    _if363 = _st348;
  } else {
  const char* _if349 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if349 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_u64(", lhs_expr), ", "), a0), ")");
  } else {
    _if349 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_u64(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if349;
  uint64_t _sa350 = (uint64_t)(fuel);
  uint64_t _sb351 = (uint64_t)(1ULL);
  __auto_type _ta352 = ((_sa350 < _sb351) ? (uint64_t)0 : (uint64_t)(_sa350 - _sb351));
  __auto_type _ta353 = 11ULL;
  __auto_type _ta354 = ts;
  __auto_type _ta355 = (ar).pos;
  __auto_type _ta356 = syms;
  __auto_type _ta357 = vtypes;
  __auto_type _ta358 = (ar).counter;
  __auto_type _ta359 = call;
  __auto_type _ta360 = "U64";
  __auto_type _ta361 = st;
  __auto_type _ta362 = "";
  fuel = _ta352;
  mode = _ta353;
  ts = _ta354;
  pos = _ta355;
  syms = _ta356;
  vtypes = _ta357;
  counter = _ta358;
  lhs_expr = _ta359;
  lhs_ty = _ta360;
  lhs_stmts = _ta361;
  aux_s = _ta362;
  goto _tco;
    _if363 = (ExprRes){0};
  }
    _if487 = _if363;
  } else {
  ExprRes _if486 = {0};
  if (dirt_str_eq(mname, "get_str")) {
  ExprRes _if379 = {0};
  if ((((dirt_str_eq(lhs_ty, "Array<U64>") || dirt_str_eq(lhs_ty, "Array<U32>")) || dirt_str_eq(lhs_ty, "Array<U8>")) || dirt_str_eq(lhs_ty, "Map<String,U64>"))) {
  ExprRes _st364 = {0};
  _st364.pos = (ar).pos;
  _st364.stmts = "";
  _st364.expr = "0";
  _st364.ty = "U64";
  _st364.counter = (ar).counter;
  _st364.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_str called on integer collection '", lhs_ty), "'"), "use get_u64");
    _if379 = _st364;
  } else {
  const char* _if365 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if365 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_str(", lhs_expr), ", "), a0), ")");
  } else {
    _if365 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if365;
  uint64_t _sa366 = (uint64_t)(fuel);
  uint64_t _sb367 = (uint64_t)(1ULL);
  __auto_type _ta368 = ((_sa366 < _sb367) ? (uint64_t)0 : (uint64_t)(_sa366 - _sb367));
  __auto_type _ta369 = 11ULL;
  __auto_type _ta370 = ts;
  __auto_type _ta371 = (ar).pos;
  __auto_type _ta372 = syms;
  __auto_type _ta373 = vtypes;
  __auto_type _ta374 = (ar).counter;
  __auto_type _ta375 = call;
  __auto_type _ta376 = "String";
  __auto_type _ta377 = st;
  __auto_type _ta378 = "";
  fuel = _ta368;
  mode = _ta369;
  ts = _ta370;
  pos = _ta371;
  syms = _ta372;
  vtypes = _ta373;
  counter = _ta374;
  lhs_expr = _ta375;
  lhs_ty = _ta376;
  lhs_stmts = _ta377;
  aux_s = _ta378;
  goto _tco;
    _if379 = (ExprRes){0};
  }
    _if486 = _if379;
  } else {
  ExprRes _if485 = {0};
  if (((((((((((((((((dirt_str_eq(mname, "wrap_add") || dirt_str_eq(mname, "wrap_sub")) || dirt_str_eq(mname, "wrap_mul")) || dirt_str_eq(mname, "wrap_div")) || dirt_str_eq(mname, "wrap_rem")) || dirt_str_eq(mname, "sat_add")) || dirt_str_eq(mname, "sat_sub")) || dirt_str_eq(mname, "checked_add")) || dirt_str_eq(mname, "checked_sub")) || dirt_str_eq(mname, "checked_mul")) || dirt_str_eq(mname, "checked_div")) || dirt_str_eq(mname, "checked_rem")) || dirt_str_eq(mname, "bit_xor")) || dirt_str_eq(mname, "bit_and")) || dirt_str_eq(mname, "bit_or")) || dirt_str_eq(mname, "shl")) || dirt_str_eq(mname, "shr"))) {
  ExprRes _if483 = {0};
  if (fn_u__is_int_type(lhs_ty)) {
  const char* _if382 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if382 = "uint8_t";
  } else {
  const char* _if381 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if381 = "uint32_t";
  } else {
  const char* _if380 = {0};
  if (dirt_str_eq(lhs_ty, "I64")) {
    _if380 = "int64_t";
  } else {
    _if380 = "uint64_t";
  }
    _if381 = _if380;
  }
    _if382 = _if381;
  }
  __auto_type cty = _if382;
  const char* _if384 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if384 = "UINT8_MAX";
  } else {
  const char* _if383 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if383 = "UINT32_MAX";
  } else {
    _if383 = "UINT64_MAX";
  }
    _if384 = _if383;
  }
  __auto_type max_lit = _if384;
  const char* _if386 = {0};
  if (dirt_str_eq(lhs_ty, "U8")) {
    _if386 = "7U";
  } else {
  const char* _if385 = {0};
  if (dirt_str_eq(lhs_ty, "U32")) {
    _if385 = "31U";
  } else {
    _if385 = "63U";
  }
    _if386 = _if385;
  }
  __auto_type smask = _if386;
  ExprRes _if481 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " < "), vb), ") ? ("), cty), ")0 : ("), cty), ")("), va), " - "), vb), "))");
  uint64_t _sa387 = (uint64_t)(fuel);
  uint64_t _sb388 = (uint64_t)(1ULL);
  __auto_type _ta389 = ((_sa387 < _sb388) ? (uint64_t)0 : (uint64_t)(_sa387 - _sb388));
  __auto_type _ta390 = 11ULL;
  __auto_type _ta391 = ts;
  __auto_type _ta392 = (ar).pos;
  __auto_type _ta393 = syms;
  __auto_type _ta394 = vtypes;
  __auto_type _ta395 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta396 = call;
  __auto_type _ta397 = lhs_ty;
  __auto_type _ta398 = dirt_str_concat(st, mat);
  __auto_type _ta399 = "";
  fuel = _ta389;
  mode = _ta390;
  ts = _ta391;
  pos = _ta392;
  syms = _ta393;
  vtypes = _ta394;
  counter = _ta395;
  lhs_expr = _ta396;
  lhs_ty = _ta397;
  lhs_stmts = _ta398;
  aux_s = _ta399;
  goto _tco;
    _if481 = (ExprRes){0};
  } else {
  ExprRes _if480 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " > ("), cty), ")("), max_lit), " - "), vb), ")) ? ("), cty), ")"), max_lit), " : ("), cty), ")("), va), " + "), vb), "))");
  uint64_t _sa400 = (uint64_t)(fuel);
  uint64_t _sb401 = (uint64_t)(1ULL);
  __auto_type _ta402 = ((_sa400 < _sb401) ? (uint64_t)0 : (uint64_t)(_sa400 - _sb401));
  __auto_type _ta403 = 11ULL;
  __auto_type _ta404 = ts;
  __auto_type _ta405 = (ar).pos;
  __auto_type _ta406 = syms;
  __auto_type _ta407 = vtypes;
  __auto_type _ta408 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta409 = call;
  __auto_type _ta410 = lhs_ty;
  __auto_type _ta411 = dirt_str_concat(st, mat);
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
    _if480 = (ExprRes){0};
  } else {
  ExprRes _if479 = {0};
  if ((dirt_str_eq(mname, "wrap_div") || dirt_str_eq(mname, "wrap_rem"))) {
  __auto_type va = dirt_str_concat("_da", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_db", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  const char* _if413 = {0};
  if (dirt_str_eq(mname, "wrap_div")) {
    _if413 = "/";
  } else {
    _if413 = "%";
  }
  __auto_type op = _if413;
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", vb), " == 0) ? ("), cty), ")0 : ("), cty), ")("), va), " "), op), " "), vb), "))");
  uint64_t _sa414 = (uint64_t)(fuel);
  uint64_t _sb415 = (uint64_t)(1ULL);
  __auto_type _ta416 = ((_sa414 < _sb415) ? (uint64_t)0 : (uint64_t)(_sa414 - _sb415));
  __auto_type _ta417 = 11ULL;
  __auto_type _ta418 = ts;
  __auto_type _ta419 = (ar).pos;
  __auto_type _ta420 = syms;
  __auto_type _ta421 = vtypes;
  __auto_type _ta422 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta423 = call;
  __auto_type _ta424 = lhs_ty;
  __auto_type _ta425 = dirt_str_concat(st, mat);
  __auto_type _ta426 = "";
  fuel = _ta416;
  mode = _ta417;
  ts = _ta418;
  pos = _ta419;
  syms = _ta420;
  vtypes = _ta421;
  counter = _ta422;
  lhs_expr = _ta423;
  lhs_ty = _ta424;
  lhs_stmts = _ta425;
  aux_s = _ta426;
  goto _tco;
    _if479 = (ExprRes){0};
  } else {
  ExprRes _if478 = {0};
  if (dirt_str_starts_with(mname, "checked_")) {
  __auto_type va = dirt_str_concat("_ca", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_cb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type co = dirt_str_concat("_co", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL))))));
  const char* _if427 = {0};
  if (dirt_str_eq(lhs_ty, "Nat")) {
    _if427 = "U64";
  } else {
    _if427 = lhs_ty;
  }
  __auto_type norm_ty = _if427;
  __auto_type oty = dirt_str_concat(dirt_str_concat("Option<", norm_ty), ">");
  __auto_type octy = fn_u__c_type_of(oty);
  __auto_type mat0 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n  "), octy), " "), co), " = {0};\n");
  const char* _if431 = {0};
  if (dirt_str_eq(mname, "checked_add")) {
    _if431 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (!__builtin_add_overflow(", va), ", "), vb), ", &"), co), ".val)) "), co), ".is_some = true;\n");
  } else {
  const char* _if430 = {0};
  if (dirt_str_eq(mname, "checked_sub")) {
    _if430 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (!__builtin_sub_overflow(", va), ", "), vb), ", &"), co), ".val)) "), co), ".is_some = true;\n");
  } else {
  const char* _if429 = {0};
  if (dirt_str_eq(mname, "checked_mul")) {
    _if429 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (!__builtin_mul_overflow(", va), ", "), vb), ", &"), co), ".val)) "), co), ".is_some = true;\n");
  } else {
  const char* _if428 = {0};
  if (dirt_str_eq(mname, "checked_div")) {
    _if428 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (", vb), " != 0) { "), co), ".is_some = true; "), co), ".val = ("), cty), ")("), va), " / "), vb), "); }\n");
  } else {
    _if428 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (", vb), " != 0) { "), co), ".is_some = true; "), co), ".val = ("), cty), ")("), va), " % "), vb), "); }\n");
  }
    _if429 = _if428;
  }
    _if430 = _if429;
  }
    _if431 = _if430;
  }
  __auto_type chk = _if431;
  uint64_t _sa432 = (uint64_t)(fuel);
  uint64_t _sb433 = (uint64_t)(1ULL);
  __auto_type _ta434 = ((_sa432 < _sb433) ? (uint64_t)0 : (uint64_t)(_sa432 - _sb433));
  __auto_type _ta435 = 11ULL;
  __auto_type _ta436 = ts;
  __auto_type _ta437 = (ar).pos;
  __auto_type _ta438 = syms;
  __auto_type _ta439 = vtypes;
  __auto_type _ta440 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(3ULL)));
  __auto_type _ta441 = co;
  __auto_type _ta442 = oty;
  __auto_type _ta443 = dirt_str_concat(dirt_str_concat(st, mat0), chk);
  __auto_type _ta444 = "";
  fuel = _ta434;
  mode = _ta435;
  ts = _ta436;
  pos = _ta437;
  syms = _ta438;
  vtypes = _ta439;
  counter = _ta440;
  lhs_expr = _ta441;
  lhs_ty = _ta442;
  lhs_stmts = _ta443;
  aux_s = _ta444;
  goto _tco;
    _if478 = (ExprRes){0};
  } else {
  ExprRes _if477 = {0};
  if ((dirt_str_eq(mname, "shl") || dirt_str_eq(mname, "shr"))) {
  const char* _if445 = {0};
  if (dirt_str_eq(mname, "shl")) {
    _if445 = "<<";
  } else {
    _if445 = ">>";
  }
  __auto_type op = _if445;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " (("), a0), ") & "), smask), ")))");
  uint64_t _sa446 = (uint64_t)(fuel);
  uint64_t _sb447 = (uint64_t)(1ULL);
  __auto_type _ta448 = ((_sa446 < _sb447) ? (uint64_t)0 : (uint64_t)(_sa446 - _sb447));
  __auto_type _ta449 = 11ULL;
  __auto_type _ta450 = ts;
  __auto_type _ta451 = (ar).pos;
  __auto_type _ta452 = syms;
  __auto_type _ta453 = vtypes;
  __auto_type _ta454 = (ar).counter;
  __auto_type _ta455 = call;
  __auto_type _ta456 = lhs_ty;
  __auto_type _ta457 = st;
  __auto_type _ta458 = "";
  fuel = _ta448;
  mode = _ta449;
  ts = _ta450;
  pos = _ta451;
  syms = _ta452;
  vtypes = _ta453;
  counter = _ta454;
  lhs_expr = _ta455;
  lhs_ty = _ta456;
  lhs_stmts = _ta457;
  aux_s = _ta458;
  goto _tco;
    _if477 = (ExprRes){0};
  } else {
  const char* _if463 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
    _if463 = "+";
  } else {
  const char* _if462 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
    _if462 = "-";
  } else {
  const char* _if461 = {0};
  if (dirt_str_eq(mname, "wrap_mul")) {
    _if461 = "*";
  } else {
  const char* _if460 = {0};
  if (dirt_str_eq(mname, "bit_xor")) {
    _if460 = "^";
  } else {
  const char* _if459 = {0};
  if (dirt_str_eq(mname, "bit_and")) {
    _if459 = "&";
  } else {
    _if459 = "|";
  }
    _if460 = _if459;
  }
    _if461 = _if460;
  }
    _if462 = _if461;
  }
    _if463 = _if462;
  }
  __auto_type op = _if463;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " ("), cty), ")("), a0), ")))");
  uint64_t _sa464 = (uint64_t)(fuel);
  uint64_t _sb465 = (uint64_t)(1ULL);
  __auto_type _ta466 = ((_sa464 < _sb465) ? (uint64_t)0 : (uint64_t)(_sa464 - _sb465));
  __auto_type _ta467 = 11ULL;
  __auto_type _ta468 = ts;
  __auto_type _ta469 = (ar).pos;
  __auto_type _ta470 = syms;
  __auto_type _ta471 = vtypes;
  __auto_type _ta472 = (ar).counter;
  __auto_type _ta473 = call;
  __auto_type _ta474 = lhs_ty;
  __auto_type _ta475 = st;
  __auto_type _ta476 = "";
  fuel = _ta466;
  mode = _ta467;
  ts = _ta468;
  pos = _ta469;
  syms = _ta470;
  vtypes = _ta471;
  counter = _ta472;
  lhs_expr = _ta473;
  lhs_ty = _ta474;
  lhs_stmts = _ta475;
  aux_s = _ta476;
  goto _tco;
    _if477 = (ExprRes){0};
  }
    _if478 = _if477;
  }
    _if479 = _if478;
  }
    _if480 = _if479;
  }
    _if481 = _if480;
  }
    _if483 = _if481;
  } else {
  ExprRes _st482 = {0};
  _st482.pos = (ar).pos;
  _st482.stmts = "";
  _st482.expr = "0";
  _st482.ty = "U64";
  _st482.counter = (ar).counter;
  _st482.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("integer method '", mname), "' requires integer receiver, got '"), lhs_ty), "'"), "");
    _if483 = _st482;
  }
    _if485 = _if483;
  } else {
  ExprRes _st484 = {0};
  _st484.pos = (ar).pos;
  _st484.stmts = "";
  _st484.expr = "0";
  _st484.ty = "U64";
  _st484.counter = (ar).counter;
  _st484.err = fn_u__fmt_diag("UnknownMethod", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("unknown method '", mname), "' on '"), lhs_ty), "'"), "");
    _if485 = _st484;
  }
    _if486 = _if485;
  }
    _if487 = _if486;
  }
    _if488 = _if487;
  }
    _if489 = _if488;
  }
    _if490 = _if489;
  }
    _if491 = _if490;
  }
    _if492 = _if491;
  }
    _if493 = _if492;
  }
    _if494 = _if493;
  }
    _if495 = _if494;
  }
    _if496 = _if495;
  }
    _if497 = _if496;
  }
    _if498 = _if497;
  }
    _if499 = _if498;
  }
    _if500 = _if499;
  }
    _if501 = _if500;
  }
    _if502 = _if501;
  }
    _if503 = _if502;
  }
    _if504 = _if503;
  }
    _if505 = _if504;
  }
    _if519 = _if505;
  } else {
  __auto_type key = dirt_str_concat(dirt_str_concat(lhs_ty, "."), mname);
  __auto_type fty = dirt_map_get_str((syms).struct_fields, key);
  __auto_type fexpr = dirt_str_concat(dirt_str_concat(dirt_str_concat("(", lhs_expr), ")."), mname);
  uint64_t _sa506 = (uint64_t)(fuel);
  uint64_t _sb507 = (uint64_t)(1ULL);
  __auto_type _ta508 = ((_sa506 < _sb507) ? (uint64_t)0 : (uint64_t)(_sa506 - _sb507));
  __auto_type _ta509 = 11ULL;
  __auto_type _ta510 = ts;
  __auto_type _ta511 = p_after_m;
  __auto_type _ta512 = syms;
  __auto_type _ta513 = vtypes;
  __auto_type _ta514 = counter;
  __auto_type _ta515 = fexpr;
  __auto_type _ta516 = fty;
  __auto_type _ta517 = lhs_stmts;
  __auto_type _ta518 = "";
  fuel = _ta508;
  mode = _ta509;
  ts = _ta510;
  pos = _ta511;
  syms = _ta512;
  vtypes = _ta513;
  counter = _ta514;
  lhs_expr = _ta515;
  lhs_ty = _ta516;
  lhs_stmts = _ta517;
  aux_s = _ta518;
  goto _tco;
    _if519 = (ExprRes){0};
  }
    _if541 = _if519;
  } else {
  ExprRes _if540 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 28ULL)) {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _if538 = {0};
  if ((dirt_str_starts_with(lhs_ty, "Result<") == false)) {
  ExprRes _st520 = {0};
  _st520.pos = pos;
  _st520.stmts = "";
  _st520.expr = "0";
  _st520.ty = "U64";
  _st520.counter = counter;
  _st520.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("'?' requires Result<T, E>, got '", lhs_ty), "'"), "");
    _if538 = _st520;
  } else {
  ExprRes _if537 = {0};
  if ((dirt_str_starts_with(cur_ret, "Result<") == false)) {
  ExprRes _st521 = {0};
  _st521.pos = pos;
  _st521.stmts = "";
  _st521.expr = "0";
  _st521.ty = "U64";
  _st521.counter = counter;
  _st521.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("'?' requires enclosing fn to return Result<..., E>, got '", cur_ret), "'"), "");
    _if537 = _st521;
  } else {
  ExprRes _if536 = {0};
  if ((!dirt_str_eq(fn_u__res_err_ty(lhs_ty), fn_u__res_err_ty(cur_ret)))) {
  ExprRes _st522 = {0};
  _st522.pos = pos;
  _st522.stmts = "";
  _st522.expr = "0";
  _st522.ty = "U64";
  _st522.counter = counter;
  _st522.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("'?' error type '", fn_u__res_err_ty(lhs_ty)), "' does not match fn error type '"), fn_u__res_err_ty(cur_ret)), "'"), "");
    _if536 = _st522;
  } else {
  __auto_type tv = dirt_str_concat("_try", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type ev = dirt_str_concat("_terr", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type unw = dirt_map_get_str(vtypes, "$prov_unwind");
  __auto_type ok_ty = fn_u__res_ok_ty(lhs_ty);
  __auto_type try_st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, "  __auto_type "), tv), " = "), lhs_expr), ";\n"), "  if (!"), tv), ".is_ok) {\n"), unw), "    "), fn_u__c_type_of(cur_ret)), " "), ev), " = {0};\n"), "    "), ev), ".is_ok = false;\n"), "    "), ev), ".data.err = "), tv), ".data.err;\n"), "    return "), ev), ";\n  }\n");
  uint64_t _sa523 = (uint64_t)(fuel);
  uint64_t _sb524 = (uint64_t)(1ULL);
  __auto_type _ta525 = ((_sa523 < _sb524) ? (uint64_t)0 : (uint64_t)(_sa523 - _sb524));
  __auto_type _ta526 = 11ULL;
  __auto_type _ta527 = ts;
  __auto_type _ta528 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta529 = syms;
  __auto_type _ta530 = vtypes;
  __auto_type _ta531 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta532 = dirt_str_concat(tv, ".data.ok");
  __auto_type _ta533 = ok_ty;
  __auto_type _ta534 = try_st;
  __auto_type _ta535 = "";
  fuel = _ta525;
  mode = _ta526;
  ts = _ta527;
  pos = _ta528;
  syms = _ta529;
  vtypes = _ta530;
  counter = _ta531;
  lhs_expr = _ta532;
  lhs_ty = _ta533;
  lhs_stmts = _ta534;
  aux_s = _ta535;
  goto _tco;
    _if536 = (ExprRes){0};
  }
    _if537 = _if536;
  }
    _if538 = _if537;
  }
    _if540 = _if538;
  } else {
  ExprRes _st539 = {0};
  _st539.pos = pos;
  _st539.stmts = lhs_stmts;
  _st539.expr = lhs_expr;
  _st539.ty = lhs_ty;
  _st539.counter = counter;
  _st539.err = "";
    _if540 = _st539;
  }
    _if541 = _if540;
  }
    _if971 = _if541;
  } else {
  ExprRes _if970 = {0};
  if ((mode == 12ULL)) {
  ExprRes _if554 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st542 = {0};
  _st542.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st542.stmts = lhs_stmts;
  _st542.expr = lhs_expr;
  _st542.ty = lhs_ty;
  _st542.counter = counter;
  _st542.err = "";
    _if554 = _st542;
  } else {
  __auto_type ntv = dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(ntv);
  uint64_t _sa543 = (uint64_t)(fuel);
  uint64_t _sb544 = (uint64_t)(1ULL);
  __auto_type r0 = fn_u__emit_expr(((_sa543 < _sb544) ? (uint64_t)0 : (uint64_t)(_sa543 - _sb544)), 1ULL, ts, pos, syms, ntv, counter, "", "", "", "");
  ExprRes _if553 = {0};
  if ((!dirt_str_eq((r0).err, ""))) {
    _if553 = r0;
  } else {
  uint64_t _if545 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r0).pos) == 10ULL)) {
    _if545 = ((uint64_t)((uint64_t)((r0).pos) + (uint64_t)(1ULL)));
  } else {
    _if545 = (r0).pos;
  }
  __auto_type p1 = _if545;
  ExprRes _if552 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 5ULL)) {
  ExprRes _st546 = {0};
  _st546.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st546.stmts = (r0).stmts;
  _st546.expr = (r0).expr;
  _st546.ty = "";
  _st546.counter = (r0).counter;
  _st546.err = "";
    _if552 = _st546;
  } else {
  uint64_t _sa547 = (uint64_t)(fuel);
  uint64_t _sb548 = (uint64_t)(1ULL);
  __auto_type r1 = fn_u__emit_expr(((_sa547 < _sb548) ? (uint64_t)0 : (uint64_t)(_sa547 - _sb548)), 1ULL, ts, p1, syms, ntv, (r0).counter, "", "", "", "");
  ExprRes _if551 = {0};
  if ((!dirt_str_eq((r1).err, ""))) {
    _if551 = r1;
  } else {
  uint64_t _if549 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r1).pos) == 10ULL)) {
    _if549 = ((uint64_t)((uint64_t)((r1).pos) + (uint64_t)(1ULL)));
  } else {
    _if549 = (r1).pos;
  }
  __auto_type p2 = _if549;
  ExprRes _st550 = {0};
  _st550.pos = ((uint64_t)((uint64_t)(p2) + (uint64_t)(1ULL)));
  _st550.stmts = dirt_str_concat((r0).stmts, (r1).stmts);
  _st550.expr = (r0).expr;
  _st550.ty = (r1).expr;
  _st550.counter = (r1).counter;
  _st550.err = "";
    _if551 = _st550;
  }
    _if552 = _if551;
  }
    _if553 = _if552;
  }
    _if554 = _if553;
  }
    _if970 = _if554;
  } else {
  ExprRes _if969 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if574 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st555 = {0};
  _st555.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st555.stmts = lhs_stmts;
  _st555.expr = lhs_expr;
  _st555.ty = "";
  _st555.counter = counter;
  _st555.err = "";
    _if574 = _st555;
  } else {
  uint64_t _sa556 = (uint64_t)(fuel);
  uint64_t _sb557 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa556 < _sb557) ? (uint64_t)0 : (uint64_t)(_sa556 - _sb557)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if573 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if573 = ar;
  } else {
  const char* _if558 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if558 = "";
  } else {
    _if558 = ", ";
  }
  __auto_type sep = _if558;
  __auto_type next_csv = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  uint64_t _if559 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if559 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if559 = (ar).pos;
  }
  __auto_type p1 = _if559;
  uint64_t _sa560 = (uint64_t)(fuel);
  uint64_t _sb561 = (uint64_t)(1ULL);
  __auto_type _ta562 = ((_sa560 < _sb561) ? (uint64_t)0 : (uint64_t)(_sa560 - _sb561));
  __auto_type _ta563 = 13ULL;
  __auto_type _ta564 = ts;
  __auto_type _ta565 = p1;
  __auto_type _ta566 = syms;
  __auto_type _ta567 = vtypes;
  __auto_type _ta568 = (ar).counter;
  __auto_type _ta569 = next_csv;
  __auto_type _ta570 = "";
  __auto_type _ta571 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta572 = "";
  fuel = _ta562;
  mode = _ta563;
  ts = _ta564;
  pos = _ta565;
  syms = _ta566;
  vtypes = _ta567;
  counter = _ta568;
  lhs_expr = _ta569;
  lhs_ty = _ta570;
  lhs_stmts = _ta571;
  aux_s = _ta572;
  goto _tco;
    _if573 = (ExprRes){0};
  }
    _if574 = _if573;
  }
    _if969 = _if574;
  } else {
  ExprRes _if968 = {0};
  if ((mode == 16ULL)) {
  ExprRes _if594 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st575 = {0};
  _st575.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st575.stmts = dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, lhs_expr), lhs_ty), "  goto _tco;\n");
  _st575.expr = "";
  _st575.ty = "";
  _st575.counter = counter;
  _st575.err = "";
    _if594 = _st575;
  } else {
  uint64_t _sa576 = (uint64_t)(fuel);
  uint64_t _sb577 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa576 < _sb577) ? (uint64_t)0 : (uint64_t)(_sa576 - _sb577)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if593 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if593 = ar;
  } else {
  __auto_type end_c = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  __auto_type pname = dirt_str_slice(aux_s, 0ULL, end_c);
  const char* _if578 = {0};
  if ((end_c < dirt_str_len(aux_s))) {
    _if578 = dirt_str_slice(aux_s, ((uint64_t)((uint64_t)(end_c) + (uint64_t)(1ULL))), dirt_str_len(aux_s));
  } else {
    _if578 = "";
  }
  __auto_type rest_p = _if578;
  __auto_type tv = dirt_str_concat("_ta", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type ntemps = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_expr, "  __auto_type "), tv), " = "), (ar).expr), ";\n");
  __auto_type nasgns = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_ty, "  "), pname), " = "), tv), ";\n");
  uint64_t _if579 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if579 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if579 = (ar).pos;
  }
  __auto_type p1 = _if579;
  uint64_t _sa580 = (uint64_t)(fuel);
  uint64_t _sb581 = (uint64_t)(1ULL);
  __auto_type _ta582 = ((_sa580 < _sb581) ? (uint64_t)0 : (uint64_t)(_sa580 - _sb581));
  __auto_type _ta583 = 16ULL;
  __auto_type _ta584 = ts;
  __auto_type _ta585 = p1;
  __auto_type _ta586 = syms;
  __auto_type _ta587 = vtypes;
  __auto_type _ta588 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta589 = ntemps;
  __auto_type _ta590 = nasgns;
  __auto_type _ta591 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta592 = rest_p;
  fuel = _ta582;
  mode = _ta583;
  ts = _ta584;
  pos = _ta585;
  syms = _ta586;
  vtypes = _ta587;
  counter = _ta588;
  lhs_expr = _ta589;
  lhs_ty = _ta590;
  lhs_stmts = _ta591;
  aux_s = _ta592;
  goto _tco;
    _if593 = (ExprRes){0};
  }
    _if594 = _if593;
  }
    _if968 = _if594;
  } else {
  ExprRes _if967 = {0};
  if ((mode == 14ULL)) {
  ExprRes _if629 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st595 = {0};
  _st595.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st595.stmts = lhs_stmts;
  _st595.expr = lhs_expr;
  _st595.ty = "";
  _st595.counter = counter;
  _st595.err = "";
    _if629 = _st595;
  } else {
  __auto_type fname = dirt_array_get_str((ts).texts, pos);
  __auto_type p_after_f = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  ExprRes _if628 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 11ULL)) {
  uint64_t _sa596 = (uint64_t)(fuel);
  uint64_t _sb597 = (uint64_t)(1ULL);
  __auto_type fv = fn_u__emit_expr(((_sa596 < _sb597) ? (uint64_t)0 : (uint64_t)(_sa596 - _sb597)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if612 = {0};
  if ((!dirt_str_eq((fv).err, ""))) {
    _if612 = fv;
  } else {
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), (fv).expr), ";\n");
  uint64_t _if598 = {0};
  if ((dirt_array_get_u64((ts).kinds, (fv).pos) == 10ULL)) {
    _if598 = ((uint64_t)((uint64_t)((fv).pos) + (uint64_t)(1ULL)));
  } else {
    _if598 = (fv).pos;
  }
  __auto_type p1 = _if598;
  uint64_t _sa599 = (uint64_t)(fuel);
  uint64_t _sb600 = (uint64_t)(1ULL);
  __auto_type _ta601 = ((_sa599 < _sb600) ? (uint64_t)0 : (uint64_t)(_sa599 - _sb600));
  __auto_type _ta602 = 14ULL;
  __auto_type _ta603 = ts;
  __auto_type _ta604 = p1;
  __auto_type _ta605 = syms;
  __auto_type _ta606 = vtypes;
  __auto_type _ta607 = (fv).counter;
  __auto_type _ta608 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta609 = "";
  __auto_type _ta610 = dirt_str_concat(lhs_stmts, (fv).stmts);
  __auto_type _ta611 = aux_s;
  fuel = _ta601;
  mode = _ta602;
  ts = _ta603;
  pos = _ta604;
  syms = _ta605;
  vtypes = _ta606;
  counter = _ta607;
  lhs_expr = _ta608;
  lhs_ty = _ta609;
  lhs_stmts = _ta610;
  aux_s = _ta611;
  goto _tco;
    _if612 = (ExprRes){0};
  }
    _if628 = _if612;
  } else {
  const char* _if613 = {0};
  if (dirt_map_contains(vtypes, dirt_str_concat("$cvar:", fname))) {
    _if613 = dirt_map_get_str(vtypes, dirt_str_concat("$cvar:", fname));
  } else {
    _if613 = fname;
  }
  __auto_type cval = _if613;
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), cval), ";\n");
  uint64_t _if614 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 10ULL)) {
    _if614 = ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL)));
  } else {
    _if614 = p_after_f;
  }
  __auto_type p1 = _if614;
  uint64_t _sa615 = (uint64_t)(fuel);
  uint64_t _sb616 = (uint64_t)(1ULL);
  __auto_type _ta617 = ((_sa615 < _sb616) ? (uint64_t)0 : (uint64_t)(_sa615 - _sb616));
  __auto_type _ta618 = 14ULL;
  __auto_type _ta619 = ts;
  __auto_type _ta620 = p1;
  __auto_type _ta621 = syms;
  __auto_type _ta622 = vtypes;
  __auto_type _ta623 = counter;
  __auto_type _ta624 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta625 = "";
  __auto_type _ta626 = lhs_stmts;
  __auto_type _ta627 = aux_s;
  fuel = _ta617;
  mode = _ta618;
  ts = _ta619;
  pos = _ta620;
  syms = _ta621;
  vtypes = _ta622;
  counter = _ta623;
  lhs_expr = _ta624;
  lhs_ty = _ta625;
  lhs_stmts = _ta626;
  aux_s = _ta627;
  goto _tco;
    _if628 = (ExprRes){0};
  }
    _if629 = _if628;
  }
    _if967 = _if629;
  } else {
  ExprRes _if966 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if770 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st630 = {0};
  _st630.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st630.stmts = lhs_stmts;
  _st630.expr = lhs_expr;
  _st630.ty = lhs_ty;
  _st630.counter = counter;
  _st630.err = "";
    _if770 = _st630;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  __auto_type pk = dirt_array_get_u64((ts).kinds, pos);
  __auto_type is_first = dirt_str_eq(lhs_stmts, "");
  const char* _if631 = {0};
  if (is_first) {
    _if631 = "if";
  } else {
    _if631 = "else if";
  }
  __auto_type pfx = _if631;
  ExprRes _if769 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  uint64_t _sa632 = (uint64_t)(fuel);
  uint64_t _sb633 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa632 < _sb633) ? (uint64_t)0 : (uint64_t)(_sa632 - _sb633)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if650 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if650 = br;
  } else {
  const char* _if634 = {0};
  if (is_first) {
    _if634 = "  {\n";
  } else {
    _if634 = "  else {\n";
  }
  __auto_type hdr = _if634;
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(hdr, (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if635 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if635 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if635 = (br).pos;
  }
  __auto_type p1 = _if635;
  const char* _if636 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if636 = (br).ty;
  } else {
    _if636 = lhs_ty;
  }
  __auto_type rty = _if636;
  uint64_t _sa637 = (uint64_t)(fuel);
  uint64_t _sb638 = (uint64_t)(1ULL);
  __auto_type _ta639 = ((_sa637 < _sb638) ? (uint64_t)0 : (uint64_t)(_sa637 - _sb638));
  __auto_type _ta640 = 15ULL;
  __auto_type _ta641 = ts;
  __auto_type _ta642 = p1;
  __auto_type _ta643 = syms;
  __auto_type _ta644 = vtypes;
  __auto_type _ta645 = (br).counter;
  __auto_type _ta646 = lhs_expr;
  __auto_type _ta647 = rty;
  __auto_type _ta648 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta649 = aux_s;
  fuel = _ta639;
  mode = _ta640;
  ts = _ta641;
  pos = _ta642;
  syms = _ta643;
  vtypes = _ta644;
  counter = _ta645;
  lhs_expr = _ta646;
  lhs_ty = _ta647;
  lhs_stmts = _ta648;
  aux_s = _ta649;
  goto _tco;
    _if650 = (ExprRes){0};
  }
    _if769 = _if650;
  } else {
  ExprRes _if768 = {0};
  if ((pk == 2ULL)) {
  __auto_type nval = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(p_tok)));
  uint64_t _sa651 = (uint64_t)(fuel);
  uint64_t _sb652 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa651 < _sb652) ? (uint64_t)0 : (uint64_t)(_sa651 - _sb652)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if668 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if668 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), " == "), nval), "ULL) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if653 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if653 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if653 = (br).pos;
  }
  __auto_type p1 = _if653;
  const char* _if654 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if654 = (br).ty;
  } else {
    _if654 = lhs_ty;
  }
  __auto_type rty = _if654;
  uint64_t _sa655 = (uint64_t)(fuel);
  uint64_t _sb656 = (uint64_t)(1ULL);
  __auto_type _ta657 = ((_sa655 < _sb656) ? (uint64_t)0 : (uint64_t)(_sa655 - _sb656));
  __auto_type _ta658 = 15ULL;
  __auto_type _ta659 = ts;
  __auto_type _ta660 = p1;
  __auto_type _ta661 = syms;
  __auto_type _ta662 = vtypes;
  __auto_type _ta663 = (br).counter;
  __auto_type _ta664 = lhs_expr;
  __auto_type _ta665 = rty;
  __auto_type _ta666 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta667 = aux_s;
  fuel = _ta657;
  mode = _ta658;
  ts = _ta659;
  pos = _ta660;
  syms = _ta661;
  vtypes = _ta662;
  counter = _ta663;
  lhs_expr = _ta664;
  lhs_ty = _ta665;
  lhs_stmts = _ta666;
  aux_s = _ta667;
  goto _tco;
    _if668 = (ExprRes){0};
  }
    _if768 = _if668;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type scr_ty = dirt_map_get_str(vtypes, "$scr_ty");
  ExprRes _if767 = {0};
  if (((dirt_str_eq(p_tok, "Option") && dirt_str_eq(vname, "Some")) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 4ULL))) {
  __auto_type bname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))));
  __auto_type ity = fn_u__opt_inner(scr_ty);
  __auto_type avt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(ity));
  dirt_rc_retain(avt0);
  DirtMap* _if669 = {0};
  if (fn_u__is_copy_type(ity)) {
    _if669 = dirt_map_insert(avt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if669 = avt0;
  }
  __auto_type avt = _if669;
  dirt_rc_retain(avt);
  uint64_t _sa670 = (uint64_t)(fuel);
  uint64_t _sb671 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa670 < _sb671) ? (uint64_t)0 : (uint64_t)(_sa670 - _sb671)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(7ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if687 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if687 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".is_some) {\n    __auto_type "), bname), " = "), lhs_expr), ".val;\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if672 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if672 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if672 = (br).pos;
  }
  __auto_type p1 = _if672;
  const char* _if673 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if673 = (br).ty;
  } else {
    _if673 = lhs_ty;
  }
  __auto_type rty = _if673;
  uint64_t _sa674 = (uint64_t)(fuel);
  uint64_t _sb675 = (uint64_t)(1ULL);
  __auto_type _ta676 = ((_sa674 < _sb675) ? (uint64_t)0 : (uint64_t)(_sa674 - _sb675));
  __auto_type _ta677 = 15ULL;
  __auto_type _ta678 = ts;
  __auto_type _ta679 = p1;
  __auto_type _ta680 = syms;
  __auto_type _ta681 = vtypes;
  __auto_type _ta682 = (br).counter;
  __auto_type _ta683 = lhs_expr;
  __auto_type _ta684 = rty;
  __auto_type _ta685 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta686 = aux_s;
  fuel = _ta676;
  mode = _ta677;
  ts = _ta678;
  pos = _ta679;
  syms = _ta680;
  vtypes = _ta681;
  counter = _ta682;
  lhs_expr = _ta683;
  lhs_ty = _ta684;
  lhs_stmts = _ta685;
  aux_s = _ta686;
  goto _tco;
    _if687 = (ExprRes){0};
  }
    _if767 = _if687;
  } else {
  ExprRes _if766 = {0};
  if ((dirt_str_eq(p_tok, "Option") && dirt_str_eq(vname, "None"))) {
  uint64_t _sa688 = (uint64_t)(fuel);
  uint64_t _sb689 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa688 < _sb689) ? (uint64_t)0 : (uint64_t)(_sa688 - _sb689)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if705 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if705 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " (!"), lhs_expr), ".is_some) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if690 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if690 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if690 = (br).pos;
  }
  __auto_type p1 = _if690;
  const char* _if691 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if691 = (br).ty;
  } else {
    _if691 = lhs_ty;
  }
  __auto_type rty = _if691;
  uint64_t _sa692 = (uint64_t)(fuel);
  uint64_t _sb693 = (uint64_t)(1ULL);
  __auto_type _ta694 = ((_sa692 < _sb693) ? (uint64_t)0 : (uint64_t)(_sa692 - _sb693));
  __auto_type _ta695 = 15ULL;
  __auto_type _ta696 = ts;
  __auto_type _ta697 = p1;
  __auto_type _ta698 = syms;
  __auto_type _ta699 = vtypes;
  __auto_type _ta700 = (br).counter;
  __auto_type _ta701 = lhs_expr;
  __auto_type _ta702 = rty;
  __auto_type _ta703 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta704 = aux_s;
  fuel = _ta694;
  mode = _ta695;
  ts = _ta696;
  pos = _ta697;
  syms = _ta698;
  vtypes = _ta699;
  counter = _ta700;
  lhs_expr = _ta701;
  lhs_ty = _ta702;
  lhs_stmts = _ta703;
  aux_s = _ta704;
  goto _tco;
    _if705 = (ExprRes){0};
  }
    _if766 = _if705;
  } else {
  ExprRes _if765 = {0};
  if (((dirt_str_eq(p_tok, "Result") && ((dirt_str_eq(vname, "Ok") || dirt_str_eq(vname, "Err")))) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 4ULL))) {
  __auto_type bname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))));
  __auto_type is_ok_arm = dirt_str_eq(vname, "Ok");
  const char* _if706 = {0};
  if (is_ok_arm) {
    _if706 = fn_u__res_ok_ty(scr_ty);
  } else {
    _if706 = fn_u__res_err_ty(scr_ty);
  }
  __auto_type ity = _if706;
  __auto_type avt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(ity));
  dirt_rc_retain(avt0);
  DirtMap* _if707 = {0};
  if (fn_u__is_copy_type(ity)) {
    _if707 = dirt_map_insert(avt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if707 = avt0;
  }
  __auto_type avt = _if707;
  dirt_rc_retain(avt);
  uint64_t _sa708 = (uint64_t)(fuel);
  uint64_t _sb709 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa708 < _sb709) ? (uint64_t)0 : (uint64_t)(_sa708 - _sb709)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(7ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if727 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if727 = br;
  } else {
  const char* _if710 = {0};
  if (is_ok_arm) {
    _if710 = dirt_str_concat(lhs_expr, ".is_ok");
  } else {
    _if710 = dirt_str_concat(dirt_str_concat("!", lhs_expr), ".is_ok");
  }
  __auto_type cond = _if710;
  const char* _if711 = {0};
  if (is_ok_arm) {
    _if711 = ".data.ok";
  } else {
    _if711 = ".data.err";
  }
  __auto_type fld = _if711;
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), cond), ") {\n    __auto_type "), bname), " = "), lhs_expr), fld), ";\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if712 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if712 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if712 = (br).pos;
  }
  __auto_type p1 = _if712;
  const char* _if713 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if713 = (br).ty;
  } else {
    _if713 = lhs_ty;
  }
  __auto_type rty = _if713;
  uint64_t _sa714 = (uint64_t)(fuel);
  uint64_t _sb715 = (uint64_t)(1ULL);
  __auto_type _ta716 = ((_sa714 < _sb715) ? (uint64_t)0 : (uint64_t)(_sa714 - _sb715));
  __auto_type _ta717 = 15ULL;
  __auto_type _ta718 = ts;
  __auto_type _ta719 = p1;
  __auto_type _ta720 = syms;
  __auto_type _ta721 = vtypes;
  __auto_type _ta722 = (br).counter;
  __auto_type _ta723 = lhs_expr;
  __auto_type _ta724 = rty;
  __auto_type _ta725 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta726 = aux_s;
  fuel = _ta716;
  mode = _ta717;
  ts = _ta718;
  pos = _ta719;
  syms = _ta720;
  vtypes = _ta721;
  counter = _ta722;
  lhs_expr = _ta723;
  lhs_ty = _ta724;
  lhs_stmts = _ta725;
  aux_s = _ta726;
  goto _tco;
    _if727 = (ExprRes){0};
  }
    _if765 = _if727;
  } else {
  ExprRes _if764 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 6ULL)) {
  __auto_type pr = fn_u__parse_pat_fields(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), dirt_str_concat(dirt_str_concat(p_tok, "::"), vname), lhs_expr, vname, syms, vtypes, "");
  uint64_t _sa728 = (uint64_t)(fuel);
  uint64_t _sb729 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa728 < _sb729) ? (uint64_t)0 : (uint64_t)(_sa728 - _sb729)), 1ULL, ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, counter, "", "", "", "");
  ExprRes _if745 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if745 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (pr).stmts), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if730 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if730 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if730 = (br).pos;
  }
  __auto_type p1 = _if730;
  const char* _if731 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if731 = (br).ty;
  } else {
    _if731 = lhs_ty;
  }
  __auto_type rty = _if731;
  uint64_t _sa732 = (uint64_t)(fuel);
  uint64_t _sb733 = (uint64_t)(1ULL);
  __auto_type _ta734 = ((_sa732 < _sb733) ? (uint64_t)0 : (uint64_t)(_sa732 - _sb733));
  __auto_type _ta735 = 15ULL;
  __auto_type _ta736 = ts;
  __auto_type _ta737 = p1;
  __auto_type _ta738 = syms;
  __auto_type _ta739 = vtypes;
  __auto_type _ta740 = (br).counter;
  __auto_type _ta741 = lhs_expr;
  __auto_type _ta742 = rty;
  __auto_type _ta743 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta744 = aux_s;
  fuel = _ta734;
  mode = _ta735;
  ts = _ta736;
  pos = _ta737;
  syms = _ta738;
  vtypes = _ta739;
  counter = _ta740;
  lhs_expr = _ta741;
  lhs_ty = _ta742;
  lhs_stmts = _ta743;
  aux_s = _ta744;
  goto _tco;
    _if745 = (ExprRes){0};
  }
    _if764 = _if745;
  } else {
  uint64_t _sa746 = (uint64_t)(fuel);
  uint64_t _sb747 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa746 < _sb747) ? (uint64_t)0 : (uint64_t)(_sa746 - _sb747)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if763 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if763 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if748 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if748 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if748 = (br).pos;
  }
  __auto_type p1 = _if748;
  const char* _if749 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if749 = (br).ty;
  } else {
    _if749 = lhs_ty;
  }
  __auto_type rty = _if749;
  uint64_t _sa750 = (uint64_t)(fuel);
  uint64_t _sb751 = (uint64_t)(1ULL);
  __auto_type _ta752 = ((_sa750 < _sb751) ? (uint64_t)0 : (uint64_t)(_sa750 - _sb751));
  __auto_type _ta753 = 15ULL;
  __auto_type _ta754 = ts;
  __auto_type _ta755 = p1;
  __auto_type _ta756 = syms;
  __auto_type _ta757 = vtypes;
  __auto_type _ta758 = (br).counter;
  __auto_type _ta759 = lhs_expr;
  __auto_type _ta760 = rty;
  __auto_type _ta761 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta762 = aux_s;
  fuel = _ta752;
  mode = _ta753;
  ts = _ta754;
  pos = _ta755;
  syms = _ta756;
  vtypes = _ta757;
  counter = _ta758;
  lhs_expr = _ta759;
  lhs_ty = _ta760;
  lhs_stmts = _ta761;
  aux_s = _ta762;
  goto _tco;
    _if763 = (ExprRes){0};
  }
    _if764 = _if763;
  }
    _if765 = _if764;
  }
    _if766 = _if765;
  }
    _if767 = _if766;
  }
    _if768 = _if767;
  }
    _if769 = _if768;
  }
    _if770 = _if769;
  }
    _if966 = _if770;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if965 = {0};
  if ((k == 2ULL)) {
  __auto_type canon = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  ExprRes _st771 = {0};
  _st771.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st771.stmts = "";
  _st771.expr = dirt_str_concat(canon, "ULL");
  _st771.ty = "U64";
  _st771.counter = counter;
  _st771.err = "";
    _if965 = _st771;
  } else {
  ExprRes _if964 = {0};
  if ((k == 34ULL)) {
  ExprRes _st772 = {0};
  _st772.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st772.stmts = "";
  _st772.expr = txt;
  _st772.ty = "F64";
  _st772.counter = counter;
  _st772.err = "";
    _if964 = _st772;
  } else {
  ExprRes _if963 = {0};
  if ((k == 29ULL)) {
  uint64_t _sa773 = (uint64_t)(fuel);
  uint64_t _sb774 = (uint64_t)(1ULL);
  __auto_type ur = fn_u__emit_expr(((_sa773 < _sb774) ? (uint64_t)0 : (uint64_t)(_sa773 - _sb774)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if778 = {0};
  if ((!dirt_str_eq((ur).err, ""))) {
    _if778 = ur;
  } else {
  ExprRes _if777 = {0};
  if ((!dirt_str_eq((ur).ty, "Bool"))) {
  ExprRes _st775 = {0};
  _st775.pos = pos;
  _st775.stmts = "";
  _st775.expr = "0";
  _st775.ty = "U64";
  _st775.counter = (ur).counter;
  _st775.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("unary '!' requires Bool, got '", (ur).ty), "'"), "");
    _if777 = _st775;
  } else {
  ExprRes _st776 = {0};
  _st776.pos = (ur).pos;
  _st776.stmts = (ur).stmts;
  _st776.expr = dirt_str_concat(dirt_str_concat("(!(", (ur).expr), "))");
  _st776.ty = "Bool";
  _st776.counter = (ur).counter;
  _st776.err = "";
    _if777 = _st776;
  }
    _if778 = _if777;
  }
    _if963 = _if778;
  } else {
  ExprRes _if962 = {0};
  if (dirt_str_eq(txt, "for")) {
  __auto_type has_acc = (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 17ULL);
  const char* _if779 = {0};
  if (has_acc) {
    _if779 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  } else {
    _if779 = "";
  }
  __auto_type acc_name = _if779;
  ExprRes _if783 = {0};
  if (has_acc) {
  uint64_t _sa780 = (uint64_t)(fuel);
  uint64_t _sb781 = (uint64_t)(1ULL);
    _if783 = fn_u__emit_expr(((_sa780 < _sb781) ? (uint64_t)0 : (uint64_t)(_sa780 - _sb781)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  } else {
  ExprRes _st782 = {0};
  _st782.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st782.stmts = "";
  _st782.expr = "0";
  _st782.ty = "Unit";
  _st782.counter = counter;
  _st782.err = "";
    _if783 = _st782;
  }
  __auto_type init_r = _if783;
  ExprRes _if810 = {0};
  if ((!dirt_str_eq((init_r).err, ""))) {
    _if810 = init_r;
  } else {
  uint64_t _if784 = {0};
  if ((has_acc && (dirt_array_get_u64((ts).kinds, (init_r).pos) == 13ULL))) {
    _if784 = ((uint64_t)((uint64_t)((init_r).pos) + (uint64_t)(1ULL)));
  } else {
    _if784 = (init_r).pos;
  }
  __auto_type p_iter = _if784;
  __auto_type ivar = dirt_array_get_str((ts).texts, p_iter);
  uint64_t _sa785 = (uint64_t)(fuel);
  uint64_t _sb786 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_expr(((_sa785 < _sb786) ? (uint64_t)0 : (uint64_t)(_sa785 - _sb786)), 1ULL, ts, ((uint64_t)((uint64_t)(p_iter) + (uint64_t)(2ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), (init_r).counter, "", "", "", "");
  ExprRes _if809 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if809 = sr;
  } else {
  ExprRes _if808 = {0};
  if ((dirt_array_get_u64((ts).kinds, (sr).pos) == 33ULL)) {
  uint64_t _sa787 = (uint64_t)(fuel);
  uint64_t _sb788 = (uint64_t)(1ULL);
  __auto_type er = fn_u__emit_expr(((_sa787 < _sb788) ? (uint64_t)0 : (uint64_t)(_sa787 - _sb788)), 1ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), (sr).counter, "", "", "", "");
  ExprRes _if797 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if797 = er;
  } else {
  __auto_type fvt0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, ivar, (uint64_t)(uintptr_t)("U64")), dirt_str_concat("$reuse:", ivar), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(fvt0);
  DirtMap* _if789 = {0};
  if (has_acc) {
    _if789 = dirt_map_insert(dirt_map_insert(fvt0, acc_name, (uint64_t)(uintptr_t)((init_r).ty)), dirt_str_concat("$reuse:", acc_name), (uint64_t)(uintptr_t)("1"));
  } else {
    _if789 = fvt0;
  }
  __auto_type fvt = _if789;
  dirt_rc_retain(fvt);
  uint64_t _sa790 = (uint64_t)(fuel);
  uint64_t _sb791 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa790 < _sb791) ? (uint64_t)0 : (uint64_t)(_sa790 - _sb791)), 0ULL, ts, ((uint64_t)((uint64_t)((er).pos) + (uint64_t)(1ULL))), syms, fvt, (er).counter, "", "", "", "");
  ExprRes _if796 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if796 = br;
  } else {
  __auto_type fs = dirt_str_concat("_fs", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type fe = dirt_str_concat("_fe", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL))))));
  const char* _if792 = {0};
  if (has_acc) {
    _if792 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((init_r).stmts, "  "), fn_u__c_type_of((init_r).ty)), " "), acc_name), " = "), (init_r).expr), ";\n");
  } else {
    _if792 = "";
  }
  __auto_type acc_decl = _if792;
  const char* _if793 = {0};
  if (has_acc) {
    _if793 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    ", acc_name), " = "), (br).expr), ";\n");
  } else {
    _if793 = dirt_str_concat(dirt_str_concat("    (void)(", (br).expr), ");\n");
  }
  __auto_type upd = _if793;
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(acc_decl, (sr).stmts), (er).stmts), "  uint64_t "), fs), " = (uint64_t)("), (sr).expr), ");\n"), "  uint64_t "), fe), " = (uint64_t)("), (er).expr), ");\n"), "  for (uint64_t "), ivar), " = "), fs), "; "), ivar), " < "), fe), "; "), ivar), "++) {\n"), (br).stmts), upd), "  }\n");
  const char* _if794 = {0};
  if (has_acc) {
    _if794 = acc_name;
  } else {
    _if794 = "0";
  }
  __auto_type out_e = _if794;
  ExprRes _st795 = {0};
  _st795.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st795.stmts = code;
  _st795.expr = out_e;
  _st795.ty = (init_r).ty;
  _st795.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(2ULL)));
  _st795.err = "";
    _if796 = _st795;
  }
    _if797 = _if796;
  }
    _if808 = _if797;
  } else {
  const char* _if798 = {0};
  if (dirt_str_starts_with((sr).ty, "Array<")) {
    _if798 = fn_u__arr_inner((sr).ty);
  } else {
    _if798 = "U64";
  }
  __auto_type ety = _if798;
  __auto_type fvt0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, ivar, (uint64_t)(uintptr_t)(ety)), dirt_str_concat("$reuse:", ivar), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(fvt0);
  DirtMap* _if799 = {0};
  if (has_acc) {
    _if799 = dirt_map_insert(dirt_map_insert(fvt0, acc_name, (uint64_t)(uintptr_t)((init_r).ty)), dirt_str_concat("$reuse:", acc_name), (uint64_t)(uintptr_t)("1"));
  } else {
    _if799 = fvt0;
  }
  __auto_type fvt = _if799;
  dirt_rc_retain(fvt);
  uint64_t _sa800 = (uint64_t)(fuel);
  uint64_t _sb801 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa800 < _sb801) ? (uint64_t)0 : (uint64_t)(_sa800 - _sb801)), 0ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, fvt, (sr).counter, "", "", "", "");
  ExprRes _if807 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if807 = br;
  } else {
  __auto_type fa = dirt_str_concat("_fa", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type fi = dirt_str_concat("_fi", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL))))));
  const char* _if802 = {0};
  if (has_acc) {
    _if802 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((init_r).stmts, "  "), fn_u__c_type_of((init_r).ty)), " "), acc_name), " = "), (init_r).expr), ";\n");
  } else {
    _if802 = "";
  }
  __auto_type acc_decl = _if802;
  const char* _if803 = {0};
  if (dirt_str_eq(ety, "String")) {
    _if803 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", fa), ", "), fi), ")");
  } else {
    _if803 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_u64(", fa), ", "), fi), ")");
  }
  __auto_type getter = _if803;
  const char* _if804 = {0};
  if (has_acc) {
    _if804 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    ", acc_name), " = "), (br).expr), ";\n");
  } else {
    _if804 = dirt_str_concat(dirt_str_concat("    (void)(", (br).expr), ");\n");
  }
  __auto_type upd = _if804;
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(acc_decl, (sr).stmts), "  DirtArray* "), fa), " = "), (sr).expr), ";\n"), "  for (uint64_t "), fi), " = 0; "), fi), " < dirt_array_len("), fa), "); "), fi), "++) {\n"), "    "), fn_u__c_type_of(ety)), " "), ivar), " = "), getter), ";\n"), (br).stmts), upd), "  }\n");
  const char* _if805 = {0};
  if (has_acc) {
    _if805 = acc_name;
  } else {
    _if805 = "0";
  }
  __auto_type out_e = _if805;
  ExprRes _st806 = {0};
  _st806.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st806.stmts = code;
  _st806.expr = out_e;
  _st806.ty = (init_r).ty;
  _st806.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(2ULL)));
  _st806.err = "";
    _if807 = _st806;
  }
    _if808 = _if807;
  }
    _if809 = _if808;
  }
    _if810 = _if809;
  }
    _if962 = _if810;
  } else {
  ExprRes _if961 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st811 = {0};
  _st811.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st811.stmts = "";
  _st811.expr = dirt_str_concat(dirt_str_concat("(-", num), "LL)");
  _st811.ty = "I64";
  _st811.counter = counter;
  _st811.err = "";
    _if961 = _st811;
  } else {
  ExprRes _if960 = {0};
  if ((k == 3ULL)) {
  ExprRes _st812 = {0};
  _st812.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st812.stmts = "";
  _st812.expr = txt;
  _st812.ty = "String";
  _st812.counter = counter;
  _st812.err = "";
    _if960 = _st812;
  } else {
  ExprRes _if959 = {0};
  if ((k == 4ULL)) {
  ExprRes _if820 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 5ULL)) {
  ExprRes _st813 = {0};
  _st813.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st813.stmts = "";
  _st813.expr = "0";
  _st813.ty = "Unit";
  _st813.counter = counter;
  _st813.err = "";
    _if820 = _st813;
  } else {
  uint64_t _sa814 = (uint64_t)(fuel);
  uint64_t _sb815 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_expr(((_sa814 < _sb815) ? (uint64_t)0 : (uint64_t)(_sa814 - _sb815)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if819 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if819 = ir;
  } else {
  ExprRes _if818 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st816 = {0};
  _st816.pos = (ir).pos;
  _st816.stmts = "";
  _st816.expr = "0";
  _st816.ty = "U64";
  _st816.counter = (ir).counter;
  _st816.err = "SyntaxError";
    _if818 = _st816;
  } else {
  ExprRes _st817 = {0};
  _st817.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st817.stmts = (ir).stmts;
  _st817.expr = dirt_str_concat(dirt_str_concat("(", (ir).expr), ")");
  _st817.ty = (ir).ty;
  _st817.counter = (ir).counter;
  _st817.err = "";
    _if818 = _st817;
  }
    _if819 = _if818;
  }
    _if820 = _if819;
  }
    _if959 = _if820;
  } else {
  ExprRes _if958 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa821 = (uint64_t)(fuel);
  uint64_t _sb822 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa821 < _sb822) ? (uint64_t)0 : (uint64_t)(_sa821 - _sb822)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if826 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if826 = br;
  } else {
  ExprRes _if825 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st823 = {0};
  _st823.pos = (br).pos;
  _st823.stmts = "";
  _st823.expr = "0";
  _st823.ty = "U64";
  _st823.counter = (br).counter;
  _st823.err = "SyntaxError";
    _if825 = _st823;
  } else {
  ExprRes _st824 = {0};
  _st824.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st824.stmts = (br).stmts;
  _st824.expr = (br).expr;
  _st824.ty = (br).ty;
  _st824.counter = (br).counter;
  _st824.err = "";
    _if825 = _st824;
  }
    _if826 = _if825;
  }
    _if958 = _if826;
  } else {
  ExprRes _if957 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st827 = {0};
  _st827.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st827.stmts = "";
  _st827.expr = txt;
  _st827.ty = "Bool";
  _st827.counter = counter;
  _st827.err = "";
    _if957 = _st827;
  } else {
  ExprRes _if956 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa828 = (uint64_t)(fuel);
  uint64_t _sb829 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_expr(((_sa828 < _sb829) ? (uint64_t)0 : (uint64_t)(_sa828 - _sb829)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if843 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if843 = cr;
  } else {
  ExprRes _if842 = {0};
  if ((!dirt_str_eq((cr).ty, "Bool"))) {
  ExprRes _st830 = {0};
  _st830.pos = (cr).pos;
  _st830.stmts = "";
  _st830.expr = "0";
  _st830.ty = "U64";
  _st830.counter = (cr).counter;
  _st830.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("if condition must be Bool, got '", (cr).ty), "'"), "");
    _if842 = _st830;
  } else {
  uint64_t _sa831 = (uint64_t)(fuel);
  uint64_t _sb832 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa831 < _sb832) ? (uint64_t)0 : (uint64_t)(_sa831 - _sb832)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vtypes, (cr).counter, "", "", "", "");
  ExprRes _if841 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if841 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if838 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa833 = (uint64_t)(fuel);
  uint64_t _sb834 = (uint64_t)(1ULL);
    _if838 = fn_u__emit_expr(((_sa833 < _sb834) ? (uint64_t)0 : (uint64_t)(_sa833 - _sb834)), 3ULL, ts, p_else, syms, vtypes, (tr).counter, "", "", "", "");
  } else {
  uint64_t _sa835 = (uint64_t)(fuel);
  uint64_t _sb836 = (uint64_t)(1ULL);
  __auto_type e_inner = fn_u__emit_expr(((_sa835 < _sb836) ? (uint64_t)0 : (uint64_t)(_sa835 - _sb836)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vtypes, (tr).counter, "", "", "", "");
  ExprRes _st837 = {0};
  _st837.pos = ((uint64_t)((uint64_t)((e_inner).pos) + (uint64_t)(1ULL)));
  _st837.stmts = (e_inner).stmts;
  _st837.expr = (e_inner).expr;
  _st837.ty = (e_inner).ty;
  _st837.counter = (e_inner).counter;
  _st837.err = (e_inner).err;
    _if838 = _st837;
  }
  __auto_type er = _if838;
  ExprRes _if840 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if840 = er;
  } else {
  __auto_type mvar = dirt_str_concat("_if", dirt_u64_to_str((uint64_t)((er).counter)));
  __auto_type cty = fn_u__c_type_of((tr).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((cr).stmts, "  "), cty), " "), mvar), " = {0};\n"), "  if ("), (cr).expr), ") {\n"), (tr).stmts), "    "), mvar), " = "), (tr).expr), ";\n  } else {\n"), (er).stmts), "    "), mvar), " = "), (er).expr), ";\n  }\n");
  ExprRes _st839 = {0};
  _st839.pos = (er).pos;
  _st839.stmts = code;
  _st839.expr = mvar;
  _st839.ty = (tr).ty;
  _st839.counter = ((uint64_t)((uint64_t)((er).counter) + (uint64_t)(1ULL)));
  _st839.err = "";
    _if840 = _st839;
  }
    _if841 = _if840;
  }
    _if842 = _if841;
  }
    _if843 = _if842;
  }
    _if956 = _if843;
  } else {
  ExprRes _if955 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa844 = (uint64_t)(fuel);
  uint64_t _sb845 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_expr(((_sa844 < _sb845) ? (uint64_t)0 : (uint64_t)(_sa844 - _sb845)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if856 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if856 = sr;
  } else {
  __auto_type scr_v = dirt_str_concat("_scr", dirt_u64_to_str((uint64_t)((sr).counter)));
  __auto_type out_v = dirt_str_concat("_m", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(1ULL))))));
  __auto_type mvt = dirt_map_insert(vtypes, "$scr_ty", (uint64_t)(uintptr_t)((sr).ty));
  dirt_rc_retain(mvt);
  uint64_t _sa846 = (uint64_t)(fuel);
  uint64_t _sb847 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa846 < _sb847) ? (uint64_t)0 : (uint64_t)(_sa846 - _sb847)), 15ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, mvt, ((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(2ULL))), scr_v, "", "", out_v);
  ExprRes _if855 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if855 = ar;
  } else {
  ExprRes _if854 = {0};
  if ((((fn_u__is_int_type((sr).ty) || dirt_str_eq((sr).ty, "String"))) && (dirt_str_contains((ar).stmts, "else {") == false))) {
  ExprRes _st848 = {0};
  _st848.pos = (ar).pos;
  _st848.stmts = "";
  _st848.expr = "0";
  _st848.ty = "U64";
  _st848.counter = (ar).counter;
  _st848.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, dirt_str_concat(dirt_str_concat("match on '", (sr).ty), "' requires wildcard '_' arm"), "add '_ => ...'");
    _if854 = _st848;
  } else {
  ExprRes _if853 = {0};
  if (((dirt_str_starts_with((sr).ty, "Option<") && (dirt_str_contains((ar).stmts, "else {") == false)) && (((dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(", scr_v), ".is_some)")) == false) || (dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(!", scr_v), ".is_some)")) == false))))) {
  ExprRes _st849 = {0};
  _st849.pos = (ar).pos;
  _st849.stmts = "";
  _st849.expr = "0";
  _st849.ty = "U64";
  _st849.counter = (ar).counter;
  _st849.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, "match on Option must cover Some and None", "add Option::Some(...) and Option::None");
    _if853 = _st849;
  } else {
  ExprRes _if852 = {0};
  if (((dirt_str_starts_with((sr).ty, "Result<") && (dirt_str_contains((ar).stmts, "else {") == false)) && (((dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(", scr_v), ".is_ok)")) == false) || (dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(!", scr_v), ".is_ok)")) == false))))) {
  ExprRes _st850 = {0};
  _st850.pos = (ar).pos;
  _st850.stmts = "";
  _st850.expr = "0";
  _st850.ty = "U64";
  _st850.counter = (ar).counter;
  _st850.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, "match on Result must cover Ok and Err", "add Result::Ok(...) and Result::Err(...)");
    _if852 = _st850;
  } else {
  __auto_type cty = fn_u__c_type_of((ar).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((sr).stmts, "  __auto_type "), scr_v), " = "), (sr).expr), ";\n"), "  "), cty), " "), out_v), " = {0};\n"), (ar).stmts);
  ExprRes _st851 = {0};
  _st851.pos = (ar).pos;
  _st851.stmts = code;
  _st851.expr = out_v;
  _st851.ty = (ar).ty;
  _st851.counter = (ar).counter;
  _st851.err = "";
    _if852 = _st851;
  }
    _if853 = _if852;
  }
    _if854 = _if853;
  }
    _if855 = _if854;
  }
    _if856 = _if855;
  }
    _if955 = _if856;
  } else {
  ExprRes _if954 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  __auto_type mlist = dirt_map_get_str((syms).eff_methods, ename);
  __auto_type pr = fn_u__emit_provide_setup(((uint64_t)((uint64_t)(dirt_str_len(mlist)) + (uint64_t)(2ULL))), mlist, 0ULL, ename, lname, is_ext, counter, "", "");
  ExprRes _if863 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if863 = pr;
  } else {
  __auto_type prev_unw = dirt_map_get_str(vtypes, "$prov_unwind");
  __auto_type nvt = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, dirt_str_concat("$eff:", ename), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0")), "$prov_unwind", (uint64_t)(uintptr_t)(dirt_str_concat((pr).expr, prev_unw)));
  dirt_rc_retain(nvt);
  uint64_t _sa857 = (uint64_t)(fuel);
  uint64_t _sb858 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa857 < _sb858) ? (uint64_t)0 : (uint64_t)(_sa857 - _sb858)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, (pr).counter, "", "", "", "");
  ExprRes _if862 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if862 = br;
  } else {
  ExprRes _if861 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st859 = {0};
  _st859.pos = (br).pos;
  _st859.stmts = "";
  _st859.expr = "0";
  _st859.ty = "U64";
  _st859.counter = (br).counter;
  _st859.err = "SyntaxError";
    _if861 = _st859;
  } else {
  __auto_type pv = dirt_str_concat("_prov", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((pr).stmts, (br).stmts), "  __auto_type "), pv), " = "), (br).expr), ";\n"), (pr).expr);
  ExprRes _st860 = {0};
  _st860.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st860.stmts = code;
  _st860.expr = pv;
  _st860.ty = (br).ty;
  _st860.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  _st860.err = "";
    _if861 = _st860;
  }
    _if862 = _if861;
  }
    _if863 = _if862;
  }
    _if954 = _if863;
  } else {
  ExprRes _if953 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if951 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if904 = {0};
  if ((dirt_str_eq(txt, "Array") && dirt_str_eq(vname, "new"))) {
  ExprRes _st864 = {0};
  _st864.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st864.stmts = "";
  _st864.expr = "dirt_array_new()";
  _st864.ty = "Array";
  _st864.counter = counter;
  _st864.err = "";
    _if904 = _st864;
  } else {
  ExprRes _if903 = {0};
  if ((dirt_str_eq(txt, "Map") && dirt_str_eq(vname, "new"))) {
  ExprRes _st865 = {0};
  _st865.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st865.stmts = "";
  _st865.expr = "dirt_map_new()";
  _st865.ty = "Map";
  _st865.counter = counter;
  _st865.err = "";
    _if903 = _st865;
  } else {
  ExprRes _if902 = {0};
  if ((dirt_str_eq(txt, "Bytes") && dirt_str_eq(vname, "from_str"))) {
  uint64_t _sa866 = (uint64_t)(fuel);
  uint64_t _sb867 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa866 < _sb867) ? (uint64_t)0 : (uint64_t)(_sa866 - _sb867)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st868 = {0};
  _st868.pos = (ar).pos;
  _st868.stmts = (ar).stmts;
  _st868.expr = dirt_str_concat(dirt_str_concat("dirt_bytes_from_str(", (ar).expr), ")");
  _st868.ty = "Bytes";
  _st868.counter = (ar).counter;
  _st868.err = (ar).err;
    _if902 = _st868;
  } else {
  ExprRes _if901 = {0};
  if ((dirt_str_eq(txt, "Box") && dirt_str_eq(vname, "new"))) {
  uint64_t _sa869 = (uint64_t)(fuel);
  uint64_t _sb870 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa869 < _sb870) ? (uint64_t)0 : (uint64_t)(_sa869 - _sb870)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if872 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if872 = ar;
  } else {
  __auto_type bv = dirt_str_concat("_box", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type cty = fn_u__c_type_of((ar).ty);
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), cty), "* "), bv), " = ("), cty), "*)dirt_rc_alloc_drop(sizeof("), cty), "), NULL);\n"), "  *"), bv), " = "), (ar).expr), ";\n");
  ExprRes _st871 = {0};
  _st871.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st871.stmts = st;
  _st871.expr = dirt_str_concat("(void*)", bv);
  _st871.ty = dirt_str_concat(dirt_str_concat("Box<", (ar).ty), ">");
  _st871.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st871.err = "";
    _if872 = _st871;
  }
    _if901 = _if872;
  } else {
  ExprRes _if900 = {0};
  if ((dirt_str_eq(txt, "Option") && dirt_str_eq(vname, "Some"))) {
  uint64_t _sa873 = (uint64_t)(fuel);
  uint64_t _sb874 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa873 < _sb874) ? (uint64_t)0 : (uint64_t)(_sa873 - _sb874)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if877 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if877 = ar;
  } else {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  const char* _if875 = {0};
  if ((dirt_str_starts_with(cur_ret, "Option<") && fn_u__types_compat((ar).ty, fn_u__opt_inner(cur_ret)))) {
    _if875 = cur_ret;
  } else {
    _if875 = dirt_str_concat(dirt_str_concat("Option<", (ar).ty), ">");
  }
  __auto_type oty = _if875;
  __auto_type ov = dirt_str_concat("_opt", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), fn_u__c_type_of(oty)), " "), ov), " = {0}; "), ov), ".is_some = true; "), ov), ".val = "), (ar).expr), ";\n");
  ExprRes _st876 = {0};
  _st876.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st876.stmts = st;
  _st876.expr = ov;
  _st876.ty = oty;
  _st876.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st876.err = "";
    _if877 = _st876;
  }
    _if900 = _if877;
  } else {
  ExprRes _if899 = {0};
  if ((dirt_str_eq(txt, "Option") && dirt_str_eq(vname, "None"))) {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _if880 = {0};
  if ((dirt_str_starts_with(cur_ret, "Option<") == false)) {
  ExprRes _st878 = {0};
  _st878.pos = pos;
  _st878.stmts = "";
  _st878.expr = "0";
  _st878.ty = "U64";
  _st878.counter = counter;
  _st878.err = fn_u__fmt_diag("TypeMismatch", ts, pos, "Option::None requires Option<T> return context", "");
    _if880 = _st878;
  } else {
  __auto_type ov = dirt_str_concat("_opt", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", fn_u__c_type_of(cur_ret)), " "), ov), " = {0}; "), ov), ".is_some = false;\n");
  ExprRes _st879 = {0};
  _st879.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st879.stmts = st;
  _st879.expr = ov;
  _st879.ty = cur_ret;
  _st879.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st879.err = "";
    _if880 = _st879;
  }
    _if899 = _if880;
  } else {
  ExprRes _if898 = {0};
  if ((dirt_str_eq(txt, "Result") && ((dirt_str_eq(vname, "Ok") || dirt_str_eq(vname, "Err"))))) {
  uint64_t _sa881 = (uint64_t)(fuel);
  uint64_t _sb882 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa881 < _sb882) ? (uint64_t)0 : (uint64_t)(_sa881 - _sb882)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if891 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if891 = ar;
  } else {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  __auto_type is_ok_c = dirt_str_eq(vname, "Ok");
  const char* _if883 = {0};
  if (is_ok_c) {
    _if883 = fn_u__res_ok_ty(cur_ret);
  } else {
    _if883 = fn_u__res_err_ty(cur_ret);
  }
  __auto_type exp_ty = _if883;
  ExprRes _if890 = {0};
  if ((dirt_str_starts_with(cur_ret, "Result<") == false)) {
  ExprRes _st884 = {0};
  _st884.pos = pos;
  _st884.stmts = "";
  _st884.expr = "0";
  _st884.ty = "U64";
  _st884.counter = (ar).counter;
  _st884.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("Result::", vname), " requires Result<T, E> return context"), "");
    _if890 = _st884;
  } else {
  ExprRes _if889 = {0};
  if ((fn_u__types_compat((ar).ty, exp_ty) == false)) {
  ExprRes _st885 = {0};
  _st885.pos = pos;
  _st885.stmts = "";
  _st885.expr = "0";
  _st885.ty = "U64";
  _st885.counter = (ar).counter;
  _st885.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("Result::", vname), " got '"), (ar).ty), "', expected '"), exp_ty), "'"), "");
    _if889 = _st885;
  } else {
  __auto_type rv = dirt_str_concat("_res", dirt_u64_to_str((uint64_t)((ar).counter)));
  const char* _if886 = {0};
  if (is_ok_c) {
    _if886 = "true";
  } else {
    _if886 = "false";
  }
  __auto_type flg = _if886;
  const char* _if887 = {0};
  if (is_ok_c) {
    _if887 = ".data.ok";
  } else {
    _if887 = ".data.err";
  }
  __auto_type fld = _if887;
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), fn_u__c_type_of(cur_ret)), " "), rv), " = {0}; "), rv), ".is_ok = "), flg), "; "), rv), fld), " = "), (ar).expr), ";\n");
  ExprRes _st888 = {0};
  _st888.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st888.stmts = st;
  _st888.expr = rv;
  _st888.ty = cur_ret;
  _st888.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st888.err = "";
    _if889 = _st888;
  }
    _if890 = _if889;
  }
    _if891 = _if890;
  }
    _if898 = _if891;
  } else {
  ExprRes _if897 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 6ULL)) {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa892 = (uint64_t)(fuel);
  uint64_t _sb893 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa892 < _sb893) ? (uint64_t)0 : (uint64_t)(_sa892 - _sb893)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", dirt_str_concat(dirt_str_concat(ev, ".data."), vname));
  ExprRes _if895 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if895 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n"), (fr).expr);
  ExprRes _st894 = {0};
  _st894.pos = (fr).pos;
  _st894.stmts = st;
  _st894.expr = ev;
  _st894.ty = txt;
  _st894.counter = (fr).counter;
  _st894.err = "";
    _if895 = _st894;
  }
    _if897 = _if895;
  } else {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n");
  ExprRes _st896 = {0};
  _st896.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st896.stmts = st;
  _st896.expr = ev;
  _st896.ty = txt;
  _st896.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st896.err = "";
    _if897 = _st896;
  }
    _if898 = _if897;
  }
    _if899 = _if898;
  }
    _if900 = _if899;
  }
    _if901 = _if900;
  }
    _if902 = _if901;
  }
    _if903 = _if902;
  }
    _if904 = _if903;
  }
    _if951 = _if904;
  } else {
  ExprRes _if950 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  ExprRes _if910 = {0};
  if ((dirt_map_contains(vtypes, dirt_str_concat("$eff:", txt)) == false)) {
  ExprRes _st905 = {0};
  _st905.pos = pos;
  _st905.stmts = "";
  _st905.expr = "0";
  _st905.ty = "U64";
  _st905.counter = counter;
  _st905.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat("effect '", txt), "' not in scope"), dirt_str_concat(dirt_str_concat("add 'needs { ", txt), " }' or 'provide { ... }'"));
    _if910 = _st905;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa906 = (uint64_t)(fuel);
  uint64_t _sb907 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa906 < _sb907) ? (uint64_t)0 : (uint64_t)(_sa906 - _sb907)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if909 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if909 = ar;
  } else {
  __auto_type ptr = dirt_str_concat(dirt_str_concat(dirt_str_concat("eff__", txt), "__"), mname);
  __auto_type guard = dirt_str_concat(dirt_str_concat("  if (!", ptr), ") { fprintf(stderr, \"error: MissingProvider\\n\"); exit(1); }\n");
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  ExprRes _st908 = {0};
  _st908.pos = (ar).pos;
  _st908.stmts = dirt_str_concat((ar).stmts, guard);
  _st908.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(ptr, "("), (ar).expr), ")");
  _st908.ty = rty;
  _st908.counter = (ar).counter;
  _st908.err = "";
    _if909 = _st908;
  }
    _if910 = _if909;
  }
    _if950 = _if910;
  } else {
  ExprRes _if949 = {0};
  if ((k1 == 4ULL)) {
  ExprRes _if932 = {0};
  if (dirt_map_contains((syms).fn_ret, txt)) {
  __auto_type req_effs = dirt_map_get_str((syms).fn_needs, txt);
  __auto_type cur_fn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  ExprRes _if930 = {0};
  if ((fn_u__check_effs_allowed(((uint64_t)((uint64_t)(dirt_str_len(req_effs)) + (uint64_t)(2ULL))), req_effs, 0ULL, vtypes) == false)) {
  ExprRes _st911 = {0};
  _st911.pos = pos;
  _st911.stmts = "";
  _st911.expr = "0";
  _st911.ty = "U64";
  _st911.counter = counter;
  _st911.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("callee '", txt), "' requires effects {"), req_effs), "}"), "declare them in needs or provide");
    _if930 = _st911;
  } else {
  ExprRes _if929 = {0};
  if ((dirt_str_eq(cur_fn, txt) && (fn_u__check_sat_sub_descent(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), p0) == false))) {
  ExprRes _st912 = {0};
  _st912.pos = pos;
  _st912.stmts = "";
  _st912.expr = "0";
  _st912.ty = "U64";
  _st912.counter = counter;
  _st912.err = fn_u__fmt_diag("NonTerminatingRecursion", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("recursive call to '", txt), "' must shrink '"), p0), "' via sat_sub(k>=1)"), dirt_str_concat(dirt_str_concat("pass ", p0), ".sat_sub(1)"));
    _if929 = _st912;
  } else {
  ExprRes _if928 = {0};
  if ((dirt_str_eq(cur_fn, txt) && dirt_str_eq(dirt_map_get_str(vtypes, "$tail"), "1"))) {
  __auto_type pnames = dirt_map_get_str(vtypes, "$pnames");
  uint64_t _sa913 = (uint64_t)(fuel);
  uint64_t _sb914 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa913 < _sb914) ? (uint64_t)0 : (uint64_t)(_sa913 - _sb914)), 16ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", pnames);
  ExprRes _if922 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if922 = tr;
  } else {
  __auto_type nk = dirt_array_get_u64((ts).kinds, (tr).pos);
  ExprRes _if921 = {0};
  if ((((fn_u__binop_prec(nk) == 0ULL) && (nk != 14ULL)) && (nk != 28ULL))) {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  __auto_type zero_e = dirt_str_concat(dirt_str_concat("(", fn_u__c_type_of(rty)), "){0}");
  ExprRes _st915 = {0};
  _st915.pos = (tr).pos;
  _st915.stmts = (tr).stmts;
  _st915.expr = zero_e;
  _st915.ty = rty;
  _st915.counter = (tr).counter;
  _st915.err = "";
    _if921 = _st915;
  } else {
  uint64_t _sa916 = (uint64_t)(fuel);
  uint64_t _sb917 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa916 < _sb917) ? (uint64_t)0 : (uint64_t)(_sa916 - _sb917)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if920 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if920 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if918 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if918 = txt;
  } else {
    _if918 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if918;
  ExprRes _st919 = {0};
  _st919.pos = (ar).pos;
  _st919.stmts = (ar).stmts;
  _st919.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st919.ty = rty;
  _st919.counter = (ar).counter;
  _st919.err = "";
    _if920 = _st919;
  }
    _if921 = _if920;
  }
    _if922 = _if921;
  }
    _if928 = _if922;
  } else {
  uint64_t _sa923 = (uint64_t)(fuel);
  uint64_t _sb924 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa923 < _sb924) ? (uint64_t)0 : (uint64_t)(_sa923 - _sb924)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if927 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if927 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if925 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if925 = txt;
  } else {
    _if925 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if925;
  ExprRes _st926 = {0};
  _st926.pos = (ar).pos;
  _st926.stmts = (ar).stmts;
  _st926.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st926.ty = rty;
  _st926.counter = (ar).counter;
  _st926.err = "";
    _if927 = _st926;
  }
    _if928 = _if927;
  }
    _if929 = _if928;
  }
    _if930 = _if929;
  }
    _if932 = _if930;
  } else {
  ExprRes _st931 = {0};
  _st931.pos = pos;
  _st931.stmts = "";
  _st931.expr = "0";
  _st931.ty = "U64";
  _st931.counter = counter;
  _st931.err = fn_u__fmt_diag("UnknownFn", ts, pos, dirt_str_concat(dirt_str_concat("undefined function '", txt), "'"), "");
    _if932 = _st931;
  }
    _if949 = _if932;
  } else {
  ExprRes _if948 = {0};
  if (((k1 == 8ULL) && dirt_map_contains((syms).struct_fields, dirt_str_concat("$gstruct_pos:", txt)))) {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  __auto_type sv = dirt_str_concat("_st", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa933 = (uint64_t)(fuel);
  uint64_t _sb934 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa933 < _sb934) ? (uint64_t)0 : (uint64_t)(_sa933 - _sb934)), 14ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", sv);
  ExprRes _if936 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if936 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), (tr).cty), " "), sv), " = {0};\n"), (fr).expr);
  ExprRes _st935 = {0};
  _st935.pos = (fr).pos;
  _st935.stmts = st;
  _st935.expr = sv;
  _st935.ty = (tr).bty;
  _st935.counter = (fr).counter;
  _st935.err = "";
    _if936 = _st935;
  }
    _if948 = _if936;
  } else {
  ExprRes _if947 = {0};
  if (((k1 == 6ULL) && fn_u__is_upper(dirt_str_byte_at(txt, 0ULL)))) {
  __auto_type sv = dirt_str_concat("_st", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa937 = (uint64_t)(fuel);
  uint64_t _sb938 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa937 < _sb938) ? (uint64_t)0 : (uint64_t)(_sa937 - _sb938)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", sv);
  ExprRes _if940 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if940 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), sv), " = {0};\n"), (fr).expr);
  ExprRes _st939 = {0};
  _st939.pos = (fr).pos;
  _st939.stmts = st;
  _st939.expr = sv;
  _st939.ty = txt;
  _st939.counter = (fr).counter;
  _st939.err = "";
    _if940 = _st939;
  }
    _if947 = _if940;
  } else {
  ExprRes _if946 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  __auto_type vty = dirt_map_get_str(vtypes, txt);
  const char* _if941 = {0};
  if (dirt_map_contains(vtypes, dirt_str_concat("$cvar:", txt))) {
    _if941 = dirt_map_get_str(vtypes, dirt_str_concat("$cvar:", txt));
  } else {
    _if941 = txt;
  }
  __auto_type ce = _if941;
  ExprRes _st942 = {0};
  _st942.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st942.stmts = "";
  _st942.expr = ce;
  _st942.ty = vty;
  _st942.counter = counter;
  _st942.err = "";
    _if946 = _st942;
  } else {
  ExprRes _if945 = {0};
  if (dirt_map_contains((syms).struct_fields, dirt_str_concat("$const:", txt))) {
  ExprRes _st943 = {0};
  _st943.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st943.stmts = "";
  _st943.expr = dirt_str_concat("const__", txt);
  _st943.ty = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$const:", txt));
  _st943.counter = counter;
  _st943.err = "";
    _if945 = _st943;
  } else {
  ExprRes _st944 = {0};
  _st944.pos = pos;
  _st944.stmts = "";
  _st944.expr = "0";
  _st944.ty = "U64";
  _st944.counter = counter;
  _st944.err = fn_u__fmt_diag("UnknownVar", ts, pos, dirt_str_concat(dirt_str_concat("undefined variable '", txt), "'"), "");
    _if945 = _st944;
  }
    _if946 = _if945;
  }
    _if947 = _if946;
  }
    _if948 = _if947;
  }
    _if949 = _if948;
  }
    _if950 = _if949;
  }
    _if951 = _if950;
  }
    _if953 = _if951;
  } else {
  ExprRes _st952 = {0};
  _st952.pos = pos;
  _st952.stmts = "";
  _st952.expr = "0";
  _st952.ty = "U64";
  _st952.counter = counter;
  _st952.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected token in expression", "");
    _if953 = _st952;
  }
    _if954 = _if953;
  }
    _if955 = _if954;
  }
    _if956 = _if955;
  }
    _if957 = _if956;
  }
    _if958 = _if957;
  }
    _if959 = _if958;
  }
    _if960 = _if959;
  }
    _if961 = _if960;
  }
    _if962 = _if961;
  }
    _if963 = _if962;
  }
    _if964 = _if963;
  }
    _if965 = _if964;
  }
    _if966 = _if965;
  }
    _if967 = _if966;
  }
    _if968 = _if967;
  }
    _if969 = _if968;
  }
    _if970 = _if969;
  }
    _if971 = _if970;
  }
    _if972 = _if971;
  }
    _if973 = _if972;
  }
    _if974 = _if973;
  }
    _if975 = _if974;
  }
    _if976 = _if975;
  }
  return _if976;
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
  CompileRes _if155 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  CompileRes _st1 = {0};
  _st1.c_code = acc;
  _st1.wasm_code = wasm_acc;
  _st1.law_names = law_names;
  _st1.law_smts = law_smts;
  _st1.err = "";
    _if155 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  CompileRes _if154 = {0};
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
    _if154 = (CompileRes){0};
  } else {
  CompileRes _if153 = {0};
  if ((dirt_str_eq(kw, "enum") || dirt_str_eq(kw, "effect"))) {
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
    _if153 = (CompileRes){0};
  } else {
  CompileRes _if152 = {0};
  if (dirt_str_eq(kw, "struct")) {
  uint64_t _if25 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
    _if25 = ((uint64_t)((uint64_t)((fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<")).pos) + (uint64_t)(1ULL)));
  } else {
    _if25 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  }
  __auto_type p_b = _if25;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_b, 1ULL);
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
    _if152 = (CompileRes){0};
  } else {
  CompileRes _if151 = {0};
  if (dirt_str_eq(kw, "const")) {
  __auto_type cname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type er = fn_u__emit_expr(fuel, 1ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, fn_u__empty_str_map(), 1ULL, "", "", "", "");
  CompileRes _if52 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
  CompileRes _st37 = {0};
  _st37.c_code = "";
  _st37.wasm_code = "";
  _st37.law_names = law_names;
  _st37.law_smts = law_smts;
  _st37.err = (er).err;
    _if52 = _st37;
  } else {
  uint64_t _if38 = {0};
  if ((dirt_array_get_u64((ts).kinds, (er).pos) == 13ULL)) {
    _if38 = ((uint64_t)((uint64_t)((er).pos) + (uint64_t)(1ULL)));
  } else {
    _if38 = (er).pos;
  }
  __auto_type next_pos = _if38;
  __auto_type cd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("static const ", (tr).cty), " const__"), cname), " = "), (er).expr), ";\n");
  __auto_type rsort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if40 = {0};
  if ((!dirt_str_eq(rsort, ""))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 1ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, fn_u__empty_str_map(), 0ULL, "", "", "");
  const char* _if39 = {0};
  if (dirt_str_eq((sf).err, "")) {
    _if39 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_fns, "(define-fun const__"), cname), " () "), rsort), " "), (sf).expr), ")\n");
  } else {
    _if39 = smt_fns;
  }
    _if40 = _if39;
  } else {
    _if40 = smt_fns;
  }
  __auto_type nsmt = _if40;
  uint64_t _sa41 = (uint64_t)(rem);
  uint64_t _sb42 = (uint64_t)(1ULL);
  __auto_type _ta43 = ((_sa41 < _sb42) ? (uint64_t)0 : (uint64_t)(_sa41 - _sb42));
  __auto_type _ta44 = ts;
  __auto_type _ta45 = next_pos;
  __auto_type _ta46 = syms;
  __auto_type _ta47 = dirt_str_concat(acc, cd);
  __auto_type _ta48 = dirt_str_concat(wasm_acc, cd);
  __auto_type _ta49 = nsmt;
  __auto_type _ta50 = law_names;
  __auto_type _ta51 = law_smts;
  rem = _ta43;
  ts = _ta44;
  pos = _ta45;
  syms = _ta46;
  acc = _ta47;
  wasm_acc = _ta48;
  smt_fns = _ta49;
  law_names = _ta50;
  law_smts = _ta51;
  goto _tco;
    _if52 = (CompileRes){0};
  }
    _if151 = _if52;
  } else {
  CompileRes _if150 = {0};
  if (dirt_str_eq(kw, "error")) {
  uint64_t _if53 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL)) {
    _if53 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if53 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_brace = _if53;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p_brace) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa54 = (uint64_t)(rem);
  uint64_t _sb55 = (uint64_t)(1ULL);
  __auto_type _ta56 = ((_sa54 < _sb55) ? (uint64_t)0 : (uint64_t)(_sa54 - _sb55));
  __auto_type _ta57 = ts;
  __auto_type _ta58 = next_pos;
  __auto_type _ta59 = syms;
  __auto_type _ta60 = acc;
  __auto_type _ta61 = wasm_acc;
  __auto_type _ta62 = smt_fns;
  __auto_type _ta63 = law_names;
  __auto_type _ta64 = law_smts;
  rem = _ta56;
  ts = _ta57;
  pos = _ta58;
  syms = _ta59;
  acc = _ta60;
  wasm_acc = _ta61;
  smt_fns = _ta62;
  law_names = _ta63;
  law_smts = _ta64;
  goto _tco;
    _if150 = (CompileRes){0};
  } else {
  CompileRes _if149 = {0};
  if (dirt_str_eq(kw, "extern")) {
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  uint64_t _sa65 = (uint64_t)(rem);
  uint64_t _sb66 = (uint64_t)(1ULL);
  __auto_type _ta67 = ((_sa65 < _sb66) ? (uint64_t)0 : (uint64_t)(_sa65 - _sb66));
  __auto_type _ta68 = ts;
  __auto_type _ta69 = next_pos;
  __auto_type _ta70 = syms;
  __auto_type _ta71 = acc;
  __auto_type _ta72 = wasm_acc;
  __auto_type _ta73 = smt_fns;
  __auto_type _ta74 = law_names;
  __auto_type _ta75 = law_smts;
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
    _if149 = (CompileRes){0};
  } else {
  CompileRes _if148 = {0};
  if (dirt_str_eq(kw, "layer")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type lr = fn_u__emit_layer_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), lname, syms, "", "");
  CompileRes _if88 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
  CompileRes _st76 = {0};
  _st76.c_code = "";
  _st76.wasm_code = "";
  _st76.law_names = law_names;
  _st76.law_smts = law_smts;
  _st76.err = (lr).err;
    _if88 = _st76;
  } else {
  uint64_t _sa77 = (uint64_t)(rem);
  uint64_t _sb78 = (uint64_t)(1ULL);
  __auto_type _ta79 = ((_sa77 < _sb78) ? (uint64_t)0 : (uint64_t)(_sa77 - _sb78));
  __auto_type _ta80 = ts;
  __auto_type _ta81 = (lr).pos;
  __auto_type _ta82 = syms;
  __auto_type _ta83 = dirt_str_concat(acc, (lr).expr);
  __auto_type _ta84 = wasm_acc;
  __auto_type _ta85 = dirt_str_concat(smt_fns, (lr).stmts);
  __auto_type _ta86 = law_names;
  __auto_type _ta87 = law_smts;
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
    _if148 = _if88;
  } else {
  CompileRes _if147 = {0};
  if (dirt_str_eq(kw, "proof")) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if89 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if89 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if89 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if89;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa90 = (uint64_t)(rem);
  uint64_t _sb91 = (uint64_t)(1ULL);
  __auto_type _ta92 = ((_sa90 < _sb91) ? (uint64_t)0 : (uint64_t)(_sa90 - _sb91));
  __auto_type _ta93 = ts;
  __auto_type _ta94 = next_pos;
  __auto_type _ta95 = syms;
  __auto_type _ta96 = acc;
  __auto_type _ta97 = wasm_acc;
  __auto_type _ta98 = smt_fns;
  __auto_type _ta99 = law_names;
  __auto_type _ta100 = law_smts;
  rem = _ta92;
  ts = _ta93;
  pos = _ta94;
  syms = _ta95;
  acc = _ta96;
  wasm_acc = _ta97;
  smt_fns = _ta98;
  law_names = _ta99;
  law_smts = _ta100;
  goto _tco;
    _if147 = (CompileRes){0};
  } else {
  CompileRes _if146 = {0};
  if (dirt_str_eq(kw, "law")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if101 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if101 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if101 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if101;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  CompileRes _if117 = {0};
  if (dirt_str_eq((pr).smt_decls, "SKIP")) {
  CompileRes _st102 = {0};
  _st102.c_code = "";
  _st102.wasm_code = "";
  _st102.law_names = law_names;
  _st102.law_smts = law_smts;
  _st102.err = "SmtUnsupported";
    _if117 = _st102;
  } else {
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type sr = fn_u__emit_smt_expr(fuel, 0ULL, ts, p_brace, syms, (pr).vtypes, 0ULL, "", "", "");
  CompileRes _if116 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  CompileRes _st103 = {0};
  _st103.c_code = "";
  _st103.wasm_code = "";
  _st103.law_names = law_names;
  _st103.law_smts = law_smts;
  _st103.err = (sr).err;
    _if116 = _st103;
  } else {
  const char* _if104 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if104 = "";
  } else {
    _if104 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(declare-datatypes (", (syms).smt_sorts), ") ("), (syms).smt_ctors), "))\n");
  }
  __auto_type dt_hdr = _if104;
  __auto_type script = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(set-logic ALL)\n", dt_hdr), smt_fns), (pr).smt_decls), "(assert (not "), (sr).expr), "))\n(check-sat)\n");
  uint64_t _sa105 = (uint64_t)(rem);
  uint64_t _sb106 = (uint64_t)(1ULL);
  __auto_type _ta107 = ((_sa105 < _sb106) ? (uint64_t)0 : (uint64_t)(_sa105 - _sb106));
  __auto_type _ta108 = ts;
  __auto_type _ta109 = next_pos;
  __auto_type _ta110 = syms;
  __auto_type _ta111 = acc;
  __auto_type _ta112 = wasm_acc;
  __auto_type _ta113 = smt_fns;
  __auto_type _ta114 = dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname));
  __auto_type _ta115 = dirt_array_push(law_smts, (uint64_t)(uintptr_t)(script));
  rem = _ta107;
  ts = _ta108;
  pos = _ta109;
  syms = _ta110;
  acc = _ta111;
  wasm_acc = _ta112;
  smt_fns = _ta113;
  law_names = _ta114;
  law_smts = _ta115;
  goto _tco;
    _if116 = (CompileRes){0};
  }
    _if117 = _if116;
  }
    _if146 = _if117;
  } else {
  CompileRes _if145 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if119 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if119 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st118 = {0};
  _st118.pos = (tr).pos;
  _st118.stmts = "";
  _st118.expr = "";
  _st118.ty = "";
  _st118.counter = 0ULL;
  _st118.err = "";
    _if119 = _st118;
  }
  __auto_type nr = _if119;
  __auto_type vt0 = fn_u__insert_effs_csv(((uint64_t)((uint64_t)(dirt_str_len((nr).expr)) + (uint64_t)(2ULL))), (nr).expr, 0ULL, (pr).vtypes);
  dirt_rc_retain(vt0);
  __auto_type vt1 = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(vt0, "$cur_fn", (uint64_t)(uintptr_t)(fname)), "$p0", (uint64_t)(uintptr_t)((pr).first_param)), "$pnames", (uint64_t)(uintptr_t)((pr).param_names_csv)), "$cur_ret", (uint64_t)(uintptr_t)((tr).bty)), "$tail", (uint64_t)(uintptr_t)("1"));
  dirt_rc_retain(vt1);
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type br = fn_u__emit_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, vt1, 1ULL, "", "", "", "");
  CompileRes _if143 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
  CompileRes _st120 = {0};
  _st120.c_code = "";
  _st120.wasm_code = "";
  _st120.law_names = law_names;
  _st120.law_smts = law_smts;
  _st120.err = (br).err;
    _if143 = _st120;
  } else {
  CompileRes _if142 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  CompileRes _st121 = {0};
  _st121.c_code = "";
  _st121.wasm_code = "";
  _st121.law_names = law_names;
  _st121.law_smts = law_smts;
  _st121.err = fn_u__fmt_diag("SyntaxError", ts, (br).pos, dirt_str_concat(dirt_str_concat("expected '}' at end of fn '", fname), "'"), "");
    _if142 = _st121;
  } else {
  CompileRes _if141 = {0};
  if ((fn_u__types_compat((br).ty, (tr).bty) == false)) {
  CompileRes _st122 = {0};
  _st122.c_code = "";
  _st122.wasm_code = "";
  _st122.law_names = law_names;
  _st122.law_smts = law_smts;
  _st122.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn '", fname), "' returns '"), (br).ty), "', expected '"), (tr).bty), "'"), "");
    _if141 = _st122;
  } else {
  __auto_type is_exp = dirt_map_get_u64((syms).fn_export, fname);
  const char* _if123 = {0};
  if ((is_exp == 1ULL)) {
    _if123 = "DIRT_EXPORT ";
  } else {
    _if123 = "static ";
  }
  __auto_type vis = _if123;
  const char* _if124 = {0};
  if ((is_exp == 1ULL)) {
    _if124 = fname;
  } else {
    _if124 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if124;
  const char* _if125 = {0};
  if (dirt_str_contains((br).stmts, "goto _tco;")) {
    _if125 = "_tco:;\n";
  } else {
    _if125 = "";
  }
  __auto_type tco_lbl = _if125;
  __auto_type fn_c = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ") {\n"), tco_lbl), (br).stmts), "  return "), (br).expr), ";\n}\n\n");
  const char* _if126 = {0};
  if ((dirt_str_eq((nr).expr, "") && fn_u__is_copy_type((tr).bty))) {
    _if126 = dirt_str_concat(wasm_acc, fn_c);
  } else {
    _if126 = wasm_acc;
  }
  __auto_type nwasm = _if126;
  __auto_type ret_sort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if129 = {0};
  if (((dirt_str_eq((nr).expr, "") && (!dirt_str_eq(ret_sort, ""))) && (!dirt_str_eq((pr).smt_params, "SKIP")))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, 0ULL, "", "", "");
  const char* _if128 = {0};
  if (dirt_str_eq((sf).err, "")) {
  const char* _if127 = {0};
  if (dirt_str_contains((sf).expr, dirt_str_concat(dirt_str_concat("(fn__", fname), " "))) {
    _if127 = "(define-fun-rec fn__";
  } else {
    _if127 = "(define-fun fn__";
  }
  __auto_type def_kw = _if127;
    _if128 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_fns, def_kw), fname), " ("), (pr).smt_params), ") "), ret_sort), " "), (sf).expr), ")\n");
  } else {
    _if128 = smt_fns;
  }
    _if129 = _if128;
  } else {
    _if129 = smt_fns;
  }
  __auto_type next_smt_fns = _if129;
  uint64_t _sa130 = (uint64_t)(rem);
  uint64_t _sb131 = (uint64_t)(1ULL);
  __auto_type _ta132 = ((_sa130 < _sb131) ? (uint64_t)0 : (uint64_t)(_sa130 - _sb131));
  __auto_type _ta133 = ts;
  __auto_type _ta134 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  __auto_type _ta135 = syms;
  __auto_type _ta136 = dirt_str_concat(acc, fn_c);
  __auto_type _ta137 = nwasm;
  __auto_type _ta138 = next_smt_fns;
  __auto_type _ta139 = law_names;
  __auto_type _ta140 = law_smts;
  rem = _ta132;
  ts = _ta133;
  pos = _ta134;
  syms = _ta135;
  acc = _ta136;
  wasm_acc = _ta137;
  smt_fns = _ta138;
  law_names = _ta139;
  law_smts = _ta140;
  goto _tco;
    _if141 = (CompileRes){0};
  }
    _if142 = _if141;
  }
    _if143 = _if142;
  }
    _if145 = _if143;
  } else {
  CompileRes _st144 = {0};
  _st144.c_code = "";
  _st144.wasm_code = "";
  _st144.law_names = law_names;
  _st144.law_smts = law_smts;
  _st144.err = "SyntaxError";
    _if145 = _st144;
  }
    _if146 = _if145;
  }
    _if147 = _if146;
  }
    _if148 = _if147;
  }
    _if149 = _if148;
  }
    _if150 = _if149;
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
  return _if155;
}

static const char* fn_u__emit_c_runtime() {
  __auto_type p1 = "#define _POSIX_C_SOURCE 200809L\n#include <stdint.h>\n#include <stdbool.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdio.h>\n#include <time.h>\n#include <unistd.h>\n#include <fcntl.h>\n#include <sys/file.h>\n#include <sys/wait.h>\n#include <dlfcn.h>\n#define DIRT_EXPORT __attribute__((visibility(\"default\")))\n\n";
  __auto_type p2 = "static bool dirt_str_eq(const char* a, const char* b) {\n  if (a == b) return true;\n  if (!a || !b) return false;\n  while (*a && *b) { if (*a != *b) return false; a++; b++; }\n  return *a == *b;\n}\n";
  __auto_type p3 = "typedef void (*DirtDropFn)(void*);\ntypedef struct DirtRcHeader { uint64_t rc; uint64_t size; DirtDropFn drop; struct DirtRcHeader* prev; struct DirtRcHeader* next; } DirtRcHeader;\ntypedef struct DirtStrNode { struct DirtStrNode* next; } DirtStrNode;\nstatic DirtRcHeader* g_dirt_rc_head = NULL;\nstatic DirtStrNode* g_dirt_str_head = NULL;\nstatic bool g_dirt_cleanup_reg = false;\nstatic uint64_t g_dirt_alloc_count = 0;\nstatic uint64_t g_dirt_free_count = 0;\nstatic uint64_t g_dirt_reuse_count = 0;\nstatic void dirt_rt_cleanup(void) { while (g_dirt_rc_head) { DirtRcHeader* h = g_dirt_rc_head; g_dirt_rc_head = h->next; if (h->drop) h->drop((void*)(h + 1)); free(h); } while (g_dirt_str_head) { DirtStrNode* s = g_dirt_str_head; g_dirt_str_head = s->next; free(s); } }\nstatic void dirt_ensure_cleanup(void) { if (!g_dirt_cleanup_reg) { g_dirt_cleanup_reg = true; atexit(dirt_rt_cleanup); } }\nstatic char* dirt_str_alloc(size_t size) { dirt_ensure_cleanup(); DirtStrNode* n = (DirtStrNode*)calloc(1, sizeof(DirtStrNode) + size); if (!n) abort(); n->next = g_dirt_str_head; g_dirt_str_head = n; return (char*)(n + 1); }\nstatic void* dirt_rc_alloc_drop(size_t size, DirtDropFn drop) { dirt_ensure_cleanup(); g_dirt_alloc_count++; DirtRcHeader* h = (DirtRcHeader*)calloc(1, sizeof(DirtRcHeader) + size); if (!h) abort(); h->rc = 1; h->size = (uint64_t)size; h->drop = drop; h->prev = NULL; h->next = g_dirt_rc_head; if (g_dirt_rc_head) g_dirt_rc_head->prev = h; g_dirt_rc_head = h; return (void*)(h + 1); }\n";
  __auto_type p4 = "static inline void dirt_rc_retain(void* p) { if (p) ((DirtRcHeader*)p - 1)->rc++; }\nstatic inline bool dirt_rc_is_unique(void* p) { return p && ((DirtRcHeader*)p - 1)->rc == 1; }\nstatic inline void dirt_rc_release(void* p) { if (!p) return; DirtRcHeader* h = (DirtRcHeader*)p - 1; if (h->rc == 0) return; if (--h->rc == 0) { g_dirt_free_count++; if (h->prev) h->prev->next = h->next; else g_dirt_rc_head = h->next; if (h->next) h->next->prev = h->prev; if (h->drop) h->drop(p); free(h); } }\n";
  __auto_type p5 = "typedef struct { uint64_t len; uint64_t cap; uint64_t* data; } DirtArray;\ntypedef struct { uint64_t len; uint8_t* data; } DirtBytes;\ntypedef struct { const char* key; uint64_t val; } DirtMapEntry;\ntypedef struct { uint64_t len; uint64_t cap; DirtMapEntry* entries; } DirtMap;\nstatic void dirt_array_drop(void* p) { DirtArray* a = (DirtArray*)p; if (a && a->data) { free(a->data); a->data = NULL; } }\nstatic void dirt_bytes_drop(void* p) { DirtBytes* b = (DirtBytes*)p; if (b && b->data) { free(b->data); b->data = NULL; } }\nstatic void dirt_map_drop(void* p) { DirtMap* m = (DirtMap*)p; if (m && m->entries) { free(m->entries); m->entries = NULL; } }\n";
  __auto_type p6 = "static DirtArray* dirt_array_new(void) { DirtArray* a = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); a->len = 0; a->cap = 4; a->data = (uint64_t*)calloc(4, sizeof(uint64_t)); return a; }\nstatic DirtArray* dirt_array_push(DirtArray* a, uint64_t val) { if (dirt_rc_is_unique(a)) { g_dirt_reuse_count++; if (a->len >= a->cap) { a->cap = a->cap ? a->cap * 2 : 4; a->data = (uint64_t*)realloc(a->data, a->cap * sizeof(uint64_t)); } a->data[a->len++] = val; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->cap = a->len + 4; n->len = a->len + 1; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); n->data[a->len] = val; return n; }\n";
  __auto_type p7 = "static uint64_t dirt_array_len(DirtArray* a) { return a ? a->len : 0; }\nstatic uint64_t dirt_array_get_u64(DirtArray* a, uint64_t i) { return (a && i < a->len) ? a->data[i] : 0; }\nstatic const char* dirt_array_get_str(DirtArray* a, uint64_t i) { return (a && i < a->len && a->data[i]) ? (const char*)(uintptr_t)a->data[i] : \"\"; }\nstatic DirtArray* dirt_array_set(DirtArray* a, uint64_t i, uint64_t v) { if (!a) return a; if (dirt_rc_is_unique(a)) { g_dirt_reuse_count++; if (i < a->len) a->data[i] = v; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->len = a->len; n->cap = a->cap; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); if (i < n->len) n->data[i] = v; return n; }\n";
  __auto_type p8 = "static DirtMap* dirt_map_new(void) { DirtMap* m = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); m->len = 0; m->cap = 8; m->entries = (DirtMapEntry*)calloc(8, sizeof(DirtMapEntry)); return m; }\nstatic DirtMap* dirt_map_insert(DirtMap* m, const char* k, uint64_t v) { if (dirt_rc_is_unique(m)) { g_dirt_reuse_count++; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) { m->entries[i].val = v; return m; } } if (m->len >= m->cap) { m->cap = m->cap ? m->cap * 2 : 8; m->entries = (DirtMapEntry*)realloc(m->entries, m->cap * sizeof(DirtMapEntry)); } m->entries[m->len].key = k; m->entries[m->len].val = v; m->len++; return m; } DirtMap* n = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); n->cap = m->len + 8; n->len = m->len; n->entries = (DirtMapEntry*)malloc(n->cap * sizeof(DirtMapEntry)); if (m->len > 0) memcpy(n->entries, m->entries, m->len * sizeof(DirtMapEntry)); for (uint64_t i = 0; i < n->len; i++) { if (dirt_str_eq(n->entries[i].key, k)) { n->entries[i].val = v; return n; } } n->entries[n->len].key = k; n->entries[n->len].val = v; n->len++; return n; }\n";
  __auto_type p9 = "static bool dirt_map_contains(DirtMap* m, const char* k) { if (!m) return false; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return true; } return false; }\nstatic uint64_t dirt_map_len(DirtMap* m) { return m ? m->len : 0; }\nstatic uint64_t dirt_map_get_u64(DirtMap* m, const char* k) { if (!m) return 0; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k)) return m->entries[i].val; } return 0; }\nstatic const char* dirt_map_get_str(DirtMap* m, const char* k) { if (!m) return \"\"; for (uint64_t i = 0; i < m->len; i++) { if (dirt_str_eq(m->entries[i].key, k) && m->entries[i].val) return (const char*)(uintptr_t)m->entries[i].val; } return \"\"; }\n";
  __auto_type p10 = "static DirtBytes* dirt_bytes_from_str(const char* s) { size_t l = s ? strlen(s) : 0; DirtBytes* b = (DirtBytes*)dirt_rc_alloc_drop(sizeof(DirtBytes), dirt_bytes_drop); b->len = (uint64_t)l; b->data = (uint8_t*)malloc(l + 1); if (l) memcpy(b->data, s, l); b->data[l] = 0; return b; }\nstatic uint64_t dirt_bytes_len(DirtBytes* b) { return b ? b->len : 0; }\nstatic uint64_t dirt_str_len(const char* s) { return s ? (uint64_t)strlen(s) : 0; }\nstatic uint64_t dirt_str_byte_at(const char* s, uint64_t i) { if (!s) return 0; size_t l = strlen(s); return i < l ? (uint64_t)(unsigned char)s[i] : 0; }\n";
  __auto_type p11 = "static const char* dirt_u64_to_str(uint64_t n) { char* buf = dirt_str_alloc(32); snprintf(buf, 32, \"%llu\", (unsigned long long)n); return buf; }\nstatic bool dirt_f64_eq_bits(double a, double b) { uint64_t ba = 0, bb = 0; memcpy(&ba, &a, 8); memcpy(&bb, &b, 8); return ba == bb; }\nstatic const char* dirt_f64_to_str(double d) { char* buf = dirt_str_alloc(64); snprintf(buf, 64, \"%.17g\", d); return buf; }\nstatic const char* dirt_str_concat(const char* a, const char* b) { size_t la = a ? strlen(a) : 0, lb = b ? strlen(b) : 0; char* r = dirt_str_alloc(la + lb + 1); if (la) memcpy(r, a, la); if (lb) memcpy(r + la, b, lb); r[la + lb] = '\\0'; return r; }\nstatic const char* dirt_str_slice(const char* s, uint64_t start, uint64_t end) { size_t l = s ? strlen(s) : 0; if (start > l) start = l; if (end > l) end = l; if (end < start) end = start; size_t n = (size_t)(end - start); char* r = dirt_str_alloc(n + 1); if (n) memcpy(r, s + start, n); r[n] = '\\0'; return r; }\n";
  __auto_type p12 = "static bool dirt_str_contains(const char* s, const char* sub) { return s && sub && strstr(s, sub) != NULL; }\nstatic bool dirt_str_starts_with(const char* s, const char* pre) { return s && pre && strncmp(s, pre, strlen(pre)) == 0; }\nstatic const char* dirt_str_json_escape(const char* s) { if (!s) return \"\"; size_t l = strlen(s); char* r = dirt_str_alloc(l * 2 + 2); size_t j = 0; for (size_t i = 0; i < l; i++) { unsigned char c = (unsigned char)s[i]; if (c == '\"') { r[j++] = '\\\\'; r[j++] = '\"'; } else if (c == '\\\\') { r[j++] = '\\\\'; r[j++] = '\\\\'; } else if (c == '\\n') { r[j++] = '\\\\'; r[j++] = 'n'; } else if (c == '\\r') { r[j++] = '\\\\'; r[j++] = 'r'; } else if (c == '\\t') { r[j++] = '\\\\'; r[j++] = 't'; } else if (c >= 32) { r[j++] = (char)c; } } r[j] = '\\0'; return r; }\nstatic int g_dirt_argc = 0;\nstatic char** g_dirt_argv = NULL;\nstatic uint64_t dirt_host_arg_count(void) { return (uint64_t)g_dirt_argc; }\nstatic const char* dirt_host_arg(uint64_t idx) { return (idx < (uint64_t)g_dirt_argc && g_dirt_argv) ? g_dirt_argv[idx] : \"\"; }\nstatic bool dirt_host_println(const char* s) { printf(\"%s\\n\", s ? s : \"\"); fflush(stdout); return true; }\nstatic const char* dirt_host_read_line(void) { size_t cap = 4096, len = 0; char* buf = (char*)malloc(cap); if (!buf) abort(); int c = 0; while ((c = fgetc(stdin)) != EOF) { if (c == '\\n') break; if (len + 2 >= cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) abort(); } buf[len++] = (char)c; } if (c == EOF && len == 0) { free(buf); return \"__EOF__\"; } while (len > 0 && buf[len - 1] == '\\r') len--; buf[len] = '\\0'; char* r = dirt_str_alloc(len + 1); memcpy(r, buf, len + 1); free(buf); return r; }\n";
  __auto_type p13 = "static uint64_t dirt_host_clock_now(void) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL); }\nstatic const char* dirt_host_fs_read(const char* path) { FILE* f = fopen(path, \"rb\"); if (!f) return \"\"; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); char* buf = dirt_str_alloc((size_t)(sz > 0 ? sz : 0) + 1); if (sz > 0) { size_t _rd = fread(buf, 1, (size_t)sz, f); (void)_rd; } buf[sz > 0 ? sz : 0] = '\\0'; fclose(f); return buf; }\n";
  __auto_type p14 = "static bool dirt_host_fs_write(const char* path, const char* content) { FILE* f = fopen(path, \"wb\"); if (!f) return false; size_t len = strlen(content); bool ok = fwrite(content, 1, len, f) == len; fclose(f); return ok; }\nstatic int64_t dirt_host_compile_c(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp(\"clang\", \"clang\", \"-O3\", \"-Wno-parentheses-equality\", \"-Wl,--build-id=none\", c_path, \"-o\", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }\nstatic int64_t dirt_host_compile_wasm(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp(\"clang\", \"clang\", \"--target=wasm32\", \"-O3\", \"-Wno-parentheses-equality\", \"-nostdlib\", \"-Wl,--no-entry\", \"-Wl,--export-all\", c_path, \"-o\", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }\n";
  __auto_type p15 = "static uint64_t g_dirt_z3_seq = 0;\nstatic const char* dirt_host_run_z3(const char* smt_in) { if (!smt_in) return \"error\"; char tmp_buf[128]; const char* path = smt_in; bool is_tmp = false; if (smt_in[0] == '(') { snprintf(tmp_buf, sizeof(tmp_buf), \"/tmp/dirt_z3_%ld_%llu.smt2\", (long)getpid(), (unsigned long long)(++g_dirt_z3_seq)); FILE* f = fopen(tmp_buf, \"wb\"); if (!f) return \"error\"; size_t sl = strlen(smt_in); bool ok = fwrite(smt_in, 1, sl, f) == sl; fclose(f); if (!ok) { unlink(tmp_buf); return \"error\"; } path = tmp_buf; is_tmp = true; } int pfd[2]; if (pipe(pfd) != 0) { if (is_tmp) unlink(path); return \"error\"; } pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); if (is_tmp) unlink(path); return \"error\"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); close(pfd[0]); close(pfd[1]); execlp(\"z3\", \"z3\", \"-T:1\", path, (char*)NULL); _exit(127); } close(pfd[1]); char buf[256]; size_t total = 0; ssize_t n = 0; while (total + 1 < sizeof(buf) && (n = read(pfd[0], buf + total, sizeof(buf) - 1 - total)) > 0) total += (size_t)n; close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); if (is_tmp) unlink(path); buf[total] = '\\0'; size_t ll = 0; while (ll < total && buf[ll] != '\\n' && buf[ll] != '\\r') ll++; char* r = dirt_str_alloc(ll + 1); if (ll) memcpy(r, buf, ll); r[ll] = '\\0'; return r; }\n";
  __auto_type p16 = "static const char* dirt_host_run_bin_out(const char* bin, const char* a1, const char* a2, const char* a3, const char* a4, const char* a5) { if (!bin) return \"127\\n\"; int pfd[2]; if (pipe(pfd) != 0) return \"127\\n\"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return \"127\\n\"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); dup2(pfd[1], STDERR_FILENO); close(pfd[0]); close(pfd[1]); char* argv[7]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; if (a3 && a3[0]) argv[k++] = (char*)a3; if (a4 && a4[0]) argv[k++] = (char*)a4; if (a5 && a5[0]) argv[k++] = (char*)a5; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(pfd[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(pfd[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\\0'; } close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, \"%d\\n%s\", code, acc); free(acc); return r; }\nstatic const char* dirt_host_run_bin_stdin(const char* bin, const char* a1, const char* a2, const char* inp) { if (!bin) return \"127\\n\"; int in_p[2], out_p[2]; if (pipe(in_p) != 0) return \"127\\n\"; if (pipe(out_p) != 0) { close(in_p[0]); close(in_p[1]); return \"127\\n\"; } pid_t pid = fork(); if (pid < 0) { close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); return \"127\\n\"; } if (pid == 0) { dup2(in_p[0], STDIN_FILENO); dup2(out_p[1], STDOUT_FILENO); dup2(out_p[1], STDERR_FILENO); close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); char* argv[4]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(in_p[0]); close(out_p[1]); if (inp && inp[0]) { size_t il = strlen(inp); ssize_t _w = write(in_p[1], inp, il); (void)_w; } close(in_p[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(out_p[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\\0'; } close(out_p[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, \"%d\\n%s\", code, acc); free(acc); return r; }\n";
  __auto_type p16b = "static int dirt_exec_argv(char* const argv[]) { pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execvp(argv[0], argv); _exit(127); } int st = 0; if (waitpid(pid, &st, 0) < 0) return 1; return WIFEXITED(st) ? WEXITSTATUS(st) : 1; }\nstatic int64_t dirt_host_git_mirror(const char* path, const char* msg, const char* remote, const char* branch) { if (!path || !path[0] || !remote || !remote[0] || !branch || !branch[0]) return 1; const char* sl = strrchr(path, '/'); const char* dir = \".\"; const char* file = path; char* dbuf = NULL; if (sl) { size_t dl = (size_t)(sl - path); dbuf = (char*)malloc(dl + 2); if (!dbuf) return 1; if (dl == 0) { dbuf[0] = '/'; dbuf[1] = '\\0'; } else { memcpy(dbuf, path, dl); dbuf[dl] = '\\0'; } dir = dbuf; file = sl + 1; } size_t lplen = strlen(dir) + 32; char* lpath = (char*)malloc(lplen); int lfd = -1; if (lpath) { snprintf(lpath, lplen, \"%s/.git/dirt-mirror.lock\", dir); lfd = open(lpath, O_CREAT | O_RDWR, 0600); if (lfd >= 0) (void)flock(lfd, LOCK_EX); free(lpath); } int64_t out_rc = 0; char* a1[] = { (char*)\"git\", (char*)\"-C\", (char*)dir, (char*)\"add\", (char*)\"--\", (char*)file, NULL }; if (dirt_exec_argv(a1) != 0) { out_rc = 2; } else { char* a2[] = { (char*)\"git\", (char*)\"-C\", (char*)dir, (char*)\"diff\", (char*)\"--cached\", (char*)\"--quiet\", (char*)\"--\", (char*)file, NULL }; int drc = dirt_exec_argv(a2); if (drc == 1) { char* a3[] = { (char*)\"git\", (char*)\"-C\", (char*)dir, (char*)\"commit\", (char*)\"-m\", (char*)(msg && msg[0] ? msg : \"dirt: merge main\"), (char*)\"--\", (char*)file, NULL }; if (dirt_exec_argv(a3) != 0) out_rc = 3; } else if (drc != 0) { out_rc = 3; } if (out_rc == 0) { size_t bl = strlen(branch); char* refspec = (char*)malloc(bl + 16); if (!refspec) { out_rc = 4; } else { snprintf(refspec, bl + 16, \"HEAD:%s\", branch); char* a4[] = { (char*)\"git\", (char*)\"-C\", (char*)dir, (char*)\"push\", (char*)remote, refspec, NULL }; int prc = dirt_exec_argv(a4); free(refspec); if (prc != 0) out_rc = 4; } } } if (lfd >= 0) { (void)flock(lfd, LOCK_UN); close(lfd); } free(dbuf); return out_rc; }\n";
  __auto_type p17 = "static const char* dirt_host_sqlite_exec(const char* db_path, const char* sql, const char* p1, const char* p2, const char* p3) { if (!db_path || !sql) return \"ERROR\"; static void* sq_lib = NULL; if (!sq_lib) sq_lib = dlopen(\"libsqlite3.so.0\", RTLD_LAZY); if (!sq_lib) sq_lib = dlopen(\"libsqlite3.so\", RTLD_LAZY); if (!sq_lib) return \"ERROR\"; typedef int (*fn_open)(const char*, void**); typedef int (*fn_close)(void*); typedef int (*fn_busy)(void*, int); typedef int (*fn_exec)(void*, const char*, void*, void*, char**); typedef int (*fn_prep)(void*, const char*, int, void**, const char**); typedef int (*fn_bcount)(void*); typedef int (*fn_btext)(void*, int, const char*, int, void(*)(void*)); typedef int (*fn_step)(void*); typedef int (*fn_ccount)(void*); typedef const unsigned char* (*fn_ctext)(void*, int); typedef int (*fn_fin)(void*); fn_open s_open = (fn_open)dlsym(sq_lib, \"sqlite3_open\"); fn_close s_close = (fn_close)dlsym(sq_lib, \"sqlite3_close\"); fn_busy s_busy = (fn_busy)dlsym(sq_lib, \"sqlite3_busy_timeout\"); fn_exec s_exec = (fn_exec)dlsym(sq_lib, \"sqlite3_exec\"); fn_prep s_prep = (fn_prep)dlsym(sq_lib, \"sqlite3_prepare_v2\"); fn_bcount s_bcount = (fn_bcount)dlsym(sq_lib, \"sqlite3_bind_parameter_count\"); fn_btext s_btext = (fn_btext)dlsym(sq_lib, \"sqlite3_bind_text\"); fn_step s_step = (fn_step)dlsym(sq_lib, \"sqlite3_step\"); fn_ccount s_ccount = (fn_ccount)dlsym(sq_lib, \"sqlite3_column_count\"); fn_ctext s_ctext = (fn_ctext)dlsym(sq_lib, \"sqlite3_column_text\"); fn_fin s_fin = (fn_fin)dlsym(sq_lib, \"sqlite3_finalize\"); if (!s_open || !s_close || !s_prep || !s_bcount || !s_btext || !s_step || !s_ccount || !s_ctext || !s_fin) return \"ERROR\"; void* db = NULL; if (s_open(db_path, &db) != 0) { if (db) s_close(db); return \"ERROR\"; } if (s_busy) s_busy(db, 5000); const char* ps[3] = { p1 ? p1 : \"\", p2 ? p2 : \"\", p3 ? p3 : \"\" }; if (strncmp(sql, \"TX:\", 3) == 0) { if (!s_exec || s_exec(db, \"BEGIN IMMEDIATE;\", NULL, NULL, NULL) != 0) { s_close(db); return \"ERROR\"; } const char* cur = sql + 3; bool tx_ok = true; while (*cur && tx_ok) { while (*cur == ' ' || *cur == '\\n' || *cur == '\\t' || *cur == ';') cur++; if (!*cur) break; const char* semi = strchr(cur, ';'); size_t slen = semi ? (size_t)(semi - cur) : strlen(cur); char* one = (char*)malloc(slen + 1); memcpy(one, cur, slen); one[slen] = '\\0'; void* st = NULL; if (s_prep(db, one, -1, &st, NULL) != 0) { free(one); tx_ok = false; break; } int bc = s_bcount(st); for (int i = 1; i <= bc && i <= 3; i++) s_btext(st, i, ps[i - 1], -1, NULL); int r = 0; while ((r = s_step(st)) == 100) {} s_fin(st); free(one); if (r != 101) { tx_ok = false; break; } cur = semi ? semi + 1 : cur + slen; } if (tx_ok) { if (s_exec(db, \"COMMIT;\", NULL, NULL, NULL) != 0) { (void)s_exec(db, \"ROLLBACK;\", NULL, NULL, NULL); tx_ok = false; } } else { (void)s_exec(db, \"ROLLBACK;\", NULL, NULL, NULL); } s_close(db); return tx_ok ? \"OK\" : \"ERROR\"; } void* stmt = NULL; if (s_prep(db, sql, -1, &stmt, NULL) != 0) { s_close(db); return \"ERROR\"; } int bc = s_bcount(stmt); for (int i = 1; i <= bc && i <= 3; i++) s_btext(stmt, i, ps[i - 1], -1, NULL); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; int rc = 0; int rows = 0; while ((rc = s_step(stmt)) == 100) { int cc = s_ccount(stmt); if (rows > 0) { if (len + 2 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } acc[len++] = '\\n'; } for (int c = 0; c < cc; c++) { const char* t = (const char*)s_ctext(stmt, c); if (!t) t = \"\"; size_t tl = strlen(t); while (len + tl + 4 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } if (c > 0) acc[len++] = '\\t'; memcpy(acc + len, t, tl); len += tl; } acc[len] = '\\0'; rows++; } s_fin(stmt); s_close(db); if (rc != 101) { free(acc); return \"ERROR\"; } if (rows == 0) { free(acc); return \"OK\"; } char* out = dirt_str_alloc(len + 1); memcpy(out, acc, len + 1); free(acc); return out; }\n\n";
  return dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(p1, p2), p3), p4), p5), p6), p7), p8), p9), p10), p11), p12), p13), p14), p15), p16), p16b), p17);
}

static CompileRes fn_u__compile_dirt_source(const char* src) {
  __auto_type ts = fn_u__lex_source(src);
  CompileRes _if13 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  CompileRes _st1 = {0};
  _st1.c_code = "";
  _st1.wasm_code = "";
  _st1.law_names = fn_u__empty_strs();
  _st1.law_smts = fn_u__empty_strs();
  _st1.err = (ts).err;
    _if13 = _st1;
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
  CompileRes _if12 = {0};
  if ((!dirt_str_eq((syms).err, ""))) {
  CompileRes _st3 = {0};
  _st3.c_code = "";
  _st3.wasm_code = "";
  _st3.law_names = fn_u__empty_strs();
  _st3.law_smts = fn_u__empty_strs();
  _st3.err = (syms).err;
    _if12 = _st3;
  } else {
  __auto_type std_opt_pre = "typedef struct { bool is_some; uint8_t val; } Opt__U8;\ntypedef struct { bool is_some; uint32_t val; } Opt__U32;\ntypedef struct { bool is_some; uint64_t val; } Opt__U64;\ntypedef struct { bool is_some; int64_t val; } Opt__I64;\n";
  __auto_type seen0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(fn_u__empty_u64_map(), "Opt__U8", (uint64_t)(uintptr_t)(1ULL)), "Opt__U32", (uint64_t)(uintptr_t)(1ULL)), "Opt__U64", (uint64_t)(uintptr_t)(1ULL)), "Opt__I64", (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(seen0);
  __auto_type gt = fn_u__collect_generic_typedefs_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), ts, 0ULL, seen0, std_opt_pre, "", (syms).struct_fields);
  CompileRes _if11 = {0};
  if ((!dirt_str_eq((gt).err, ""))) {
  CompileRes _st4 = {0};
  _st4.c_code = "";
  _st4.wasm_code = "";
  _st4.law_names = fn_u__empty_strs();
  _st4.law_smts = fn_u__empty_strs();
  _st4.err = (gt).err;
    _if11 = _st4;
  } else {
  SymTables _st5 = {0};
  _st5.eff_ret = (syms).eff_ret;
  _st5.eff_methods = (syms).eff_methods;
  _st5.layer_eff = (syms).layer_eff;
  _st5.layer_extern = (syms).layer_extern;
  _st5.fn_ret = (syms).fn_ret;
  _st5.fn_needs = (syms).fn_needs;
  _st5.fn_export = (syms).fn_export;
  _st5.struct_fields = (gt).struct_fields;
  _st5.enum_set = (syms).enum_set;
  _st5.c_types = (syms).c_types;
  _st5.c_effs = (syms).c_effs;
  _st5.c_fwd = (syms).c_fwd;
  _st5.wasm_fwd = (syms).wasm_fwd;
  _st5.smt_sorts = (syms).smt_sorts;
  _st5.smt_ctors = (syms).smt_ctors;
  _st5.main_ret = (syms).main_ret;
  _st5.err = "";
  __auto_type syms2 = _st5;
  __auto_type fr = fn_u__emit_fns_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), ts, 0ULL, syms2, "", "", "", fn_u__empty_strs(), fn_u__empty_strs());
  CompileRes _if10 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if10 = fr;
  } else {
  const char* _if8 = {0};
  if (dirt_str_eq((syms2).main_ret, "String")) {
    _if8 = "int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; printf(\"%s\\n\", fn_u__main()); return 0; }\n";
  } else {
  const char* _if7 = {0};
  if (dirt_str_eq((syms2).main_ret, "U64")) {
    _if7 = "int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; return (int)fn_u__main(); }\n";
  } else {
  const char* _if6 = {0};
  if ((!dirt_str_eq((syms2).main_ret, ""))) {
    _if6 = "int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; (void)fn_u__main(); return 0; }\n";
  } else {
    _if6 = "";
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
  __auto_type main_c = _if8;
  __auto_type full = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(fn_u__emit_c_runtime(), (gt).pre), (syms2).c_types), (gt).post), (syms2).c_effs), "\n"), (syms2).c_fwd), "\n"), (fr).c_code), main_c);
  __auto_type wasm_hdr = "#include <stdint.h>\n#include <stdbool.h>\n#define DIRT_EXPORT __attribute__((visibility(\"default\")))\n\n";
  __auto_type wasm_full = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(wasm_hdr, (gt).pre), (syms2).c_types), (gt).post), (syms2).wasm_fwd), "\n"), (fr).wasm_code);
  CompileRes _st9 = {0};
  _st9.c_code = full;
  _st9.wasm_code = wasm_full;
  _st9.law_names = (fr).law_names;
  _st9.law_smts = (fr).law_smts;
  _st9.err = "";
    _if10 = _st9;
  }
    _if11 = _if10;
  }
    _if12 = _if11;
  }
    _if13 = _if12;
  }
  return _if13;
}

static uint64_t fn_u__verify_laws_loop(uint64_t rem, uint64_t idx, DirtArray* law_names, DirtArray* law_smts, const char* tmp_prefix, const char* db_path, const char* branch) {
_tco:;
  uint64_t _if24 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(law_names)))) {
    _if24 = 0ULL;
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
  uint64_t _if23 = {0};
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
    _if23 = (uint64_t){0};
  } else {
  if (!eff__Process__run_z3) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_z3(smt);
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
  return _if24;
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

static uint64_t fn_u__trim_ws_end(uint64_t rem, const char* s, uint64_t end) {
_tco:;
  uint64_t _if11 = {0};
  if (((rem == 0ULL) || (end == 0ULL))) {
    _if11 = end;
  } else {
  uint64_t _sa1 = (uint64_t)(end);
  uint64_t _sb2 = (uint64_t)(1ULL);
  uint64_t _if10 = {0};
  if (fn_u__is_ws(dirt_str_byte_at(s, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))))) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  uint64_t _sa7 = (uint64_t)(end);
  uint64_t _sb8 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = s;
  __auto_type _ta9 = ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8));
  rem = _ta5;
  s = _ta6;
  end = _ta9;
  goto _tco;
    _if10 = (uint64_t){0};
  } else {
    _if10 = end;
  }
    _if11 = _if10;
  }
  return _if11;
}

static SplitRes fn_u__split_decls_loop(uint64_t rem, const char* src, TokStream ts, uint64_t pos, uint64_t attr_start, bool has_attr, DirtArray* names, DirtArray* kinds, DirtArray* srcs, DirtArray* tstarts, DirtArray* tends, DirtMap* name_set) {
_tco:;
  SplitRes _if53 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  SplitRes _st1 = {0};
  _st1.names = names;
  _st1.kinds = kinds;
  _st1.srcs = srcs;
  _st1.tstarts = tstarts;
  _st1.tends = tends;
  _st1.name_set = name_set;
  _st1.err = "";
    _if53 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SplitRes _if52 = {0};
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
    _if52 = (SplitRes){0};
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
  uint64_t _if33 = {0};
  if ((dirt_str_eq(kw, "enum") || dirt_str_eq(kw, "effect"))) {
    _if33 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL);
  } else {
  uint64_t _if32 = {0};
  if (dirt_str_eq(kw, "struct")) {
  uint64_t _if20 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
    _if20 = ((uint64_t)((uint64_t)((fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<")).pos) + (uint64_t)(1ULL)));
  } else {
    _if20 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  }
  __auto_type pb = _if20;
    _if32 = fn_u__skip_braced(rem, ts, pb, 1ULL);
  } else {
  uint64_t _if31 = {0};
  if (dirt_str_eq(kw, "const")) {
  __auto_type ps = fn_u__find_tok_kind(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), dirt_array_len((ts).kinds), 13ULL);
  uint64_t _if21 = {0};
  if ((ps == 0ULL)) {
    _if21 = 0ULL;
  } else {
    _if21 = ((uint64_t)((uint64_t)(ps) + (uint64_t)(1ULL)));
  }
    _if31 = _if21;
  } else {
  uint64_t _if30 = {0};
  if (dirt_str_eq(kw, "error")) {
  uint64_t _if22 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL)) {
    _if22 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if22 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type pb = _if22;
    _if30 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pb) + (uint64_t)(1ULL))), 1ULL);
  } else {
  uint64_t _if29 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if29 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  } else {
  uint64_t _if28 = {0};
  if (dirt_str_eq(kw, "layer")) {
    _if28 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), 1ULL);
  } else {
  uint64_t _if27 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
  uint64_t _if23 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if23 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if23 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type pb = _if23;
    _if27 = fn_u__skip_braced(rem, ts, pb, 1ULL);
  } else {
  uint64_t _if26 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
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
    _if26 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), 1ULL);
  } else {
    _if26 = 0ULL;
  }
    _if27 = _if26;
  }
    _if28 = _if27;
  }
    _if29 = _if28;
  }
    _if30 = _if29;
  }
    _if31 = _if30;
  }
    _if32 = _if31;
  }
    _if33 = _if32;
  }
  __auto_type next_pos = _if33;
  SplitRes _if51 = {0};
  if ((next_pos == 0ULL)) {
  SplitRes _st34 = {0};
  _st34.names = names;
  _st34.kinds = kinds;
  _st34.srcs = srcs;
  _st34.tstarts = tstarts;
  _st34.tends = tends;
  _st34.name_set = name_set;
  _st34.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected declaration in split", "");
    _if51 = _st34;
  } else {
  __auto_type b0 = dirt_array_get_u64((ts).offsets, st_tok);
  __auto_type b1_raw = dirt_array_get_u64((ts).offsets, next_pos);
  uint64_t _sa35 = (uint64_t)(b1_raw);
  uint64_t _sb36 = (uint64_t)(b0);
  __auto_type b1 = fn_u__trim_ws_end(((uint64_t)((uint64_t)(((_sa35 < _sb36) ? (uint64_t)0 : (uint64_t)(_sa35 - _sb36))) + (uint64_t)(1ULL))), src, b1_raw);
  __auto_type dsrc = dirt_str_slice(src, b0, b1);
  uint64_t _sa37 = (uint64_t)(rem);
  uint64_t _sb38 = (uint64_t)(1ULL);
  __auto_type _ta39 = ((_sa37 < _sb38) ? (uint64_t)0 : (uint64_t)(_sa37 - _sb38));
  __auto_type _ta40 = src;
  __auto_type _ta41 = ts;
  __auto_type _ta42 = next_pos;
  __auto_type _ta43 = 0ULL;
  __auto_type _ta44 = false;
  __auto_type _ta45 = dirt_array_push(names, (uint64_t)(uintptr_t)(dname));
  __auto_type _ta46 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(kw));
  __auto_type _ta47 = dirt_array_push(srcs, (uint64_t)(uintptr_t)(dsrc));
  __auto_type _ta48 = dirt_array_push(tstarts, (uint64_t)(uintptr_t)(st_tok));
  __auto_type _ta49 = dirt_array_push(tends, (uint64_t)(uintptr_t)(next_pos));
  __auto_type _ta50 = dirt_map_insert(name_set, dname, (uint64_t)(uintptr_t)(1ULL));
  rem = _ta39;
  src = _ta40;
  ts = _ta41;
  pos = _ta42;
  attr_start = _ta43;
  has_attr = _ta44;
  names = _ta45;
  kinds = _ta46;
  srcs = _ta47;
  tstarts = _ta48;
  tends = _ta49;
  name_set = _ta50;
  goto _tco;
    _if51 = (SplitRes){0};
  }
    _if52 = _if51;
  }
    _if53 = _if52;
  }
  return _if53;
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
  __auto_type r1c = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS base_defs (branch TEXT NOT NULL, name TEXT NOT NULL, hash TEXT NOT NULL, PRIMARY KEY (branch, name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS verdicts (branch TEXT NOT NULL, law_name TEXT NOT NULL, hash TEXT NOT NULL DEFAULT '', status TEXT NOT NULL, PRIMARY KEY (branch, law_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r3 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS branches (name TEXT PRIMARY KEY)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r4 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS snapshots (id INTEGER PRIMARY KEY AUTOINCREMENT, branch TEXT NOT NULL, action TEXT NOT NULL, detail TEXT NOT NULL)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r4b = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS remotes (name TEXT PRIMARY KEY, export_path TEXT NOT NULL, git_remote TEXT NOT NULL, git_branch TEXT NOT NULL)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r5 = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES ('main')", "", "", "");
  uint64_t _if1 = {0};
  if ((((((((dirt_str_starts_with(r1, "ERROR") || dirt_str_starts_with(r1b, "ERROR")) || dirt_str_starts_with(r1c, "ERROR")) || dirt_str_starts_with(r2, "ERROR")) || dirt_str_starts_with(r3, "ERROR")) || dirt_str_starts_with(r4, "ERROR")) || dirt_str_starts_with(r4b, "ERROR")) || dirt_str_starts_with(r5, "ERROR"))) {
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

static uint64_t fn_u__print_sql_rows(const char* rows) {
  uint64_t _if2 = {0};
  if (dirt_str_starts_with(rows, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if2 = 3ULL;
  } else {
  uint64_t _if1 = {0};
  if (dirt_str_eq(rows, "OK")) {
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__db_branch_create(const char* db, const char* b) {
  uint64_t _if2 = {0};
  if (dirt_str_eq(b, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if2 = 7ULL;
  } else {
  __auto_type tx = "TX:CREATE TABLE IF NOT EXISTS base_defs (branch TEXT NOT NULL, name TEXT NOT NULL, hash TEXT NOT NULL, PRIMARY KEY (branch, name)); INSERT OR IGNORE INTO branches(name) VALUES (?1); DELETE FROM defs WHERE branch = ?1; DELETE FROM def_deps WHERE branch = ?1; DELETE FROM base_defs WHERE branch = ?1; INSERT INTO defs(branch, name, kind, hash, ord, src) SELECT ?1, name, kind, hash, ord, src FROM defs WHERE branch = 'main'; INSERT INTO def_deps(branch, def_name, dep_name) SELECT ?1, def_name, dep_name FROM def_deps WHERE branch = 'main'; INSERT INTO base_defs(branch, name, hash) SELECT ?1, name, hash FROM defs WHERE branch = 'main';";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, tx, b, "", "");
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if1 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat("branch_created: ", b));
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__db_deps(const char* db, const char* branch, const char* name) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "WITH RECURSIVE r(dep) AS (SELECT dep_name FROM def_deps WHERE branch = ?1 AND def_name = ?2 UNION SELECT d.dep_name FROM def_deps d JOIN r ON d.def_name = r.dep WHERE d.branch = ?1) SELECT dep FROM r ORDER BY dep", branch, name, "");
  return fn_u__print_sql_rows(rows);
}

static uint64_t fn_u__db_callers(const char* db, const char* branch, const char* name) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "WITH RECURSIVE r(caller) AS (SELECT def_name FROM def_deps WHERE branch = ?1 AND dep_name = ?2 UNION SELECT d.def_name FROM def_deps d JOIN r ON d.dep_name = r.caller WHERE d.branch = ?1) SELECT caller FROM r ORDER BY caller", branch, name, "");
  return fn_u__print_sql_rows(rows);
}

static const char* fn_u__db_load_branch_src(const char* db, const char* branch) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  return eff__Sqlite__exec(db, "SELECT src || char(10) FROM defs WHERE branch = ?1 ORDER BY CASE kind WHEN 'effect' THEN 1 WHEN 'extern' THEN 2 WHEN 'enum' THEN 3 WHEN 'struct' THEN 4 WHEN 'error' THEN 5 WHEN 'layer' THEN 6 WHEN 'fn' THEN 7 WHEN 'law' THEN 8 ELSE 9 END, ord, name", branch, "", "");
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

static uint64_t fn_u__db_export(const char* db, const char* branch, const char* out_path) {
  __auto_type src = fn_u__db_load_branch_src(db, branch);
  uint64_t _if2 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if2 = 3ULL;
  } else {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if1 = {0};
  if (eff__Fs__write_file(out_path, dirt_str_concat(src, "\n"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("exported: ", branch), " -> "), out_path));
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if1 = 3ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__db_remote_set(const char* db, const char* export_path, const char* git_remote, const char* git_branch) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _c = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS remotes (name TEXT PRIMARY KEY, export_path TEXT NOT NULL, git_remote TEXT NOT NULL, git_branch TEXT NOT NULL)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO remotes(name, export_path, git_remote, git_branch) VALUES ('main', ?1, ?2, ?3)", export_path, git_remote, git_branch);
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if1 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("remote_set: main -> ", export_path), " ("), git_remote), "/"), git_branch), ")"));
    _if1 = 0ULL;
  }
  return _if1;
}

static uint64_t fn_u__db_push_mirror(const char* db, const char* commit_msg) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type exp_path = eff__Sqlite__exec(db, "SELECT export_path FROM remotes WHERE name = 'main'", "", "", "");
  uint64_t _if4 = {0};
  if (((dirt_str_eq(exp_path, "") || dirt_str_eq(exp_path, "OK")) || dirt_str_starts_with(exp_path, "ERROR"))) {
    _if4 = 0ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type grem = eff__Sqlite__exec(db, "SELECT git_remote FROM remotes WHERE name = 'main'", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type gbr = eff__Sqlite__exec(db, "SELECT git_branch FROM remotes WHERE name = 'main'", "", "", "");
  __auto_type src = fn_u__db_load_branch_src(db, "main");
  uint64_t _if3 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if3 = 3ULL;
  } else {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if2 = {0};
  if ((eff__Fs__write_file(exp_path, dirt_str_concat(src, "\n")) == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if2 = 3ULL;
  } else {
  if (!eff__Process__git_mirror) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rc = eff__Process__git_mirror(exp_path, commit_msg, grem, gbr);
  uint64_t _if1 = {0};
  if ((rc == 0ULL)) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _s = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES ('main', 'git-push', ?1)", dirt_str_concat(dirt_str_concat(grem, "/"), gbr), "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("mirrored: ", exp_path), " -> "), grem), "/"), gbr));
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: GitPushFailed");
    _if1 = 8ULL;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
  return _if4;
}

static uint64_t fn_u__db_merge(const char* db, const char* src_branch, bool do_push) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _tb = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS base_defs (branch TEXT NOT NULL, name TEXT NOT NULL, hash TEXT NOT NULL, PRIMARY KEY (branch, name))", "", "", "");
  __auto_type conflict_sql = "SELECT name FROM (SELECT s.name FROM defs s JOIN defs m ON m.branch = 'main' AND m.name = s.name LEFT JOIN base_defs b ON b.branch = ?1 AND b.name = s.name WHERE s.branch = ?1 AND s.hash != m.hash AND s.hash != COALESCE(b.hash, '') AND m.hash != COALESCE(b.hash, '') UNION SELECT b.name FROM base_defs b JOIN defs m ON m.branch = 'main' AND m.name = b.name LEFT JOIN defs s ON s.branch = ?1 AND s.name = b.name WHERE b.branch = ?1 AND s.name IS NULL AND m.hash != b.hash UNION SELECT b.name FROM base_defs b JOIN defs s ON s.branch = ?1 AND s.name = b.name LEFT JOIN defs m ON m.branch = 'main' AND m.name = b.name WHERE b.branch = ?1 AND m.name IS NULL AND s.hash != b.hash) ORDER BY name";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type conflicts = eff__Sqlite__exec(db, conflict_sql, src_branch, "", "");
  uint64_t _if6 = {0};
  if (dirt_str_starts_with(conflicts, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if6 = 3ULL;
  } else {
  uint64_t _if5 = {0};
  if (((!dirt_str_eq(conflicts, "OK")) && (!dirt_str_eq(conflicts, "")))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("error: MergeConflict (", conflicts), ") | hint: both main and "), src_branch), " modified the same definition"));
    _if5 = 9ULL;
  } else {
  __auto_type st = dirt_str_concat("_m_", src_branch);
  __auto_type stage_tx = "TX:DELETE FROM defs WHERE branch = ?1; DELETE FROM def_deps WHERE branch = ?1; INSERT INTO defs(branch, name, kind, hash, ord, src) SELECT ?1, name, kind, hash, ord, src FROM defs WHERE branch = 'main'; INSERT INTO def_deps(branch, def_name, dep_name) SELECT ?1, def_name, dep_name FROM def_deps WHERE branch = 'main'; DELETE FROM defs WHERE branch = ?1 AND name IN (SELECT b.name FROM base_defs b LEFT JOIN defs s ON s.branch = ?2 AND s.name = b.name WHERE b.branch = ?2 AND s.name IS NULL); DELETE FROM def_deps WHERE branch = ?1 AND def_name IN (SELECT b.name FROM base_defs b LEFT JOIN defs s ON s.branch = ?2 AND s.name = b.name WHERE b.branch = ?2 AND s.name IS NULL); INSERT OR REPLACE INTO defs(branch, name, kind, hash, ord, src) SELECT ?1, s.name, s.kind, s.hash, s.ord, s.src FROM defs s LEFT JOIN base_defs b ON b.branch = ?2 AND b.name = s.name WHERE s.branch = ?2 AND s.hash != COALESCE(b.hash, ''); DELETE FROM def_deps WHERE branch = ?1 AND def_name IN (SELECT s.name FROM defs s LEFT JOIN base_defs b ON b.branch = ?2 AND b.name = s.name WHERE s.branch = ?2 AND s.hash != COALESCE(b.hash, '')); INSERT OR REPLACE INTO def_deps(branch, def_name, dep_name) SELECT ?1, d.def_name, d.dep_name FROM def_deps d JOIN defs s ON s.branch = ?2 AND s.name = d.def_name LEFT JOIN base_defs b ON b.branch = ?2 AND b.name = s.name WHERE d.branch = ?2 AND s.hash != COALESCE(b.hash, '');";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sr = eff__Sqlite__exec(db, stage_tx, st, src_branch, "");
  uint64_t _if4 = {0};
  if (dirt_str_starts_with(sr, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbMergeFailed");
    _if4 = 3ULL;
  } else {
  __auto_type crc = fn_u__db_check(db, st);
  uint64_t _if3 = {0};
  if ((crc != 0ULL)) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _cl = eff__Sqlite__exec(db, "TX:DELETE FROM defs WHERE branch = ?1; DELETE FROM def_deps WHERE branch = ?1; DELETE FROM verdicts WHERE branch = ?1;", st, "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: UnverifiedMerge");
    _if3 = crc;
  } else {
  __auto_type prom_tx = "TX:DELETE FROM defs WHERE branch = 'main'; DELETE FROM def_deps WHERE branch = 'main'; INSERT INTO defs(branch, name, kind, hash, ord, src) SELECT 'main', name, kind, hash, ord, src FROM defs WHERE branch = ?1; INSERT INTO def_deps(branch, def_name, dep_name) SELECT 'main', def_name, dep_name FROM def_deps WHERE branch = ?1; INSERT OR REPLACE INTO verdicts(branch, law_name, hash, status) SELECT 'main', law_name, hash, status FROM verdicts WHERE branch = ?1; INSERT INTO snapshots(branch, action, detail) VALUES ('main', 'merge', ?2); DELETE FROM defs WHERE branch = ?1; DELETE FROM def_deps WHERE branch = ?1; DELETE FROM verdicts WHERE branch = ?1;";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type pr = eff__Sqlite__exec(db, prom_tx, st, src_branch, "");
  uint64_t _if2 = {0};
  if (dirt_str_starts_with(pr, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbMergeFailed");
    _if2 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("merged: ", src_branch), " -> main"));
  uint64_t _if1 = {0};
  if (do_push) {
    _if1 = fn_u__db_push_mirror(db, dirt_str_concat(dirt_str_concat("dirt: merge ", src_branch), " -> main"));
  } else {
    _if1 = 0ULL;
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
  return _if6;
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

static uint64_t fn_u__find_tok_kind(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t target_k) {
_tco:;
  uint64_t _if9 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if9 = 0ULL;
  } else {
  uint64_t _if8 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == target_k)) {
    _if8 = pos;
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta6 = end_pos;
  __auto_type _ta7 = target_k;
  rem = _ta3;
  ts = _ta4;
  pos = _ta5;
  end_pos = _ta6;
  target_k = _ta7;
  goto _tco;
    _if8 = (uint64_t){0};
  }
    _if9 = _if8;
  }
  return _if9;
}

static uint64_t fn_u__find_arm_end(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t depth) {
_tco:;
  uint64_t _if27 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if27 = pos;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  uint64_t _if26 = {0};
  if (((depth == 0ULL) && (((k == 10ULL) || (k == 7ULL))))) {
    _if26 = pos;
  } else {
  uint64_t _if25 = {0};
  if (((k == 6ULL) || (k == 4ULL))) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta6 = end_pos;
  __auto_type _ta7 = ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL)));
  rem = _ta3;
  ts = _ta4;
  pos = _ta5;
  end_pos = _ta6;
  depth = _ta7;
  goto _tco;
    _if25 = (uint64_t){0};
  } else {
  uint64_t _if24 = {0};
  if (((k == 7ULL) || (k == 5ULL))) {
  uint64_t _sa8 = (uint64_t)(rem);
  uint64_t _sb9 = (uint64_t)(1ULL);
  uint64_t _sa14 = (uint64_t)(depth);
  uint64_t _sb15 = (uint64_t)(1ULL);
  __auto_type _ta10 = ((_sa8 < _sb9) ? (uint64_t)0 : (uint64_t)(_sa8 - _sb9));
  __auto_type _ta11 = ts;
  __auto_type _ta12 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta13 = end_pos;
  __auto_type _ta16 = ((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15));
  rem = _ta10;
  ts = _ta11;
  pos = _ta12;
  end_pos = _ta13;
  depth = _ta16;
  goto _tco;
    _if24 = (uint64_t){0};
  } else {
  uint64_t _sa17 = (uint64_t)(rem);
  uint64_t _sb18 = (uint64_t)(1ULL);
  __auto_type _ta19 = ((_sa17 < _sb18) ? (uint64_t)0 : (uint64_t)(_sa17 - _sb18));
  __auto_type _ta20 = ts;
  __auto_type _ta21 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta22 = end_pos;
  __auto_type _ta23 = depth;
  rem = _ta19;
  ts = _ta20;
  pos = _ta21;
  end_pos = _ta22;
  depth = _ta23;
  goto _tco;
    _if24 = (uint64_t){0};
  }
    _if25 = _if24;
  }
    _if26 = _if25;
  }
    _if27 = _if26;
  }
  return _if27;
}

static const char* fn_u__mutate_fn_body(uint64_t rem, const char* src, TokStream ts, uint64_t pos, uint64_t end_pos) {
_tco:;
  const char* _if58 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if58 = "";
  } else {
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  const char* _if57 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa1 = (uint64_t)(end_pos);
  uint64_t _sb2 = (uint64_t)(pos);
  __auto_type tb = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, 6ULL);
  const char* _if27 = {0};
  if ((tb == 0ULL)) {
    _if27 = "";
  } else {
  uint64_t _sa3 = (uint64_t)(end_pos);
  uint64_t _sb4 = (uint64_t)(tb);
  __auto_type t_after = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(tb) + (uint64_t)(1ULL))), 1ULL);
  const char* _if26 = {0};
  if ((dirt_str_eq(dirt_array_get_str((ts).texts, t_after), "else") && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(t_after) + (uint64_t)(1ULL)))) == 6ULL))) {
  __auto_type eb = ((uint64_t)((uint64_t)(t_after) + (uint64_t)(1ULL)));
  uint64_t _sa5 = (uint64_t)(end_pos);
  uint64_t _sb6 = (uint64_t)(eb);
  __auto_type e_after = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(eb) + (uint64_t)(1ULL))), 1ULL);
  __auto_type tb0 = dirt_array_get_u64((ts).offsets, ((uint64_t)((uint64_t)(tb) + (uint64_t)(1ULL))));
  uint64_t _sa7 = (uint64_t)(t_after);
  uint64_t _sb8 = (uint64_t)(1ULL);
  __auto_type tb1 = dirt_array_get_u64((ts).offsets, ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8)));
  __auto_type eb0 = dirt_array_get_u64((ts).offsets, ((uint64_t)((uint64_t)(eb) + (uint64_t)(1ULL))));
  uint64_t _sa9 = (uint64_t)(e_after);
  uint64_t _sb10 = (uint64_t)(1ULL);
  __auto_type eb1 = dirt_array_get_u64((ts).offsets, ((_sa9 < _sb10) ? (uint64_t)0 : (uint64_t)(_sa9 - _sb10)));
  __auto_type s1 = dirt_str_slice(src, tb0, tb1);
  __auto_type s2 = dirt_str_slice(src, eb0, eb1);
  const char* _if18 = {0};
  if ((!dirt_str_eq(s1, s2))) {
    _if18 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_slice(src, 0ULL, tb0), s2), dirt_str_slice(src, tb1, eb0)), s1), dirt_str_slice(src, eb1, dirt_str_len(src)));
  } else {
  uint64_t _sa11 = (uint64_t)(rem);
  uint64_t _sb12 = (uint64_t)(1ULL);
  __auto_type _ta13 = ((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12));
  __auto_type _ta14 = src;
  __auto_type _ta15 = ts;
  __auto_type _ta16 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta17 = end_pos;
  rem = _ta13;
  src = _ta14;
  ts = _ta15;
  pos = _ta16;
  end_pos = _ta17;
  goto _tco;
    _if18 = (const char*){0};
  }
    _if26 = _if18;
  } else {
  uint64_t _sa19 = (uint64_t)(rem);
  uint64_t _sb20 = (uint64_t)(1ULL);
  __auto_type _ta21 = ((_sa19 < _sb20) ? (uint64_t)0 : (uint64_t)(_sa19 - _sb20));
  __auto_type _ta22 = src;
  __auto_type _ta23 = ts;
  __auto_type _ta24 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta25 = end_pos;
  rem = _ta21;
  src = _ta22;
  ts = _ta23;
  pos = _ta24;
  end_pos = _ta25;
  goto _tco;
    _if26 = (const char*){0};
  }
    _if27 = _if26;
  }
    _if57 = _if27;
  } else {
  const char* _if56 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa28 = (uint64_t)(end_pos);
  uint64_t _sb29 = (uint64_t)(pos);
  __auto_type mb = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa28 < _sb29) ? (uint64_t)0 : (uint64_t)(_sa28 - _sb29))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, 6ULL);
  const char* _if48 = {0};
  if ((mb == 0ULL)) {
    _if48 = "";
  } else {
  uint64_t _sa30 = (uint64_t)(end_pos);
  uint64_t _sb31 = (uint64_t)(mb);
  __auto_type a1 = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa30 < _sb31) ? (uint64_t)0 : (uint64_t)(_sa30 - _sb31))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(mb) + (uint64_t)(1ULL))), end_pos, 16ULL);
  const char* _if47 = {0};
  if ((a1 == 0ULL)) {
    _if47 = "";
  } else {
  uint64_t _sa32 = (uint64_t)(end_pos);
  uint64_t _sb33 = (uint64_t)(a1);
  __auto_type e1 = fn_u__find_arm_end(((uint64_t)((uint64_t)(((_sa32 < _sb33) ? (uint64_t)0 : (uint64_t)(_sa32 - _sb33))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(a1) + (uint64_t)(1ULL))), end_pos, 0ULL);
  uint64_t _sa34 = (uint64_t)(end_pos);
  uint64_t _sb35 = (uint64_t)(e1);
  __auto_type a2 = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa34 < _sb35) ? (uint64_t)0 : (uint64_t)(_sa34 - _sb35))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(e1) + (uint64_t)(1ULL))), end_pos, 16ULL);
  const char* _if46 = {0};
  if ((a2 == 0ULL)) {
    _if46 = "";
  } else {
  uint64_t _sa36 = (uint64_t)(end_pos);
  uint64_t _sb37 = (uint64_t)(a2);
  __auto_type e2 = fn_u__find_arm_end(((uint64_t)((uint64_t)(((_sa36 < _sb37) ? (uint64_t)0 : (uint64_t)(_sa36 - _sb37))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(a2) + (uint64_t)(1ULL))), end_pos, 0ULL);
  __auto_type b10 = dirt_array_get_u64((ts).offsets, ((uint64_t)((uint64_t)(a1) + (uint64_t)(1ULL))));
  __auto_type b11 = dirt_array_get_u64((ts).offsets, e1);
  __auto_type b20 = dirt_array_get_u64((ts).offsets, ((uint64_t)((uint64_t)(a2) + (uint64_t)(1ULL))));
  __auto_type b21 = dirt_array_get_u64((ts).offsets, e2);
  __auto_type s1 = dirt_str_slice(src, b10, b11);
  __auto_type s2 = dirt_str_slice(src, b20, b21);
  const char* _if45 = {0};
  if ((!dirt_str_eq(s1, s2))) {
    _if45 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_slice(src, 0ULL, b10), s2), dirt_str_slice(src, b11, b20)), s1), dirt_str_slice(src, b21, dirt_str_len(src)));
  } else {
  uint64_t _sa38 = (uint64_t)(rem);
  uint64_t _sb39 = (uint64_t)(1ULL);
  __auto_type _ta40 = ((_sa38 < _sb39) ? (uint64_t)0 : (uint64_t)(_sa38 - _sb39));
  __auto_type _ta41 = src;
  __auto_type _ta42 = ts;
  __auto_type _ta43 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta44 = end_pos;
  rem = _ta40;
  src = _ta41;
  ts = _ta42;
  pos = _ta43;
  end_pos = _ta44;
  goto _tco;
    _if45 = (const char*){0};
  }
    _if46 = _if45;
  }
    _if47 = _if46;
  }
    _if48 = _if47;
  }
    _if56 = _if48;
  } else {
  uint64_t _sa49 = (uint64_t)(rem);
  uint64_t _sb50 = (uint64_t)(1ULL);
  __auto_type _ta51 = ((_sa49 < _sb50) ? (uint64_t)0 : (uint64_t)(_sa49 - _sb50));
  __auto_type _ta52 = src;
  __auto_type _ta53 = ts;
  __auto_type _ta54 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta55 = end_pos;
  rem = _ta51;
  src = _ta52;
  ts = _ta53;
  pos = _ta54;
  end_pos = _ta55;
  goto _tco;
    _if56 = (const char*){0};
  }
    _if57 = _if56;
  }
    _if58 = _if57;
  }
  return _if58;
}

static const char* fn_u__find_and_mutate_fn(uint64_t rem, const char* src, TokStream ts, uint64_t pos, const char* target_fn) {
_tco:;
  const char* _if13 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if13 = "";
  } else {
  const char* _if12 = {0};
  if ((dirt_str_eq(dirt_array_get_str((ts).texts, pos), "fn") && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))), target_fn))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if2 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if2 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st1 = {0};
  _st1.pos = (tr).pos;
  _st1.stmts = "";
  _st1.expr = "";
  _st1.ty = "";
  _st1.counter = 0ULL;
  _st1.err = "";
    _if2 = _st1;
  }
  __auto_type nr = _if2;
  __auto_type b_start = ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL)));
  __auto_type b_end = fn_u__skip_braced(rem, ts, b_start, 1ULL);
  uint64_t _sa3 = (uint64_t)(b_end);
  uint64_t _sb4 = (uint64_t)(b_start);
    _if12 = fn_u__mutate_fn_body(((uint64_t)((uint64_t)(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4))) + (uint64_t)(1ULL))), src, ts, b_start, b_end);
  } else {
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type _ta7 = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  __auto_type _ta8 = src;
  __auto_type _ta9 = ts;
  __auto_type _ta10 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta11 = target_fn;
  rem = _ta7;
  src = _ta8;
  ts = _ta9;
  pos = _ta10;
  target_fn = _ta11;
  goto _tco;
    _if12 = (const char*){0};
  }
    _if13 = _if12;
  }
  return _if13;
}

static uint64_t fn_u__verify_laws_quiet_loop(uint64_t rem, uint64_t idx, DirtArray* law_names, DirtArray* law_smts, const char* tmp_prefix, const char* db_path, const char* branch) {
_tco:;
  uint64_t _if24 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(law_names)))) {
    _if24 = 0ULL;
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
  uint64_t _if23 = {0};
  if (dirt_str_eq(cached, "pass")) {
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
    _if23 = (uint64_t){0};
  } else {
  if (!eff__Process__run_z3) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_z3(smt);
  uint64_t _if22 = {0};
  if (dirt_str_eq(res, "unsat")) {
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
    _if22 = 6ULL;
  }
    _if23 = _if22;
  }
    _if24 = _if23;
  }
  return _if24;
}

static uint64_t fn_u__db_mutate(const char* db, const char* branch, const char* fn_name) {
  __auto_type src = fn_u__db_load_branch_src(db, branch);
  uint64_t _if5 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if5 = 3ULL;
  } else {
  __auto_type ts = fn_u__lex_source(src);
  __auto_type mut_src = fn_u__find_and_mutate_fn(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), src, ts, 0ULL, fn_name);
  uint64_t _if4 = {0};
  if (dirt_str_eq(mut_src, "")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("mutation_gate: skipped (no swappable branches in ", fn_name), ")"));
    _if4 = 0ULL;
  } else {
  __auto_type cr = fn_u__compile_dirt_source(mut_src);
  uint64_t _if3 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("mutation_gate: killed=1/1 (", fn_name), ", static)"));
    _if3 = 0ULL;
  } else {
  uint64_t _if2 = {0};
  if ((dirt_array_len((cr).law_names) == 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: WeakLaw (", fn_name), "): no laws cover target | hint: add a quantified law"));
    _if2 = 6ULL;
  } else {
  __auto_type vrc = fn_u__verify_laws_quiet_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, "", "", "");
  uint64_t _if1 = {0};
  if ((vrc == 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("mutation_gate: killed=1/1 (", fn_name), ", z3)"));
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("error: WeakLaw (", fn_name), "): mutant survived all laws | hint: strengthen laws covering "), fn_name));
    _if1 = 6ULL;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
  return _if5;
}

static uint64_t fn_u__skip_json_ws(uint64_t rem, const char* s, uint64_t idx) {
_tco:;
  uint64_t _if7 = {0};
  if ((rem == 0ULL)) {
    _if7 = idx;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  uint64_t _if6 = {0};
  if (((((b == 32ULL) || (b == 9ULL)) || (b == 13ULL)) || (b == 10ULL))) {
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
  } else {
    _if6 = idx;
  }
    _if7 = _if6;
  }
  return _if7;
}

static uint64_t fn_u__find_sub_loop(uint64_t rem, const char* s, const char* pat, uint64_t idx) {
_tco:;
  __auto_type plen = dirt_str_len(pat);
  __auto_type slen = dirt_str_len(s);
  uint64_t _if8 = {0};
  if (((rem == 0ULL) || (((uint64_t)((uint64_t)(idx) + (uint64_t)(plen))) > slen))) {
    _if8 = ((uint64_t)((uint64_t)(slen) + (uint64_t)(1ULL)));
  } else {
  uint64_t _if7 = {0};
  if (dirt_str_eq(dirt_str_slice(s, idx, ((uint64_t)((uint64_t)(idx) + (uint64_t)(plen)))), pat)) {
    _if7 = idx;
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = s;
  __auto_type _ta5 = pat;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  rem = _ta3;
  s = _ta4;
  pat = _ta5;
  idx = _ta6;
  goto _tco;
    _if7 = (uint64_t){0};
  }
    _if8 = _if7;
  }
  return _if8;
}

static uint64_t fn_u__find_json_val_start(const char* line, const char* key) {
  __auto_type pat = dirt_str_concat(dirt_str_concat("\"", key), "\"");
  __auto_type slen = dirt_str_len(line);
  __auto_type p0 = fn_u__find_sub_loop(((uint64_t)((uint64_t)(slen) + (uint64_t)(1ULL))), line, pat, 0ULL);
  uint64_t _if2 = {0};
  if ((p0 > slen)) {
    _if2 = ((uint64_t)((uint64_t)(slen) + (uint64_t)(1ULL)));
  } else {
  __auto_type p1 = fn_u__skip_json_ws(((uint64_t)((uint64_t)(slen) + (uint64_t)(1ULL))), line, ((uint64_t)((uint64_t)(p0) + (uint64_t)(dirt_str_len(pat)))));
  uint64_t _if1 = {0};
  if ((dirt_str_byte_at(line, p1) != 58ULL)) {
    _if1 = ((uint64_t)((uint64_t)(slen) + (uint64_t)(1ULL)));
  } else {
    _if1 = fn_u__skip_json_ws(((uint64_t)((uint64_t)(slen) + (uint64_t)(1ULL))), line, ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL))));
  }
    _if2 = _if1;
  }
  return _if2;
}

static const char* fn_u__extract_json_id(const char* line) {
  __auto_type slen = dirt_str_len(line);
  __auto_type v0 = fn_u__find_json_val_start(line, "id");
  const char* _if5 = {0};
  if ((v0 >= slen)) {
    _if5 = "";
  } else {
  __auto_type b = dirt_str_byte_at(line, v0);
  const char* _if4 = {0};
  if ((b == 34ULL)) {
  __auto_type end = fn_u__scan_str(((uint64_t)((uint64_t)(slen) + (uint64_t)(1ULL))), line, ((uint64_t)((uint64_t)(v0) + (uint64_t)(1ULL))), false);
  const char* _if1 = {0};
  if ((end == 0ULL)) {
    _if1 = "";
  } else {
    _if1 = dirt_str_slice(line, v0, end);
  }
    _if4 = _if1;
  } else {
  const char* _if3 = {0};
  if ((fn_u__is_digit(b) || (b == 45ULL))) {
  uint64_t _if2 = {0};
  if ((b == 45ULL)) {
    _if2 = ((uint64_t)((uint64_t)(v0) + (uint64_t)(1ULL)));
  } else {
    _if2 = v0;
  }
  __auto_type p_dig = _if2;
  __auto_type end = fn_u__scan_int(((uint64_t)((uint64_t)(slen) + (uint64_t)(1ULL))), line, p_dig);
    _if3 = dirt_str_slice(line, v0, end);
  } else {
    _if3 = "";
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
  return _if5;
}

static const char* fn_u__extract_json_str(const char* line, const char* key) {
  __auto_type slen = dirt_str_len(line);
  __auto_type v0 = fn_u__find_json_val_start(line, key);
  const char* _if4 = {0};
  if (((v0 >= slen) || (dirt_str_byte_at(line, v0) != 34ULL))) {
    _if4 = "";
  } else {
  __auto_type end = fn_u__scan_str(((uint64_t)((uint64_t)(slen) + (uint64_t)(1ULL))), line, ((uint64_t)((uint64_t)(v0) + (uint64_t)(1ULL))), false);
  const char* _if3 = {0};
  if ((end < ((uint64_t)((uint64_t)(v0) + (uint64_t)(2ULL))))) {
    _if3 = "";
  } else {
  uint64_t _sa1 = (uint64_t)(end);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = dirt_str_slice(line, ((uint64_t)((uint64_t)(v0) + (uint64_t)(1ULL))), ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
  }
    _if4 = _if3;
  }
  return _if4;
}

static const char* fn_u__mcp_tool_call(const char* db, const char* line) {
  __auto_type tname = fn_u__extract_json_str(line, "name");
  __auto_type br0 = fn_u__extract_json_str(line, "branch");
  const char* _if1 = {0};
  if (dirt_str_eq(br0, "")) {
    _if1 = "main";
  } else {
    _if1 = br0;
  }
  __auto_type br = _if1;
  __auto_type dname = fn_u__extract_json_str(line, "def_name");
  const char* _if11 = {0};
  if (dirt_str_eq(tname, "dirt_ls")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if11 = eff__Sqlite__exec(db, "SELECT name, kind, hash FROM defs WHERE branch = ?1 ORDER BY name", br, "", "");
  } else {
  const char* _if10 = {0};
  if (dirt_str_eq(tname, "dirt_cat")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if10 = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", br, dname, "");
  } else {
  const char* _if9 = {0};
  if (dirt_str_eq(tname, "dirt_deps")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if9 = eff__Sqlite__exec(db, "WITH RECURSIVE r(dep) AS (SELECT dep_name FROM def_deps WHERE branch = ?1 AND def_name = ?2 UNION SELECT d.dep_name FROM def_deps d JOIN r ON d.def_name = r.dep WHERE d.branch = ?1) SELECT dep FROM r ORDER BY dep", br, dname, "");
  } else {
  const char* _if8 = {0};
  if (dirt_str_eq(tname, "dirt_callers")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if8 = eff__Sqlite__exec(db, "WITH RECURSIVE r(caller) AS (SELECT def_name FROM def_deps WHERE branch = ?1 AND dep_name = ?2 UNION SELECT d.def_name FROM def_deps d JOIN r ON d.dep_name = r.caller WHERE d.branch = ?1) SELECT caller FROM r ORDER BY caller", br, dname, "");
  } else {
  const char* _if7 = {0};
  if (dirt_str_eq(tname, "dirt_sql")) {
  __auto_type q = fn_u__extract_json_str(line, "query");
  const char* _if2 = {0};
  if ((((((dirt_str_starts_with(q, "SELECT ") || dirt_str_starts_with(q, "select ")) || dirt_str_starts_with(q, "WITH ")) || dirt_str_starts_with(q, "with "))) && (dirt_str_contains(q, ";") == false))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = eff__Sqlite__exec(db, q, "", "", "");
  } else {
    _if2 = "error: ReadOnlySql";
  }
    _if7 = _if2;
  } else {
  const char* _if6 = {0};
  if (dirt_str_eq(tname, "dirt_check")) {
  __auto_type src = fn_u__db_load_branch_src(db, br);
  const char* _if5 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
    _if5 = "error: DbReadFailed";
  } else {
  __auto_type cr = fn_u__compile_dirt_source(src);
  const char* _if4 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if4 = dirt_str_concat("error: ", (cr).err);
  } else {
  __auto_type vrc = fn_u__verify_laws_quiet_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, dirt_str_concat(db, ".mcpchk"), db, br);
  const char* _if3 = {0};
  if ((vrc == 0ULL)) {
    _if3 = "check: ok";
  } else {
    _if3 = "error: LawFalsified";
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  } else {
    _if6 = "error: UnknownTool";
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

static uint64_t fn_u__mcp_handle_line(const char* db, const char* line) {
  __auto_type id = fn_u__extract_json_id(line);
  uint64_t _if5 = {0};
  if (dirt_str_eq(id, "")) {
    _if5 = 0ULL;
  } else {
  __auto_type method = fn_u__extract_json_str(line, "method");
  const char* _if4 = {0};
  if (dirt_str_eq(method, "initialize")) {
    _if4 = dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"dirt\",\"version\":\"0.2.0\"}}}");
  } else {
  const char* _if3 = {0};
  if (dirt_str_eq(method, "ping")) {
    _if3 = dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":{}}");
  } else {
  const char* _if2 = {0};
  if (dirt_str_eq(method, "tools/list")) {
  __auto_type t1 = "{\"name\":\"dirt_ls\",\"description\":\"List defs on a branch\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"}}}}";
  __auto_type t2 = "{\"name\":\"dirt_cat\",\"description\":\"Read source of one def\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"},\"def_name\":{\"type\":\"string\"}}}}";
  __auto_type t3 = "{\"name\":\"dirt_deps\",\"description\":\"Transitive dependencies of a def\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"},\"def_name\":{\"type\":\"string\"}}}}";
  __auto_type t4 = "{\"name\":\"dirt_callers\",\"description\":\"Transitive blast-radius callers of a def\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"},\"def_name\":{\"type\":\"string\"}}}}";
  __auto_type t5 = "{\"name\":\"dirt_check\",\"description\":\"Type-check and Z3-verify a branch\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"}}}}";
  __auto_type t6 = "{\"name\":\"dirt_sql\",\"description\":\"Read-only SQL query over Dirt DB\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"}}}}";
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":{\"tools\":["), t1), ","), t2), ","), t3), ","), t4), ","), t5), ","), t6), "]}}");
  } else {
  const char* _if1 = {0};
  if (dirt_str_eq(method, "tools/call")) {
  __auto_type out = fn_u__mcp_tool_call(db, line);
    _if1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":\""), dirt_str_json_escape(out)), "\"}]}}");
  } else {
    _if1 = dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"error\":{\"code\":-32601,\"message\":\"method not found\"}}");
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
  __auto_type resp = _if4;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(resp);
    _if5 = 0ULL;
  }
  return _if5;
}

static uint64_t fn_u__mcp_loop(uint64_t rem, const char* db) {
_tco:;
  uint64_t _if7 = {0};
  if ((rem == 0ULL)) {
    _if7 = 0ULL;
  } else {
  if (!eff__Io__read_line) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type line = eff__Io__read_line();
  uint64_t _if6 = {0};
  if (dirt_str_eq(line, "__EOF__")) {
    _if6 = 0ULL;
  } else {
  uint64_t _if1 = {0};
  if ((!dirt_str_eq(line, ""))) {
    _if1 = fn_u__mcp_handle_line(db, line);
  } else {
    _if1 = 0ULL;
  }
  __auto_type _h = _if1;
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = db;
  rem = _ta4;
  db = _ta5;
  goto _tco;
    _if6 = (uint64_t){0};
  }
    _if7 = _if6;
  }
  return _if7;
}

static uint64_t fn_u__print_guide() {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("dirt: self-hosted verified DB-native language (zero comments, Z3 laws, static capabilities)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("vcs: init <db> | branch list <db> | branch create <db> <br> (forks main) | ls <db> <br> | cat <db> <br> <def>");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("edit: tee-batch <db> <br> <file.dirt> | tee <db> <br> <name> <file.dirt> | mv <db> <br> <old> <new> | rm <db> <br> <def>");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("verify: check <db> <br> | mutate <db> <br> <fn> | merge <db> <br> [--no-push] (3-way merge + Z3 gate + git mirror)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println("query: deps <db> <br> <def> | callers <db> <br> <def> | diff <db> <br1> <br2> | log <db> | sql <db> <SELECT...>");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _6 = eff__Io__println("build: build <db> <br> <out> | build-wasm <db> <br> <out.wasm> | export <db> <br> <out.dirt> | mirror <db> [<path> <rem> <br>|--rm] | push <db> | mcp <db>");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _7 = eff__Io__println("rules: no // or /* comments | +x for reusable non-copy | sat_sub(k>=1) recursion | main protected");
  return 0ULL;
}

static uint64_t fn_u__run_compiler() {
  if (!eff__Args__arg_count) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type argc = eff__Args__arg_count();
  uint64_t _if65 = {0};
  if ((argc < 2ULL)) {
    _if65 = fn_u__print_guide();
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type cmd = eff__Args__arg(1ULL);
  uint64_t _if64 = {0};
  if ((((dirt_str_eq(cmd, "guide") || dirt_str_eq(cmd, "--help")) || dirt_str_eq(cmd, "-h")) || dirt_str_eq(cmd, "help"))) {
    _if64 = fn_u__print_guide();
  } else {
  uint64_t _if63 = {0};
  if (dirt_str_eq(cmd, "init")) {
  uint64_t _if1 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt init <db>");
    _if1 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = fn_u__db_init(eff__Args__arg(2ULL));
  }
    _if63 = _if1;
  } else {
  uint64_t _if62 = {0};
  if (dirt_str_eq(cmd, "branch")) {
  uint64_t _if4 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt branch list <db> | dirt branch create <db> <branch>");
    _if4 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sub = eff__Args__arg(2ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(3ULL);
  uint64_t _if3 = {0};
  if (dirt_str_eq(sub, "list")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if3 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name FROM branches ORDER BY name", "", "", ""));
  } else {
  uint64_t _if2 = {0};
  if ((dirt_str_eq(sub, "create") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = fn_u__db_branch_create(db, eff__Args__arg(4ULL));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt branch list <db> | dirt branch create <db> <branch>");
    _if2 = 1ULL;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if62 = _if4;
  } else {
  uint64_t _if61 = {0};
  if (dirt_str_eq(cmd, "mirror")) {
  uint64_t _if8 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mirror <db> [<export_path> <git_remote> <git_branch> | --rm]");
    _if8 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(2ULL);
  uint64_t _if7 = {0};
  if ((argc == 3ULL)) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if7 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, export_path, git_remote, git_branch FROM remotes ORDER BY name", "", "", ""));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if6 = {0};
  if (((argc == 4ULL) && dirt_str_eq(eff__Args__arg(3ULL), "--rm"))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r = eff__Sqlite__exec(db, "DELETE FROM remotes WHERE name = 'main'", "", "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("remote_removed: main");
    _if6 = 0ULL;
  } else {
  uint64_t _if5 = {0};
  if ((argc >= 6ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if5 = fn_u__db_remote_set(db, eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mirror <db> [<export_path> <git_remote> <git_branch> | --rm]");
    _if5 = 1ULL;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
    _if61 = _if8;
  } else {
  uint64_t _if60 = {0};
  if (dirt_str_eq(cmd, "remote")) {
  uint64_t _if12 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt remote list <db> | dirt remote set <db> <export_path> <git_remote> <git_branch> | dirt remote rm <db>");
    _if12 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sub = eff__Args__arg(2ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(3ULL);
  uint64_t _if11 = {0};
  if (dirt_str_eq(sub, "list")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if11 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, export_path, git_remote, git_branch FROM remotes ORDER BY name", "", "", ""));
  } else {
  uint64_t _if10 = {0};
  if (dirt_str_eq(sub, "rm")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r = eff__Sqlite__exec(db, "DELETE FROM remotes WHERE name = 'main'", "", "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("remote_removed: main");
    _if10 = 0ULL;
  } else {
  uint64_t _if9 = {0};
  if ((dirt_str_eq(sub, "set") && (argc >= 7ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if9 = fn_u__db_remote_set(db, eff__Args__arg(4ULL), eff__Args__arg(5ULL), eff__Args__arg(6ULL));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt remote list <db> | dirt remote set <db> <export_path> <git_remote> <git_branch> | dirt remote rm <db>");
    _if9 = 1ULL;
  }
    _if10 = _if9;
  }
    _if11 = _if10;
  }
    _if12 = _if11;
  }
    _if60 = _if12;
  } else {
  uint64_t _if59 = {0};
  if (dirt_str_eq(cmd, "export")) {
  uint64_t _if13 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt export <db> <branch> <out.dirt>");
    _if13 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if13 = fn_u__db_export(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if59 = _if13;
  } else {
  uint64_t _if58 = {0};
  if (dirt_str_eq(cmd, "push")) {
  uint64_t _if15 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt push <db>");
    _if15 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type exp = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT export_path FROM remotes WHERE name = 'main'", "", "", "");
  uint64_t _if14 = {0};
  if (((dirt_str_eq(exp, "") || dirt_str_eq(exp, "OK")) || dirt_str_starts_with(exp, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: NoRemoteConfigured");
    _if14 = 7ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if14 = fn_u__db_push_mirror(eff__Args__arg(2ULL), "dirt: push main");
  }
    _if15 = _if14;
  }
    _if58 = _if15;
  } else {
  uint64_t _if57 = {0};
  if (dirt_str_eq(cmd, "tee")) {
  uint64_t _if16 = {0};
  if ((argc < 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt tee <db> <branch> <name> <file.dirt>");
    _if16 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if16 = fn_u__db_tee(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  }
    _if57 = _if16;
  } else {
  uint64_t _if56 = {0};
  if (dirt_str_eq(cmd, "tee-batch")) {
  uint64_t _if17 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt tee-batch <db> <branch> <file.dirt>");
    _if17 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if17 = fn_u__db_tee_batch(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if56 = _if17;
  } else {
  uint64_t _if55 = {0};
  if (dirt_str_eq(cmd, "ls")) {
  uint64_t _if18 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt ls <db> <branch>");
    _if18 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if18 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT name FROM defs WHERE branch = ?1 ORDER BY name", eff__Args__arg(3ULL), "", ""));
  }
    _if55 = _if18;
  } else {
  uint64_t _if54 = {0};
  if (dirt_str_eq(cmd, "cat")) {
  uint64_t _if19 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt cat <db> <branch> <def>");
    _if19 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if19 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", eff__Args__arg(3ULL), eff__Args__arg(4ULL), ""));
  }
    _if54 = _if19;
  } else {
  uint64_t _if53 = {0};
  if (dirt_str_eq(cmd, "deps")) {
  uint64_t _if20 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt deps <db> <branch> <def>");
    _if20 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if20 = fn_u__db_deps(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if53 = _if20;
  } else {
  uint64_t _if52 = {0};
  if (dirt_str_eq(cmd, "callers")) {
  uint64_t _if21 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt callers <db> <branch> <def>");
    _if21 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if21 = fn_u__db_callers(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if52 = _if21;
  } else {
  uint64_t _if51 = {0};
  if (dirt_str_eq(cmd, "mv")) {
  uint64_t _if22 = {0};
  if ((argc < 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mv <db> <branch> <old> <new>");
    _if22 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if22 = fn_u__db_mv(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  }
    _if51 = _if22;
  } else {
  uint64_t _if50 = {0};
  if (dirt_str_eq(cmd, "rm")) {
  uint64_t _if23 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt rm <db> <branch> <def>");
    _if23 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if23 = fn_u__db_rm(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if50 = _if23;
  } else {
  uint64_t _if49 = {0};
  if (dirt_str_eq(cmd, "diff")) {
  uint64_t _if24 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt diff <db> <branch1> <branch2>");
    _if24 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if24 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT a.name, a.hash, COALESCE(b.hash, 'MISSING') FROM defs a LEFT JOIN defs b ON a.name = b.name AND b.branch = ?2 WHERE a.branch = ?1 AND a.hash != COALESCE(b.hash, '') ORDER BY a.name", eff__Args__arg(3ULL), eff__Args__arg(4ULL), ""));
  }
    _if49 = _if24;
  } else {
  uint64_t _if48 = {0};
  if (dirt_str_eq(cmd, "log")) {
  uint64_t _if25 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt log <db>");
    _if25 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if25 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT id, branch, action, detail FROM snapshots ORDER BY id DESC LIMIT 20", "", "", ""));
  }
    _if48 = _if25;
  } else {
  uint64_t _if47 = {0};
  if (dirt_str_eq(cmd, "sql")) {
  uint64_t _if26 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt sql <db> <SELECT ...>");
    _if26 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if26 = fn_u__db_sql(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  }
    _if47 = _if26;
  } else {
  uint64_t _if46 = {0};
  if (dirt_str_eq(cmd, "dump")) {
  uint64_t _if29 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt dump <db> <branch>");
    _if29 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = fn_u__db_load_branch_src(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  uint64_t _if28 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if28 = 3ULL;
  } else {
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if27 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if27 = 5ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println((cr).c_code);
    _if27 = 0ULL;
  }
    _if28 = _if27;
  }
    _if29 = _if28;
  }
    _if46 = _if29;
  } else {
  uint64_t _if45 = {0};
  if (dirt_str_eq(cmd, "check")) {
  uint64_t _if30 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt check <db> <branch>");
    _if30 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if30 = fn_u__db_check(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  }
    _if45 = _if30;
  } else {
  uint64_t _if44 = {0};
  if (dirt_str_eq(cmd, "mutate")) {
  uint64_t _if31 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mutate <db> <branch> <fn_name>");
    _if31 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if31 = fn_u__db_mutate(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if44 = _if31;
  } else {
  uint64_t _if43 = {0};
  if (dirt_str_eq(cmd, "merge")) {
  uint64_t _if33 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt merge <db> <branch> [--no-push]");
    _if33 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  bool _if32 = {0};
  if (((argc >= 5ULL) && dirt_str_eq(eff__Args__arg(4ULL), "--no-push"))) {
    _if32 = false;
  } else {
    _if32 = true;
  }
  __auto_type do_push = _if32;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if33 = fn_u__db_merge(eff__Args__arg(2ULL), eff__Args__arg(3ULL), do_push);
  }
    _if43 = _if33;
  } else {
  uint64_t _if42 = {0};
  if (dirt_str_eq(cmd, "build")) {
  uint64_t _if34 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt build <db> <branch> <out.bin>");
    _if34 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if34 = fn_u__db_build(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if42 = _if34;
  } else {
  uint64_t _if41 = {0};
  if (dirt_str_eq(cmd, "build-wasm")) {
  uint64_t _if35 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt build-wasm <db> <branch> <out.wasm>");
    _if35 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if35 = fn_u__db_build_wasm(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if41 = _if35;
  } else {
  uint64_t _if40 = {0};
  if (dirt_str_eq(cmd, "mcp")) {
  uint64_t _if36 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mcp <db>");
    _if36 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if36 = fn_u__mcp_loop(1000000ULL, eff__Args__arg(2ULL));
  }
    _if40 = _if36;
  } else {
  uint64_t _if39 = {0};
  if ((argc >= 3ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type in_path = eff__Args__arg(1ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type out_path = eff__Args__arg(2ULL);
  uint64_t _if38 = {0};
  if (dirt_str_contains(out_path, ".db")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: RefusingToOverwriteDb (", out_path), ")"));
    _if38 = 1ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(in_path);
  uint64_t _if37 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FileNotFound (", in_path), ") | hint: run 'dirt guide' for CLI syntax"));
    _if37 = 1ULL;
  } else {
    _if37 = fn_u__compile_file(src, out_path);
  }
    _if38 = _if37;
  }
    _if39 = _if38;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: UnknownCommand (", cmd), ") | hint: run 'dirt guide' for CLI syntax"));
    _if39 = 1ULL;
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
    _if50 = _if49;
  }
    _if51 = _if50;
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
  return _if65;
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
  __auto_type _sav7 = eff__Process__git_mirror;
  eff__Process__git_mirror = dirt_host_git_mirror;
  __auto_type _sav8 = eff__Sqlite__exec;
  eff__Sqlite__exec = dirt_host_sqlite_exec;
  __auto_type _sav9 = eff__Args__arg_count;
  eff__Args__arg_count = dirt_host_arg_count;
  __auto_type _sav10 = eff__Args__arg;
  eff__Args__arg = dirt_host_arg;
  __auto_type _sav11 = eff__Io__println;
  eff__Io__println = dirt_host_println;
  __auto_type _sav12 = eff__Io__read_line;
  eff__Io__read_line = dirt_host_read_line;
  __auto_type _prov13 = fn_u__run_compiler();
  eff__Io__println = _sav11;
  eff__Io__read_line = _sav12;
  __auto_type _prov14 = _prov13;
  eff__Args__arg_count = _sav9;
  eff__Args__arg = _sav10;
  __auto_type _prov15 = _prov14;
  eff__Sqlite__exec = _sav8;
  __auto_type _prov16 = _prov15;
  eff__Process__compile_c = _sav3;
  eff__Process__compile_wasm = _sav4;
  eff__Process__run_z3 = _sav5;
  eff__Process__run_bin_out = _sav6;
  eff__Process__git_mirror = _sav7;
  __auto_type _prov17 = _prov16;
  eff__Fs__read_file = _sav1;
  eff__Fs__write_file = _sav2;
  return _prov17;
}

int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; return (int)fn_u__main(); }
