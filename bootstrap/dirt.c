#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <dlfcn.h>
#define DIRT_EXPORT __attribute__((visibility("default")))

static bool dirt_str_eq(const char* a, const char* b) {
  if (a == b) return true;
  if (!a || !b) return false;
  return strcmp(a, b) == 0;
}
static uint64_t dirt_str_hash(const char* s) { uint64_t h = 14695981039346656037ULL; if (!s) return h; while (*s) { h = (h ^ (uint8_t)(*s++)) * 1099511628211ULL; } return h ? h : 1ULL; }
static bool dirt_str_is_valid_utf8(const char* s) { if (!s) return true; const unsigned char* p = (const unsigned char*)s; while (*p) { unsigned char c = *p; if (c < 0x80) { p++; } else if ((c & 0xE0) == 0xC0) { if ((p[1] & 0xC0) != 0x80 || c < 0xC2) return false; p += 2; } else if ((c & 0xF0) == 0xE0) { if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return false; if (c == 0xE0 && p[1] < 0xA0) return false; if (c == 0xED && p[1] >= 0xA0) return false; p += 3; } else if ((c & 0xF8) == 0xF0) { if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return false; if (c == 0xF0 && p[1] < 0x90) return false; if (c > 0xF4 || (c == 0xF4 && p[1] >= 0x90)) return false; p += 4; } else { return false; } } return true; }
typedef void (*DirtDropFn)(void*);
typedef struct DirtRcHeader { _Atomic uint64_t rc; uint64_t size; DirtDropFn drop; struct DirtRcHeader* prev; struct DirtRcHeader* next; } DirtRcHeader;
typedef struct DirtStrNode { struct DirtStrNode* next; } DirtStrNode;
static DirtRcHeader* g_dirt_rc_head = NULL;
static DirtStrNode* g_dirt_str_head = NULL;
static bool g_dirt_cleanup_reg = false;
static uint64_t g_dirt_alloc_count = 0;
static uint64_t g_dirt_free_count = 0;
static uint64_t g_dirt_reuse_count = 0;
static uint64_t g_dirt_str_count = 0;
static void dirt_rt_cleanup(void) { while (g_dirt_rc_head) { DirtRcHeader* h = g_dirt_rc_head; g_dirt_rc_head = h->next; if (h->drop) h->drop((void*)(h + 1)); free(h); } while (g_dirt_str_head) { DirtStrNode* s = g_dirt_str_head; g_dirt_str_head = s->next; free(s); } g_dirt_str_count = 0; }
static void dirt_ensure_cleanup(void) { if (!g_dirt_cleanup_reg) { g_dirt_cleanup_reg = true; atexit(dirt_rt_cleanup); } }
static char* dirt_str_alloc(size_t size) { dirt_ensure_cleanup(); DirtStrNode* n = (DirtStrNode*)calloc(1, sizeof(DirtStrNode) + size); if (!n) abort(); n->next = g_dirt_str_head; g_dirt_str_head = n; g_dirt_str_count++; return (char*)(n + 1); }
static void* dirt_rc_alloc_drop(size_t size, DirtDropFn drop) { dirt_ensure_cleanup(); g_dirt_alloc_count++; DirtRcHeader* h = (DirtRcHeader*)calloc(1, sizeof(DirtRcHeader) + size); if (!h) abort(); atomic_init(&h->rc, 1ULL); h->size = (uint64_t)size; h->drop = drop; h->prev = NULL; h->next = g_dirt_rc_head; if (g_dirt_rc_head) g_dirt_rc_head->prev = h; g_dirt_rc_head = h; return (void*)(h + 1); }
static inline void dirt_rc_retain(void* p) { if (p) atomic_fetch_add_explicit(&((DirtRcHeader*)p - 1)->rc, 1ULL, memory_order_relaxed); }
static inline bool dirt_rc_is_unique(void* p) { return p && atomic_load_explicit(&((DirtRcHeader*)p - 1)->rc, memory_order_acquire) == 1ULL; }
static inline void dirt_rc_release(void* p) { if (!p) return; DirtRcHeader* h = (DirtRcHeader*)p - 1; uint64_t prev = atomic_fetch_sub_explicit(&h->rc, 1ULL, memory_order_acq_rel); if (prev == 1ULL) { g_dirt_free_count++; if (h->prev) h->prev->next = h->next; else g_dirt_rc_head = h->next; if (h->next) h->next->prev = h->prev; if (h->drop) h->drop(p); free(h); } }
typedef struct { uint64_t len; uint64_t cap; uint64_t* data; } DirtArray;
typedef struct { uint64_t len; uint8_t* data; } DirtBytes;
typedef struct { uint64_t len; uint64_t cap; char* data; } DirtStrBuf;
typedef struct { const char* key; uint64_t hash; uint64_t val; } DirtMapEntry;
typedef struct { uint64_t len; uint64_t cap; DirtMapEntry* entries; } DirtMap;
static void dirt_array_drop(void* p) { DirtArray* a = (DirtArray*)p; if (a && a->data) { free(a->data); a->data = NULL; } }
static void dirt_bytes_drop(void* p) { DirtBytes* b = (DirtBytes*)p; if (b && b->data) { free(b->data); b->data = NULL; } }
static void dirt_strbuf_drop(void* p) { DirtStrBuf* b = (DirtStrBuf*)p; if (b && b->data) { free(b->data); b->data = NULL; } }
static void dirt_map_drop(void* p) { DirtMap* m = (DirtMap*)p; if (m && m->entries) { free(m->entries); m->entries = NULL; } }
static DirtArray* dirt_array_new(void) { DirtArray* a = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); a->len = 0; a->cap = 4; a->data = (uint64_t*)calloc(4, sizeof(uint64_t)); return a; }
static DirtArray* dirt_array_push(DirtArray* a, uint64_t val) { if (dirt_rc_is_unique(a)) { g_dirt_reuse_count++; if (a->len >= a->cap) { a->cap = a->cap ? a->cap * 2 : 4; a->data = (uint64_t*)realloc(a->data, a->cap * sizeof(uint64_t)); } a->data[a->len++] = val; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->cap = a->len + 4; n->len = a->len + 1; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); n->data[a->len] = val; return n; }
static uint64_t dirt_array_len(DirtArray* a) { return a ? a->len : 0; }
static uint64_t dirt_array_get_u64(DirtArray* a, uint64_t i) { return (a && i < a->len) ? a->data[i] : 0; }
static const char* dirt_array_get_str(DirtArray* a, uint64_t i) { return (a && i < a->len && a->data[i]) ? (const char*)(uintptr_t)a->data[i] : ""; }
static DirtArray* dirt_array_set(DirtArray* a, uint64_t i, uint64_t v) { if (!a) return a; if (dirt_rc_is_unique(a)) { g_dirt_reuse_count++; if (i < a->len) a->data[i] = v; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->len = a->len; n->cap = a->cap; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); if (i < n->len) n->data[i] = v; return n; }
static DirtStrBuf* dirt_strbuf_new(void) { DirtStrBuf* b = (DirtStrBuf*)dirt_rc_alloc_drop(sizeof(DirtStrBuf), dirt_strbuf_drop); b->len = 0; b->cap = 64; b->data = (char*)malloc(64); b->data[0] = '\0'; return b; }
static DirtStrBuf* dirt_strbuf_push(DirtStrBuf* b, const char* s) { if (!b || !s || !s[0]) return b; size_t sl = strlen(s); if (dirt_rc_is_unique(b)) { g_dirt_reuse_count++; if (b->len + sl + 1 > b->cap) { while (b->len + sl + 1 > b->cap) b->cap *= 2; b->data = (char*)realloc(b->data, b->cap); } memcpy(b->data + b->len, s, sl); b->len += sl; b->data[b->len] = '\0'; return b; } DirtStrBuf* n = (DirtStrBuf*)dirt_rc_alloc_drop(sizeof(DirtStrBuf), dirt_strbuf_drop); n->cap = b->len + sl + 64; n->len = b->len + sl; n->data = (char*)malloc(n->cap); if (b->len) memcpy(n->data, b->data, b->len); memcpy(n->data + b->len, s, sl); n->data[n->len] = '\0'; return n; }
static uint64_t dirt_strbuf_len(DirtStrBuf* b) { return b ? b->len : 0; }
static const char* dirt_strbuf_finish(DirtStrBuf* b) { if (!b || b->len == 0) return ""; char* r = dirt_str_alloc((size_t)b->len + 1); memcpy(r, b->data, (size_t)b->len); r[b->len] = '\0'; return r; }
static void dirt_map_put_raw(DirtMapEntry* ents, uint64_t cap, const char* k, uint64_t h, uint64_t v, uint64_t* len_ptr) { uint64_t mask = cap - 1; uint64_t idx = h & mask; while (ents[idx].key) { if (ents[idx].hash == h && dirt_str_eq(ents[idx].key, k)) { ents[idx].val = v; return; } idx = (idx + 1) & mask; } ents[idx].key = k; ents[idx].hash = h; ents[idx].val = v; (*len_ptr)++; }
static void dirt_map_grow(DirtMap* m) { uint64_t ncap = m->cap ? m->cap * 2 : 16; DirtMapEntry* nents = (DirtMapEntry*)calloc((size_t)ncap, sizeof(DirtMapEntry)); uint64_t nlen = 0; for (uint64_t i = 0; i < m->cap; i++) { if (m->entries[i].key) dirt_map_put_raw(nents, ncap, m->entries[i].key, m->entries[i].hash, m->entries[i].val, &nlen); } free(m->entries); m->entries = nents; m->cap = ncap; m->len = nlen; }
static DirtMap* dirt_map_new(void) { DirtMap* m = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); m->len = 0; m->cap = 16; m->entries = (DirtMapEntry*)calloc(16, sizeof(DirtMapEntry)); return m; }
static DirtMap* dirt_map_insert(DirtMap* m, const char* k, uint64_t v) { if (!m) m = dirt_map_new(); uint64_t h = dirt_str_hash(k); if (dirt_rc_is_unique(m)) { g_dirt_reuse_count++; if ((m->len + 1) * 10 >= m->cap * 7) dirt_map_grow(m); dirt_map_put_raw(m->entries, m->cap, k, h, v, &m->len); return m; } DirtMap* n = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); n->cap = m->cap ? m->cap : 16; n->len = m->len; n->entries = (DirtMapEntry*)malloc((size_t)n->cap * sizeof(DirtMapEntry)); memcpy(n->entries, m->entries, (size_t)n->cap * sizeof(DirtMapEntry)); if ((n->len + 1) * 10 >= n->cap * 7) dirt_map_grow(n); dirt_map_put_raw(n->entries, n->cap, k, h, v, &n->len); return n; }
static DirtMapEntry* dirt_map_find(DirtMap* m, const char* k) { if (!m || m->cap == 0) return NULL; uint64_t h = dirt_str_hash(k); uint64_t mask = m->cap - 1; uint64_t idx = h & mask; while (m->entries[idx].key) { if (m->entries[idx].hash == h && dirt_str_eq(m->entries[idx].key, k)) return &m->entries[idx]; idx = (idx + 1) & mask; } return NULL; }
static bool dirt_map_contains(DirtMap* m, const char* k) { return dirt_map_find(m, k) != NULL; }
static uint64_t dirt_map_len(DirtMap* m) { return m ? m->len : 0; }
static uint64_t dirt_map_get_u64(DirtMap* m, const char* k) { DirtMapEntry* e = dirt_map_find(m, k); return e ? e->val : 0; }
static const char* dirt_map_get_str(DirtMap* m, const char* k) { DirtMapEntry* e = dirt_map_find(m, k); return (e && e->val) ? (const char*)(uintptr_t)e->val : ""; }
static DirtBytes* dirt_bytes_from_str(const char* s) { size_t l = s ? strlen(s) : 0; DirtBytes* b = (DirtBytes*)dirt_rc_alloc_drop(sizeof(DirtBytes), dirt_bytes_drop); b->len = (uint64_t)l; b->data = (uint8_t*)malloc(l + 1); if (l) memcpy(b->data, s, l); b->data[l] = 0; return b; }
static uint64_t dirt_bytes_len(DirtBytes* b) { return b ? b->len : 0; }
typedef struct { uint64_t state; } DirtTape;
static DirtTape* dirt_tape_new(uint64_t seed) { DirtTape* t = (DirtTape*)dirt_rc_alloc_drop(sizeof(DirtTape), NULL); t->state = seed ? seed : 0x9e3779b97f4a7c15ULL; return t; }
static uint64_t dirt_tape_next_u64(DirtTape* t) { if (!t) return 0; uint64_t z = (t->state += 0x9e3779b97f4a7c15ULL); z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL; z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL; return z ^ (z >> 31); }
static bool dirt_tape_next_bool(DirtTape* t) { return (dirt_tape_next_u64(t) & 1ULL) != 0; }
static uint8_t dirt_tape_next_u8(DirtTape* t) { return (uint8_t)(dirt_tape_next_u64(t) & 255ULL); }
typedef struct { const char* ptr; size_t len; } DirtStrLenCache;
static DirtStrLenCache g_dirt_slen_cache[8];
static uint64_t dirt_str_len(const char* s) { if (!s) return 0; size_t slot = (((uintptr_t)s) >> 4) & 7U; if (g_dirt_slen_cache[slot].ptr == s) return (uint64_t)g_dirt_slen_cache[slot].len; size_t l = strlen(s); g_dirt_slen_cache[slot].ptr = s; g_dirt_slen_cache[slot].len = l; return (uint64_t)l; }
static uint64_t dirt_str_byte_at(const char* s, uint64_t i) { if (!s) return 0; uint64_t l = dirt_str_len(s); return i < l ? (uint64_t)(unsigned char)s[i] : 0; }
static const char* dirt_u64_to_str(uint64_t n) { char* buf = dirt_str_alloc(32); snprintf(buf, 32, "%llu", (unsigned long long)n); return buf; }
static bool dirt_f64_eq_bits(double a, double b) { uint64_t ba = 0, bb = 0; memcpy(&ba, &a, 8); memcpy(&bb, &b, 8); return ba == bb; }
static const char* dirt_f64_to_str(double d) { char* buf = dirt_str_alloc(64); snprintf(buf, 64, "%.17g", d); return buf; }
static const char* dirt_str_concat(const char* a, const char* b) { size_t la = a ? (size_t)dirt_str_len(a) : 0, lb = b ? (size_t)dirt_str_len(b) : 0; char* r = dirt_str_alloc(la + lb + 1); if (la) memcpy(r, a, la); if (lb) memcpy(r + la, b, lb); r[la + lb] = '\0'; return r; }
static const char* dirt_str_slice(const char* s, uint64_t start, uint64_t end) { size_t l = s ? (size_t)dirt_str_len(s) : 0; if (start > l) start = l; if (end > l) end = l; while (start > 0 && start < l && (((unsigned char)s[start]) & 0xC0) == 0x80) start--; while (end > start && end < l && (((unsigned char)s[end]) & 0xC0) == 0x80) end--; if (end < start) end = start; size_t n = (size_t)(end - start); char* r = dirt_str_alloc(n + 1); if (n) memcpy(r, s + start, n); r[n] = '\0'; return r; }
static inline uint32_t dirt_rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32U - n)); }
static void dirt_b3_g(uint32_t s[16], int a, int b, int c, int d, uint32_t mx, uint32_t my) { s[a] += s[b] + mx; s[d] = dirt_rotr32(s[d] ^ s[a], 16); s[c] += s[d]; s[b] = dirt_rotr32(s[b] ^ s[c], 12); s[a] += s[b] + my; s[d] = dirt_rotr32(s[d] ^ s[a], 8); s[c] += s[d]; s[b] = dirt_rotr32(s[b] ^ s[c], 7); }
static void dirt_b3_compress(const uint32_t cv[8], const uint8_t block[64], uint8_t blen, uint64_t ctr, uint32_t flags, uint32_t out[16]) { static const uint32_t IV[8] = {0x6A09E667U,0xBB67AE85U,0x3C6EF372U,0xA54FF53AU,0x510E527FU,0x9B05688CU,0x1F83D9ABU,0x5BE0CD19U}; static const uint8_t P[16] = {2,6,3,10,7,0,4,13,1,11,12,5,9,14,15,8}; uint32_t m[16]; for (int i=0;i<16;i++) m[i] = (uint32_t)block[4*i] | ((uint32_t)block[4*i+1]<<8) | ((uint32_t)block[4*i+2]<<16) | ((uint32_t)block[4*i+3]<<24); uint32_t s[16] = {cv[0],cv[1],cv[2],cv[3],cv[4],cv[5],cv[6],cv[7],IV[0],IV[1],IV[2],IV[3],(uint32_t)ctr,(uint32_t)(ctr>>32),(uint32_t)blen,flags}; for (int r=0;r<7;r++) { dirt_b3_g(s,0,4,8,12,m[0],m[1]); dirt_b3_g(s,1,5,9,13,m[2],m[3]); dirt_b3_g(s,2,6,10,14,m[4],m[5]); dirt_b3_g(s,3,7,11,15,m[6],m[7]); dirt_b3_g(s,0,5,10,15,m[8],m[9]); dirt_b3_g(s,1,6,11,12,m[10],m[11]); dirt_b3_g(s,2,7,8,13,m[12],m[13]); dirt_b3_g(s,3,4,9,14,m[14],m[15]); uint32_t nm[16]; for (int i=0;i<16;i++) nm[i] = m[P[i]]; memcpy(m, nm, sizeof(m)); } for (int i=0;i<8;i++) { out[i] = s[i] ^ s[i+8]; out[i+8] = s[i+8] ^ cv[i]; } }
static void dirt_b3_chunk(const uint8_t* data, size_t len, uint64_t cidx, uint32_t root_flag, uint32_t cv_out[8]) { static const uint32_t IV[8] = {0x6A09E667U,0xBB67AE85U,0x3C6EF372U,0xA54FF53AU,0x510E527FU,0x9B05688CU,0x1F83D9ABU,0x5BE0CD19U}; uint32_t cv[8]; memcpy(cv, IV, sizeof(cv)); size_t off = 0; int bidx = 0; do { uint8_t blk[64]; memset(blk, 0, 64); size_t take = len - off; if (take > 64) take = 64; if (take) memcpy(blk, data + off, take); uint32_t fl = (bidx == 0 ? 1U : 0U) | (off + take >= len ? (2U | root_flag) : 0U); uint32_t out[16]; dirt_b3_compress(cv, blk, (uint8_t)take, cidx, fl, out); memcpy(cv, out, 32); off += take; bidx++; } while (off < len); memcpy(cv_out, cv, 32); }
static void dirt_b3_parent(const uint32_t l[8], const uint32_t r[8], uint32_t root_flag, uint32_t out_cv[8]) { static const uint32_t IV[8] = {0x6A09E667U,0xBB67AE85U,0x3C6EF372U,0xA54FF53AU,0x510E527FU,0x9B05688CU,0x1F83D9ABU,0x5BE0CD19U}; uint8_t blk[64]; for (int i=0;i<8;i++) { blk[4*i]=(uint8_t)l[i]; blk[4*i+1]=(uint8_t)(l[i]>>8); blk[4*i+2]=(uint8_t)(l[i]>>16); blk[4*i+3]=(uint8_t)(l[i]>>24); blk[32+4*i]=(uint8_t)r[i]; blk[32+4*i+1]=(uint8_t)(r[i]>>8); blk[32+4*i+2]=(uint8_t)(r[i]>>16); blk[32+4*i+3]=(uint8_t)(r[i]>>24); } uint32_t out[16]; dirt_b3_compress(IV, blk, 64, 0, 4U | root_flag, out); memcpy(out_cv, out, 32); }
static const char* dirt_blake3_hex(const char* s) { const uint8_t* data = (const uint8_t*)(s ? s : ""); size_t len = s ? (size_t)dirt_str_len(s) : 0; uint32_t root_cv[8]; if (len <= 1024) { dirt_b3_chunk(data, len, 0, 8U, root_cv); } else { uint32_t stack[54][8]; int sp = 0; uint64_t cidx = 0; size_t off = 0; while (off < len) { size_t clen = len - off; if (clen > 1024) clen = 1024; uint32_t cv[8]; dirt_b3_chunk(data + off, clen, cidx, 0U, cv); off += clen; cidx++; uint64_t total = cidx; while ((total & 1ULL) == 0ULL && sp > 0 && off < len) { dirt_b3_parent(stack[sp - 1], cv, 0U, cv); sp--; total >>= 1; } if (off < len) { memcpy(stack[sp], cv, 32); sp++; } else { while (sp > 1) { dirt_b3_parent(stack[sp - 1], cv, 0U, cv); sp--; } dirt_b3_parent(stack[0], cv, 8U, root_cv); } } } static const char* H = "0123456789abcdef"; char* hex = dirt_str_alloc(65); for (int i=0;i<8;i++) { for (int b=0;b<4;b++) { uint8_t v = (uint8_t)(root_cv[i] >> (8 * b)); hex[(i*4+b)*2] = H[v >> 4]; hex[(i*4+b)*2+1] = H[v & 15]; } } hex[64] = '\0'; return hex; }
static bool dirt_str_contains(const char* s, const char* sub) { return s && sub && strstr(s, sub) != NULL; }
static bool dirt_str_starts_with(const char* s, const char* pre) { return s && pre && strncmp(s, pre, strlen(pre)) == 0; }
static const char* dirt_str_json_escape(const char* s) { if (!s) return ""; size_t l = strlen(s); char* r = dirt_str_alloc(l * 2 + 2); size_t j = 0; for (size_t i = 0; i < l; i++) { unsigned char c = (unsigned char)s[i]; if (c == '"') { r[j++] = '\\'; r[j++] = '"'; } else if (c == '\\') { r[j++] = '\\'; r[j++] = '\\'; } else if (c == '\n') { r[j++] = '\\'; r[j++] = 'n'; } else if (c == '\r') { r[j++] = '\\'; r[j++] = 'r'; } else if (c == '\t') { r[j++] = '\\'; r[j++] = 't'; } else if (c >= 32) { r[j++] = (char)c; } } r[j] = '\0'; return r; }
typedef struct { uint32_t prev; const char* def; uint32_t line; const char* ctx; } DirtTraceEntry;
static DirtTraceEntry g_dirt_trace_ring[256];
static uint32_t g_dirt_trace_next = 1;
static uint32_t dirt_trace_push(uint32_t prev, const char* def, uint32_t line, const char* ctx) { uint32_t id = g_dirt_trace_next++; if (id == 0) id = g_dirt_trace_next++; uint32_t slot = id & 255U; g_dirt_trace_ring[slot].prev = prev; g_dirt_trace_ring[slot].def = def ? def : ""; g_dirt_trace_ring[slot].line = line; g_dirt_trace_ring[slot].ctx = ctx ? ctx : ""; return id; }
static const char* dirt_trace_format(uint32_t id) { char* out = dirt_str_alloc(2048); out[0] = '\0'; uint32_t cur = id; for (int step = 0; step < 32 && cur != 0; step++) { DirtTraceEntry* e = &g_dirt_trace_ring[cur & 255U]; char lb[256]; if (e->ctx && e->ctx[0]) snprintf(lb, sizeof(lb), "%s@%s:%u(%s)", step > 0 ? " <- " : "", e->def, e->line, e->ctx); else snprintf(lb, sizeof(lb), "%s@%s:%u", step > 0 ? " <- " : "", e->def, e->line); if (strlen(out) + strlen(lb) + 1 < 2048) strcat(out, lb); cur = e->prev; } return out; }
static int g_dirt_argc = 0;
static char** g_dirt_argv = NULL;
static uint64_t dirt_host_arg_count(void) { return (uint64_t)g_dirt_argc; }
static const char* dirt_host_arg(uint64_t idx) { return (idx < (uint64_t)g_dirt_argc && g_dirt_argv) ? g_dirt_argv[idx] : ""; }
static bool dirt_host_println(const char* s) { printf("%s\n", s ? s : ""); fflush(stdout); return true; }
static const char* dirt_host_read_line(void) { size_t cap = 4096, len = 0; char* buf = (char*)malloc(cap); if (!buf) abort(); int c = 0; while ((c = fgetc(stdin)) != EOF) { if (c == '\n') break; if (len + 2 >= cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) abort(); } buf[len++] = (char)c; } if (c == EOF && len == 0) { free(buf); return "__EOF__"; } while (len > 0 && buf[len - 1] == '\r') len--; buf[len] = '\0'; char* r = dirt_str_alloc(len + 1); memcpy(r, buf, len + 1); free(buf); return r; }
static uint64_t dirt_arena_mark(void) { return (uint64_t)(uintptr_t)g_dirt_str_head; }
static void dirt_arena_reset(uint64_t mark) { DirtStrNode* stop = (DirtStrNode*)(uintptr_t)mark; while (g_dirt_str_head && g_dirt_str_head != stop) { DirtStrNode* s = g_dirt_str_head; g_dirt_str_head = s->next; free(s); if (g_dirt_str_count > 0) g_dirt_str_count--; } memset(g_dirt_slen_cache, 0, sizeof(g_dirt_slen_cache)); }
static uint8_t dirt_bytes_byte_at(DirtBytes* b, uint64_t i) { return (b && i < b->len) ? b->data[i] : 0; }
static const char* dirt_bytes_to_utf8(DirtBytes* b) { if (!b) return ""; for (uint64_t i = 0; i < b->len; i++) { if (b->data[i] == 0) return NULL; } char* s = dirt_str_alloc((size_t)b->len + 1); if (b->len) memcpy(s, b->data, (size_t)b->len); s[b->len] = '\0'; if (!dirt_str_is_valid_utf8(s)) return NULL; return s; }
static const char* dirt_str_trim(const char* s) { if (!s) return ""; size_t l = (size_t)dirt_str_len(s); size_t a = 0; while (a < l && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r')) a++; size_t b = l; while (b > a && (s[b-1] == ' ' || s[b-1] == '\t' || s[b-1] == '\n' || s[b-1] == '\r')) b--; char* r = dirt_str_alloc(b - a + 1); if (b > a) memcpy(r, s + a, b - a); r[b - a] = '\0'; return r; }
static const char* dirt_str_replace(const char* s, const char* old_s, const char* new_s) { if (!s || !old_s || !old_s[0]) return s ? s : ""; if (!new_s) new_s = ""; size_t ol = strlen(old_s), nl = strlen(new_s); DirtStrBuf* buf = dirt_strbuf_new(); const char* cur = s; while (*cur) { const char* hit = strstr(cur, old_s); if (!hit) { dirt_strbuf_push(buf, cur); break; } if (hit > cur) { size_t n = (size_t)(hit - cur); char* tmp = (char*)malloc(n + 1); memcpy(tmp, cur, n); tmp[n] = '\0'; dirt_strbuf_push(buf, tmp); free(tmp); } if (nl) dirt_strbuf_push(buf, new_s); cur = hit + ol; } const char* out = dirt_strbuf_finish(buf); dirt_rc_release(buf); return out; }
static DirtArray* dirt_str_split(const char* s, const char* delim) { DirtArray* a = dirt_array_new(); if (!s) return a; if (!delim || !delim[0]) return dirt_array_push(a, (uint64_t)(uintptr_t)s); size_t dl = strlen(delim); const char* cur = s; while (1) { const char* hit = strstr(cur, delim); if (!hit) { char* part = dirt_str_alloc(strlen(cur) + 1); strcpy(part, cur); a = dirt_array_push(a, (uint64_t)(uintptr_t)part); break; } size_t n = (size_t)(hit - cur); char* part = dirt_str_alloc(n + 1); if (n) memcpy(part, cur, n); part[n] = '\0'; a = dirt_array_push(a, (uint64_t)(uintptr_t)part); cur = hit + dl; } return a; }
static bool dirt_str_parse_u64(const char* s, uint64_t* out) { if (!s || !s[0]) return false; uint64_t v = 0; for (size_t i = 0; s[i]; i++) { if (s[i] < '0' || s[i] > '9') return false; uint64_t d = (uint64_t)(s[i] - '0'); if (v > (UINT64_MAX - d) / 10ULL) return false; v = v * 10ULL + d; } *out = v; return true; }
static const char* dirt_json_find_val(const char* j, const char* key) { if (!j || !key) return NULL; char pat[256]; snprintf(pat, sizeof(pat), "\"%s\"", key); const char* p = strstr(j, pat); if (!p) return NULL; p += strlen(pat); while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; if (*p != ':') return NULL; p++; while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; return p; }
static const char* dirt_json_get_str(const char* j, const char* key) { const char* p = dirt_json_find_val(j, key); if (!p || *p != '"') return NULL; p++; DirtStrBuf* b = dirt_strbuf_new(); while (*p && *p != '"') { if (*p == '\\' && p[1]) { p++; char ch[2] = { *p == 'n' ? '\n' : (*p == 't' ? '\t' : (*p == 'r' ? '\r' : *p)), '\0' }; dirt_strbuf_push(b, ch); p++; } else { char ch[2] = { *p++, '\0' }; dirt_strbuf_push(b, ch); } } const char* out = dirt_strbuf_finish(b); dirt_rc_release(b); return out; }
static bool dirt_json_get_u64(const char* j, const char* key, uint64_t* out) { const char* p = dirt_json_find_val(j, key); if (!p || *p < '0' || *p > '9') return false; uint64_t v = 0; while (*p >= '0' && *p <= '9') { v = v * 10ULL + (uint64_t)(*p - '0'); p++; } *out = v; return true; }
static const char* dirt_json_kv_str(const char* k, const char* v) { const char* ek = dirt_str_json_escape(k); const char* ev = dirt_str_json_escape(v); size_t sz = strlen(ek) + strlen(ev) + 8; char* r = dirt_str_alloc(sz); snprintf(r, sz, "\"%s\":\"%s\"", ek, ev); return r; }
static const char* dirt_json_kv_u64(const char* k, uint64_t v) { const char* ek = dirt_str_json_escape(k); size_t sz = strlen(ek) + 32; char* r = dirt_str_alloc(sz); snprintf(r, sz, "\"%s\":%llu", ek, (unsigned long long)v); return r; }
static FILE* g_dirt_replay_fp = NULL;
static bool g_dirt_replay_init = false;
static const char* dirt_flight_replay_next(const char* op) { const char* rp = getenv("DIRT_REPLAY_PATH"); if (!rp || !rp[0]) return NULL; if (!g_dirt_replay_init) { g_dirt_replay_init = true; g_dirt_replay_fp = fopen(rp, "rb"); } if (!g_dirt_replay_fp) return NULL; char line[4096]; if (!fgets(line, sizeof(line), g_dirt_replay_fp)) return NULL; size_t ll = strlen(line); while (ll > 0 && (line[ll-1] == '\n' || line[ll-1] == '\r')) line[--ll] = '\0'; size_t ol = strlen(op); if (strncmp(line, op, ol) != 0 || line[ol] != '\t') return NULL; char* v = dirt_str_alloc(ll - ol + 1); memcpy(v, line + ol + 1, ll - ol); v[ll - ol] = '\0'; return v; }
static void dirt_flight_record(const char* op, const char* val) { const char* wp = getenv("DIRT_RECORD_PATH"); if (!wp || !wp[0]) return; FILE* f = fopen(wp, "ab"); if (!f) return; const char* v = val ? val : ""; fprintf(f, "%s\t", op); for (size_t i = 0; v[i]; i++) { char c = v[i]; if (c == '\n' || c == '\r') fputc(' ', f); else fputc(c, f); } fputc('\n', f); fclose(f); }
static uint64_t dirt_host_clock_now(void) { const char* rep = dirt_flight_replay_next("clock_now"); if (rep) return (uint64_t)strtoull(rep, NULL, 10); struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); uint64_t ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL); char buf[32]; snprintf(buf, sizeof(buf), "%llu", (unsigned long long)ms); dirt_flight_record("clock_now", buf); return ms; }
static const char* dirt_host_env_get(const char* key) { if (!key) return ""; const char* rep = dirt_flight_replay_next("env_get"); if (rep) return rep; const char* v = getenv(key); const char* out = v ? v : ""; bool is_sec = strstr(key, "SECRET") || strstr(key, "TOKEN") || strstr(key, "KEY") || strstr(key, "PASS"); dirt_flight_record("env_get", is_sec ? "<REDACTED>" : out); return out; }
static const char* dirt_host_fs_read(const char* path) { const char* rep = dirt_flight_replay_next("fs_read"); if (rep) return rep; FILE* f = fopen(path, "rb"); if (!f) { dirt_flight_record("fs_read", ""); return ""; } fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); char* buf = dirt_str_alloc((size_t)(sz > 0 ? sz : 0) + 1); if (sz > 0) { size_t _rd = fread(buf, 1, (size_t)sz, f); (void)_rd; } buf[sz > 0 ? sz : 0] = '\0'; fclose(f); dirt_flight_record("fs_read", buf); return buf; }
static bool dirt_host_fs_write(const char* path, const char* content) { FILE* f = fopen(path, "wb"); if (!f) return false; size_t len = strlen(content); bool ok = fwrite(content, 1, len, f) == len; fclose(f); return ok; }
static int64_t dirt_host_compile_c(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp("clang", "clang", "-O3", "-Wno-parentheses-equality", "-Wl,--build-id=none", c_path, "-lpthread", "-o", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }
static int64_t dirt_host_compile_c_fast(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp("clang", "clang", "-O1", "-Wno-parentheses-equality", "-Wl,--build-id=none", c_path, "-lpthread", "-o", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }
static int64_t dirt_host_compile_wasm(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp("clang", "clang", "--target=wasm32", "-O3", "-Wno-parentheses-equality", "-nostdlib", "-Wl,--no-entry", "-Wl,--export-all", c_path, "-o", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }
static uint64_t g_dirt_z3_seq = 0;
static const char* dirt_host_run_z3(const char* smt_in) { if (!smt_in) return "error"; const char* rlim = "rlimit=500000"; if (strncmp(smt_in, "Z3H:", 4) == 0) { smt_in += 4; rlim = "rlimit=2000000"; } char tmp_buf[128]; const char* path = smt_in; bool is_tmp = false; if (smt_in[0] == '(') { snprintf(tmp_buf, sizeof(tmp_buf), "/tmp/dirt_z3_%ld_%llu.smt2", (long)getpid(), (unsigned long long)(++g_dirt_z3_seq)); FILE* f = fopen(tmp_buf, "wb"); if (!f) return "error"; size_t sl = strlen(smt_in); bool ok = fwrite(smt_in, 1, sl, f) == sl; fclose(f); if (!ok) { unlink(tmp_buf); return "error"; } path = tmp_buf; is_tmp = true; } int pfd[2]; if (pipe(pfd) != 0) { if (is_tmp) unlink(path); return "error"; } pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); if (is_tmp) unlink(path); return "error"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); close(pfd[0]); close(pfd[1]); execlp("z3", "z3", rlim, "-T:5", path, (char*)NULL); _exit(127); } close(pfd[1]); char buf[256]; size_t total = 0; ssize_t n = 0; while (total + 1 < sizeof(buf) && (n = read(pfd[0], buf + total, sizeof(buf) - 1 - total)) > 0) total += (size_t)n; close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); if (is_tmp) unlink(path); buf[total] = '\0'; size_t ll = 0; while (ll < total && buf[ll] != '\n' && buf[ll] != '\r') ll++; char* r = dirt_str_alloc(ll + 1); if (ll) memcpy(r, buf, ll); r[ll] = '\0'; if (strcmp(r, "sat") == 0 && smt_in[0] == '(') { snprintf(tmp_buf, sizeof(tmp_buf), "/tmp/dirt_z3m_%ld_%llu.smt2", (long)getpid(), (unsigned long long)(++g_dirt_z3_seq)); FILE* fm = fopen(tmp_buf, "wb"); if (fm) { fwrite(smt_in, 1, strlen(smt_in), fm); fwrite("(get-model)\n", 1, 12, fm); fclose(fm); int mp[2]; if (pipe(mp) == 0) { pid_t mpid = fork(); if (mpid == 0) { dup2(mp[1], STDOUT_FILENO); close(mp[0]); close(mp[1]); execlp("z3", "z3", rlim, "-T:5", tmp_buf, (char*)NULL); _exit(127); } close(mp[1]); char mbuf[1024]; size_t mt = 0; ssize_t mn = 0; while (mt + 1 < sizeof(mbuf) && (mn = read(mp[0], mbuf + mt, sizeof(mbuf) - 1 - mt)) > 0) mt += (size_t)mn; close(mp[0]); (void)waitpid(mpid, &st, 0); mbuf[mt] = '\0'; for (size_t i = 0; i < mt; i++) { if (mbuf[i] == '\n' || mbuf[i] == '\r') mbuf[i] = ' '; } char* mr = dirt_str_alloc(mt + 16); snprintf(mr, mt + 16, "sat: %s", mbuf); unlink(tmp_buf); return mr; } unlink(tmp_buf); } } return r; }
static const char* dirt_host_run_bin_out(const char* bin, const char* a1, const char* a2, const char* a3, const char* a4, const char* a5) { if (!bin) return "127\n"; int pfd[2]; if (pipe(pfd) != 0) return "127\n"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return "127\n"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); dup2(pfd[1], STDERR_FILENO); close(pfd[0]); close(pfd[1]); char* argv[7]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; if (a3 && a3[0]) argv[k++] = (char*)a3; if (a4 && a4[0]) argv[k++] = (char*)a4; if (a5 && a5[0]) argv[k++] = (char*)a5; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(pfd[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(pfd[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\0'; } close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, "%d\n%s", code, acc); free(acc); return r; }
static const char* dirt_host_run_bin_stdin(const char* bin, const char* a1, const char* a2, const char* inp) { if (!bin) return "127\n"; int in_p[2], out_p[2]; if (pipe(in_p) != 0) return "127\n"; if (pipe(out_p) != 0) { close(in_p[0]); close(in_p[1]); return "127\n"; } pid_t pid = fork(); if (pid < 0) { close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); return "127\n"; } if (pid == 0) { dup2(in_p[0], STDIN_FILENO); dup2(out_p[1], STDOUT_FILENO); dup2(out_p[1], STDERR_FILENO); close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); char* argv[4]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(in_p[0]); close(out_p[1]); if (inp && inp[0]) { size_t il = strlen(inp); ssize_t _w = write(in_p[1], inp, il); (void)_w; } close(in_p[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(out_p[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\0'; } close(out_p[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, "%d\n%s", code, acc); free(acc); return r; }
static int dirt_exec_argv(char* const argv[]) { pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execvp(argv[0], argv); _exit(127); } int st = 0; if (waitpid(pid, &st, 0) < 0) return 1; return WIFEXITED(st) ? WEXITSTATUS(st) : 1; }
static int64_t dirt_host_git_mirror(const char* path, const char* msg, const char* remote, const char* branch) { if (!path || !path[0] || !remote || !remote[0] || !branch || !branch[0]) return 1; const char* sl = strrchr(path, '/'); const char* dir = "."; const char* file = path; char* dbuf = NULL; if (sl) { size_t dl = (size_t)(sl - path); dbuf = (char*)malloc(dl + 2); if (!dbuf) return 1; if (dl == 0) { dbuf[0] = '/'; dbuf[1] = '\0'; } else { memcpy(dbuf, path, dl); dbuf[dl] = '\0'; } dir = dbuf; file = sl + 1; } size_t lplen = strlen(dir) + 32; char* lpath = (char*)malloc(lplen); int lfd = -1; if (lpath) { snprintf(lpath, lplen, "%s/.git/dirt-mirror.lock", dir); lfd = open(lpath, O_CREAT | O_RDWR, 0600); if (lfd >= 0) (void)flock(lfd, LOCK_EX); free(lpath); } int64_t out_rc = 0; char* a1[] = { (char*)"git", (char*)"-C", (char*)dir, (char*)"add", (char*)"--", (char*)file, NULL }; if (dirt_exec_argv(a1) != 0) { out_rc = 2; } else { char* a2[] = { (char*)"git", (char*)"-C", (char*)dir, (char*)"diff", (char*)"--cached", (char*)"--quiet", (char*)"--", (char*)file, NULL }; int drc = dirt_exec_argv(a2); if (drc == 1) { char* a3[] = { (char*)"git", (char*)"-C", (char*)dir, (char*)"commit", (char*)"-m", (char*)(msg && msg[0] ? msg : "dirt: merge main"), (char*)"--", (char*)file, NULL }; if (dirt_exec_argv(a3) != 0) out_rc = 3; } else if (drc != 0) { out_rc = 3; } if (out_rc == 0) { size_t bl = strlen(branch); char* refspec = (char*)malloc(bl + 16); if (!refspec) { out_rc = 4; } else { snprintf(refspec, bl + 16, "HEAD:%s", branch); char* a4[] = { (char*)"git", (char*)"-C", (char*)dir, (char*)"push", (char*)remote, refspec, NULL }; int prc = dirt_exec_argv(a4); free(refspec); if (prc != 0) out_rc = 4; } } } if (lfd >= 0) { (void)flock(lfd, LOCK_UN); close(lfd); } free(dbuf); return out_rc; }
static const char* dirt_host_pg_exec(const char* conn, const char* sql, const char* p1, const char* p2, const char* p3);
static const char* dirt_host_sqlite_exec(const char* db_path, const char* sql, const char* p1, const char* p2, const char* p3) { if (!db_path || !sql) return "ERROR"; if (strncmp(db_path, "postgres://", 11) == 0 || strncmp(db_path, "postgresql://", 13) == 0) { const char* s = (strncmp(sql, "RO:", 3) == 0 || strncmp(sql, "TX:", 3) == 0) ? sql + 3 : sql; size_t sl = strlen(s); char* pg_sql = (char*)malloc(sl + 1); for (size_t i = 0; i < sl; i++) { if (s[i] == '?' && i + 1 < sl && s[i+1] >= '1' && s[i+1] <= '9') pg_sql[i] = '$'; else pg_sql[i] = s[i]; } pg_sql[sl] = '\0'; const char* pr = dirt_host_pg_exec(db_path, pg_sql, p1, p2, p3); free(pg_sql); return pr; } static void* sq_lib = NULL; if (!sq_lib) sq_lib = dlopen("libsqlite3.so.0", RTLD_LAZY); if (!sq_lib) sq_lib = dlopen("libsqlite3.so", RTLD_LAZY); if (!sq_lib) return "ERROR"; typedef int (*fn_open)(const char*, void**); typedef int (*fn_open_v2)(const char*, void**, int, const char*); typedef int (*fn_close)(void*); typedef int (*fn_busy)(void*, int); typedef int (*fn_exec)(void*, const char*, void*, void*, char**); typedef int (*fn_prep)(void*, const char*, int, void**, const char**); typedef int (*fn_ro)(void*); typedef int (*fn_bcount)(void*); typedef int (*fn_btext)(void*, int, const char*, int, void(*)(void*)); typedef int (*fn_step)(void*); typedef int (*fn_ccount)(void*); typedef const unsigned char* (*fn_ctext)(void*, int); typedef int (*fn_fin)(void*); fn_open s_open = (fn_open)dlsym(sq_lib, "sqlite3_open"); fn_open_v2 s_open_v2 = (fn_open_v2)dlsym(sq_lib, "sqlite3_open_v2"); fn_close s_close = (fn_close)dlsym(sq_lib, "sqlite3_close"); fn_busy s_busy = (fn_busy)dlsym(sq_lib, "sqlite3_busy_timeout"); fn_exec s_exec = (fn_exec)dlsym(sq_lib, "sqlite3_exec"); fn_prep s_prep = (fn_prep)dlsym(sq_lib, "sqlite3_prepare_v2"); fn_ro s_ro = (fn_ro)dlsym(sq_lib, "sqlite3_stmt_readonly"); fn_bcount s_bcount = (fn_bcount)dlsym(sq_lib, "sqlite3_bind_parameter_count"); fn_btext s_btext = (fn_btext)dlsym(sq_lib, "sqlite3_bind_text"); fn_step s_step = (fn_step)dlsym(sq_lib, "sqlite3_step"); fn_ccount s_ccount = (fn_ccount)dlsym(sq_lib, "sqlite3_column_count"); fn_ctext s_ctext = (fn_ctext)dlsym(sq_lib, "sqlite3_column_text"); fn_fin s_fin = (fn_fin)dlsym(sq_lib, "sqlite3_finalize"); if (!s_open || !s_close || !s_prep || !s_bcount || !s_btext || !s_step || !s_ccount || !s_ctext || !s_fin) return "ERROR"; bool is_ro = (strncmp(sql, "RO:", 3) == 0); if (is_ro) sql += 3; void* db = NULL; if (is_ro) { if (!s_open_v2 || s_open_v2(db_path, &db, 1, NULL) != 0) { if (db) s_close(db); return "ERROR"; } if (s_exec && s_exec(db, "PRAGMA query_only = ON;", NULL, NULL, NULL) != 0) { s_close(db); return "ERROR"; } } else { if (s_open(db_path, &db) != 0) { if (db) s_close(db); return "ERROR"; } } if (s_busy) s_busy(db, 5000); const char* ps[3] = { p1 ? p1 : "", p2 ? p2 : "", p3 ? p3 : "" }; if (!is_ro && strncmp(sql, "TX:", 3) == 0) { if (!s_exec || s_exec(db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != 0) { s_close(db); return "ERROR"; } const char* cur = sql + 3; bool tx_ok = true; while (*cur && tx_ok) { while (*cur == ' ' || *cur == '\n' || *cur == '\t' || *cur == ';') cur++; if (!*cur) break; const char* semi = strchr(cur, ';'); size_t slen = semi ? (size_t)(semi - cur) : strlen(cur); char* one = (char*)malloc(slen + 1); memcpy(one, cur, slen); one[slen] = '\0'; void* st = NULL; if (s_prep(db, one, -1, &st, NULL) != 0) { free(one); tx_ok = false; break; } int bc = s_bcount(st); for (int i = 1; i <= bc && i <= 3; i++) s_btext(st, i, ps[i - 1], -1, NULL); int r = 0; while ((r = s_step(st)) == 100) {} s_fin(st); free(one); if (r != 101) { tx_ok = false; break; } cur = semi ? semi + 1 : cur + slen; } if (tx_ok) { if (s_exec(db, "COMMIT;", NULL, NULL, NULL) != 0) { (void)s_exec(db, "ROLLBACK;", NULL, NULL, NULL); tx_ok = false; } } else { (void)s_exec(db, "ROLLBACK;", NULL, NULL, NULL); } s_close(db); return tx_ok ? "OK" : "ERROR"; } void* stmt = NULL; const char* tail = NULL; if (s_prep(db, sql, -1, &stmt, &tail) != 0) { s_close(db); return "ERROR"; } if (is_ro) { if (!s_ro || !s_ro(stmt)) { s_fin(stmt); s_close(db); return "ERROR"; } if (tail) { while (*tail == ' ' || *tail == '\t' || *tail == '\n' || *tail == '\r' || *tail == ';') tail++; if (*tail != '\0') { s_fin(stmt); s_close(db); return "ERROR"; } } } int bc = s_bcount(stmt); for (int i = 1; i <= bc && i <= 3; i++) s_btext(stmt, i, ps[i - 1], -1, NULL); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; int rc = 0; int rows = 0; while ((rc = s_step(stmt)) == 100) { int cc = s_ccount(stmt); if (rows > 0) { if (len + 2 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } acc[len++] = '\n'; } for (int c = 0; c < cc; c++) { const char* t = (const char*)s_ctext(stmt, c); if (!t) t = ""; size_t tl = strlen(t); while (len + tl + 4 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } if (c > 0) acc[len++] = '\t'; memcpy(acc + len, t, tl); len += tl; } acc[len] = '\0'; rows++; } s_fin(stmt); s_close(db); if (rc != 101) { free(acc); return "ERROR"; } if (rows == 0) { free(acc); return "OK"; } char* out = dirt_str_alloc(len + 1); memcpy(out, acc, len + 1); free(acc); return out; }

static void dirt_sha256_raw(const uint8_t* data, size_t len, uint8_t out[32]) { static const uint32_t K[64] = {0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2}; uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}; size_t pad = ((len + 9 + 63) / 64) * 64; uint8_t* msg = (uint8_t*)calloc(1, pad); if (len) memcpy(msg, data, len); msg[len] = 0x80; uint64_t bits = (uint64_t)len * 8ULL; for (int i=0;i<8;i++) msg[pad - 1 - i] = (uint8_t)(bits >> (8 * i)); for (size_t o=0; o<pad; o+=64) { uint32_t w[64]; for (int i=0;i<16;i++) w[i]=((uint32_t)msg[o+4*i]<<24)|((uint32_t)msg[o+4*i+1]<<16)|((uint32_t)msg[o+4*i+2]<<8)|msg[o+4*i+3]; for (int i=16;i<64;i++) { uint32_t s0=dirt_rotr32(w[i-15],7)^dirt_rotr32(w[i-15],18)^(w[i-15]>>3); uint32_t s1=dirt_rotr32(w[i-2],17)^dirt_rotr32(w[i-2],19)^(w[i-2]>>10); w[i]=w[i-16]+s0+w[i-7]+s1; } uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7]; for (int i=0;i<64;i++) { uint32_t S1=dirt_rotr32(e,6)^dirt_rotr32(e,11)^dirt_rotr32(e,25); uint32_t ch=(e&f)^((~e)&g); uint32_t t1=hh+S1+ch+K[i]+w[i]; uint32_t S0=dirt_rotr32(a,2)^dirt_rotr32(a,13)^dirt_rotr32(a,22); uint32_t maj=(a&b)^(a&c)^(b&c); uint32_t t2=S0+maj; hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2; } h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh; } free(msg); for (int i=0;i<8;i++) { out[4*i]=(uint8_t)(h[i]>>24); out[4*i+1]=(uint8_t)(h[i]>>16); out[4*i+2]=(uint8_t)(h[i]>>8); out[4*i+3]=(uint8_t)h[i]; } }
static const char* dirt_hex32(const uint8_t d[32]) { static const char* H="0123456789abcdef"; char* r=dirt_str_alloc(65); for (int i=0;i<32;i++) { r[2*i]=H[d[i]>>4]; r[2*i+1]=H[d[i]&15]; } r[64]='\0'; return r; }
static const char* dirt_sha256_hex(const char* s) { uint8_t out[32]; dirt_sha256_raw((const uint8_t*)(s ? s : ""), s ? strlen(s) : 0, out); return dirt_hex32(out); }
static const char* dirt_hmac_sha256_hex(const char* key, const char* data) { uint8_t kb[64]; memset(kb, 0, 64); size_t kl = key ? strlen(key) : 0; if (kl > 64) dirt_sha256_raw((const uint8_t*)key, kl, kb); else if (kl) memcpy(kb, key, kl); uint8_t ipad[64], opad[64]; for (int i=0;i<64;i++) { ipad[i]=kb[i]^0x36; opad[i]=kb[i]^0x5c; } size_t dl = data ? strlen(data) : 0; uint8_t* ib = (uint8_t*)malloc(64 + dl); memcpy(ib, ipad, 64); if (dl) memcpy(ib + 64, data, dl); uint8_t ih[32]; dirt_sha256_raw(ib, 64 + dl, ih); free(ib); uint8_t ob[96]; memcpy(ob, opad, 64); memcpy(ob + 64, ih, 32); uint8_t oh[32]; dirt_sha256_raw(ob, 96, oh); return dirt_hex32(oh); }
static uint64_t dirt_host_random_u64(void) { uint64_t v = 0; FILE* f = fopen("/dev/urandom", "rb"); if (f) { size_t _r = fread(&v, 1, 8, f); (void)_r; fclose(f); } return v; }
static const char* dirt_host_run_bin_env(const char* bin, const char* ek, const char* ev, const char* a1, const char* a2) { if (!bin) return "127\n"; int pfd[2]; if (pipe(pfd) != 0) return "127\n"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return "127\n"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); dup2(pfd[1], STDERR_FILENO); close(pfd[0]); close(pfd[1]); if (ek && ek[0]) setenv(ek, ev ? ev : "", 1); char* argv[4]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(pfd[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(pfd[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\0'; } close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, "%d\n%s", code, acc); free(acc); return r; }
static const char* dirt_host_http_get(const char* url) { if (!url) return ""; const char* rep = dirt_flight_replay_next("http_get"); if (rep) return rep; const char* p = strncmp(url, "http://", 7) == 0 ? url + 7 : url; const char* sl = strchr(p, '/'); const char* path = sl ? sl : "/"; size_t hlen = sl ? (size_t)(sl - p) : strlen(p); char host[256]; char port[16] = "80"; const char* col = memchr(p, ':', hlen); if (col) { size_t hl = (size_t)(col - p); if (hl >= sizeof(host)) hl = sizeof(host) - 1; memcpy(host, p, hl); host[hl] = '\0'; size_t pl = hlen - hl - 1; if (pl >= sizeof(port)) pl = sizeof(port) - 1; memcpy(port, col + 1, pl); port[pl] = '\0'; } else { if (hlen >= sizeof(host)) hlen = sizeof(host) - 1; memcpy(host, p, hlen); host[hlen] = '\0'; } struct addrinfo hints, *res = NULL; memset(&hints, 0, sizeof(hints)); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM; if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return "ERROR:DnsFailed"; int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol); if (fd < 0) { freeaddrinfo(res); return "ERROR:SocketFailed"; } if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) { close(fd); freeaddrinfo(res); return "ERROR:ConnectFailed"; } freeaddrinfo(res); char req[1024]; snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host); ssize_t _w = write(fd, req, strlen(req)); (void)_w; char buf[4096]; size_t tot = 0; ssize_t nr = 0; while (tot + 1 < sizeof(buf) && (nr = read(fd, buf + tot, sizeof(buf) - 1 - tot)) > 0) tot += (size_t)nr; close(fd); buf[tot] = '\0'; const char* body = strstr(buf, "\r\n\r\n"); const char* out_p = body ? body + 4 : buf; char* r = dirt_str_alloc(strlen(out_p) + 1); strcpy(r, out_p); dirt_flight_record("http_get", r); return r; }
static const char* dirt_host_http_serve_once(uint64_t port, const char* body) { int sfd = socket(AF_INET, SOCK_STREAM, 0); if (sfd < 0) return "ERROR:SocketFailed"; int one = 1; setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)); struct sockaddr_in addr; memset(&addr, 0, sizeof(addr)); addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); addr.sin_port = htons((uint16_t)port); if (bind(sfd, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(sfd, 4) != 0) { close(sfd); return "ERROR:BindFailed"; } int cfd = accept(sfd, NULL, NULL); if (cfd < 0) { close(sfd); return "ERROR:AcceptFailed"; } char req[1024]; ssize_t nr = read(cfd, req, sizeof(req) - 1); req[nr > 0 ? nr : 0] = '\0'; const char* b = body ? body : "ok"; char resp[2048]; snprintf(resp, sizeof(resp), "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s", strlen(b), b); ssize_t _w = write(cfd, resp, strlen(resp)); (void)_w; close(cfd); close(sfd); char* nl = strchr(req, '\r'); if (nl) *nl = '\0'; char* r = dirt_str_alloc(strlen(req) + 1); strcpy(r, req); return r; }
static const char* dirt_host_pg_exec(const char* conn, const char* sql, const char* p1, const char* p2, const char* p3) { static void* pq = NULL; if (!pq) pq = dlopen("libpq.so.5", RTLD_LAZY); if (!pq) pq = dlopen("libpq.so", RTLD_LAZY); if (!pq) return "ERROR:LibPqUnavailable"; typedef void* (*f_conn)(const char*); typedef int (*f_stat)(void*); typedef void (*f_fin)(void*); typedef void* (*f_execp)(void*, const char*, int, const void*, const char* const*, const int*, const int*, int); typedef int (*f_rstat)(void*); typedef int (*f_ntup)(void*); typedef int (*f_nfld)(void*); typedef char* (*f_val)(void*, int, int); typedef void (*f_clr)(void*); f_conn p_conn = (f_conn)dlsym(pq, "PQconnectdb"); f_stat p_stat = (f_stat)dlsym(pq, "PQstatus"); f_fin p_fin = (f_fin)dlsym(pq, "PQfinish"); f_execp p_execp = (f_execp)dlsym(pq, "PQexecParams"); f_rstat p_rstat = (f_rstat)dlsym(pq, "PQresultStatus"); f_ntup p_ntup = (f_ntup)dlsym(pq, "PQntuples"); f_nfld p_nfld = (f_nfld)dlsym(pq, "PQnfields"); f_val p_val = (f_val)dlsym(pq, "PQgetvalue"); f_clr p_clr = (f_clr)dlsym(pq, "PQclear"); if (!p_conn || !p_stat || !p_fin || !p_execp || !p_rstat || !p_ntup || !p_nfld || !p_val || !p_clr) return "ERROR:LibPqSymbols"; void* c = p_conn(conn ? conn : ""); if (!c || p_stat(c) != 0) { if (c) p_fin(c); return "ERROR:PgConnectFailed"; } const char* pv[3] = { p1, p2, p3 }; int np = (p3 && p3[0]) ? 3 : ((p2 && p2[0]) ? 2 : ((p1 && p1[0]) ? 1 : 0)); void* res = p_execp(c, sql ? sql : "", np, NULL, pv, NULL, NULL, 0); if (!res) { p_fin(c); return "ERROR:PgExecFailed"; } int st = p_rstat(res); if (st != 1 && st != 2) { p_clr(res); p_fin(c); return "ERROR:PgQueryFailed"; } int rows = p_ntup(res), cols = p_nfld(res); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\0'; for (int r=0; r<rows; r++) { if (r > 0) { if (len + 2 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } acc[len++] = '\n'; } for (int cl=0; cl<cols; cl++) { const char* v = p_val(res, r, cl); if (!v) v = ""; size_t vl = strlen(v); while (len + vl + 4 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } if (cl > 0) acc[len++] = '\t'; memcpy(acc + len, v, vl); len += vl; } acc[len] = '\0'; } p_clr(res); p_fin(c); if (rows == 0) { free(acc); return "OK"; } char* out = dirt_str_alloc(len + 1); memcpy(out, acc, len + 1); free(acc); return out; }
typedef struct { pthread_mutex_t mu; pthread_cond_t cv; const char* buf[64]; int head; int tail; int count; } DirtChan;
static DirtChan g_dirt_chans[16];
static _Atomic uint64_t g_dirt_chan_next = 0;
static uint64_t dirt_host_chan_new(void) { uint64_t id = atomic_fetch_add(&g_dirt_chan_next, 1ULL); if (id >= 16) return 0; pthread_mutex_init(&g_dirt_chans[id].mu, NULL); pthread_cond_init(&g_dirt_chans[id].cv, NULL); g_dirt_chans[id].head = g_dirt_chans[id].tail = g_dirt_chans[id].count = 0; return id + 1; }
static bool dirt_host_chan_send(uint64_t cid, const char* msg) { if (cid == 0 || cid > 16) return false; DirtChan* ch = &g_dirt_chans[cid - 1]; pthread_mutex_lock(&ch->mu); while (ch->count >= 64) pthread_cond_wait(&ch->cv, &ch->mu); ch->buf[ch->tail] = msg ? msg : ""; ch->tail = (ch->tail + 1) & 63; ch->count++; pthread_cond_signal(&ch->cv); pthread_mutex_unlock(&ch->mu); return true; }
static const char* dirt_host_chan_recv(uint64_t cid) { if (cid == 0 || cid > 16) return ""; DirtChan* ch = &g_dirt_chans[cid - 1]; pthread_mutex_lock(&ch->mu); while (ch->count == 0) pthread_cond_wait(&ch->cv, &ch->mu); const char* m = ch->buf[ch->head]; ch->head = (ch->head + 1) & 63; ch->count--; pthread_cond_signal(&ch->cv); pthread_mutex_unlock(&ch->mu); return m; }
typedef struct { uint64_t cid; const char* bin; const char* a1; const char* a2; } DirtTaskArg;
static void* dirt_task_worker(void* vp) { DirtTaskArg* ta = (DirtTaskArg*)vp; const char* out = dirt_host_run_bin_out(ta->bin, ta->a1, ta->a2, "", "", ""); dirt_host_chan_send(ta->cid, out); free(ta); return NULL; }
static bool dirt_host_tasks_spawn_exec(uint64_t cid, const char* bin, const char* a1, const char* a2) { DirtTaskArg* ta = (DirtTaskArg*)malloc(sizeof(DirtTaskArg)); ta->cid = cid; ta->bin = bin; ta->a1 = a1; ta->a2 = a2; pthread_t th; if (pthread_create(&th, NULL, dirt_task_worker, ta) != 0) { free(ta); return false; } pthread_detach(th); return true; }

static const char* dirt_rt_dup(const char* s) { const char* v = s ? s : ""; size_t l = strlen(v); char* r = dirt_str_alloc(l + 1); memcpy(r, v, l + 1); return r; }
typedef struct { int used; char method[16]; char path[1024]; char* body; } DirtHttpReq;
static DirtHttpReq g_dirt_http_reqs[1024];
static uint64_t dirt_host_http_listen(uint64_t port) { int sfd = socket(AF_INET, SOCK_STREAM, 0); if (sfd < 0) return 0; int one = 1; setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)); struct sockaddr_in a; memset(&a, 0, sizeof(a)); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons((uint16_t)port); if (bind(sfd, (struct sockaddr*)&a, sizeof(a)) != 0 || listen(sfd, 64) != 0) { close(sfd); return 0; } return (uint64_t)sfd + 1; }
static uint64_t dirt_host_http_accept(uint64_t sh) { if (sh == 0) return 0; int cfd = accept((int)(sh - 1), NULL, NULL); if (cfd < 0) return 0; if (cfd >= 1024) { close(cfd); return 0; } DirtHttpReq* r = &g_dirt_http_reqs[cfd]; free(r->body); memset(r, 0, sizeof(*r)); size_t cap = 8192, len = 0; char* buf = (char*)malloc(cap); if (!buf) abort(); buf[0] = '\0'; char* hend = NULL; while (!hend) { if (len + 1 >= cap) { if (cap >= 65536) break; cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) abort(); } ssize_t n = read(cfd, buf + len, cap - 1 - len); if (n <= 0) break; len += (size_t)n; buf[len] = '\0'; hend = strstr(buf, "\r\n\r\n"); } if (!hend) { free(buf); close(cfd); return 0; } if (sscanf(buf, "%15s %1023s", r->method, r->path) != 2) { free(buf); close(cfd); return 0; } size_t clen = 0; const char* cl = strstr(buf, "Content-Length:"); if (!cl) cl = strstr(buf, "content-length:"); if (cl && cl < hend) clen = (size_t)strtoull(cl + 15, NULL, 10); if (clen > 1048576) clen = 1048576; size_t have = len - (size_t)(hend + 4 - buf); r->body = (char*)malloc(clen + 1); if (!r->body) abort(); size_t take = have < clen ? have : clen; if (take) memcpy(r->body, hend + 4, take); while (take < clen) { ssize_t n = read(cfd, r->body + take, clen - take); if (n <= 0) break; take += (size_t)n; } r->body[take] = '\0'; r->used = 1; free(buf); dirt_flight_record("http_accept", r->path); return (uint64_t)cfd + 1; }
static const char* dirt_host_http_req_method(uint64_t ch) { if (ch == 0 || ch > 1024 || !g_dirt_http_reqs[ch - 1].used) return ""; return dirt_rt_dup(g_dirt_http_reqs[ch - 1].method); }
static const char* dirt_host_http_req_path(uint64_t ch) { if (ch == 0 || ch > 1024 || !g_dirt_http_reqs[ch - 1].used) return ""; return dirt_rt_dup(g_dirt_http_reqs[ch - 1].path); }
static const char* dirt_host_http_req_body(uint64_t ch) { if (ch == 0 || ch > 1024 || !g_dirt_http_reqs[ch - 1].used) return ""; return dirt_rt_dup(g_dirt_http_reqs[ch - 1].body); }
static bool dirt_host_http_respond(uint64_t ch, uint64_t status, const char* body) { if (ch == 0 || ch > 1024) return false; int cfd = (int)(ch - 1); const char* b = body ? body : ""; const char* reason = status == 200 ? "OK" : status == 201 ? "Created" : status == 204 ? "No Content" : status == 400 ? "Bad Request" : status == 401 ? "Unauthorized" : status == 403 ? "Forbidden" : status == 404 ? "Not Found" : status == 500 ? "Internal Server Error" : "Status"; size_t bl = strlen(b); char hdr[256]; int hl = snprintf(hdr, sizeof(hdr), "HTTP/1.1 %llu %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", (unsigned long long)status, reason, bl); bool ok = send(cfd, hdr, (size_t)hl, MSG_NOSIGNAL) == (ssize_t)hl; size_t off = 0; while (ok && off < bl) { ssize_t n = send(cfd, b + off, bl - off, MSG_NOSIGNAL); if (n <= 0) { ok = false; break; } off += (size_t)n; } close(cfd); DirtHttpReq* r = &g_dirt_http_reqs[cfd]; free(r->body); memset(r, 0, sizeof(*r)); return ok; }
static bool dirt_host_http_close(uint64_t sh) { if (sh == 0) return false; return close((int)(sh - 1)) == 0; }
static const char* dirt_host_https_get(const char* url) { if (!url || strncmp(url, "https://", 8) != 0) return "ERROR:NotHttps"; const char* rep = dirt_flight_replay_next("https_get"); if (rep) return rep; static void* ssl = NULL; if (!ssl) ssl = dlopen("libssl.so.3", RTLD_LAZY); if (!ssl) ssl = dlopen("libssl.so", RTLD_LAZY); if (!ssl) return "ERROR:LibSslUnavailable"; typedef void* (*f_meth)(void); typedef void* (*f_ctxnew)(void*); typedef int (*f_ctxvp)(void*); typedef void (*f_ctxsv)(void*, int, void*); typedef void* (*f_new)(void*); typedef int (*f_setfd)(void*, int); typedef long (*f_ctrl)(void*, int, long, void*); typedef int (*f_set1host)(void*, const char*); typedef int (*f_conn)(void*); typedef int (*f_rw)(void*, void*, int); typedef void (*f_free)(void*); f_meth p_meth = (f_meth)dlsym(ssl, "TLS_client_method"); f_ctxnew p_ctxnew = (f_ctxnew)dlsym(ssl, "SSL_CTX_new"); f_ctxvp p_vp = (f_ctxvp)dlsym(ssl, "SSL_CTX_set_default_verify_paths"); f_ctxsv p_sv = (f_ctxsv)dlsym(ssl, "SSL_CTX_set_verify"); f_new p_new = (f_new)dlsym(ssl, "SSL_new"); f_setfd p_setfd = (f_setfd)dlsym(ssl, "SSL_set_fd"); f_ctrl p_ctrl = (f_ctrl)dlsym(ssl, "SSL_ctrl"); f_set1host p_host = (f_set1host)dlsym(ssl, "SSL_set1_host"); f_conn p_conn = (f_conn)dlsym(ssl, "SSL_connect"); f_rw p_write = (f_rw)dlsym(ssl, "SSL_write"); f_rw p_read = (f_rw)dlsym(ssl, "SSL_read"); f_free p_free = (f_free)dlsym(ssl, "SSL_free"); f_free p_ctxfree = (f_free)dlsym(ssl, "SSL_CTX_free"); if (!p_meth || !p_ctxnew || !p_vp || !p_sv || !p_new || !p_setfd || !p_ctrl || !p_host || !p_conn || !p_write || !p_read || !p_free || !p_ctxfree) return "ERROR:LibSslSymbols"; const char* p = url + 8; const char* sl = strchr(p, '/'); const char* path = sl ? sl : "/"; size_t hlen = sl ? (size_t)(sl - p) : strlen(p); char host[256]; char port[16] = "443"; const char* col = memchr(p, ':', hlen); if (col) { size_t hl = (size_t)(col - p); if (hl >= sizeof(host)) hl = sizeof(host) - 1; memcpy(host, p, hl); host[hl] = '\0'; size_t pl = hlen - hl - 1; if (pl >= sizeof(port)) pl = sizeof(port) - 1; memcpy(port, col + 1, pl); port[pl] = '\0'; } else { if (hlen >= sizeof(host)) hlen = sizeof(host) - 1; memcpy(host, p, hlen); host[hlen] = '\0'; } struct addrinfo hints, *res = NULL; memset(&hints, 0, sizeof(hints)); hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM; if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return "ERROR:DnsFailed"; int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol); if (fd < 0) { freeaddrinfo(res); return "ERROR:SocketFailed"; } if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) { close(fd); freeaddrinfo(res); return "ERROR:ConnectFailed"; } freeaddrinfo(res); void* ctx = p_ctxnew(p_meth()); if (!ctx) { close(fd); return "ERROR:TlsInitFailed"; } p_vp(ctx); p_sv(ctx, 1, NULL); void* s = p_new(ctx); if (!s) { p_ctxfree(ctx); close(fd); return "ERROR:TlsInitFailed"; } p_setfd(s, fd); p_ctrl(s, 55, 0, (void*)host); p_host(s, host); if (p_conn(s) != 1) { p_free(s); p_ctxfree(ctx); close(fd); return "ERROR:TlsHandshakeFailed"; } char req[1536]; int rl = snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host); if (p_write(s, req, rl) != rl) { p_free(s); p_ctxfree(ctx); close(fd); return "ERROR:TlsWriteFailed"; } size_t cap = 8192, len = 0; char* acc = (char*)malloc(cap); if (!acc) abort(); int n = 0; while ((n = p_read(s, acc + len, (int)(cap - 1 - len))) > 0) { len += (size_t)n; if (len + 1 >= cap) { if (cap >= 4194304) break; cap *= 2; acc = (char*)realloc(acc, cap); if (!acc) abort(); } } acc[len] = '\0'; p_free(s); p_ctxfree(ctx); close(fd); const char* body = strstr(acc, "\r\n\r\n"); const char* out = dirt_rt_dup(body ? body + 4 : acc); free(acc); dirt_flight_record("https_get", out); return out; }
typedef struct { char* k; char* v; } DirtMemEnt;
static DirtMemEnt g_dirt_memfs[256];
static DirtMemEnt g_dirt_memkv[256];
static DirtMemEnt g_dirt_memhttp[64];
static uint64_t g_dirt_mem_fail_next = 0;
static bool g_dirt_mem_cleanup_reg = false;
static void dirt_mem_clear(DirtMemEnt* t, size_t n) { for (size_t i = 0; i < n; i++) { free(t[i].k); free(t[i].v); t[i].k = NULL; t[i].v = NULL; } }
static void dirt_mem_cleanup(void) { dirt_mem_clear(g_dirt_memfs, 256); dirt_mem_clear(g_dirt_memkv, 256); dirt_mem_clear(g_dirt_memhttp, 64); }
static DirtMemEnt* dirt_mem_find(DirtMemEnt* t, size_t n, const char* k, bool create) { if (!g_dirt_mem_cleanup_reg) { g_dirt_mem_cleanup_reg = true; atexit(dirt_mem_cleanup); } const char* kk = k ? k : ""; for (size_t i = 0; i < n; i++) { if (t[i].k && strcmp(t[i].k, kk) == 0) return &t[i]; } if (!create) return NULL; for (size_t i = 0; i < n; i++) { if (!t[i].k) { t[i].k = strdup(kk); return &t[i]; } } return NULL; }
static bool dirt_mem_should_fail(void) { if (g_dirt_mem_fail_next > 0) { g_dirt_mem_fail_next--; return true; } return false; }
static bool dirt_mem_put(DirtMemEnt* t, size_t n, const char* k, const char* v) { if (dirt_mem_should_fail()) return false; DirtMemEnt* e = dirt_mem_find(t, n, k, true); if (!e) return false; free(e->v); e->v = strdup(v ? v : ""); return true; }
static const char* dirt_mem_get(DirtMemEnt* t, size_t n, const char* k) { if (dirt_mem_should_fail()) return ""; DirtMemEnt* e = dirt_mem_find(t, n, k, false); return (e && e->v) ? dirt_rt_dup(e->v) : ""; }
static const char* dirt_memfs_read(const char* p) { return dirt_mem_get(g_dirt_memfs, 256, p); }
static bool dirt_memfs_write(const char* p, const char* c) { return dirt_mem_put(g_dirt_memfs, 256, p, c); }
static const char* dirt_memkv_get(const char* k) { return dirt_mem_get(g_dirt_memkv, 256, k); }
static bool dirt_memkv_put(const char* k, const char* v) { return dirt_mem_put(g_dirt_memkv, 256, k, v); }
static const char* dirt_memhttp_get(const char* url) { if (dirt_mem_should_fail()) return "ERROR:InjectedFailure"; DirtMemEnt* e = dirt_mem_find(g_dirt_memhttp, 64, url, false); return (e && e->v) ? dirt_rt_dup(e->v) : "ERROR:NoStub"; }
static bool dirt_memctl_stub_http(const char* url, const char* body) { DirtMemEnt* e = dirt_mem_find(g_dirt_memhttp, 64, url, true); if (!e) return false; free(e->v); e->v = strdup(body ? body : ""); return true; }
static bool dirt_memctl_fail_next(uint64_t n) { g_dirt_mem_fail_next = n; return true; }
static const char* dirt_scoped_path(const char* p) { if (!p || !p[0] || p[0] == '/') return NULL; const char* s = p; while (*s) { if (s[0] == '.' && s[1] == '.' && (s[2] == '/' || s[2] == '\0') && (s == p || s[-1] == '/')) return NULL; s++; } const char* root = getenv("DIRT_FS_ROOT"); if (!root || !root[0]) root = "."; size_t rl = strlen(root), pl = strlen(p); char* full = dirt_str_alloc(rl + pl + 2); memcpy(full, root, rl); full[rl] = '/'; memcpy(full + rl + 1, p, pl + 1); return full; }
static const char* dirt_scoped_fs_read(const char* p) { const char* full = dirt_scoped_path(p); if (!full) { fprintf(stderr, "error: CapabilityDenied (ScopedFs.read_file %s)\n", p ? p : ""); return ""; } return dirt_host_fs_read(full); }
static bool dirt_scoped_fs_write(const char* p, const char* c) { const char* full = dirt_scoped_path(p); if (!full) { fprintf(stderr, "error: CapabilityDenied (ScopedFs.write_file %s)\n", p ? p : ""); return false; } return dirt_host_fs_write(full, c ? c : ""); }typedef struct { bool is_some; uint8_t val; } Opt__U8;
typedef struct { bool is_some; uint32_t val; } Opt__U32;
typedef struct { bool is_some; uint64_t val; } Opt__U64;
typedef struct { bool is_some; int64_t val; } Opt__I64;
typedef struct { bool is_some; const char* val; } Opt__String;
typedef struct { uint64_t _0; uint64_t _1; } Tuple__U64__U64;
typedef struct { uint64_t _0; const char* _1; } Tuple__U64__String;
typedef struct { const char* _0; uint64_t _1; } Tuple__String__U64;
typedef struct { const char* _0; const char* _1; } Tuple__String__String;
typedef struct { bool _0; uint64_t _1; } Tuple__Bool__U64;
typedef struct {
  uint64_t pos;
  uint64_t uses;
} UseRes;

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
  DirtArray* law_labels;
  const char* err;
} CompileRes;

static const char* (*eff__Fs__read_file)(const char*) = NULL;
static bool (*eff__Fs__write_file)(const char*, const char*) = NULL;
static int64_t (*eff__Process__compile_c)(const char*, const char*) = NULL;
static int64_t (*eff__Process__compile_c_fast)(const char*, const char*) = NULL;
static int64_t (*eff__Process__compile_wasm)(const char*, const char*) = NULL;
static const char* (*eff__Process__run_z3)(const char*) = NULL;
static const char* (*eff__Process__run_bin_out)(const char*, const char*, const char*, const char*, const char*, const char*) = NULL;
static const char* (*eff__Process__run_bin_env)(const char*, const char*, const char*, const char*, const char*) = NULL;
static int64_t (*eff__Process__git_mirror)(const char*, const char*, const char*, const char*) = NULL;
static const char* (*eff__Sqlite__exec)(const char*, const char*, const char*, const char*, const char*) = NULL;
static uint64_t (*eff__Args__arg_count)(void) = NULL;
static const char* (*eff__Args__arg)(uint64_t) = NULL;
static bool (*eff__Io__println)(const char*) = NULL;
static const char* (*eff__Io__read_line)(void) = NULL;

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
static bool fn_u__is_unsigned_int_type(const char* t);
static const char* fn_u__resolve_concrete_ty(const char* t);
static const char* fn_u__unify_types(const char* a, const char* b);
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
static const char* fn_u__map_val_ty(const char* bty);
static const char* fn_u__tup_first(const char* bty);
static const char* fn_u__tup_second(const char* bty);
static bool fn_u__is_boxed_elem_ty(const char* ety);
static bool fn_u__is_builtin_c_type(const char* bty);
static const char* fn_u__box_inner(const char* bty);
static const char* fn_u__arr_inner(const char* bty);
static const char* fn_u__c_type_of(const char* bty);
static ExprRes fn_u__collect_angles(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth, const char* acc);
static uint64_t fn_u__skip_braced(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth);
static TypeRes fn_u__parse_type_ref_go(uint64_t rem, TokStream ts, uint64_t pos);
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
static EnumRes fn_u__collect_genum_variants(uint64_t rem, TokStream ts, uint64_t pos, const char* inst_bty, const char* inst_cty, uint64_t idx, DirtMap* tmap, const char* c_acc, const char* u_acc, bool has_payload, DirtMap* sf);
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
static uint64_t fn_u__max_u64(uint64_t a, uint64_t b);
static uint64_t fn_u__scan_semi_item(uint64_t rem, const char* s, uint64_t idx);
static uint64_t fn_u__cond_zero_guard_loop(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* p0, uint64_t pdepth, bool has_and, bool has_or, bool has_eq0, bool has_gt0);
static uint64_t fn_u__cond_proves_zero_guard(TokStream ts, uint64_t pos, uint64_t end_pos, const char* p0);
static bool fn_u__check_sat_sub_descent(TokStream ts, uint64_t arg_pos, const char* p0, DirtMap* vtypes);
static bool fn_u__check_structural_descent(TokStream ts, uint64_t arg_pos, const char* p0, DirtMap* vtypes);
static const char* fn_u__collect_fn_callees(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* fname, DirtMap* fn_ret, DirtMap* seen, const char* acc);
static DirtMap* fn_u__collect_call_graph_loop(uint64_t rem, TokStream ts, uint64_t pos, DirtMap* fn_ret, DirtMap* cg);
static bool fn_u__dfs_reaches_target(uint64_t fuel, const char* target, const char* csv, uint64_t idx, DirtMap* cg, DirtMap* vis);
static const char* fn_u__check_mutual_rec_loop(uint64_t rem, TokStream ts, uint64_t pos, DirtMap* cg);
static uint64_t fn_u__skip_to_top_brace(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t pdepth);
static uint64_t fn_u__skip_to_top_semi(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t bdepth);
static uint64_t fn_u__skip_if_chain(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos);
static bool fn_u__pat_binds_var(uint64_t rem, TokStream ts, uint64_t pos, uint64_t arrow_pos, const char* vname);
static uint64_t fn_u__find_arm_body_end(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t depth);
static uint64_t fn_u__count_uses_cf(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, uint64_t end_pos, const char* vname, uint64_t acc);
static const char* fn_u__validate_manual_proof(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* lname, SymTables syms, bool has_witness);
static uint64_t fn_u__count_var_uses(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* vname, uint64_t count, uint64_t depth);
static ExprRes fn_u__emit_smt_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* aux_s);
static ExprRes fn_u__emit_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* lhs_stmts, const char* aux_s);
static ExprRes fn_u__emit_layer_methods(uint64_t rem, TokStream ts, uint64_t pos, const char* lname, SymTables syms, const char* c_acc, const char* smt_acc);
static const char* fn_u__find_law_layer(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos);
static bool fn_u__tok_seq_eq(uint64_t rem, TokStream ts, uint64_t a, uint64_t b, uint64_t len);
static bool fn_u__is_reflexive_law_body(TokStream ts, uint64_t p_brace, uint64_t next_pos);
static ParamsRes fn_u__parse_law_params_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, const char* smt_decls, DirtMap* vtypes);
static CompileRes fn_u__emit_fns_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, const char* acc, const char* wasm_acc, const char* smt_fns, DirtArray* law_names, DirtArray* law_smts, DirtArray* law_labels);
static const char* fn_u__emit_c_runtime();
static const char* fn_u__emit_host_test_calls(uint64_t rem, const char* csv, uint64_t idx, const char* acc);
static CompileRes fn_u__compile_dirt_source(const char* src0);
static uint64_t fn_u__verify_laws_loop(uint64_t rem, uint64_t idx, DirtArray* law_names, DirtArray* law_smts, DirtArray* law_labels, const char* db_path, const char* branch);
static uint64_t fn_u__compile_file(const char* src, const char* out_path);
static uint64_t fn_u__run_test_src(const char* src);
static uint64_t fn_u__trim_ws_end(uint64_t rem, const char* s, uint64_t end);
static SplitRes fn_u__split_decls_loop(uint64_t rem, const char* src, TokStream ts, uint64_t pos, uint64_t attr_start, bool has_attr, DirtArray* names, DirtArray* kinds, DirtArray* srcs, DirtArray* tstarts, DirtArray* tends, DirtMap* name_set);
static uint64_t fn_u__index_def_deps_loop(uint64_t rem, const char* db, const char* branch, const char* dname, TokStream ts, uint64_t pos, uint64_t end_pos, DirtMap* name_set, DirtMap* seen);
static bool fn_u__str_lt_loop(uint64_t rem, const char* a, const char* b, uint64_t idx);
static bool fn_u__str_lt(const char* a, const char* b);
static DirtArray* fn_u__insert_sorted_str_loop(uint64_t rem, DirtArray* arr, uint64_t idx, const char* item, bool placed, DirtArray* out);
static DirtArray* fn_u__sort_csv_loop(uint64_t rem, const char* csv, uint64_t idx, DirtArray* acc);
static const char* fn_u__join_strs_loop(uint64_t rem, DirtArray* arr, uint64_t idx, const char* sep, const char* acc);
static const char* fn_u__canon_sort_csv(const char* csv);
static PatRes fn_u__canon_params_loop(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth, DirtMap* bmap, const char* sig_acc);
static const char* fn_u__canon_expr_loop(uint64_t fuel, TokStream ts, uint64_t pos, uint64_t end_pos, const char* self_name, uint64_t depth, DirtMap* bmap, const char* acc);
static const char* fn_u__canon_decl_norm(const char* dsrc);
static const char* fn_u__dump_norm_loop(uint64_t rem, uint64_t idx, SplitRes sr, bool mode_ast, const char* acc);
static const char* fn_u__rewrite_ident_loop(uint64_t rem, const char* src, TokStream ts, uint64_t pos, const char* old_name, const char* new_name, uint64_t last_off, const char* acc);
static const char* fn_u__rewrite_ident_in_src(const char* src, const char* old_name, const char* new_name);
static uint64_t fn_u__db_mv_callers_loop(uint64_t rem, const char* db, const char* branch, const char* rows, uint64_t idx, const char* old_name, const char* new_name);
static uint64_t fn_u__cmd_promote(const char* db_arg);
static const char* fn_u__read_stdin_all_loop(uint64_t rem, DirtStrBuf* buf, bool first);
static const char* fn_u__read_stdin_all();
static DirtMap* fn_u__parse_names_set_loop(uint64_t rem, const char* rows, uint64_t idx, DirtMap* acc);
static DirtMap* fn_u__db_load_branch_names_map(const char* db, const char* branch);
static uint64_t fn_u__count_sub_loop(uint64_t rem, const char* s, const char* pat, uint64_t idx, uint64_t acc);
static const char* fn_u__db_next_or_keep_ord(const char* db, const char* branch, const char* dname);
static const char* fn_u__db_tee_src_core(const char* db, const char* branch, const char* name, const char* src, const char* msg);
static const char* fn_u__db_patch_core(const char* db, const char* branch, const char* name, const char* old_s, const char* new_s, const char* msg, bool allow_multi);
static const char* fn_u__grep_lines_loop(uint64_t rem, const char* dname, DirtArray* lines, uint64_t idx, const char* pat, DirtStrBuf* buf);
static const char* fn_u__db_grep_defs_loop(uint64_t rem, const char* db, const char* branch, DirtArray* names, uint64_t idx, const char* pat, DirtStrBuf* buf);
static const char* fn_u__db_grep_core(const char* db, const char* branch, const char* pat);
static uint64_t fn_u__db_grep(const char* db, const char* branch, const char* pat);
static uint64_t fn_u__db_patch(const char* db, const char* branch, const char* name, const char* old_arg, const char* new_arg, const char* msg, bool allow_multi);
static uint64_t fn_u__store_split_defs_loop(uint64_t rem, uint64_t idx, const char* db, const char* branch, TokStream ts, SplitRes sr);
static uint64_t fn_u__db_init(const char* db);
static uint64_t fn_u__store_rationale_loop(uint64_t rem, uint64_t idx, const char* db, const char* branch, DirtArray* names, const char* msg);
static uint64_t fn_u__db_tee_batch(const char* db, const char* branch, const char* file_path, const char* msg);
static uint64_t fn_u__db_tee(const char* db, const char* branch, const char* name, const char* file_path, const char* msg);
static uint64_t fn_u__db_mv(const char* db, const char* branch, const char* old_name, const char* new_name);
static uint64_t fn_u__db_rm(const char* db, const char* branch, const char* name);
static uint64_t fn_u__print_sql_rows(const char* rows);
static uint64_t fn_u__db_branch_create(const char* db, const char* b);
static uint64_t fn_u__db_deps(const char* db, const char* branch, const char* name);
static uint64_t fn_u__db_callers(const char* db, const char* branch, const char* name);
static const char* fn_u__db_load_branch_src(const char* db, const char* branch);
static uint64_t fn_u__db_sql(const char* db, const char* query);
static uint64_t fn_u__db_check(const char* db, const char* branch);
static uint64_t fn_u__db_export_why(const char* db, const char* branch, const char* out_path);
static uint64_t fn_u__db_export(const char* db, const char* branch, const char* out_path);
static uint64_t fn_u__db_remote_set(const char* db, const char* export_path, const char* git_remote, const char* git_branch);
static uint64_t fn_u__db_push_mirror(const char* db, const char* commit_msg);
static uint64_t fn_u__db_config(const char* db, const char* key, const char* val);
static uint64_t fn_u__check_merge_mutants_loop(uint64_t rem, const char* db, const char* st, const char* src, TokStream ts, const char* fn_rows, uint64_t idx);
static uint64_t fn_u__db_merge_gates(const char* db, const char* st);
static uint64_t fn_u__db_merge(const char* db, const char* src_branch, bool do_push);
static uint64_t fn_u__db_cat_why(const char* db, const char* branch, const char* def_name);
static uint64_t fn_u__db_propose(const char* db, const char* src_branch, const char* target, bool is_refactor, const char* msg);
static uint64_t fn_u__db_merge_entry(const char* db, const char* target_or_prop, bool do_push);
static uint64_t fn_u__db_diff(const char* db, const char* br1, const char* br2);
static uint64_t fn_u__db_find(const char* db, const char* branch, const char* flag, const char* val);
static uint64_t fn_u__db_eval(const char* db, const char* branch, const char* expr_str);
static const char* fn_u__bundle_emit_loop(uint64_t rem, const char* db, const char* branch, const char* names_rows, uint64_t idx, const char* acc);
static uint64_t fn_u__db_bundle(const char* db, const char* branch, const char* out_path);
static const char* fn_u__pull_parse_loop(uint64_t rem, const char* text, uint64_t pos, uint64_t end_pos, const char* acc_src);
static uint64_t fn_u__db_pull(const char* db, const char* branch, const char* in_path);
static uint64_t fn_u__find_first_law_for_falsify(uint64_t rem, TokStream ts, uint64_t pos);
static const char* fn_u__strip_laws_loop(uint64_t rem, const char* src, SplitRes sr, uint64_t idx, const char* acc);
static uint64_t fn_u__run_falsifier_src(const char* src, const char* seed_s);
static uint64_t fn_u__db_record_or_replay(const char* db, const char* branch, const char* trace_path, bool is_record);
static uint64_t fn_u__db_diff_run(const char* db, const char* br1, const char* br2, const char* trace_path);
static uint64_t fn_u__db_test_cached(const char* db, const char* branch);
static uint64_t fn_u__db_build(const char* db, const char* branch, const char* out_path);
static uint64_t fn_u__db_build_wasm(const char* db, const char* branch, const char* out_path);
static uint64_t fn_u__find_tok_kind(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t target_k);
static uint64_t fn_u__find_arm_end(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t depth);
static DirtArray* fn_u__collect_mutations(uint64_t rem, const char* src, TokStream ts, uint64_t pos, uint64_t end_pos, DirtArray* acc);
static DirtArray* fn_u__find_fn_mutations(uint64_t rem, const char* src, TokStream ts, uint64_t pos, const char* target_fn);
static uint64_t fn_u__verify_laws_quiet_loop(uint64_t rem, uint64_t idx, DirtArray* law_names, DirtArray* law_smts, const char* tmp_prefix, const char* db_path, const char* branch);
static uint64_t fn_u__run_mutations_loop(uint64_t rem, uint64_t idx, DirtArray* muts, uint64_t killed);
static uint64_t fn_u__db_mutate(const char* db, const char* branch, const char* fn_name);
static uint64_t fn_u__skip_json_ws(uint64_t rem, const char* s, uint64_t idx);
static uint64_t fn_u__find_sub_loop(uint64_t rem, const char* s, const char* pat, uint64_t idx);
static uint64_t fn_u__find_json_val_start(const char* line, const char* key);
static const char* fn_u__extract_json_id(const char* line);
static const char* fn_u__extract_json_str(const char* line, const char* key);
static const char* fn_u__mcp_tool_call(const char* db, const char* line);
static uint64_t fn_u__mcp_handle_line(const char* db, const char* line);
static uint64_t fn_u__mcp_loop(uint64_t rem, const char* db);
static ExprRes fn_u__audit_bundle_caps_loop(uint64_t rem, TokStream ts, uint64_t pos, const char* ext_acc, const char* cap_acc, uint64_t laws, uint64_t defs);
static uint64_t fn_u__cmd_pkg_audit(const char* in_path);
static const char* fn_u__fmt_indent(uint64_t n);
static const char* fn_u__fmt_tokens_loop(uint64_t rem, TokStream ts, uint64_t pos, uint64_t indent, bool at_line_start, uint64_t prev_k, const char* acc);
static uint64_t fn_u__cmd_fmt(const char* path, bool check_only);
static uint64_t fn_u__lsp_handle_msg(const char* db, const char* line);
static uint64_t fn_u__lsp_loop(uint64_t rem, const char* db);
static const char* fn_u__guide_example_syntax();
static const char* fn_u__guide_example_laws();
static const char* fn_u__guide_example_effects();
static uint64_t fn_u__verify_one_guide_example(const char* label, const char* src, const char* expect_code);
static uint64_t fn_u__print_guide_topic(const char* topic);
static uint64_t fn_u__run_compiler();
static uint64_t fn_u__main();
static const char* fn_u__index_def_deps_sql_loop(uint64_t rem, const char* dname, TokStream ts, uint64_t pos, uint64_t end_pos, DirtMap* name_set, DirtMap* seen, DirtStrBuf* buf);
static const char* fn_u__cat_lines_loop(uint64_t rem, DirtArray* lines, uint64_t idx, uint64_t start_l, uint64_t end_l, DirtStrBuf* buf);
static uint64_t fn_u__db_cat_lines(const char* db, const char* branch, const char* def_name, const char* range_s);
static uint64_t fn_u__db_branch_rm(const char* db, const char* b);
static const char* fn_u__dirt_quote(const char* s);
static const char* fn_u__collect_ffi_wrappers(uint64_t rem, TokStream ts, uint64_t pos, const char* lname, const char* lib, const char* acc);
static const char* fn_u__prelude_entry(const char* src, const char* acc, const char* lname, const char* ename, const char* edecl);
static const char* fn_u__std_prelude_for(const char* src);
static uint64_t fn_u__reindex_def(const char* db, const char* branch, const char* dname, DirtMap* nset);
static uint64_t fn_u__reindex_rows_loop(uint64_t rem, const char* db, const char* branch, DirtArray* rows, uint64_t idx, DirtMap* nset, uint64_t acc);
static uint64_t fn_u__reindex_mentions_loop(uint64_t rem, const char* db, const char* branch, DirtArray* names, uint64_t idx, DirtMap* nset, uint64_t acc);
static uint64_t fn_u__db_reindex(const char* db, const char* branch);
static uint64_t fn_u__selftest_quote();
static uint64_t fn_u__selftest_compile_tier1b();
static uint64_t fn_u__selftest_cli_guide();
static uint64_t fn_u__selftest_ffi_thunk_codegen();
static uint64_t fn_u__selftest_std_prelude_and_unknown_layer();
static uint64_t fn_u__selftest_effect_call_checks();

static uint64_t layer__SelftestArgs__arg_count(void) {
  return 3ULL;
}

static const char* layer__SelftestArgs__arg(uint64_t idx) {
  const char* _if2 = {0};
  if ((idx == 1ULL)) {
    _if2 = "guide";
  } else {
  const char* _if1 = {0};
  if ((idx == 2ULL)) {
    _if1 = "syntax";
  } else {
    _if1 = "dirt";
  }
    _if2 = _if1;
  }
  return _if2;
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
  return dirt_blake3_hex(src);
}

static bool fn_u__is_int_type(const char* t) {
  return (((((dirt_str_eq(t, "U8") || dirt_str_eq(t, "U32")) || dirt_str_eq(t, "U64")) || dirt_str_eq(t, "I64")) || dirt_str_eq(t, "Nat")) || dirt_str_eq(t, "IntLit"));
}

static bool fn_u__is_unsigned_int_type(const char* t) {
  return ((((dirt_str_eq(t, "U8") || dirt_str_eq(t, "U32")) || dirt_str_eq(t, "U64")) || dirt_str_eq(t, "Nat")) || dirt_str_eq(t, "IntLit"));
}

static const char* fn_u__resolve_concrete_ty(const char* t) {
  const char* _if1 = {0};
  if (dirt_str_eq(t, "IntLit")) {
    _if1 = "U64";
  } else {
    _if1 = t;
  }
  return _if1;
}

static const char* fn_u__unify_types(const char* a, const char* b) {
  const char* _if2 = {0};
  if (dirt_str_eq(a, "IntLit")) {
    _if2 = b;
  } else {
  const char* _if1 = {0};
  if (dirt_str_eq(b, "IntLit")) {
    _if1 = a;
  } else {
    _if1 = a;
  }
    _if2 = _if1;
  }
  return _if2;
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
  if ((((dirt_str_eq(a, "IntLit") && fn_u__is_int_type(b))) || ((dirt_str_eq(b, "IntLit") && fn_u__is_int_type(a))))) {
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

static const char* fn_u__map_val_ty(const char* bty) {
  const char* _if4 = {0};
  if ((dirt_str_starts_with(bty, "Map<") && (dirt_str_len(bty) > 5ULL))) {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(bty));
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type inner = dirt_str_slice(bty, 4ULL, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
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

static const char* fn_u__tup_first(const char* bty) {
  const char* _if3 = {0};
  if ((dirt_str_starts_with(bty, "Tuple<") && (dirt_str_len(bty) > 7ULL))) {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(bty));
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type inner = dirt_str_slice(bty, 6ULL, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
  __auto_type ci = fn_u__find_top_comma(((uint64_t)((uint64_t)(dirt_str_len(inner)) + (uint64_t)(1ULL))), inner, 0ULL, 0ULL);
    _if3 = dirt_str_slice(inner, 0ULL, ci);
  } else {
    _if3 = "U64";
  }
  return _if3;
}

static const char* fn_u__tup_second(const char* bty) {
  const char* _if4 = {0};
  if ((dirt_str_starts_with(bty, "Tuple<") && (dirt_str_len(bty) > 7ULL))) {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(bty));
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type inner = dirt_str_slice(bty, 6ULL, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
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

static bool fn_u__is_boxed_elem_ty(const char* ety) {
  return (((((((((((fn_u__is_copy_type(ety) == false) && (!dirt_str_eq(ety, "String"))) && (!dirt_str_eq(ety, "Array"))) && (dirt_str_starts_with(ety, "Array<") == false)) && (!dirt_str_eq(ety, "Map"))) && (dirt_str_starts_with(ety, "Map<") == false)) && (!dirt_str_eq(ety, "Bytes"))) && (!dirt_str_eq(ety, "StrBuf"))) && (!dirt_str_eq(ety, "Tape"))) && (!dirt_str_eq(ety, "Box"))) && (dirt_str_starts_with(ety, "Box<") == false));
}

static bool fn_u__is_builtin_c_type(const char* bty) {
  return ((((((((((fn_u__is_copy_type(bty) || dirt_str_eq(bty, "String")) || dirt_str_eq(bty, "Array")) || dirt_str_starts_with(bty, "Array<")) || dirt_str_eq(bty, "Map")) || dirt_str_starts_with(bty, "Map<")) || dirt_str_eq(bty, "Bytes")) || dirt_str_eq(bty, "Tape")) || dirt_str_eq(bty, "StrBuf")) || dirt_str_eq(bty, "Box")) || dirt_str_starts_with(bty, "Box<"));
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
  const char* _if18 = {0};
  if (dirt_str_eq(bty, "Bool")) {
    _if18 = "bool";
  } else {
  const char* _if17 = {0};
  if (dirt_str_eq(bty, "Unit")) {
    _if17 = "uint8_t";
  } else {
  const char* _if16 = {0};
  if (dirt_str_eq(bty, "U8")) {
    _if16 = "uint8_t";
  } else {
  const char* _if15 = {0};
  if (dirt_str_eq(bty, "U32")) {
    _if15 = "uint32_t";
  } else {
  const char* _if14 = {0};
  if (((dirt_str_eq(bty, "U64") || dirt_str_eq(bty, "Nat")) || dirt_str_eq(bty, "IntLit"))) {
    _if14 = "uint64_t";
  } else {
  const char* _if13 = {0};
  if (dirt_str_eq(bty, "I64")) {
    _if13 = "int64_t";
  } else {
  const char* _if12 = {0};
  if (dirt_str_eq(bty, "F64")) {
    _if12 = "double";
  } else {
  const char* _if11 = {0};
  if (dirt_str_eq(bty, "String")) {
    _if11 = "const char*";
  } else {
  const char* _if10 = {0};
  if ((dirt_str_eq(bty, "Array") || dirt_str_starts_with(bty, "Array<"))) {
    _if10 = "DirtArray*";
  } else {
  const char* _if9 = {0};
  if ((dirt_str_eq(bty, "Map") || dirt_str_starts_with(bty, "Map<"))) {
    _if9 = "DirtMap*";
  } else {
  const char* _if8 = {0};
  if (dirt_str_eq(bty, "Bytes")) {
    _if8 = "DirtBytes*";
  } else {
  const char* _if7 = {0};
  if (dirt_str_eq(bty, "Tape")) {
    _if7 = "DirtTape*";
  } else {
  const char* _if6 = {0};
  if (dirt_str_eq(bty, "StrBuf")) {
    _if6 = "DirtStrBuf*";
  } else {
  const char* _if5 = {0};
  if ((dirt_str_eq(bty, "Box") || dirt_str_starts_with(bty, "Box<"))) {
    _if5 = "void*";
  } else {
  const char* _if4 = {0};
  if (dirt_str_starts_with(bty, "Option<")) {
    _if4 = dirt_str_concat("Opt__", fn_u__mangle_type_name(fn_u__opt_inner(bty)));
  } else {
  const char* _if3 = {0};
  if (dirt_str_starts_with(bty, "Result<")) {
    _if3 = dirt_str_concat(dirt_str_concat(dirt_str_concat("Res__", fn_u__mangle_type_name(fn_u__res_ok_ty(bty))), "__"), fn_u__mangle_type_name(fn_u__res_err_ty(bty)));
  } else {
  const char* _if2 = {0};
  if (dirt_str_starts_with(bty, "Tuple<")) {
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat("Tuple__", fn_u__mangle_type_name(fn_u__tup_first(bty))), "__"), fn_u__mangle_type_name(fn_u__tup_second(bty)));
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
    _if16 = _if15;
  }
    _if17 = _if16;
  }
    _if18 = _if17;
  }
  return _if18;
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

static TypeRes fn_u__parse_type_ref_go(uint64_t rem, TokStream ts, uint64_t pos) {
  TypeRes _if13 = {0};
  if ((rem == 0ULL)) {
  TypeRes _st1 = {0};
  _st1.pos = pos;
  _st1.bty = "U64";
  _st1.cty = "uint64_t";
    _if13 = _st1;
  } else {
  TypeRes _if12 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 4ULL)) {
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type t1 = fn_u__parse_type_ref_go(((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _if4 = {0};
  if ((dirt_array_get_u64((ts).kinds, (t1).pos) == 10ULL)) {
    _if4 = ((uint64_t)((uint64_t)((t1).pos) + (uint64_t)(1ULL)));
  } else {
    _if4 = (t1).pos;
  }
  __auto_type p_c = _if4;
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type t2 = fn_u__parse_type_ref_go(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)), ts, p_c);
  uint64_t _if7 = {0};
  if ((dirt_array_get_u64((ts).kinds, (t2).pos) == 5ULL)) {
    _if7 = ((uint64_t)((uint64_t)((t2).pos) + (uint64_t)(1ULL)));
  } else {
    _if7 = (t2).pos;
  }
  __auto_type p_end = _if7;
  __auto_type full = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("Tuple<", (t1).bty), ","), (t2).bty), ">");
  TypeRes _st8 = {0};
  _st8.pos = p_end;
  _st8.bty = full;
  _st8.cty = fn_u__c_type_of(full);
    _if12 = _st8;
  } else {
  __auto_type name = dirt_array_get_str((ts).texts, pos);
  __auto_type next = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  TypeRes _if11 = {0};
  if ((dirt_array_get_u64((ts).kinds, next) == 8ULL)) {
  __auto_type ar = fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(next) + (uint64_t)(1ULL))), 1ULL, "<");
  __auto_type full = dirt_str_concat(name, (ar).expr);
  TypeRes _st9 = {0};
  _st9.pos = (ar).pos;
  _st9.bty = full;
  _st9.cty = fn_u__c_type_of(full);
    _if11 = _st9;
  } else {
  TypeRes _st10 = {0};
  _st10.pos = next;
  _st10.bty = name;
  _st10.cty = fn_u__c_type_of(name);
    _if11 = _st10;
  }
    _if12 = _if11;
  }
    _if13 = _if12;
  }
  return _if13;
}

static TypeRes fn_u__parse_type_ref(TokStream ts, uint64_t pos) {
  return fn_u__parse_type_ref_go(16ULL, ts, pos);
}

static ParamsRes fn_u__parse_params_loop(uint64_t rem, TokStream ts, uint64_t pos, const char* c_params, const char* c_types, const char* smt_params, const char* smt_decls, const char* first_param, const char* pnames_csv, DirtMap* vtypes, DirtMap* enum_set, bool first) {
_tco:;
  ParamsRes _if30 = {0};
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
    _if30 = _st1;
  } else {
  __auto_type is_s0 = ((dirt_array_get_u64((ts).kinds, pos) == 26ULL) && ((dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))), "secret") || dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))), "public"))));
  __auto_type is_pub0 = ((dirt_array_get_u64((ts).kinds, pos) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))), "public"));
  uint64_t _if2 = {0};
  if (is_s0) {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if2 = pos;
  }
  __auto_type pa = _if2;
  __auto_type is_reuse = (dirt_array_get_u64((ts).kinds, pa) == 24ULL);
  uint64_t _if3 = {0};
  if ((is_reuse || (dirt_array_get_u64((ts).kinds, pa) == 25ULL))) {
    _if3 = ((uint64_t)((uint64_t)(pa) + (uint64_t)(1ULL)));
  } else {
    _if3 = pa;
  }
  __auto_type pb = _if3;
  __auto_type is_s1 = ((dirt_array_get_u64((ts).kinds, pb) == 26ULL) && ((dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pb) + (uint64_t)(1ULL)))), "secret") || dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pb) + (uint64_t)(1ULL)))), "public"))));
  __auto_type is_pub1 = ((dirt_array_get_u64((ts).kinds, pb) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pb) + (uint64_t)(1ULL)))), "public"));
  uint64_t _if4 = {0};
  if (is_s1) {
    _if4 = ((uint64_t)((uint64_t)(pb) + (uint64_t)(2ULL)));
  } else {
    _if4 = pb;
  }
  __auto_type p0 = _if4;
  __auto_type is_pub = (is_pub0 || is_pub1);
  __auto_type is_sec = (((is_s0 || is_s1)) && (is_pub == false));
  __auto_type pname = dirt_array_get_str((ts).texts, p0);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(2ULL))));
  const char* _if5 = {0};
  if (first) {
    _if5 = "";
  } else {
    _if5 = ", ";
  }
  __auto_type sep = _if5;
  const char* _if6 = {0};
  if (first) {
    _if6 = "";
  } else {
    _if6 = ",";
  }
  __auto_type csep = _if6;
  const char* _if7 = {0};
  if (first) {
    _if7 = "";
  } else {
    _if7 = " ";
  }
  __auto_type ssep = _if7;
  __auto_type bty = (tr).bty;
  __auto_type cty = (tr).cty;
  __auto_type np = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(c_params, sep), cty), " "), pname);
  __auto_type nt = dirt_str_concat(dirt_str_concat(c_types, sep), cty);
  __auto_type npn = dirt_str_concat(dirt_str_concat(pnames_csv, csep), pname);
  __auto_type ssort = fn_u__smt_sort_of(bty, enum_set);
  const char* _if8 = {0};
  if ((dirt_str_eq(ssort, "") || dirt_str_eq(smt_params, "SKIP"))) {
    _if8 = "SKIP";
  } else {
    _if8 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_params, ssep), "(v__"), pname), " "), ssort), ")");
  }
  __auto_type nsp = _if8;
  const char* _if9 = {0};
  if ((dirt_str_eq(ssort, "") || dirt_str_eq(smt_decls, "SKIP"))) {
    _if9 = "SKIP";
  } else {
    _if9 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_decls, "(declare-const v__"), pname), " "), ssort), ")\n"), fn_u__smt_range_assert(pname, bty));
  }
  __auto_type nsd = _if9;
  __auto_type nv0 = dirt_map_insert(vtypes, pname, (uint64_t)(uintptr_t)(bty));
  dirt_rc_retain(nv0);
  __auto_type prev_ptys = dirt_map_get_str(vtypes, "$ptys");
  const char* _if10 = {0};
  if (dirt_str_eq(prev_ptys, "")) {
    _if10 = bty;
  } else {
    _if10 = dirt_str_concat(dirt_str_concat(prev_ptys, ";"), bty);
  }
  __auto_type next_ptys = _if10;
  __auto_type nv0b = dirt_map_insert(nv0, "$ptys", (uint64_t)(uintptr_t)(next_ptys));
  dirt_rc_retain(nv0b);
  DirtMap* _if12 = {0};
  if (is_sec) {
    _if12 = dirt_map_insert(nv0b, dirt_str_concat("$secret:", pname), (uint64_t)(uintptr_t)("1"));
  } else {
  DirtMap* _if11 = {0};
  if (is_pub) {
    _if11 = dirt_map_insert(nv0b, dirt_str_concat("$public:", pname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if11 = nv0b;
  }
    _if12 = _if11;
  }
  __auto_type nv1 = _if12;
  dirt_rc_retain(nv1);
  DirtMap* _if13 = {0};
  if ((is_reuse || fn_u__is_copy_type(bty))) {
    _if13 = dirt_map_insert(nv1, dirt_str_concat("$reuse:", pname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if13 = nv1;
  }
  __auto_type nv = _if13;
  dirt_rc_retain(nv);
  const char* _if14 = {0};
  if (first) {
    _if14 = pname;
  } else {
    _if14 = first_param;
  }
  __auto_type fp = _if14;
  uint64_t _if15 = {0};
  if ((dirt_array_get_u64((ts).kinds, (tr).pos) == 10ULL)) {
    _if15 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL)));
  } else {
    _if15 = (tr).pos;
  }
  __auto_type p_after = _if15;
  uint64_t _sa16 = (uint64_t)(rem);
  uint64_t _sb17 = (uint64_t)(1ULL);
  __auto_type _ta18 = ((_sa16 < _sb17) ? (uint64_t)0 : (uint64_t)(_sa16 - _sb17));
  __auto_type _ta19 = ts;
  __auto_type _ta20 = p_after;
  __auto_type _ta21 = np;
  __auto_type _ta22 = nt;
  __auto_type _ta23 = nsp;
  __auto_type _ta24 = nsd;
  __auto_type _ta25 = fp;
  __auto_type _ta26 = npn;
  __auto_type _ta27 = nv;
  __auto_type _ta28 = enum_set;
  __auto_type _ta29 = false;
  rem = _ta18;
  ts = _ta19;
  pos = _ta20;
  c_params = _ta21;
  c_types = _ta22;
  smt_params = _ta23;
  smt_decls = _ta24;
  first_param = _ta25;
  pnames_csv = _ta26;
  vtypes = _ta27;
  enum_set = _ta28;
  first = _ta29;
  goto _tco;
    _if30 = (ParamsRes){0};
  }
  return _if30;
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
  const char* _if21 = {0};
  if ((rem == 0ULL)) {
    _if21 = bty;
  } else {
  const char* _if20 = {0};
  if (dirt_map_contains(tmap, bty)) {
    _if20 = dirt_map_get_str(tmap, bty);
  } else {
  const char* _if19 = {0};
  if (dirt_str_starts_with(bty, "Option<")) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if19 = dirt_str_concat(dirt_str_concat("Option<", fn_u__subst_type_name(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)), fn_u__opt_inner(bty), tmap)), ">");
  } else {
  const char* _if18 = {0};
  if (dirt_str_starts_with(bty, "Box<")) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
    _if18 = dirt_str_concat(dirt_str_concat("Box<", fn_u__subst_type_name(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4)), fn_u__box_inner(bty), tmap)), ">");
  } else {
  const char* _if17 = {0};
  if (dirt_str_starts_with(bty, "Array<")) {
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
    _if17 = dirt_str_concat(dirt_str_concat("Array<", fn_u__subst_type_name(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)), fn_u__arr_inner(bty), tmap)), ">");
  } else {
  const char* _if16 = {0};
  if (dirt_str_starts_with(bty, "Result<")) {
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
  uint64_t _sa9 = (uint64_t)(rem);
  uint64_t _sb10 = (uint64_t)(1ULL);
    _if16 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("Result<", fn_u__subst_type_name(((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8)), fn_u__res_ok_ty(bty), tmap)), ","), fn_u__subst_type_name(((_sa9 < _sb10) ? (uint64_t)0 : (uint64_t)(_sa9 - _sb10)), fn_u__res_err_ty(bty), tmap)), ">");
  } else {
  const char* _if15 = {0};
  if (dirt_str_starts_with(bty, "Tuple<")) {
  uint64_t _sa11 = (uint64_t)(rem);
  uint64_t _sb12 = (uint64_t)(1ULL);
  uint64_t _sa13 = (uint64_t)(rem);
  uint64_t _sb14 = (uint64_t)(1ULL);
    _if15 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("Tuple<", fn_u__subst_type_name(((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12)), fn_u__tup_first(bty), tmap)), ","), fn_u__subst_type_name(((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14)), fn_u__tup_second(bty), tmap)), ">");
  } else {
    _if15 = bty;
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

static EnumRes fn_u__collect_genum_variants(uint64_t rem, TokStream ts, uint64_t pos, const char* inst_bty, const char* inst_cty, uint64_t idx, DirtMap* tmap, const char* c_acc, const char* u_acc, bool has_payload, DirtMap* sf) {
_tco:;
  EnumRes _if31 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  EnumRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.tags_c = c_acc;
  _st1.union_c = u_acc;
  _st1.smt_ctors = "";
  _st1.has_payload = has_payload;
  _st1.struct_fields = sf;
    _if31 = _st1;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, pos);
  __auto_type line = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", inst_cty), "__"), vname), " = "), dirt_u64_to_str((uint64_t)(idx))), ",\n");
  __auto_type p1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  EnumRes _if30 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 6ULL)) {
  __auto_type pfx = dirt_str_concat(dirt_str_concat(inst_bty, "::"), vname);
  __auto_type fr = fn_u__collect_gstruct_fields(rem, ts, ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL))), pfx, tmap, "", sf);
  __auto_type p_after_b = fn_u__str_to_u64((fr).c_fwd);
  uint64_t _if2 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_b) == 10ULL)) {
    _if2 = ((uint64_t)((uint64_t)(p_after_b) + (uint64_t)(1ULL)));
  } else {
    _if2 = p_after_b;
  }
  __auto_type p2 = _if2;
  __auto_type umem = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    struct {\n", (fr).c_types), "    } "), vname), ";\n");
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = ts;
  __auto_type _ta7 = p2;
  __auto_type _ta8 = inst_bty;
  __auto_type _ta9 = inst_cty;
  __auto_type _ta10 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta11 = tmap;
  __auto_type _ta12 = dirt_str_concat(c_acc, line);
  __auto_type _ta13 = dirt_str_concat(u_acc, umem);
  __auto_type _ta14 = true;
  __auto_type _ta15 = (fr).struct_fields;
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  inst_bty = _ta8;
  inst_cty = _ta9;
  idx = _ta10;
  tmap = _ta11;
  c_acc = _ta12;
  u_acc = _ta13;
  has_payload = _ta14;
  sf = _ta15;
  goto _tco;
    _if30 = (EnumRes){0};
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
  __auto_type _ta22 = inst_bty;
  __auto_type _ta23 = inst_cty;
  __auto_type _ta24 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta25 = tmap;
  __auto_type _ta26 = dirt_str_concat(c_acc, line);
  __auto_type _ta27 = u_acc;
  __auto_type _ta28 = has_payload;
  __auto_type _ta29 = sf;
  rem = _ta19;
  ts = _ta20;
  pos = _ta21;
  inst_bty = _ta22;
  inst_cty = _ta23;
  idx = _ta24;
  tmap = _ta25;
  c_acc = _ta26;
  u_acc = _ta27;
  has_payload = _ta28;
  sf = _ta29;
  goto _tco;
    _if30 = (EnumRes){0};
  }
    _if31 = _if30;
  }
  return _if31;
}

static GenTypesRes fn_u__collect_generic_typedefs_loop(uint64_t rem, TokStream ts, uint64_t pos, DirtMap* seen, const char* pre, const char* post, DirtMap* sf) {
_tco:;
  GenTypesRes _if188 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  GenTypesRes _st1 = {0};
  _st1.pre = pre;
  _st1.post = post;
  _st1.struct_fields = sf;
  _st1.err = "";
    _if188 = _st1;
  } else {
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  GenTypesRes _if187 = {0};
  if (((((dirt_str_eq(txt, "Option") || dirt_str_eq(txt, "Result")) || dirt_str_eq(txt, "Tuple"))) && (k1 == 8ULL))) {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  GenTypesRes _if72 = {0};
  if ((dirt_str_eq(txt, "Result") && dirt_str_eq(fn_u__res_err_ty((tr).bty), "String"))) {
  GenTypesRes _st2 = {0};
  _st2.pre = "";
  _st2.post = "";
  _st2.struct_fields = sf;
  _st2.err = fn_u__fmt_diag("StringErrorForbidden", ts, pos, "bare String error forbidden in Result<T, String> (Axiom A4)", "define a typed 'error Name : Root { ... }'");
    _if72 = _st2;
  } else {
  GenTypesRes _if71 = {0};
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
    _if71 = (GenTypesRes){0};
  } else {
  __auto_type nseen = dirt_map_insert(seen, (tr).cty, (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(nseen);
  GenTypesRes _if70 = {0};
  if (dirt_str_eq(txt, "Tuple")) {
  __auto_type t0 = fn_u__tup_first((tr).bty);
  __auto_type t1 = fn_u__tup_second((tr).bty);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct { ", fn_u__c_type_of(t0)), " _0; "), fn_u__c_type_of(t1)), " _1; } "), (tr).cty), ";\n");
  GenTypesRes _if30 = {0};
  if ((fn_u__is_builtin_c_type(t0) && fn_u__is_builtin_c_type(t1))) {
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
    _if70 = _if30;
  } else {
  GenTypesRes _if69 = {0};
  if (dirt_str_eq(txt, "Option")) {
  __auto_type inner = fn_u__opt_inner((tr).bty);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct { bool is_some; ", fn_u__c_type_of(inner)), " val; } "), (tr).cty), ";\n");
  GenTypesRes _if49 = {0};
  if (fn_u__is_builtin_c_type(inner)) {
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
    _if69 = _if49;
  } else {
  __auto_type ok_t = fn_u__res_ok_ty((tr).bty);
  __auto_type err_t = fn_u__res_err_ty((tr).bty);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct { bool is_ok; union { ", fn_u__c_type_of(ok_t)), " ok; "), fn_u__c_type_of(err_t)), " err; } data; } "), (tr).cty), ";\n");
  GenTypesRes _if68 = {0};
  if ((fn_u__is_builtin_c_type(ok_t) && fn_u__is_builtin_c_type(err_t))) {
  uint64_t _sa50 = (uint64_t)(rem);
  uint64_t _sb51 = (uint64_t)(1ULL);
  __auto_type _ta52 = ((_sa50 < _sb51) ? (uint64_t)0 : (uint64_t)(_sa50 - _sb51));
  __auto_type _ta53 = ts;
  __auto_type _ta54 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta55 = nseen;
  __auto_type _ta56 = dirt_str_concat(pre, td);
  __auto_type _ta57 = post;
  __auto_type _ta58 = sf;
  rem = _ta52;
  ts = _ta53;
  pos = _ta54;
  seen = _ta55;
  pre = _ta56;
  post = _ta57;
  sf = _ta58;
  goto _tco;
    _if68 = (GenTypesRes){0};
  } else {
  uint64_t _sa59 = (uint64_t)(rem);
  uint64_t _sb60 = (uint64_t)(1ULL);
  __auto_type _ta61 = ((_sa59 < _sb60) ? (uint64_t)0 : (uint64_t)(_sa59 - _sb60));
  __auto_type _ta62 = ts;
  __auto_type _ta63 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta64 = nseen;
  __auto_type _ta65 = pre;
  __auto_type _ta66 = dirt_str_concat(post, td);
  __auto_type _ta67 = sf;
  rem = _ta61;
  ts = _ta62;
  pos = _ta63;
  seen = _ta64;
  pre = _ta65;
  post = _ta66;
  sf = _ta67;
  goto _tco;
    _if68 = (GenTypesRes){0};
  }
    _if69 = _if68;
  }
    _if70 = _if69;
  }
    _if71 = _if70;
  }
    _if72 = _if71;
  }
    _if187 = _if72;
  } else {
  GenTypesRes _if186 = {0};
  if (((k1 == 8ULL) && dirt_map_contains(sf, dirt_str_concat("$genum_pos:", txt)))) {
  const char* _if75 = {0};
  if ((pos > 0ULL)) {
  uint64_t _sa73 = (uint64_t)(pos);
  uint64_t _sb74 = (uint64_t)(1ULL);
    _if75 = dirt_array_get_str((ts).texts, ((_sa73 < _sb74) ? (uint64_t)0 : (uint64_t)(_sa73 - _sb74)));
  } else {
    _if75 = "";
  }
  __auto_type prev_txt = _if75;
  GenTypesRes _if107 = {0};
  if (dirt_str_eq(prev_txt, "enum")) {
  uint64_t _sa76 = (uint64_t)(rem);
  uint64_t _sb77 = (uint64_t)(1ULL);
  __auto_type _ta78 = ((_sa76 < _sb77) ? (uint64_t)0 : (uint64_t)(_sa76 - _sb77));
  __auto_type _ta79 = ts;
  __auto_type _ta80 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta81 = seen;
  __auto_type _ta82 = pre;
  __auto_type _ta83 = post;
  __auto_type _ta84 = sf;
  rem = _ta78;
  ts = _ta79;
  pos = _ta80;
  seen = _ta81;
  pre = _ta82;
  post = _ta83;
  sf = _ta84;
  goto _tco;
    _if107 = (GenTypesRes){0};
  } else {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  GenTypesRes _if106 = {0};
  if (dirt_map_contains(seen, (tr).cty)) {
  uint64_t _sa85 = (uint64_t)(rem);
  uint64_t _sb86 = (uint64_t)(1ULL);
  __auto_type _ta87 = ((_sa85 < _sb86) ? (uint64_t)0 : (uint64_t)(_sa85 - _sb86));
  __auto_type _ta88 = ts;
  __auto_type _ta89 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta90 = seen;
  __auto_type _ta91 = pre;
  __auto_type _ta92 = post;
  __auto_type _ta93 = sf;
  rem = _ta87;
  ts = _ta88;
  pos = _ta89;
  seen = _ta90;
  pre = _ta91;
  post = _ta92;
  sf = _ta93;
  goto _tco;
    _if106 = (GenTypesRes){0};
  } else {
  __auto_type nseen = dirt_map_insert(seen, (tr).cty, (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(nseen);
  __auto_type bpos = fn_u__str_to_u64(dirt_map_get_str(sf, dirt_str_concat("$genum_pos:", txt)));
  __auto_type pcsv = dirt_map_get_str(sf, dirt_str_concat("$genum_tparams:", txt));
  uint64_t _sa94 = (uint64_t)(dirt_str_len((tr).bty));
  uint64_t _sb95 = (uint64_t)(1ULL);
  __auto_type acsv = dirt_str_slice((tr).bty, ((uint64_t)((uint64_t)(dirt_str_len(txt)) + (uint64_t)(1ULL))), ((_sa94 < _sb95) ? (uint64_t)0 : (uint64_t)(_sa94 - _sb95)));
  __auto_type tmap = fn_u__build_tparam_map(((uint64_t)((uint64_t)(dirt_str_len(pcsv)) + (uint64_t)(2ULL))), pcsv, 0ULL, acsv, 0ULL, fn_u__empty_str_map());
  dirt_rc_retain(tmap);
  __auto_type er = fn_u__collect_genum_variants(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, bpos, (tr).bty, (tr).cty, 0ULL, tmap, "", "", false, sf);
  const char* _if96 = {0};
  if ((er).has_payload) {
    _if96 = dirt_str_concat(dirt_str_concat(" union { uint8_t _empty;\n", (er).union_c), "  } data; ");
  } else {
    _if96 = " ";
  }
  __auto_type body_u = _if96;
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef enum {\n", (er).tags_c), "} "), (tr).cty), "__Tag;\ntypedef struct { "), (tr).cty), "__Tag tag;"), body_u), "} "), (tr).cty), ";\n");
  uint64_t _sa97 = (uint64_t)(rem);
  uint64_t _sb98 = (uint64_t)(1ULL);
  __auto_type _ta99 = ((_sa97 < _sb98) ? (uint64_t)0 : (uint64_t)(_sa97 - _sb98));
  __auto_type _ta100 = ts;
  __auto_type _ta101 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta102 = nseen;
  __auto_type _ta103 = pre;
  __auto_type _ta104 = dirt_str_concat(post, td);
  __auto_type _ta105 = (er).struct_fields;
  rem = _ta99;
  ts = _ta100;
  pos = _ta101;
  seen = _ta102;
  pre = _ta103;
  post = _ta104;
  sf = _ta105;
  goto _tco;
    _if106 = (GenTypesRes){0};
  }
    _if107 = _if106;
  }
    _if186 = _if107;
  } else {
  uint64_t _sa108 = (uint64_t)(pos);
  uint64_t _sb109 = (uint64_t)(1ULL);
  uint64_t _sa110 = (uint64_t)(pos);
  uint64_t _sb111 = (uint64_t)(1ULL);
  GenTypesRes _if185 = {0};
  if (((dirt_array_get_u64((ts).kinds, pos) == 4ULL) && (((pos > 0ULL) && (((dirt_array_get_u64((ts).kinds, ((_sa108 < _sb109) ? (uint64_t)0 : (uint64_t)(_sa108 - _sb109))) == 11ULL) || (dirt_array_get_u64((ts).kinds, ((_sa110 < _sb111) ? (uint64_t)0 : (uint64_t)(_sa110 - _sb111))) == 15ULL))))))) {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  GenTypesRes _if140 = {0};
  if ((dirt_str_starts_with((tr).bty, "Tuple<") && (dirt_map_contains(seen, (tr).cty) == false))) {
  __auto_type nseen = dirt_map_insert(seen, (tr).cty, (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(nseen);
  __auto_type t0 = fn_u__tup_first((tr).bty);
  __auto_type t1 = fn_u__tup_second((tr).bty);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct { ", fn_u__c_type_of(t0)), " _0; "), fn_u__c_type_of(t1)), " _1; } "), (tr).cty), ";\n");
  GenTypesRes _if130 = {0};
  if ((fn_u__is_builtin_c_type(t0) && fn_u__is_builtin_c_type(t1))) {
  uint64_t _sa112 = (uint64_t)(rem);
  uint64_t _sb113 = (uint64_t)(1ULL);
  __auto_type _ta114 = ((_sa112 < _sb113) ? (uint64_t)0 : (uint64_t)(_sa112 - _sb113));
  __auto_type _ta115 = ts;
  __auto_type _ta116 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta117 = nseen;
  __auto_type _ta118 = dirt_str_concat(pre, td);
  __auto_type _ta119 = post;
  __auto_type _ta120 = sf;
  rem = _ta114;
  ts = _ta115;
  pos = _ta116;
  seen = _ta117;
  pre = _ta118;
  post = _ta119;
  sf = _ta120;
  goto _tco;
    _if130 = (GenTypesRes){0};
  } else {
  uint64_t _sa121 = (uint64_t)(rem);
  uint64_t _sb122 = (uint64_t)(1ULL);
  __auto_type _ta123 = ((_sa121 < _sb122) ? (uint64_t)0 : (uint64_t)(_sa121 - _sb122));
  __auto_type _ta124 = ts;
  __auto_type _ta125 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta126 = nseen;
  __auto_type _ta127 = pre;
  __auto_type _ta128 = dirt_str_concat(post, td);
  __auto_type _ta129 = sf;
  rem = _ta123;
  ts = _ta124;
  pos = _ta125;
  seen = _ta126;
  pre = _ta127;
  post = _ta128;
  sf = _ta129;
  goto _tco;
    _if130 = (GenTypesRes){0};
  }
    _if140 = _if130;
  } else {
  uint64_t _sa131 = (uint64_t)(rem);
  uint64_t _sb132 = (uint64_t)(1ULL);
  __auto_type _ta133 = ((_sa131 < _sb132) ? (uint64_t)0 : (uint64_t)(_sa131 - _sb132));
  __auto_type _ta134 = ts;
  __auto_type _ta135 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta136 = seen;
  __auto_type _ta137 = pre;
  __auto_type _ta138 = post;
  __auto_type _ta139 = sf;
  rem = _ta133;
  ts = _ta134;
  pos = _ta135;
  seen = _ta136;
  pre = _ta137;
  post = _ta138;
  sf = _ta139;
  goto _tco;
    _if140 = (GenTypesRes){0};
  }
    _if185 = _if140;
  } else {
  GenTypesRes _if184 = {0};
  if (((k1 == 8ULL) && dirt_map_contains(sf, dirt_str_concat("$gstruct_pos:", txt)))) {
  const char* _if143 = {0};
  if ((pos > 0ULL)) {
  uint64_t _sa141 = (uint64_t)(pos);
  uint64_t _sb142 = (uint64_t)(1ULL);
    _if143 = dirt_array_get_str((ts).texts, ((_sa141 < _sb142) ? (uint64_t)0 : (uint64_t)(_sa141 - _sb142)));
  } else {
    _if143 = "";
  }
  __auto_type prev_txt = _if143;
  GenTypesRes _if174 = {0};
  if (dirt_str_eq(prev_txt, "struct")) {
  uint64_t _sa144 = (uint64_t)(rem);
  uint64_t _sb145 = (uint64_t)(1ULL);
  __auto_type _ta146 = ((_sa144 < _sb145) ? (uint64_t)0 : (uint64_t)(_sa144 - _sb145));
  __auto_type _ta147 = ts;
  __auto_type _ta148 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta149 = seen;
  __auto_type _ta150 = pre;
  __auto_type _ta151 = post;
  __auto_type _ta152 = sf;
  rem = _ta146;
  ts = _ta147;
  pos = _ta148;
  seen = _ta149;
  pre = _ta150;
  post = _ta151;
  sf = _ta152;
  goto _tco;
    _if174 = (GenTypesRes){0};
  } else {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  GenTypesRes _if173 = {0};
  if (dirt_map_contains(seen, (tr).cty)) {
  uint64_t _sa153 = (uint64_t)(rem);
  uint64_t _sb154 = (uint64_t)(1ULL);
  __auto_type _ta155 = ((_sa153 < _sb154) ? (uint64_t)0 : (uint64_t)(_sa153 - _sb154));
  __auto_type _ta156 = ts;
  __auto_type _ta157 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta158 = seen;
  __auto_type _ta159 = pre;
  __auto_type _ta160 = post;
  __auto_type _ta161 = sf;
  rem = _ta155;
  ts = _ta156;
  pos = _ta157;
  seen = _ta158;
  pre = _ta159;
  post = _ta160;
  sf = _ta161;
  goto _tco;
    _if173 = (GenTypesRes){0};
  } else {
  __auto_type nseen = dirt_map_insert(seen, (tr).cty, (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(nseen);
  __auto_type bpos = fn_u__str_to_u64(dirt_map_get_str(sf, dirt_str_concat("$gstruct_pos:", txt)));
  __auto_type pcsv = dirt_map_get_str(sf, dirt_str_concat("$gstruct_tparams:", txt));
  uint64_t _sa162 = (uint64_t)(dirt_str_len((tr).bty));
  uint64_t _sb163 = (uint64_t)(1ULL);
  __auto_type acsv = dirt_str_slice((tr).bty, ((uint64_t)((uint64_t)(dirt_str_len(txt)) + (uint64_t)(1ULL))), ((_sa162 < _sb163) ? (uint64_t)0 : (uint64_t)(_sa162 - _sb163)));
  __auto_type tmap = fn_u__build_tparam_map(((uint64_t)((uint64_t)(dirt_str_len(pcsv)) + (uint64_t)(2ULL))), pcsv, 0ULL, acsv, 0ULL, fn_u__empty_str_map());
  dirt_rc_retain(tmap);
  __auto_type sr = fn_u__collect_gstruct_fields(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, bpos, (tr).bty, tmap, "", sf);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n", (sr).c_types), "} "), (tr).cty), ";\n");
  uint64_t _sa164 = (uint64_t)(rem);
  uint64_t _sb165 = (uint64_t)(1ULL);
  __auto_type _ta166 = ((_sa164 < _sb165) ? (uint64_t)0 : (uint64_t)(_sa164 - _sb165));
  __auto_type _ta167 = ts;
  __auto_type _ta168 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta169 = nseen;
  __auto_type _ta170 = pre;
  __auto_type _ta171 = dirt_str_concat(post, td);
  __auto_type _ta172 = (sr).struct_fields;
  rem = _ta166;
  ts = _ta167;
  pos = _ta168;
  seen = _ta169;
  pre = _ta170;
  post = _ta171;
  sf = _ta172;
  goto _tco;
    _if173 = (GenTypesRes){0};
  }
    _if174 = _if173;
  }
    _if184 = _if174;
  } else {
  uint64_t _sa175 = (uint64_t)(rem);
  uint64_t _sb176 = (uint64_t)(1ULL);
  __auto_type _ta177 = ((_sa175 < _sb176) ? (uint64_t)0 : (uint64_t)(_sa175 - _sb176));
  __auto_type _ta178 = ts;
  __auto_type _ta179 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta180 = seen;
  __auto_type _ta181 = pre;
  __auto_type _ta182 = post;
  __auto_type _ta183 = sf;
  rem = _ta177;
  ts = _ta178;
  pos = _ta179;
  seen = _ta180;
  pre = _ta181;
  post = _ta182;
  sf = _ta183;
  goto _tco;
    _if184 = (GenTypesRes){0};
  }
    _if185 = _if184;
  }
    _if186 = _if185;
  }
    _if187 = _if186;
  }
    _if188 = _if187;
  }
  return _if188;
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
  __auto_type nvt0 = dirt_map_insert(dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(fty)), dirt_str_concat("$subterm:", bname), (uint64_t)(uintptr_t)("1"));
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
  _st5.struct_fields = dirt_map_insert((syms).struct_fields, dirt_str_concat("$eff_ptys:", key), (uint64_t)(uintptr_t)(dirt_map_get_str((pr).vtypes, "$ptys")));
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
  SymTables _if173 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if173 = syms;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SymTables _if172 = {0};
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
  DirtMap* _if4 = {0};
  if ((dirt_str_eq(aname, "budget") && (dirt_array_get_u64((ts).kinds, p1) == 4ULL))) {
    _if4 = dirt_map_insert((syms).struct_fields, "$pending_budget", (uint64_t)(uintptr_t)(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL))))));
  } else {
  DirtMap* _if3 = {0};
  if ((dirt_str_eq(aname, "ffi") && (dirt_array_get_u64((ts).kinds, p1) == 4ULL))) {
    _if3 = dirt_map_insert((syms).struct_fields, "$pending_ffi", (uint64_t)(uintptr_t)(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL))))));
  } else {
    _if3 = (syms).struct_fields;
  }
    _if4 = _if3;
  }
  __auto_type nsf = _if4;
  dirt_rc_retain(nsf);
  SymTables _st5 = {0};
  _st5.eff_ret = (syms).eff_ret;
  _st5.eff_methods = (syms).eff_methods;
  _st5.layer_eff = (syms).layer_eff;
  _st5.layer_extern = (syms).layer_extern;
  _st5.fn_ret = (syms).fn_ret;
  _st5.fn_needs = (syms).fn_needs;
  _st5.fn_export = (syms).fn_export;
  _st5.struct_fields = nsf;
  _st5.enum_set = (syms).enum_set;
  _st5.c_types = (syms).c_types;
  _st5.c_effs = (syms).c_effs;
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
  __auto_type _ta10 = p2;
  __auto_type _ta11 = nsyms;
  __auto_type _ta12 = nexp;
  rem = _ta8;
  ts = _ta9;
  pos = _ta10;
  syms = _ta11;
  pending_exp = _ta12;
  goto _tco;
    _if172 = (SymTables){0};
  } else {
  SymTables _if171 = {0};
  if (dirt_str_eq(kw, "type")) {
  __auto_type tname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type btr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  __auto_type p_semi = fn_u__find_tok_kind(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, (btr).pos, dirt_array_len((ts).kinds), 13ULL);
  uint64_t _if13 = {0};
  if ((p_semi == 0ULL)) {
    _if13 = ((uint64_t)((uint64_t)((btr).pos) + (uint64_t)(2ULL)));
  } else {
    _if13 = ((uint64_t)((uint64_t)(p_semi) + (uint64_t)(1ULL)));
  }
  __auto_type next_pos = _if13;
  uint64_t _if14 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (btr).pos), "where")) {
    _if14 = ((uint64_t)((uint64_t)((btr).pos) + (uint64_t)(1ULL)));
  } else {
    _if14 = 0ULL;
  }
  __auto_type pstart = _if14;
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef ", (btr).cty), " "), tname), ";\ntypedef struct { bool is_some; "), tname), " val; } Opt__"), tname), ";\n");
  __auto_type fwd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("static Opt__", tname), " ref_new__"), tname), "("), (btr).cty), " self);\n");
  __auto_type nsf = dirt_map_insert(dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$ref_base:", tname), (uint64_t)(uintptr_t)((btr).bty)), dirt_str_concat("$ref_pstart:", tname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(pstart)))), dirt_str_concat("$ref_pend:", tname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(p_semi))));
  dirt_rc_retain(nsf);
  SymTables _st15 = {0};
  _st15.eff_ret = (syms).eff_ret;
  _st15.eff_methods = (syms).eff_methods;
  _st15.layer_eff = (syms).layer_eff;
  _st15.layer_extern = (syms).layer_extern;
  _st15.fn_ret = (syms).fn_ret;
  _st15.fn_needs = (syms).fn_needs;
  _st15.fn_export = (syms).fn_export;
  _st15.struct_fields = nsf;
  _st15.enum_set = (syms).enum_set;
  _st15.c_types = dirt_str_concat((syms).c_types, td);
  _st15.c_effs = (syms).c_effs;
  _st15.c_fwd = dirt_str_concat((syms).c_fwd, fwd);
  _st15.wasm_fwd = (syms).wasm_fwd;
  _st15.smt_sorts = (syms).smt_sorts;
  _st15.smt_ctors = (syms).smt_ctors;
  _st15.main_ret = (syms).main_ret;
  _st15.err = "";
  __auto_type nsyms = _st15;
  uint64_t _sa16 = (uint64_t)(rem);
  uint64_t _sb17 = (uint64_t)(1ULL);
  __auto_type _ta18 = ((_sa16 < _sb17) ? (uint64_t)0 : (uint64_t)(_sa16 - _sb17));
  __auto_type _ta19 = ts;
  __auto_type _ta20 = next_pos;
  __auto_type _ta21 = nsyms;
  __auto_type _ta22 = 0ULL;
  rem = _ta18;
  ts = _ta19;
  pos = _ta20;
  syms = _ta21;
  pending_exp = _ta22;
  goto _tco;
    _if171 = (SymTables){0};
  } else {
  SymTables _if170 = {0};
  if (dirt_str_eq(kw, "enum")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  SymTables _if46 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
  __auto_type ar = fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<");
  uint64_t _sa23 = (uint64_t)(dirt_str_len((ar).expr));
  uint64_t _sb24 = (uint64_t)(1ULL);
  __auto_type tparams = dirt_str_slice((ar).expr, 1ULL, ((_sa23 < _sb24) ? (uint64_t)0 : (uint64_t)(_sa23 - _sb24)));
  __auto_type b_start = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, b_start, 1ULL);
  __auto_type nsf = dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$genum_pos:", ename), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(b_start)))), dirt_str_concat("$genum_tparams:", ename), (uint64_t)(uintptr_t)(tparams));
  dirt_rc_retain(nsf);
  SymTables _st25 = {0};
  _st25.eff_ret = (syms).eff_ret;
  _st25.eff_methods = (syms).eff_methods;
  _st25.layer_eff = (syms).layer_eff;
  _st25.layer_extern = (syms).layer_extern;
  _st25.fn_ret = (syms).fn_ret;
  _st25.fn_needs = (syms).fn_needs;
  _st25.fn_export = (syms).fn_export;
  _st25.struct_fields = nsf;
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
    _if46 = (SymTables){0};
  } else {
  __auto_type er = fn_u__collect_enum_variants(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, 0ULL, "", "", "", false, (syms).struct_fields);
  const char* _if33 = {0};
  if ((er).has_payload) {
    _if33 = dirt_str_concat(dirt_str_concat(" union { uint8_t _empty;\n", (er).union_c), "  } data; ");
  } else {
    _if33 = " ";
  }
  __auto_type body_u = _if33;
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef enum {\n", (er).tags_c), "} "), ename), "__Tag;\ntypedef struct { "), ename), "__Tag tag;"), body_u), "} "), ename), ";\n\n");
  const char* _if34 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if34 = "";
  } else {
    _if34 = " ";
  }
  __auto_type ssep = _if34;
  const char* _if35 = {0};
  if ((er).has_payload) {
    _if35 = (syms).smt_sorts;
  } else {
    _if35 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_sorts, ssep), "("), ename), " 0)");
  }
  __auto_type nsorts = _if35;
  const char* _if36 = {0};
  if ((er).has_payload) {
    _if36 = (syms).smt_ctors;
  } else {
    _if36 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_ctors, ssep), "("), (er).smt_ctors), ")");
  }
  __auto_type nctors = _if36;
  DirtMap* _if37 = {0};
  if ((er).has_payload) {
    _if37 = (syms).enum_set;
  } else {
    _if37 = dirt_map_insert((syms).enum_set, ename, (uint64_t)(uintptr_t)(1ULL));
  }
  __auto_type neset = _if37;
  dirt_rc_retain(neset);
  SymTables _st38 = {0};
  _st38.eff_ret = (syms).eff_ret;
  _st38.eff_methods = (syms).eff_methods;
  _st38.layer_eff = (syms).layer_eff;
  _st38.layer_extern = (syms).layer_extern;
  _st38.fn_ret = (syms).fn_ret;
  _st38.fn_needs = (syms).fn_needs;
  _st38.fn_export = (syms).fn_export;
  _st38.struct_fields = (er).struct_fields;
  _st38.enum_set = neset;
  _st38.c_types = dirt_str_concat((syms).c_types, td);
  _st38.c_effs = (syms).c_effs;
  _st38.c_fwd = (syms).c_fwd;
  _st38.wasm_fwd = (syms).wasm_fwd;
  _st38.smt_sorts = nsorts;
  _st38.smt_ctors = nctors;
  _st38.main_ret = (syms).main_ret;
  _st38.err = "";
  __auto_type nsyms = _st38;
  uint64_t _sa39 = (uint64_t)(rem);
  uint64_t _sb40 = (uint64_t)(1ULL);
  __auto_type _ta41 = ((_sa39 < _sb40) ? (uint64_t)0 : (uint64_t)(_sa39 - _sb40));
  __auto_type _ta42 = ts;
  __auto_type _ta43 = (er).pos;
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
    _if170 = _if46;
  } else {
  SymTables _if169 = {0};
  if (dirt_str_eq(kw, "const")) {
  __auto_type cname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  SymTables _if57 = {0};
  if ((fn_u__is_screaming_snake(cname) == false)) {
  SymTables _st47 = {0};
  _st47.eff_ret = (syms).eff_ret;
  _st47.eff_methods = (syms).eff_methods;
  _st47.layer_eff = (syms).layer_eff;
  _st47.layer_extern = (syms).layer_extern;
  _st47.fn_ret = (syms).fn_ret;
  _st47.fn_needs = (syms).fn_needs;
  _st47.fn_export = (syms).fn_export;
  _st47.struct_fields = (syms).struct_fields;
  _st47.enum_set = (syms).enum_set;
  _st47.c_types = (syms).c_types;
  _st47.c_effs = (syms).c_effs;
  _st47.c_fwd = (syms).c_fwd;
  _st47.wasm_fwd = (syms).wasm_fwd;
  _st47.smt_sorts = (syms).smt_sorts;
  _st47.smt_ctors = (syms).smt_ctors;
  _st47.main_ret = (syms).main_ret;
  _st47.err = fn_u__fmt_diag("NamingViolation", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat("const '", cname), "' must be SCREAMING_SNAKE_CASE"), "");
    _if57 = _st47;
  } else {
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  __auto_type p_semi = fn_u__find_tok_kind(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, (tr).pos, dirt_array_len((ts).kinds), 13ULL);
  uint64_t _if48 = {0};
  if ((p_semi == 0ULL)) {
    _if48 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  } else {
    _if48 = ((uint64_t)((uint64_t)(p_semi) + (uint64_t)(1ULL)));
  }
  __auto_type next_pos = _if48;
  SymTables _st49 = {0};
  _st49.eff_ret = (syms).eff_ret;
  _st49.eff_methods = (syms).eff_methods;
  _st49.layer_eff = (syms).layer_eff;
  _st49.layer_extern = (syms).layer_extern;
  _st49.fn_ret = (syms).fn_ret;
  _st49.fn_needs = (syms).fn_needs;
  _st49.fn_export = (syms).fn_export;
  _st49.struct_fields = dirt_map_insert((syms).struct_fields, dirt_str_concat("$const:", cname), (uint64_t)(uintptr_t)((tr).bty));
  _st49.enum_set = (syms).enum_set;
  _st49.c_types = (syms).c_types;
  _st49.c_effs = (syms).c_effs;
  _st49.c_fwd = (syms).c_fwd;
  _st49.wasm_fwd = (syms).wasm_fwd;
  _st49.smt_sorts = (syms).smt_sorts;
  _st49.smt_ctors = (syms).smt_ctors;
  _st49.main_ret = (syms).main_ret;
  _st49.err = "";
  __auto_type nsyms = _st49;
  uint64_t _sa50 = (uint64_t)(rem);
  uint64_t _sb51 = (uint64_t)(1ULL);
  __auto_type _ta52 = ((_sa50 < _sb51) ? (uint64_t)0 : (uint64_t)(_sa50 - _sb51));
  __auto_type _ta53 = ts;
  __auto_type _ta54 = next_pos;
  __auto_type _ta55 = nsyms;
  __auto_type _ta56 = 0ULL;
  rem = _ta52;
  ts = _ta53;
  pos = _ta54;
  syms = _ta55;
  pending_exp = _ta56;
  goto _tco;
    _if57 = (SymTables){0};
  }
    _if169 = _if57;
  } else {
  SymTables _if168 = {0};
  if (dirt_str_eq(kw, "error")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type has_root = (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL);
  const char* _if58 = {0};
  if (has_root) {
    _if58 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  } else {
    _if58 = "Root";
  }
  __auto_type root_name = _if58;
  SymTables _if71 = {0};
  if ((fn_u__is_upper(dirt_str_byte_at(ename, 0ULL)) == false)) {
  SymTables _st59 = {0};
  _st59.eff_ret = (syms).eff_ret;
  _st59.eff_methods = (syms).eff_methods;
  _st59.layer_eff = (syms).layer_eff;
  _st59.layer_extern = (syms).layer_extern;
  _st59.fn_ret = (syms).fn_ret;
  _st59.fn_needs = (syms).fn_needs;
  _st59.fn_export = (syms).fn_export;
  _st59.struct_fields = (syms).struct_fields;
  _st59.enum_set = (syms).enum_set;
  _st59.c_types = (syms).c_types;
  _st59.c_effs = (syms).c_effs;
  _st59.c_fwd = (syms).c_fwd;
  _st59.wasm_fwd = (syms).wasm_fwd;
  _st59.smt_sorts = (syms).smt_sorts;
  _st59.smt_ctors = (syms).smt_ctors;
  _st59.main_ret = (syms).main_ret;
  _st59.err = fn_u__fmt_diag("NamingViolation", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat("error '", ename), "' must be PascalCase"), "");
    _if71 = _st59;
  } else {
  SymTables _if70 = {0};
  if ((fn_u__is_valid_error_root(root_name) == false)) {
  SymTables _st60 = {0};
  _st60.eff_ret = (syms).eff_ret;
  _st60.eff_methods = (syms).eff_methods;
  _st60.layer_eff = (syms).layer_eff;
  _st60.layer_extern = (syms).layer_extern;
  _st60.fn_ret = (syms).fn_ret;
  _st60.fn_needs = (syms).fn_needs;
  _st60.fn_export = (syms).fn_export;
  _st60.struct_fields = (syms).struct_fields;
  _st60.enum_set = (syms).enum_set;
  _st60.c_types = (syms).c_types;
  _st60.c_effs = (syms).c_effs;
  _st60.c_fwd = (syms).c_fwd;
  _st60.wasm_fwd = (syms).wasm_fwd;
  _st60.smt_sorts = (syms).smt_sorts;
  _st60.smt_ctors = (syms).smt_ctors;
  _st60.main_ret = (syms).main_ret;
  _st60.err = fn_u__fmt_diag("UnknownErrorRoot", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), dirt_str_concat(dirt_str_concat("unknown error root '", root_name), "'"), "use NotFound|Conflict|InvalidInput|IoFailed|Timeout|...");
    _if70 = _st60;
  } else {
  uint64_t _if61 = {0};
  if (has_root) {
    _if61 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if61 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_brace = _if61;
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(p_brace) + (uint64_t)(1ULL))), ename, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n  uint32_t _trace_node;\n", (sr).c_types), "} "), ename), ";\n\n");
  SymTables _st62 = {0};
  _st62.eff_ret = (syms).eff_ret;
  _st62.eff_methods = (syms).eff_methods;
  _st62.layer_eff = (syms).layer_eff;
  _st62.layer_extern = (syms).layer_extern;
  _st62.fn_ret = (syms).fn_ret;
  _st62.fn_needs = (syms).fn_needs;
  _st62.fn_export = (syms).fn_export;
  _st62.struct_fields = dirt_map_insert((sr).struct_fields, dirt_str_concat("$err_root:", ename), (uint64_t)(uintptr_t)(root_name));
  _st62.enum_set = (syms).enum_set;
  _st62.c_types = dirt_str_concat((syms).c_types, td);
  _st62.c_effs = (syms).c_effs;
  _st62.c_fwd = (syms).c_fwd;
  _st62.wasm_fwd = (syms).wasm_fwd;
  _st62.smt_sorts = (syms).smt_sorts;
  _st62.smt_ctors = (syms).smt_ctors;
  _st62.main_ret = (syms).main_ret;
  _st62.err = "";
  __auto_type nsyms = _st62;
  uint64_t _sa63 = (uint64_t)(rem);
  uint64_t _sb64 = (uint64_t)(1ULL);
  __auto_type _ta65 = ((_sa63 < _sb64) ? (uint64_t)0 : (uint64_t)(_sa63 - _sb64));
  __auto_type _ta66 = ts;
  __auto_type _ta67 = next_pos;
  __auto_type _ta68 = nsyms;
  __auto_type _ta69 = 0ULL;
  rem = _ta65;
  ts = _ta66;
  pos = _ta67;
  syms = _ta68;
  pending_exp = _ta69;
  goto _tco;
    _if70 = (SymTables){0};
  }
    _if71 = _if70;
  }
    _if168 = _if71;
  } else {
  SymTables _if167 = {0};
  if (dirt_str_eq(kw, "struct")) {
  __auto_type sname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  SymTables _if92 = {0};
  if ((fn_u__is_upper(dirt_str_byte_at(sname, 0ULL)) == false)) {
  SymTables _st72 = {0};
  _st72.eff_ret = (syms).eff_ret;
  _st72.eff_methods = (syms).eff_methods;
  _st72.layer_eff = (syms).layer_eff;
  _st72.layer_extern = (syms).layer_extern;
  _st72.fn_ret = (syms).fn_ret;
  _st72.fn_needs = (syms).fn_needs;
  _st72.fn_export = (syms).fn_export;
  _st72.struct_fields = (syms).struct_fields;
  _st72.enum_set = (syms).enum_set;
  _st72.c_types = (syms).c_types;
  _st72.c_effs = (syms).c_effs;
  _st72.c_fwd = (syms).c_fwd;
  _st72.wasm_fwd = (syms).wasm_fwd;
  _st72.smt_sorts = (syms).smt_sorts;
  _st72.smt_ctors = (syms).smt_ctors;
  _st72.main_ret = (syms).main_ret;
  _st72.err = fn_u__fmt_diag("NamingViolation", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat("struct '", sname), "' must be PascalCase"), "");
    _if92 = _st72;
  } else {
  SymTables _if91 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
  __auto_type ar = fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<");
  uint64_t _sa73 = (uint64_t)(dirt_str_len((ar).expr));
  uint64_t _sb74 = (uint64_t)(1ULL);
  __auto_type tparams = dirt_str_slice((ar).expr, 1ULL, ((_sa73 < _sb74) ? (uint64_t)0 : (uint64_t)(_sa73 - _sb74)));
  __auto_type b_start = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, b_start, 1ULL);
  __auto_type nsf = dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$gstruct_pos:", sname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(b_start)))), dirt_str_concat("$gstruct_tparams:", sname), (uint64_t)(uintptr_t)(tparams));
  dirt_rc_retain(nsf);
  SymTables _st75 = {0};
  _st75.eff_ret = (syms).eff_ret;
  _st75.eff_methods = (syms).eff_methods;
  _st75.layer_eff = (syms).layer_eff;
  _st75.layer_extern = (syms).layer_extern;
  _st75.fn_ret = (syms).fn_ret;
  _st75.fn_needs = (syms).fn_needs;
  _st75.fn_export = (syms).fn_export;
  _st75.struct_fields = nsf;
  _st75.enum_set = (syms).enum_set;
  _st75.c_types = (syms).c_types;
  _st75.c_effs = (syms).c_effs;
  _st75.c_fwd = (syms).c_fwd;
  _st75.wasm_fwd = (syms).wasm_fwd;
  _st75.smt_sorts = (syms).smt_sorts;
  _st75.smt_ctors = (syms).smt_ctors;
  _st75.main_ret = (syms).main_ret;
  _st75.err = "";
  __auto_type nsyms = _st75;
  uint64_t _sa76 = (uint64_t)(rem);
  uint64_t _sb77 = (uint64_t)(1ULL);
  __auto_type _ta78 = ((_sa76 < _sb77) ? (uint64_t)0 : (uint64_t)(_sa76 - _sb77));
  __auto_type _ta79 = ts;
  __auto_type _ta80 = next_pos;
  __auto_type _ta81 = nsyms;
  __auto_type _ta82 = 0ULL;
  rem = _ta78;
  ts = _ta79;
  pos = _ta80;
  syms = _ta81;
  pending_exp = _ta82;
  goto _tco;
    _if91 = (SymTables){0};
  } else {
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), sname, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n", (sr).c_types), "} "), sname), ";\n\n");
  SymTables _st83 = {0};
  _st83.eff_ret = (syms).eff_ret;
  _st83.eff_methods = (syms).eff_methods;
  _st83.layer_eff = (syms).layer_eff;
  _st83.layer_extern = (syms).layer_extern;
  _st83.fn_ret = (syms).fn_ret;
  _st83.fn_needs = (syms).fn_needs;
  _st83.fn_export = (syms).fn_export;
  _st83.struct_fields = (sr).struct_fields;
  _st83.enum_set = (syms).enum_set;
  _st83.c_types = dirt_str_concat((syms).c_types, td);
  _st83.c_effs = (syms).c_effs;
  _st83.c_fwd = (syms).c_fwd;
  _st83.wasm_fwd = (syms).wasm_fwd;
  _st83.smt_sorts = (syms).smt_sorts;
  _st83.smt_ctors = (syms).smt_ctors;
  _st83.main_ret = (syms).main_ret;
  _st83.err = "";
  __auto_type nsyms = _st83;
  uint64_t _sa84 = (uint64_t)(rem);
  uint64_t _sb85 = (uint64_t)(1ULL);
  __auto_type _ta86 = ((_sa84 < _sb85) ? (uint64_t)0 : (uint64_t)(_sa84 - _sb85));
  __auto_type _ta87 = ts;
  __auto_type _ta88 = next_pos;
  __auto_type _ta89 = nsyms;
  __auto_type _ta90 = 0ULL;
  rem = _ta86;
  ts = _ta87;
  pos = _ta88;
  syms = _ta89;
  pending_exp = _ta90;
  goto _tco;
    _if91 = (SymTables){0};
  }
    _if92 = _if91;
  }
    _if167 = _if92;
  } else {
  SymTables _if166 = {0};
  if (dirt_str_eq(kw, "effect")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type res = fn_u__collect_effect_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, syms, "");
  __auto_type next_pos = fn_u__str_to_u64((res).c_fwd);
  SymTables _st93 = {0};
  _st93.eff_ret = (res).eff_ret;
  _st93.eff_methods = (res).eff_methods;
  _st93.layer_eff = (res).layer_eff;
  _st93.layer_extern = (res).layer_extern;
  _st93.fn_ret = (res).fn_ret;
  _st93.fn_needs = (res).fn_needs;
  _st93.fn_export = (res).fn_export;
  _st93.struct_fields = (res).struct_fields;
  _st93.enum_set = (res).enum_set;
  _st93.c_types = (res).c_types;
  _st93.c_effs = (res).c_effs;
  _st93.c_fwd = (syms).c_fwd;
  _st93.wasm_fwd = (syms).wasm_fwd;
  _st93.smt_sorts = (res).smt_sorts;
  _st93.smt_ctors = (res).smt_ctors;
  _st93.main_ret = (res).main_ret;
  _st93.err = "";
  __auto_type nsyms = _st93;
  uint64_t _sa94 = (uint64_t)(rem);
  uint64_t _sb95 = (uint64_t)(1ULL);
  __auto_type _ta96 = ((_sa94 < _sb95) ? (uint64_t)0 : (uint64_t)(_sa94 - _sb95));
  __auto_type _ta97 = ts;
  __auto_type _ta98 = next_pos;
  __auto_type _ta99 = nsyms;
  __auto_type _ta100 = 0ULL;
  rem = _ta96;
  ts = _ta97;
  pos = _ta98;
  syms = _ta99;
  pending_exp = _ta100;
  goto _tco;
    _if166 = (SymTables){0};
  } else {
  SymTables _if165 = {0};
  if ((dirt_str_eq(kw, "extern") || dirt_str_eq(kw, "layer"))) {
  uint64_t _if101 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if101 = 1ULL;
  } else {
    _if101 = 0ULL;
  }
  __auto_type is_ext = _if101;
  uint64_t _if102 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if102 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if102 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p0 = _if102;
  __auto_type lname = dirt_array_get_str((ts).texts, p0);
  __auto_type eff = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(2ULL))));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(4ULL))), 1ULL);
  const char* _if103 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if103 = dirt_map_get_str((syms).struct_fields, "$pending_ffi");
  } else {
    _if103 = "";
  }
  __auto_type ffi_lib = _if103;
  const char* _if104 = {0};
  if ((!dirt_str_eq(ffi_lib, ""))) {
    _if104 = fn_u__collect_ffi_wrappers(rem, ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(4ULL))), lname, ffi_lib, "");
  } else {
    _if104 = "";
  }
  __auto_type ffi_c = _if104;
  DirtMap* _if105 = {0};
  if ((!dirt_str_eq(ffi_lib, ""))) {
    _if105 = dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$ffi_lib:", lname), (uint64_t)(uintptr_t)(ffi_lib)), "$pending_ffi", (uint64_t)(uintptr_t)(""));
  } else {
    _if105 = (syms).struct_fields;
  }
  __auto_type nsf = _if105;
  dirt_rc_retain(nsf);
  SymTables _st106 = {0};
  _st106.eff_ret = (syms).eff_ret;
  _st106.eff_methods = (syms).eff_methods;
  _st106.layer_eff = dirt_map_insert((syms).layer_eff, lname, (uint64_t)(uintptr_t)(eff));
  _st106.layer_extern = dirt_map_insert((syms).layer_extern, lname, (uint64_t)(uintptr_t)(is_ext));
  _st106.fn_ret = (syms).fn_ret;
  _st106.fn_needs = (syms).fn_needs;
  _st106.fn_export = (syms).fn_export;
  _st106.struct_fields = nsf;
  _st106.enum_set = (syms).enum_set;
  _st106.c_types = (syms).c_types;
  _st106.c_effs = (syms).c_effs;
  _st106.c_fwd = dirt_str_concat((syms).c_fwd, ffi_c);
  _st106.wasm_fwd = (syms).wasm_fwd;
  _st106.smt_sorts = (syms).smt_sorts;
  _st106.smt_ctors = (syms).smt_ctors;
  _st106.main_ret = (syms).main_ret;
  _st106.err = "";
  __auto_type nsyms = _st106;
  uint64_t _sa107 = (uint64_t)(rem);
  uint64_t _sb108 = (uint64_t)(1ULL);
  __auto_type _ta109 = ((_sa107 < _sb108) ? (uint64_t)0 : (uint64_t)(_sa107 - _sb108));
  __auto_type _ta110 = ts;
  __auto_type _ta111 = next_pos;
  __auto_type _ta112 = nsyms;
  __auto_type _ta113 = 0ULL;
  rem = _ta109;
  ts = _ta110;
  pos = _ta111;
  syms = _ta112;
  pending_exp = _ta113;
  goto _tco;
    _if165 = (SymTables){0};
  } else {
  SymTables _if164 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type dname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  SymTables _if125 = {0};
  if ((dirt_str_eq(kw, "law") && dirt_str_eq((pr).c_params, ""))) {
  SymTables _st114 = {0};
  _st114.eff_ret = (syms).eff_ret;
  _st114.eff_methods = (syms).eff_methods;
  _st114.layer_eff = (syms).layer_eff;
  _st114.layer_extern = (syms).layer_extern;
  _st114.fn_ret = (syms).fn_ret;
  _st114.fn_needs = (syms).fn_needs;
  _st114.fn_export = (syms).fn_export;
  _st114.struct_fields = (syms).struct_fields;
  _st114.enum_set = (syms).enum_set;
  _st114.c_types = (syms).c_types;
  _st114.c_effs = (syms).c_effs;
  _st114.c_fwd = (syms).c_fwd;
  _st114.wasm_fwd = (syms).wasm_fwd;
  _st114.smt_sorts = (syms).smt_sorts;
  _st114.smt_ctors = (syms).smt_ctors;
  _st114.main_ret = (syms).main_ret;
  _st114.err = fn_u__fmt_diag("ClosedLaw", ts, pos, "law must quantify at least one parameter", "add (x: T)");
    _if125 = _st114;
  } else {
  uint64_t _if115 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if115 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if115 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if115;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  DirtMap* _if116 = {0};
  if (dirt_str_eq(kw, "proof")) {
    _if116 = dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$proof_pos:", dname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(p_brace)))), dirt_str_concat("$proof_end:", dname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(next_pos))));
  } else {
    _if116 = (syms).struct_fields;
  }
  __auto_type nsf = _if116;
  dirt_rc_retain(nsf);
  SymTables _st117 = {0};
  _st117.eff_ret = (syms).eff_ret;
  _st117.eff_methods = (syms).eff_methods;
  _st117.layer_eff = (syms).layer_eff;
  _st117.layer_extern = (syms).layer_extern;
  _st117.fn_ret = (syms).fn_ret;
  _st117.fn_needs = (syms).fn_needs;
  _st117.fn_export = (syms).fn_export;
  _st117.struct_fields = nsf;
  _st117.enum_set = (syms).enum_set;
  _st117.c_types = (syms).c_types;
  _st117.c_effs = (syms).c_effs;
  _st117.c_fwd = (syms).c_fwd;
  _st117.wasm_fwd = (syms).wasm_fwd;
  _st117.smt_sorts = (syms).smt_sorts;
  _st117.smt_ctors = (syms).smt_ctors;
  _st117.main_ret = (syms).main_ret;
  _st117.err = "";
  __auto_type nsyms = _st117;
  uint64_t _sa118 = (uint64_t)(rem);
  uint64_t _sb119 = (uint64_t)(1ULL);
  __auto_type _ta120 = ((_sa118 < _sb119) ? (uint64_t)0 : (uint64_t)(_sa118 - _sb119));
  __auto_type _ta121 = ts;
  __auto_type _ta122 = next_pos;
  __auto_type _ta123 = nsyms;
  __auto_type _ta124 = 0ULL;
  rem = _ta120;
  ts = _ta121;
  pos = _ta122;
  syms = _ta123;
  pending_exp = _ta124;
  goto _tco;
    _if125 = (SymTables){0};
  }
    _if164 = _if125;
  } else {
  SymTables _if163 = {0};
  if ((dirt_str_eq(kw, "fn") || dirt_str_eq(kw, "host_test"))) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  SymTables _if161 = {0};
  if ((dirt_str_eq(kw, "fn") && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL))) {
  __auto_type ar = fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<");
  uint64_t _sa126 = (uint64_t)(dirt_str_len((ar).expr));
  uint64_t _sb127 = (uint64_t)(1ULL);
  __auto_type tparams = dirt_str_slice((ar).expr, 1ULL, ((_sa126 < _sb127) ? (uint64_t)0 : (uint64_t)(_sa126 - _sb127)));
  __auto_type pr = fn_u__parse_params(ts, (ar).pos, (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), 1ULL);
  __auto_type nsf = dirt_map_insert(dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$gfn_pos:", fname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)((ar).pos)))), dirt_str_concat("$gfn_tparams:", fname), (uint64_t)(uintptr_t)(tparams)), dirt_str_concat("$gfn_ret:", fname), (uint64_t)(uintptr_t)((tr).bty));
  dirt_rc_retain(nsf);
  SymTables _st128 = {0};
  _st128.eff_ret = (syms).eff_ret;
  _st128.eff_methods = (syms).eff_methods;
  _st128.layer_eff = (syms).layer_eff;
  _st128.layer_extern = (syms).layer_extern;
  _st128.fn_ret = (syms).fn_ret;
  _st128.fn_needs = (syms).fn_needs;
  _st128.fn_export = (syms).fn_export;
  _st128.struct_fields = nsf;
  _st128.enum_set = (syms).enum_set;
  _st128.c_types = (syms).c_types;
  _st128.c_effs = (syms).c_effs;
  _st128.c_fwd = (syms).c_fwd;
  _st128.wasm_fwd = (syms).wasm_fwd;
  _st128.smt_sorts = (syms).smt_sorts;
  _st128.smt_ctors = (syms).smt_ctors;
  _st128.main_ret = (syms).main_ret;
  _st128.err = "";
  __auto_type nsyms = _st128;
  uint64_t _sa129 = (uint64_t)(rem);
  uint64_t _sb130 = (uint64_t)(1ULL);
  __auto_type _ta131 = ((_sa129 < _sb130) ? (uint64_t)0 : (uint64_t)(_sa129 - _sb130));
  __auto_type _ta132 = ts;
  __auto_type _ta133 = next_pos;
  __auto_type _ta134 = nsyms;
  __auto_type _ta135 = 0ULL;
  rem = _ta131;
  ts = _ta132;
  pos = _ta133;
  syms = _ta134;
  pending_exp = _ta135;
  goto _tco;
    _if161 = (SymTables){0};
  } else {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type has_ret = (dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL);
  TypeRes _if137 = {0};
  if (has_ret) {
    _if137 = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  } else {
  TypeRes _st136 = {0};
  _st136.pos = (pr).pos;
  _st136.bty = "U64";
  _st136.cty = "uint64_t";
    _if137 = _st136;
  }
  __auto_type tr = _if137;
  ExprRes _if139 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if139 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st138 = {0};
  _st138.pos = (tr).pos;
  _st138.stmts = "";
  _st138.expr = "";
  _st138.ty = "";
  _st138.counter = 0ULL;
  _st138.err = "";
    _if139 = _st138;
  }
  __auto_type nr = _if139;
  __auto_type b_start = ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL)));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, b_start, 1ULL);
  __auto_type pbud_s = dirt_map_get_str((syms).struct_fields, "$pending_budget");
  uint64_t _if140 = {0};
  if (dirt_str_eq(pbud_s, "")) {
    _if140 = 0ULL;
  } else {
    _if140 = fn_u__str_to_u64(pbud_s);
  }
  __auto_type pbud = _if140;
  uint64_t _sa141 = (uint64_t)(next_pos);
  uint64_t _sb142 = (uint64_t)(b_start);
  uint64_t _sa143 = (uint64_t)(((_sa141 < _sb142) ? (uint64_t)0 : (uint64_t)(_sa141 - _sb142)));
  uint64_t _sb144 = (uint64_t)(1ULL);
  __auto_type btoks = ((_sa143 < _sb144) ? (uint64_t)0 : (uint64_t)(_sa143 - _sb144));
  SymTables _if160 = {0};
  if (((pbud > 0ULL) && (btoks > pbud))) {
  SymTables _st145 = {0};
  _st145.eff_ret = (syms).eff_ret;
  _st145.eff_methods = (syms).eff_methods;
  _st145.layer_eff = (syms).layer_eff;
  _st145.layer_extern = (syms).layer_extern;
  _st145.fn_ret = (syms).fn_ret;
  _st145.fn_needs = (syms).fn_needs;
  _st145.fn_export = (syms).fn_export;
  _st145.struct_fields = (syms).struct_fields;
  _st145.enum_set = (syms).enum_set;
  _st145.c_types = (syms).c_types;
  _st145.c_effs = (syms).c_effs;
  _st145.c_fwd = (syms).c_fwd;
  _st145.wasm_fwd = (syms).wasm_fwd;
  _st145.smt_sorts = (syms).smt_sorts;
  _st145.smt_ctors = (syms).smt_ctors;
  _st145.main_ret = (syms).main_ret;
  _st145.err = fn_u__fmt_diag("BudgetExceeded", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn '", fname), "' uses "), dirt_u64_to_str((uint64_t)(btoks))), " AST tokens, exceeding @budget("), pbud_s), ")"), "simplify or split into smaller helpers");
    _if160 = _st145;
  } else {
  const char* _if146 = {0};
  if ((pending_exp == 1ULL)) {
    _if146 = "DIRT_EXPORT ";
  } else {
    _if146 = "static ";
  }
  __auto_type vis = _if146;
  const char* _if147 = {0};
  if ((pending_exp == 1ULL)) {
    _if147 = fname;
  } else {
    _if147 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if147;
  __auto_type fwd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ");\n");
  const char* _if148 = {0};
  if (((dirt_str_eq(kw, "fn") && dirt_str_eq((nr).expr, "")) && fn_u__is_copy_type((tr).bty))) {
    _if148 = dirt_str_concat((syms).wasm_fwd, fwd);
  } else {
    _if148 = (syms).wasm_fwd;
  }
  __auto_type wfwd = _if148;
  const char* _if149 = {0};
  if (dirt_str_eq(fname, "main")) {
    _if149 = (tr).bty;
  } else {
    _if149 = (syms).main_ret;
  }
  __auto_type mret = _if149;
  __auto_type prev_ht = dirt_map_get_str((syms).struct_fields, "$host_tests");
  const char* _if151 = {0};
  if (dirt_str_eq(kw, "host_test")) {
  const char* _if150 = {0};
  if (dirt_str_eq(prev_ht, "")) {
    _if150 = fname;
  } else {
    _if150 = dirt_str_concat(dirt_str_concat(prev_ht, ","), fname);
  }
    _if151 = _if150;
  } else {
    _if151 = prev_ht;
  }
  __auto_type next_ht = _if151;
  SymTables _st152 = {0};
  _st152.eff_ret = (syms).eff_ret;
  _st152.eff_methods = (syms).eff_methods;
  _st152.layer_eff = (syms).layer_eff;
  _st152.layer_extern = (syms).layer_extern;
  _st152.fn_ret = dirt_map_insert((syms).fn_ret, fname, (uint64_t)(uintptr_t)((tr).bty));
  _st152.fn_needs = dirt_map_insert((syms).fn_needs, fname, (uint64_t)(uintptr_t)((nr).expr));
  _st152.fn_export = dirt_map_insert((syms).fn_export, fname, (uint64_t)(uintptr_t)(pending_exp));
  _st152.struct_fields = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$fn_ptys:", fname), (uint64_t)(uintptr_t)(dirt_map_get_str((pr).vtypes, "$ptys"))), dirt_str_concat("$fn_bpos:", fname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(b_start)))), "$host_tests", (uint64_t)(uintptr_t)(next_ht)), "$pending_budget", (uint64_t)(uintptr_t)(""));
  _st152.enum_set = (syms).enum_set;
  _st152.c_types = (syms).c_types;
  _st152.c_effs = (syms).c_effs;
  _st152.c_fwd = dirt_str_concat((syms).c_fwd, fwd);
  _st152.wasm_fwd = wfwd;
  _st152.smt_sorts = (syms).smt_sorts;
  _st152.smt_ctors = (syms).smt_ctors;
  _st152.main_ret = mret;
  _st152.err = "";
  __auto_type nsyms = _st152;
  uint64_t _sa153 = (uint64_t)(rem);
  uint64_t _sb154 = (uint64_t)(1ULL);
  __auto_type _ta155 = ((_sa153 < _sb154) ? (uint64_t)0 : (uint64_t)(_sa153 - _sb154));
  __auto_type _ta156 = ts;
  __auto_type _ta157 = next_pos;
  __auto_type _ta158 = nsyms;
  __auto_type _ta159 = 0ULL;
  rem = _ta155;
  ts = _ta156;
  pos = _ta157;
  syms = _ta158;
  pending_exp = _ta159;
  goto _tco;
    _if160 = (SymTables){0};
  }
    _if161 = _if160;
  }
    _if163 = _if161;
  } else {
  SymTables _st162 = {0};
  _st162.eff_ret = (syms).eff_ret;
  _st162.eff_methods = (syms).eff_methods;
  _st162.layer_eff = (syms).layer_eff;
  _st162.layer_extern = (syms).layer_extern;
  _st162.fn_ret = (syms).fn_ret;
  _st162.fn_needs = (syms).fn_needs;
  _st162.fn_export = (syms).fn_export;
  _st162.struct_fields = (syms).struct_fields;
  _st162.enum_set = (syms).enum_set;
  _st162.c_types = (syms).c_types;
  _st162.c_effs = (syms).c_effs;
  _st162.c_fwd = (syms).c_fwd;
  _st162.wasm_fwd = (syms).wasm_fwd;
  _st162.smt_sorts = (syms).smt_sorts;
  _st162.smt_ctors = (syms).smt_ctors;
  _st162.main_ret = (syms).main_ret;
  _st162.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected top-level declaration", "expected fn, struct, enum, effect, layer, law, or proof");
    _if163 = _st162;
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
    _if173 = _if172;
  }
  return _if173;
}

static const char* fn_u__host_fn_for(const char* lname, const char* mname) {
  const char* _if49 = {0};
  if ((dirt_str_eq(lname, "RealFs") && dirt_str_eq(mname, "read_file"))) {
    _if49 = "dirt_host_fs_read";
  } else {
  const char* _if48 = {0};
  if ((dirt_str_eq(lname, "RealFs") && dirt_str_eq(mname, "write_file"))) {
    _if48 = "dirt_host_fs_write";
  } else {
  const char* _if47 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_c"))) {
    _if47 = "dirt_host_compile_c";
  } else {
  const char* _if46 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_c_fast"))) {
    _if46 = "dirt_host_compile_c_fast";
  } else {
  const char* _if45 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_wasm"))) {
    _if45 = "dirt_host_compile_wasm";
  } else {
  const char* _if44 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_z3"))) {
    _if44 = "dirt_host_run_z3";
  } else {
  const char* _if43 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_bin_out"))) {
    _if43 = "dirt_host_run_bin_out";
  } else {
  const char* _if42 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_bin_env"))) {
    _if42 = "dirt_host_run_bin_env";
  } else {
  const char* _if41 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_bin_stdin"))) {
    _if41 = "dirt_host_run_bin_stdin";
  } else {
  const char* _if40 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "git_mirror"))) {
    _if40 = "dirt_host_git_mirror";
  } else {
  const char* _if39 = {0};
  if ((dirt_str_eq(lname, "RealSqlite") && dirt_str_eq(mname, "exec"))) {
    _if39 = "dirt_host_sqlite_exec";
  } else {
  const char* _if38 = {0};
  if ((dirt_str_eq(lname, "RealArgs") && dirt_str_eq(mname, "arg"))) {
    _if38 = "dirt_host_arg";
  } else {
  const char* _if37 = {0};
  if ((dirt_str_eq(lname, "RealArgs") && dirt_str_eq(mname, "arg_count"))) {
    _if37 = "dirt_host_arg_count";
  } else {
  const char* _if36 = {0};
  if ((dirt_str_eq(lname, "RealIo") && dirt_str_eq(mname, "println"))) {
    _if36 = "dirt_host_println";
  } else {
  const char* _if35 = {0};
  if ((dirt_str_eq(lname, "RealIo") && dirt_str_eq(mname, "read_line"))) {
    _if35 = "dirt_host_read_line";
  } else {
  const char* _if34 = {0};
  if ((dirt_str_eq(lname, "RealClock") && dirt_str_eq(mname, "now"))) {
    _if34 = "dirt_host_clock_now";
  } else {
  const char* _if33 = {0};
  if ((dirt_str_eq(lname, "RealEnv") && dirt_str_eq(mname, "get"))) {
    _if33 = "dirt_host_env_get";
  } else {
  const char* _if32 = {0};
  if ((dirt_str_eq(lname, "RealCrypto") && dirt_str_eq(mname, "blake3"))) {
    _if32 = "dirt_blake3_hex";
  } else {
  const char* _if31 = {0};
  if ((dirt_str_eq(lname, "RealCrypto") && dirt_str_eq(mname, "sha256"))) {
    _if31 = "dirt_sha256_hex";
  } else {
  const char* _if30 = {0};
  if ((dirt_str_eq(lname, "RealCrypto") && dirt_str_eq(mname, "hmac_sha256"))) {
    _if30 = "dirt_hmac_sha256_hex";
  } else {
  const char* _if29 = {0};
  if ((dirt_str_eq(lname, "RealCrypto") && dirt_str_eq(mname, "random_u64"))) {
    _if29 = "dirt_host_random_u64";
  } else {
  const char* _if28 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "get"))) {
    _if28 = "dirt_host_http_get";
  } else {
  const char* _if27 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "serve_once"))) {
    _if27 = "dirt_host_http_serve_once";
  } else {
  const char* _if26 = {0};
  if ((dirt_str_eq(lname, "RealPg") && dirt_str_eq(mname, "exec"))) {
    _if26 = "dirt_host_pg_exec";
  } else {
  const char* _if25 = {0};
  if ((dirt_str_eq(lname, "RealTasks") && dirt_str_eq(mname, "chan_new"))) {
    _if25 = "dirt_host_chan_new";
  } else {
  const char* _if24 = {0};
  if ((dirt_str_eq(lname, "RealTasks") && dirt_str_eq(mname, "chan_send"))) {
    _if24 = "dirt_host_chan_send";
  } else {
  const char* _if23 = {0};
  if ((dirt_str_eq(lname, "RealTasks") && dirt_str_eq(mname, "chan_recv"))) {
    _if23 = "dirt_host_chan_recv";
  } else {
  const char* _if22 = {0};
  if ((dirt_str_eq(lname, "RealTasks") && dirt_str_eq(mname, "spawn_exec"))) {
    _if22 = "dirt_host_tasks_spawn_exec";
  } else {
  const char* _if21 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "get_tls"))) {
    _if21 = "dirt_host_https_get";
  } else {
  const char* _if20 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "listen"))) {
    _if20 = "dirt_host_http_listen";
  } else {
  const char* _if19 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "accept"))) {
    _if19 = "dirt_host_http_accept";
  } else {
  const char* _if18 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "req_method"))) {
    _if18 = "dirt_host_http_req_method";
  } else {
  const char* _if17 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "req_path"))) {
    _if17 = "dirt_host_http_req_path";
  } else {
  const char* _if16 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "req_body"))) {
    _if16 = "dirt_host_http_req_body";
  } else {
  const char* _if15 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "respond"))) {
    _if15 = "dirt_host_http_respond";
  } else {
  const char* _if14 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "close"))) {
    _if14 = "dirt_host_http_close";
  } else {
  const char* _if13 = {0};
  if ((dirt_str_eq(lname, "RealHttpClient") && dirt_str_eq(mname, "get"))) {
    _if13 = "dirt_host_http_get";
  } else {
  const char* _if12 = {0};
  if ((dirt_str_eq(lname, "RealHttpClient") && dirt_str_eq(mname, "get_tls"))) {
    _if12 = "dirt_host_https_get";
  } else {
  const char* _if11 = {0};
  if ((dirt_str_eq(lname, "MemHttp") && ((dirt_str_eq(mname, "get") || dirt_str_eq(mname, "get_tls"))))) {
    _if11 = "dirt_memhttp_get";
  } else {
  const char* _if10 = {0};
  if ((dirt_str_eq(lname, "RealFsRead") && dirt_str_eq(mname, "read_file"))) {
    _if10 = "dirt_host_fs_read";
  } else {
  const char* _if9 = {0};
  if ((dirt_str_eq(lname, "RealFsWrite") && dirt_str_eq(mname, "write_file"))) {
    _if9 = "dirt_host_fs_write";
  } else {
  const char* _if8 = {0};
  if ((dirt_str_eq(lname, "ScopedFs") && dirt_str_eq(mname, "read_file"))) {
    _if8 = "dirt_scoped_fs_read";
  } else {
  const char* _if7 = {0};
  if ((dirt_str_eq(lname, "ScopedFs") && dirt_str_eq(mname, "write_file"))) {
    _if7 = "dirt_scoped_fs_write";
  } else {
  const char* _if6 = {0};
  if ((dirt_str_eq(lname, "MemFs") && dirt_str_eq(mname, "read_file"))) {
    _if6 = "dirt_memfs_read";
  } else {
  const char* _if5 = {0};
  if ((dirt_str_eq(lname, "MemFs") && dirt_str_eq(mname, "write_file"))) {
    _if5 = "dirt_memfs_write";
  } else {
  const char* _if4 = {0};
  if ((dirt_str_eq(lname, "MemKv") && dirt_str_eq(mname, "get"))) {
    _if4 = "dirt_memkv_get";
  } else {
  const char* _if3 = {0};
  if ((dirt_str_eq(lname, "MemKv") && dirt_str_eq(mname, "put"))) {
    _if3 = "dirt_memkv_put";
  } else {
  const char* _if2 = {0};
  if ((dirt_str_eq(lname, "MemTestCtl") && dirt_str_eq(mname, "stub_http"))) {
    _if2 = "dirt_memctl_stub_http";
  } else {
  const char* _if1 = {0};
  if ((dirt_str_eq(lname, "MemTestCtl") && dirt_str_eq(mname, "fail_next"))) {
    _if1 = "dirt_memctl_fail_next";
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
    _if30 = _if29;
  }
    _if31 = _if30;
  }
    _if32 = _if31;
  }
    _if33 = _if32;
  }
    _if34 = _if33;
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
  return _if49;
}

static ExprRes fn_u__emit_provide_setup(uint64_t rem, const char* mlist, uint64_t idx, const char* ename, const char* lname, uint64_t is_ext, uint64_t counter, const char* setup_acc, const char* restore_acc) {
_tco:;
  __auto_type mlen = dirt_str_len(mlist);
  ExprRes _if18 = {0};
  if (((rem == 0ULL) || (idx >= mlen))) {
  ExprRes _st1 = {0};
  _st1.pos = 0ULL;
  _st1.stmts = setup_acc;
  _st1.expr = restore_acc;
  _st1.ty = "";
  _st1.counter = counter;
  _st1.err = "";
    _if18 = _st1;
  } else {
  __auto_type end = fn_u__scan_csv_item(rem, mlist, idx);
  __auto_type mname = dirt_str_slice(mlist, idx, end);
  __auto_type ptr = dirt_str_concat(dirt_str_concat(dirt_str_concat("eff__", ename), "__"), mname);
  __auto_type sav = dirt_str_concat("_sav", dirt_u64_to_str((uint64_t)(counter)));
  const char* _if3 = {0};
  if ((is_ext == 2ULL)) {
    _if3 = dirt_str_concat(dirt_str_concat(dirt_str_concat("ffi__", lname), "__"), mname);
  } else {
  const char* _if2 = {0};
  if ((is_ext == 1ULL)) {
    _if2 = fn_u__host_fn_for(lname, mname);
  } else {
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat("layer__", lname), "__"), mname);
  }
    _if3 = _if2;
  }
  __auto_type hfn = _if3;
  ExprRes _if17 = {0};
  if (dirt_str_eq(hfn, "NULL")) {
  ExprRes _st4 = {0};
  _st4.pos = 0ULL;
  _st4.stmts = "";
  _st4.expr = "";
  _st4.ty = "";
  _st4.counter = counter;
  _st4.err = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("UnknownExternOp (", lname), "."), mname), ") | hint: extern layers map to built-in host ops; bind custom C symbols with @ffi(\"lib.so\") extern layer");
    _if17 = _st4;
  } else {
  __auto_type s1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  __auto_type ", sav), " = "), ptr), ";\n  "), ptr), " = "), hfn), ";\n");
  __auto_type r1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", ptr), " = "), sav), ";\n");
  uint64_t _if5 = {0};
  if ((end < mlen)) {
    _if5 = ((uint64_t)((uint64_t)(end) + (uint64_t)(1ULL)));
  } else {
    _if5 = mlen;
  }
  __auto_type next_i = _if5;
  uint64_t _sa6 = (uint64_t)(rem);
  uint64_t _sb7 = (uint64_t)(1ULL);
  __auto_type _ta8 = ((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7));
  __auto_type _ta9 = mlist;
  __auto_type _ta10 = next_i;
  __auto_type _ta11 = ename;
  __auto_type _ta12 = lname;
  __auto_type _ta13 = is_ext;
  __auto_type _ta14 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta15 = dirt_str_concat(setup_acc, s1);
  __auto_type _ta16 = dirt_str_concat(restore_acc, r1);
  rem = _ta8;
  mlist = _ta9;
  idx = _ta10;
  ename = _ta11;
  lname = _ta12;
  is_ext = _ta13;
  counter = _ta14;
  setup_acc = _ta15;
  restore_acc = _ta16;
  goto _tco;
    _if17 = (ExprRes){0};
  }
    _if18 = _if17;
  }
  return _if18;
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
  bool _if3 = {0};
  if (((k == 22ULL) || (k == 23ULL))) {
    _if3 = (dirt_str_eq(lty, "Bool") && dirt_str_eq(rty, "Bool"));
  } else {
  bool _if2 = {0};
  if ((k == 24ULL)) {
    _if2 = (((dirt_str_eq(lty, "Nat") && ((dirt_str_eq(rty, "Nat") || dirt_str_eq(rty, "IntLit"))))) || ((dirt_str_eq(rty, "Nat") && dirt_str_eq(lty, "IntLit"))));
  } else {
  bool _if1 = {0};
  if (((((k == 8ULL) || (k == 9ULL)) || (k == 20ULL)) || (k == 21ULL))) {
    _if1 = ((fn_u__is_int_type(lty) && fn_u__is_int_type(rty)) && fn_u__types_compat(lty, rty));
  } else {
    _if1 = fn_u__types_compat(lty, rty);
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
  return _if3;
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

static uint64_t fn_u__max_u64(uint64_t a, uint64_t b) {
  uint64_t _if1 = {0};
  if ((a > b)) {
    _if1 = a;
  } else {
    _if1 = b;
  }
  return _if1;
}

static uint64_t fn_u__scan_semi_item(uint64_t rem, const char* s, uint64_t idx) {
_tco:;
  uint64_t _if7 = {0};
  if ((rem == 0ULL)) {
    _if7 = idx;
  } else {
  __auto_type b = dirt_str_byte_at(s, idx);
  uint64_t _if6 = {0};
  if (((b == 0ULL) || (b == 59ULL))) {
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

static uint64_t fn_u__cond_zero_guard_loop(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* p0, uint64_t pdepth, bool has_and, bool has_or, bool has_eq0, bool has_gt0) {
_tco:;
  uint64_t _if58 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
  uint64_t _if2 = {0};
  if ((has_eq0 && (has_and == false))) {
    _if2 = 2ULL;
  } else {
  uint64_t _if1 = {0};
  if ((has_gt0 && (has_or == false))) {
    _if1 = 1ULL;
  } else {
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
    _if58 = _if2;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  uint64_t _if57 = {0};
  if ((k == 4ULL)) {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = ts;
  __auto_type _ta7 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta8 = end_pos;
  __auto_type _ta9 = p0;
  __auto_type _ta10 = ((uint64_t)((uint64_t)(pdepth) + (uint64_t)(1ULL)));
  __auto_type _ta11 = has_and;
  __auto_type _ta12 = has_or;
  __auto_type _ta13 = has_eq0;
  __auto_type _ta14 = has_gt0;
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  end_pos = _ta8;
  p0 = _ta9;
  pdepth = _ta10;
  has_and = _ta11;
  has_or = _ta12;
  has_eq0 = _ta13;
  has_gt0 = _ta14;
  goto _tco;
    _if57 = (uint64_t){0};
  } else {
  uint64_t _if56 = {0};
  if ((k == 5ULL)) {
  uint64_t _sa15 = (uint64_t)(rem);
  uint64_t _sb16 = (uint64_t)(1ULL);
  uint64_t _sa22 = (uint64_t)(pdepth);
  uint64_t _sb23 = (uint64_t)(1ULL);
  __auto_type _ta17 = ((_sa15 < _sb16) ? (uint64_t)0 : (uint64_t)(_sa15 - _sb16));
  __auto_type _ta18 = ts;
  __auto_type _ta19 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta20 = end_pos;
  __auto_type _ta21 = p0;
  __auto_type _ta24 = ((_sa22 < _sb23) ? (uint64_t)0 : (uint64_t)(_sa22 - _sb23));
  __auto_type _ta25 = has_and;
  __auto_type _ta26 = has_or;
  __auto_type _ta27 = has_eq0;
  __auto_type _ta28 = has_gt0;
  rem = _ta17;
  ts = _ta18;
  pos = _ta19;
  end_pos = _ta20;
  p0 = _ta21;
  pdepth = _ta24;
  has_and = _ta25;
  has_or = _ta26;
  has_eq0 = _ta27;
  has_gt0 = _ta28;
  goto _tco;
    _if56 = (uint64_t){0};
  } else {
  uint64_t _if55 = {0};
  if ((pdepth == 0ULL)) {
  __auto_type na = (has_and || (k == 22ULL));
  __auto_type no = (has_or || (k == 23ULL));
  uint64_t _sa29 = (uint64_t)(pos);
  uint64_t _sb30 = (uint64_t)(1ULL);
  __auto_type prev_not = ((pos > 0ULL) && (dirt_array_get_u64((ts).kinds, ((_sa29 < _sb30) ? (uint64_t)0 : (uint64_t)(_sa29 - _sb30))) == 29ULL));
  __auto_type t0 = dirt_array_get_str((ts).texts, pos);
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type k2 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type t2 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type after_dot = (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 14ULL);
  __auto_type eq0_a = ((((((prev_not == false) && (after_dot == false)) && dirt_str_eq(t0, p0)) && (((k1 == 18ULL) || (k1 == 20ULL)))) && (k2 == 2ULL)) && (fn_u__str_to_u64(t2) == 0ULL));
  __auto_type eq0_b = ((((((prev_not == false) && (after_dot == false)) && (k == 2ULL)) && (fn_u__str_to_u64(t0) == 0ULL)) && (k1 == 18ULL)) && dirt_str_eq(t2, p0));
  __auto_type gt0_a = ((((((prev_not == false) && (after_dot == false)) && dirt_str_eq(t0, p0)) && (((k1 == 9ULL) || (k1 == 19ULL)))) && (k2 == 2ULL)) && (fn_u__str_to_u64(t2) == 0ULL));
  __auto_type gt0_b = ((((((prev_not == false) && (after_dot == false)) && dirt_str_eq(t0, p0)) && (k1 == 21ULL)) && (k2 == 2ULL)) && (fn_u__str_to_u64(t2) >= 1ULL));
  __auto_type gt0_c = ((((((prev_not == false) && (after_dot == false)) && (k == 2ULL)) && (fn_u__str_to_u64(t0) == 0ULL)) && (((k1 == 8ULL) || (k1 == 19ULL)))) && dirt_str_eq(t2, p0));
  uint64_t _sa31 = (uint64_t)(rem);
  uint64_t _sb32 = (uint64_t)(1ULL);
  __auto_type _ta33 = ((_sa31 < _sb32) ? (uint64_t)0 : (uint64_t)(_sa31 - _sb32));
  __auto_type _ta34 = ts;
  __auto_type _ta35 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta36 = end_pos;
  __auto_type _ta37 = p0;
  __auto_type _ta38 = pdepth;
  __auto_type _ta39 = na;
  __auto_type _ta40 = no;
  __auto_type _ta41 = ((has_eq0 || eq0_a) || eq0_b);
  __auto_type _ta42 = (((has_gt0 || gt0_a) || gt0_b) || gt0_c);
  rem = _ta33;
  ts = _ta34;
  pos = _ta35;
  end_pos = _ta36;
  p0 = _ta37;
  pdepth = _ta38;
  has_and = _ta39;
  has_or = _ta40;
  has_eq0 = _ta41;
  has_gt0 = _ta42;
  goto _tco;
    _if55 = (uint64_t){0};
  } else {
  uint64_t _sa43 = (uint64_t)(rem);
  uint64_t _sb44 = (uint64_t)(1ULL);
  __auto_type _ta45 = ((_sa43 < _sb44) ? (uint64_t)0 : (uint64_t)(_sa43 - _sb44));
  __auto_type _ta46 = ts;
  __auto_type _ta47 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta48 = end_pos;
  __auto_type _ta49 = p0;
  __auto_type _ta50 = pdepth;
  __auto_type _ta51 = has_and;
  __auto_type _ta52 = has_or;
  __auto_type _ta53 = has_eq0;
  __auto_type _ta54 = has_gt0;
  rem = _ta45;
  ts = _ta46;
  pos = _ta47;
  end_pos = _ta48;
  p0 = _ta49;
  pdepth = _ta50;
  has_and = _ta51;
  has_or = _ta52;
  has_eq0 = _ta53;
  has_gt0 = _ta54;
  goto _tco;
    _if55 = (uint64_t){0};
  }
    _if56 = _if55;
  }
    _if57 = _if56;
  }
    _if58 = _if57;
  }
  return _if58;
}

static uint64_t fn_u__cond_proves_zero_guard(TokStream ts, uint64_t pos, uint64_t end_pos, const char* p0) {
  uint64_t _if3 = {0};
  if (dirt_str_eq(p0, "")) {
    _if3 = 0ULL;
  } else {
  uint64_t _sa1 = (uint64_t)(end_pos);
  uint64_t _sb2 = (uint64_t)(pos);
    _if3 = fn_u__cond_zero_guard_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), ts, pos, end_pos, p0, 0ULL, false, false, false, false);
  }
  return _if3;
}

static bool fn_u__check_sat_sub_descent(TokStream ts, uint64_t arg_pos, const char* p0, DirtMap* vtypes) {
  bool _if4 = {0};
  if (dirt_str_eq(p0, "")) {
    _if4 = false;
  } else {
  bool _if3 = {0};
  if ((fn_u__is_unsigned_int_type(dirt_map_get_str(vtypes, p0)) == false)) {
    _if3 = false;
  } else {
  bool _if2 = {0};
  if ((!dirt_str_eq(dirt_map_get_str(vtypes, dirt_str_concat("$nonzero:", p0)), "1"))) {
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
    _if3 = _if2;
  }
    _if4 = _if3;
  }
  return _if4;
}

static bool fn_u__check_structural_descent(TokStream ts, uint64_t arg_pos, const char* p0, DirtMap* vtypes) {
  bool _if1 = {0};
  if (fn_u__check_sat_sub_descent(ts, arg_pos, p0, vtypes)) {
    _if1 = true;
  } else {
  __auto_type t0 = dirt_array_get_str((ts).texts, arg_pos);
    _if1 = dirt_map_contains(vtypes, dirt_str_concat("$subterm:", t0));
  }
  return _if1;
}

static const char* fn_u__collect_fn_callees(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* fname, DirtMap* fn_ret, DirtMap* seen, const char* acc) {
_tco:;
  const char* _if25 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if25 = acc;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _sa1 = (uint64_t)(pos);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type prev_dot = ((pos > 0ULL) && (dirt_array_get_u64((ts).kinds, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) == 14ULL));
  const char* _if24 = {0};
  if (((((((k == 1ULL) && (k1 == 4ULL)) && (prev_dot == false)) && (!dirt_str_eq(txt, fname))) && dirt_map_contains(fn_ret, txt)) && (dirt_map_contains(seen, txt) == false))) {
  const char* _if3 = {0};
  if (dirt_str_eq(acc, "")) {
    _if3 = "";
  } else {
    _if3 = ",";
  }
  __auto_type sep = _if3;
  uint64_t _sa4 = (uint64_t)(rem);
  uint64_t _sb5 = (uint64_t)(1ULL);
  __auto_type _ta6 = ((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5));
  __auto_type _ta7 = ts;
  __auto_type _ta8 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta9 = end_pos;
  __auto_type _ta10 = fname;
  __auto_type _ta11 = fn_ret;
  __auto_type _ta12 = dirt_map_insert(seen, txt, (uint64_t)(uintptr_t)(1ULL));
  __auto_type _ta13 = dirt_str_concat(dirt_str_concat(acc, sep), txt);
  rem = _ta6;
  ts = _ta7;
  pos = _ta8;
  end_pos = _ta9;
  fname = _ta10;
  fn_ret = _ta11;
  seen = _ta12;
  acc = _ta13;
  goto _tco;
    _if24 = (const char*){0};
  } else {
  uint64_t _sa14 = (uint64_t)(rem);
  uint64_t _sb15 = (uint64_t)(1ULL);
  __auto_type _ta16 = ((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15));
  __auto_type _ta17 = ts;
  __auto_type _ta18 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta19 = end_pos;
  __auto_type _ta20 = fname;
  __auto_type _ta21 = fn_ret;
  __auto_type _ta22 = seen;
  __auto_type _ta23 = acc;
  rem = _ta16;
  ts = _ta17;
  pos = _ta18;
  end_pos = _ta19;
  fname = _ta20;
  fn_ret = _ta21;
  seen = _ta22;
  acc = _ta23;
  goto _tco;
    _if24 = (const char*){0};
  }
    _if25 = _if24;
  }
  return _if25;
}

static DirtMap* fn_u__collect_call_graph_loop(uint64_t rem, TokStream ts, uint64_t pos, DirtMap* fn_ret, DirtMap* cg) {
_tco:;
  DirtMap* _if30 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if30 = cg;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  DirtMap* _if29 = {0};
  if (dirt_str_eq(kw, "@")) {
  __auto_type p1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  uint64_t _if1 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 4ULL)) {
    _if1 = ((uint64_t)((uint64_t)(p1) + (uint64_t)(3ULL)));
  } else {
    _if1 = p1;
  }
  __auto_type p2 = _if1;
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = ts;
  __auto_type _ta6 = p2;
  __auto_type _ta7 = fn_ret;
  __auto_type _ta8 = cg;
  rem = _ta4;
  ts = _ta5;
  pos = _ta6;
  fn_ret = _ta7;
  cg = _ta8;
  goto _tco;
    _if29 = (DirtMap*){0};
  } else {
  DirtMap* _if28 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _if9 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
    _if9 = (fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<")).pos;
  } else {
    _if9 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_par = _if9;
  __auto_type pr = fn_u__parse_params(ts, p_par, fn_u__empty_u64_map());
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if11 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if11 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st10 = {0};
  _st10.pos = (tr).pos;
  _st10.stmts = "";
  _st10.expr = "";
  _st10.ty = "";
  _st10.counter = 0ULL;
  _st10.err = "";
    _if11 = _st10;
  }
  __auto_type nr = _if11;
  __auto_type b_start = ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL)));
  __auto_type b_end = fn_u__skip_braced(rem, ts, b_start, 1ULL);
  uint64_t _sa12 = (uint64_t)(b_end);
  uint64_t _sb13 = (uint64_t)(b_start);
  __auto_type callees = fn_u__collect_fn_callees(((uint64_t)((uint64_t)(((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13))) + (uint64_t)(1ULL))), ts, b_start, b_end, fname, fn_ret, fn_u__empty_u64_map(), "");
  uint64_t _sa14 = (uint64_t)(rem);
  uint64_t _sb15 = (uint64_t)(1ULL);
  __auto_type _ta16 = ((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15));
  __auto_type _ta17 = ts;
  __auto_type _ta18 = b_end;
  __auto_type _ta19 = fn_ret;
  __auto_type _ta20 = dirt_map_insert(cg, fname, (uint64_t)(uintptr_t)(callees));
  rem = _ta16;
  ts = _ta17;
  pos = _ta18;
  fn_ret = _ta19;
  cg = _ta20;
  goto _tco;
    _if28 = (DirtMap*){0};
  } else {
  uint64_t _sa21 = (uint64_t)(rem);
  uint64_t _sb22 = (uint64_t)(1ULL);
  __auto_type _ta23 = ((_sa21 < _sb22) ? (uint64_t)0 : (uint64_t)(_sa21 - _sb22));
  __auto_type _ta24 = ts;
  __auto_type _ta25 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta26 = fn_ret;
  __auto_type _ta27 = cg;
  rem = _ta23;
  ts = _ta24;
  pos = _ta25;
  fn_ret = _ta26;
  cg = _ta27;
  goto _tco;
    _if28 = (DirtMap*){0};
  }
    _if29 = _if28;
  }
    _if30 = _if29;
  }
  return _if30;
}

static bool fn_u__dfs_reaches_target(uint64_t fuel, const char* target, const char* csv, uint64_t idx, DirtMap* cg, DirtMap* vis) {
_tco:;
  bool _if23 = {0};
  if (((fuel == 0ULL) || (idx >= dirt_str_len(csv)))) {
    _if23 = false;
  } else {
  __auto_type end = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len(csv)) + (uint64_t)(1ULL))), csv, idx);
  __auto_type nb = dirt_str_slice(csv, idx, end);
  uint64_t _if1 = {0};
  if ((end < dirt_str_len(csv))) {
    _if1 = ((uint64_t)((uint64_t)(end) + (uint64_t)(1ULL)));
  } else {
    _if1 = dirt_str_len(csv);
  }
  __auto_type next_i = _if1;
  bool _if22 = {0};
  if (dirt_str_eq(nb, target)) {
    _if22 = true;
  } else {
  bool _if21 = {0};
  if (dirt_map_contains(vis, nb)) {
  uint64_t _sa2 = (uint64_t)(fuel);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = target;
  __auto_type _ta6 = csv;
  __auto_type _ta7 = next_i;
  __auto_type _ta8 = cg;
  __auto_type _ta9 = vis;
  fuel = _ta4;
  target = _ta5;
  csv = _ta6;
  idx = _ta7;
  cg = _ta8;
  vis = _ta9;
  goto _tco;
    _if21 = (bool){0};
  } else {
  __auto_type sub_csv = dirt_map_get_str(cg, nb);
  uint64_t _sa10 = (uint64_t)(fuel);
  uint64_t _sb11 = (uint64_t)(1ULL);
  bool _if20 = {0};
  if (fn_u__dfs_reaches_target(((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11)), target, sub_csv, 0ULL, cg, dirt_map_insert(vis, nb, (uint64_t)(uintptr_t)(1ULL)))) {
    _if20 = true;
  } else {
  uint64_t _sa12 = (uint64_t)(fuel);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type _ta14 = ((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13));
  __auto_type _ta15 = target;
  __auto_type _ta16 = csv;
  __auto_type _ta17 = next_i;
  __auto_type _ta18 = cg;
  __auto_type _ta19 = dirt_map_insert(vis, nb, (uint64_t)(uintptr_t)(1ULL));
  fuel = _ta14;
  target = _ta15;
  csv = _ta16;
  idx = _ta17;
  cg = _ta18;
  vis = _ta19;
  goto _tco;
    _if20 = (bool){0};
  }
    _if21 = _if20;
  }
    _if22 = _if21;
  }
    _if23 = _if22;
  }
  return _if23;
}

static const char* fn_u__check_mutual_rec_loop(uint64_t rem, TokStream ts, uint64_t pos, DirtMap* cg) {
_tco:;
  const char* _if15 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if15 = "";
  } else {
  const char* _if14 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, pos), "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type callees = dirt_map_get_str(cg, fname);
  const char* _if7 = {0};
  if (((!dirt_str_eq(callees, "")) && fn_u__dfs_reaches_target(256ULL, fname, callees, 0ULL, cg, fn_u__empty_u64_map()))) {
    _if7 = fn_u__fmt_diag("MutualRecursionForbidden", ts, pos, dirt_str_concat(dirt_str_concat("mutual recursion cycle involving '", fname), "'"), "combine into one structurally recursive function");
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta6 = cg;
  rem = _ta3;
  ts = _ta4;
  pos = _ta5;
  cg = _ta6;
  goto _tco;
    _if7 = (const char*){0};
  }
    _if14 = _if7;
  } else {
  uint64_t _sa8 = (uint64_t)(rem);
  uint64_t _sb9 = (uint64_t)(1ULL);
  __auto_type _ta10 = ((_sa8 < _sb9) ? (uint64_t)0 : (uint64_t)(_sa8 - _sb9));
  __auto_type _ta11 = ts;
  __auto_type _ta12 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta13 = cg;
  rem = _ta10;
  ts = _ta11;
  pos = _ta12;
  cg = _ta13;
  goto _tco;
    _if14 = (const char*){0};
  }
    _if15 = _if14;
  }
  return _if15;
}

static uint64_t fn_u__skip_to_top_brace(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t pdepth) {
_tco:;
  uint64_t _if27 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if27 = pos;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  uint64_t _if26 = {0};
  if (((pdepth == 0ULL) && (k == 6ULL))) {
    _if26 = pos;
  } else {
  uint64_t _if25 = {0};
  if ((k == 4ULL)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta6 = end_pos;
  __auto_type _ta7 = ((uint64_t)((uint64_t)(pdepth) + (uint64_t)(1ULL)));
  rem = _ta3;
  ts = _ta4;
  pos = _ta5;
  end_pos = _ta6;
  pdepth = _ta7;
  goto _tco;
    _if25 = (uint64_t){0};
  } else {
  uint64_t _if24 = {0};
  if ((k == 5ULL)) {
  uint64_t _sa8 = (uint64_t)(rem);
  uint64_t _sb9 = (uint64_t)(1ULL);
  uint64_t _sa14 = (uint64_t)(pdepth);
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
  pdepth = _ta16;
  goto _tco;
    _if24 = (uint64_t){0};
  } else {
  uint64_t _sa17 = (uint64_t)(rem);
  uint64_t _sb18 = (uint64_t)(1ULL);
  __auto_type _ta19 = ((_sa17 < _sb18) ? (uint64_t)0 : (uint64_t)(_sa17 - _sb18));
  __auto_type _ta20 = ts;
  __auto_type _ta21 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta22 = end_pos;
  __auto_type _ta23 = pdepth;
  rem = _ta19;
  ts = _ta20;
  pos = _ta21;
  end_pos = _ta22;
  pdepth = _ta23;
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

static uint64_t fn_u__skip_to_top_semi(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t bdepth) {
_tco:;
  uint64_t _if27 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if27 = pos;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  uint64_t _if26 = {0};
  if (((bdepth == 0ULL) && (k == 13ULL))) {
    _if26 = pos;
  } else {
  uint64_t _if25 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta6 = end_pos;
  __auto_type _ta7 = ((uint64_t)((uint64_t)(bdepth) + (uint64_t)(1ULL)));
  rem = _ta3;
  ts = _ta4;
  pos = _ta5;
  end_pos = _ta6;
  bdepth = _ta7;
  goto _tco;
    _if25 = (uint64_t){0};
  } else {
  uint64_t _if24 = {0};
  if ((k == 7ULL)) {
  uint64_t _sa8 = (uint64_t)(rem);
  uint64_t _sb9 = (uint64_t)(1ULL);
  uint64_t _sa14 = (uint64_t)(bdepth);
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
  bdepth = _ta16;
  goto _tco;
    _if24 = (uint64_t){0};
  } else {
  uint64_t _sa17 = (uint64_t)(rem);
  uint64_t _sb18 = (uint64_t)(1ULL);
  __auto_type _ta19 = ((_sa17 < _sb18) ? (uint64_t)0 : (uint64_t)(_sa17 - _sb18));
  __auto_type _ta20 = ts;
  __auto_type _ta21 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta22 = end_pos;
  __auto_type _ta23 = bdepth;
  rem = _ta19;
  ts = _ta20;
  pos = _ta21;
  end_pos = _ta22;
  bdepth = _ta23;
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

static uint64_t fn_u__skip_if_chain(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos) {
_tco:;
  uint64_t _if15 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if15 = pos;
  } else {
  uint64_t _sa1 = (uint64_t)(end_pos);
  uint64_t _sb2 = (uint64_t)(pos);
  __auto_type tb = fn_u__skip_to_top_brace(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, 0ULL);
  uint64_t _sa3 = (uint64_t)(end_pos);
  uint64_t _sb4 = (uint64_t)(tb);
  __auto_type t_end = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(tb) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _if14 = {0};
  if (((t_end < end_pos) && dirt_str_eq(dirt_array_get_str((ts).texts, t_end), "else"))) {
  __auto_type p_after_else = ((uint64_t)((uint64_t)(t_end) + (uint64_t)(1ULL)));
  uint64_t _if13 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_after_else), "if")) {
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type _ta7 = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  __auto_type _ta8 = ts;
  __auto_type _ta9 = p_after_else;
  __auto_type _ta10 = end_pos;
  rem = _ta7;
  ts = _ta8;
  pos = _ta9;
  end_pos = _ta10;
  goto _tco;
    _if13 = (uint64_t){0};
  } else {
  uint64_t _sa11 = (uint64_t)(end_pos);
  uint64_t _sb12 = (uint64_t)(p_after_else);
    _if13 = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(p_after_else) + (uint64_t)(1ULL))), 1ULL);
  }
    _if14 = _if13;
  } else {
    _if14 = t_end;
  }
    _if15 = _if14;
  }
  return _if15;
}

static bool fn_u__pat_binds_var(uint64_t rem, TokStream ts, uint64_t pos, uint64_t arrow_pos, const char* vname) {
_tco:;
  bool _if20 = {0};
  if (((rem == 0ULL) || (pos >= arrow_pos))) {
    _if20 = false;
  } else {
  bool _if19 = {0};
  if (((dirt_array_get_u64((ts).kinds, pos) == 1ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, pos), vname))) {
  uint64_t _if3 = {0};
  if ((pos > 0ULL)) {
  uint64_t _sa1 = (uint64_t)(pos);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = dirt_array_get_u64((ts).kinds, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
  } else {
    _if3 = 0ULL;
  }
  __auto_type prev_k = _if3;
  __auto_type next_k = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  bool _if11 = {0};
  if ((((prev_k != 12ULL) && (next_k != 12ULL)) && (next_k != 11ULL))) {
    _if11 = true;
  } else {
  uint64_t _sa4 = (uint64_t)(rem);
  uint64_t _sb5 = (uint64_t)(1ULL);
  __auto_type _ta6 = ((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5));
  __auto_type _ta7 = ts;
  __auto_type _ta8 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta9 = arrow_pos;
  __auto_type _ta10 = vname;
  rem = _ta6;
  ts = _ta7;
  pos = _ta8;
  arrow_pos = _ta9;
  vname = _ta10;
  goto _tco;
    _if11 = (bool){0};
  }
    _if19 = _if11;
  } else {
  uint64_t _sa12 = (uint64_t)(rem);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type _ta14 = ((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13));
  __auto_type _ta15 = ts;
  __auto_type _ta16 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta17 = arrow_pos;
  __auto_type _ta18 = vname;
  rem = _ta14;
  ts = _ta15;
  pos = _ta16;
  arrow_pos = _ta17;
  vname = _ta18;
  goto _tco;
    _if19 = (bool){0};
  }
    _if20 = _if19;
  }
  return _if20;
}

static uint64_t fn_u__find_arm_body_end(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, uint64_t depth) {
_tco:;
  uint64_t _if27 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if27 = pos;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  uint64_t _if26 = {0};
  if (((depth == 0ULL) && (k == 10ULL))) {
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

static uint64_t fn_u__count_uses_cf(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, uint64_t end_pos, const char* vname, uint64_t acc) {
_tco:;
  uint64_t _if159 = {0};
  if (((fuel == 0ULL) || (pos >= end_pos))) {
    _if159 = acc;
  } else {
  uint64_t _if158 = {0};
  if ((mode == 1ULL)) {
  uint64_t _sa1 = (uint64_t)(end_pos);
  uint64_t _sb2 = (uint64_t)(pos);
  __auto_type arrow = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), ts, pos, end_pos, 16ULL);
  uint64_t _if20 = {0};
  if (((arrow == 0ULL) || (arrow >= end_pos))) {
    _if20 = acc;
  } else {
  __auto_type b_start = ((uint64_t)((uint64_t)(arrow) + (uint64_t)(1ULL)));
  uint64_t _sa3 = (uint64_t)(end_pos);
  uint64_t _sb4 = (uint64_t)(b_start);
  __auto_type b_end = fn_u__find_arm_body_end(((uint64_t)((uint64_t)(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4))) + (uint64_t)(1ULL))), ts, b_start, end_pos, 0ULL);
  uint64_t _sa5 = (uint64_t)(arrow);
  uint64_t _sb6 = (uint64_t)(pos);
  uint64_t _if9 = {0};
  if (fn_u__pat_binds_var(((uint64_t)((uint64_t)(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6))) + (uint64_t)(1ULL))), ts, pos, arrow, vname)) {
    _if9 = 0ULL;
  } else {
  uint64_t _sa7 = (uint64_t)(fuel);
  uint64_t _sb8 = (uint64_t)(1ULL);
    _if9 = fn_u__count_uses_cf(((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8)), 0ULL, ts, b_start, b_end, vname, 0ULL);
  }
  __auto_type arm_u = _if9;
  uint64_t _if10 = {0};
  if (((b_end < end_pos) && (dirt_array_get_u64((ts).kinds, b_end) == 10ULL))) {
    _if10 = ((uint64_t)((uint64_t)(b_end) + (uint64_t)(1ULL)));
  } else {
    _if10 = b_end;
  }
  __auto_type next_p = _if10;
  uint64_t _sa11 = (uint64_t)(fuel);
  uint64_t _sb12 = (uint64_t)(1ULL);
  __auto_type _ta13 = ((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12));
  __auto_type _ta14 = 1ULL;
  __auto_type _ta15 = ts;
  __auto_type _ta16 = next_p;
  __auto_type _ta17 = end_pos;
  __auto_type _ta18 = vname;
  __auto_type _ta19 = fn_u__max_u64(acc, arm_u);
  fuel = _ta13;
  mode = _ta14;
  ts = _ta15;
  pos = _ta16;
  end_pos = _ta17;
  vname = _ta18;
  acc = _ta19;
  goto _tco;
    _if20 = (uint64_t){0};
  }
    _if158 = _if20;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  uint64_t _if157 = {0};
  if (dirt_str_eq(txt, "let")) {
  __auto_type is_s0 = ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))), "secret"));
  uint64_t _if21 = {0};
  if (is_s0) {
    _if21 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  } else {
    _if21 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_r = _if21;
  __auto_type is_reuse = (dirt_array_get_u64((ts).kinds, p_r) == 24ULL);
  uint64_t _if22 = {0};
  if (is_reuse) {
    _if22 = ((uint64_t)((uint64_t)(p_r) + (uint64_t)(1ULL)));
  } else {
    _if22 = p_r;
  }
  __auto_type p_s1 = _if22;
  __auto_type is_s1 = ((dirt_array_get_u64((ts).kinds, p_s1) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(1ULL)))), "secret"));
  uint64_t _if23 = {0};
  if (is_s1) {
    _if23 = ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(2ULL)));
  } else {
    _if23 = p_s1;
  }
  __auto_type p_n = _if23;
  __auto_type bname = dirt_array_get_str((ts).texts, p_n);
  __auto_type rhs_start = ((uint64_t)((uint64_t)(p_n) + (uint64_t)(2ULL)));
  uint64_t _sa24 = (uint64_t)(end_pos);
  uint64_t _sb25 = (uint64_t)(rhs_start);
  __auto_type semi_p = fn_u__skip_to_top_semi(((uint64_t)((uint64_t)(((_sa24 < _sb25) ? (uint64_t)0 : (uint64_t)(_sa24 - _sb25))) + (uint64_t)(1ULL))), ts, rhs_start, end_pos, 0ULL);
  uint64_t _sa26 = (uint64_t)(fuel);
  uint64_t _sb27 = (uint64_t)(1ULL);
  __auto_type rhs_u = fn_u__count_uses_cf(((_sa26 < _sb27) ? (uint64_t)0 : (uint64_t)(_sa26 - _sb27)), 0ULL, ts, rhs_start, semi_p, vname, 0ULL);
  uint64_t _if38 = {0};
  if (dirt_str_eq(bname, vname)) {
    _if38 = ((uint64_t)((uint64_t)(acc) + (uint64_t)(rhs_u)));
  } else {
  uint64_t _if28 = {0};
  if (((semi_p < end_pos) && (dirt_array_get_u64((ts).kinds, semi_p) == 13ULL))) {
    _if28 = ((uint64_t)((uint64_t)(semi_p) + (uint64_t)(1ULL)));
  } else {
    _if28 = semi_p;
  }
  __auto_type next_p = _if28;
  uint64_t _sa29 = (uint64_t)(fuel);
  uint64_t _sb30 = (uint64_t)(1ULL);
  __auto_type _ta31 = ((_sa29 < _sb30) ? (uint64_t)0 : (uint64_t)(_sa29 - _sb30));
  __auto_type _ta32 = 0ULL;
  __auto_type _ta33 = ts;
  __auto_type _ta34 = next_p;
  __auto_type _ta35 = end_pos;
  __auto_type _ta36 = vname;
  __auto_type _ta37 = ((uint64_t)((uint64_t)(acc) + (uint64_t)(rhs_u)));
  fuel = _ta31;
  mode = _ta32;
  ts = _ta33;
  pos = _ta34;
  end_pos = _ta35;
  vname = _ta36;
  acc = _ta37;
  goto _tco;
    _if38 = (uint64_t){0};
  }
    _if157 = _if38;
  } else {
  uint64_t _if156 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa39 = (uint64_t)(end_pos);
  uint64_t _sb40 = (uint64_t)(pos);
  __auto_type tb = fn_u__skip_to_top_brace(((uint64_t)((uint64_t)(((_sa39 < _sb40) ? (uint64_t)0 : (uint64_t)(_sa39 - _sb40))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, 0ULL);
  uint64_t _sa41 = (uint64_t)(fuel);
  uint64_t _sb42 = (uint64_t)(1ULL);
  __auto_type c_u = fn_u__count_uses_cf(((_sa41 < _sb42) ? (uint64_t)0 : (uint64_t)(_sa41 - _sb42)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), tb, vname, 0ULL);
  uint64_t _sa43 = (uint64_t)(end_pos);
  uint64_t _sb44 = (uint64_t)(tb);
  __auto_type t_end = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa43 < _sb44) ? (uint64_t)0 : (uint64_t)(_sa43 - _sb44))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(tb) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa45 = (uint64_t)(fuel);
  uint64_t _sb46 = (uint64_t)(1ULL);
  uint64_t _sa47 = (uint64_t)(t_end);
  uint64_t _sb48 = (uint64_t)(1ULL);
  __auto_type t_u = fn_u__count_uses_cf(((_sa45 < _sb46) ? (uint64_t)0 : (uint64_t)(_sa45 - _sb46)), 0ULL, ts, ((uint64_t)((uint64_t)(tb) + (uint64_t)(1ULL))), ((_sa47 < _sb48) ? (uint64_t)0 : (uint64_t)(_sa47 - _sb48)), vname, 0ULL);
  uint64_t _if87 = {0};
  if (((t_end < end_pos) && dirt_str_eq(dirt_array_get_str((ts).texts, t_end), "else"))) {
  __auto_type p_ae = ((uint64_t)((uint64_t)(t_end) + (uint64_t)(1ULL)));
  uint64_t _if77 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_ae), "if")) {
  uint64_t _sa49 = (uint64_t)(end_pos);
  uint64_t _sb50 = (uint64_t)(p_ae);
  __auto_type e_end = fn_u__skip_if_chain(((uint64_t)((uint64_t)(((_sa49 < _sb50) ? (uint64_t)0 : (uint64_t)(_sa49 - _sb50))) + (uint64_t)(1ULL))), ts, p_ae, end_pos);
  uint64_t _sa51 = (uint64_t)(fuel);
  uint64_t _sb52 = (uint64_t)(1ULL);
  __auto_type e_u = fn_u__count_uses_cf(((_sa51 < _sb52) ? (uint64_t)0 : (uint64_t)(_sa51 - _sb52)), 0ULL, ts, p_ae, e_end, vname, 0ULL);
  uint64_t _sa53 = (uint64_t)(fuel);
  uint64_t _sb54 = (uint64_t)(1ULL);
  __auto_type _ta55 = ((_sa53 < _sb54) ? (uint64_t)0 : (uint64_t)(_sa53 - _sb54));
  __auto_type _ta56 = 0ULL;
  __auto_type _ta57 = ts;
  __auto_type _ta58 = e_end;
  __auto_type _ta59 = end_pos;
  __auto_type _ta60 = vname;
  __auto_type _ta61 = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(acc) + (uint64_t)(c_u)))) + (uint64_t)(fn_u__max_u64(t_u, e_u))));
  fuel = _ta55;
  mode = _ta56;
  ts = _ta57;
  pos = _ta58;
  end_pos = _ta59;
  vname = _ta60;
  acc = _ta61;
  goto _tco;
    _if77 = (uint64_t){0};
  } else {
  uint64_t _sa62 = (uint64_t)(end_pos);
  uint64_t _sb63 = (uint64_t)(p_ae);
  __auto_type e_end = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa62 < _sb63) ? (uint64_t)0 : (uint64_t)(_sa62 - _sb63))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(p_ae) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa64 = (uint64_t)(fuel);
  uint64_t _sb65 = (uint64_t)(1ULL);
  uint64_t _sa66 = (uint64_t)(e_end);
  uint64_t _sb67 = (uint64_t)(1ULL);
  __auto_type e_u = fn_u__count_uses_cf(((_sa64 < _sb65) ? (uint64_t)0 : (uint64_t)(_sa64 - _sb65)), 0ULL, ts, ((uint64_t)((uint64_t)(p_ae) + (uint64_t)(1ULL))), ((_sa66 < _sb67) ? (uint64_t)0 : (uint64_t)(_sa66 - _sb67)), vname, 0ULL);
  uint64_t _sa68 = (uint64_t)(fuel);
  uint64_t _sb69 = (uint64_t)(1ULL);
  __auto_type _ta70 = ((_sa68 < _sb69) ? (uint64_t)0 : (uint64_t)(_sa68 - _sb69));
  __auto_type _ta71 = 0ULL;
  __auto_type _ta72 = ts;
  __auto_type _ta73 = e_end;
  __auto_type _ta74 = end_pos;
  __auto_type _ta75 = vname;
  __auto_type _ta76 = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(acc) + (uint64_t)(c_u)))) + (uint64_t)(fn_u__max_u64(t_u, e_u))));
  fuel = _ta70;
  mode = _ta71;
  ts = _ta72;
  pos = _ta73;
  end_pos = _ta74;
  vname = _ta75;
  acc = _ta76;
  goto _tco;
    _if77 = (uint64_t){0};
  }
    _if87 = _if77;
  } else {
  uint64_t _sa78 = (uint64_t)(fuel);
  uint64_t _sb79 = (uint64_t)(1ULL);
  __auto_type _ta80 = ((_sa78 < _sb79) ? (uint64_t)0 : (uint64_t)(_sa78 - _sb79));
  __auto_type _ta81 = 0ULL;
  __auto_type _ta82 = ts;
  __auto_type _ta83 = t_end;
  __auto_type _ta84 = end_pos;
  __auto_type _ta85 = vname;
  __auto_type _ta86 = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(acc) + (uint64_t)(c_u)))) + (uint64_t)(t_u)));
  fuel = _ta80;
  mode = _ta81;
  ts = _ta82;
  pos = _ta83;
  end_pos = _ta84;
  vname = _ta85;
  acc = _ta86;
  goto _tco;
    _if87 = (uint64_t){0};
  }
    _if156 = _if87;
  } else {
  uint64_t _if155 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa88 = (uint64_t)(end_pos);
  uint64_t _sb89 = (uint64_t)(pos);
  __auto_type mb = fn_u__skip_to_top_brace(((uint64_t)((uint64_t)(((_sa88 < _sb89) ? (uint64_t)0 : (uint64_t)(_sa88 - _sb89))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, 0ULL);
  uint64_t _sa90 = (uint64_t)(fuel);
  uint64_t _sb91 = (uint64_t)(1ULL);
  __auto_type s_u = fn_u__count_uses_cf(((_sa90 < _sb91) ? (uint64_t)0 : (uint64_t)(_sa90 - _sb91)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), mb, vname, 0ULL);
  uint64_t _sa92 = (uint64_t)(end_pos);
  uint64_t _sb93 = (uint64_t)(mb);
  __auto_type m_end = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa92 < _sb93) ? (uint64_t)0 : (uint64_t)(_sa92 - _sb93))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(mb) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa94 = (uint64_t)(fuel);
  uint64_t _sb95 = (uint64_t)(1ULL);
  uint64_t _sa96 = (uint64_t)(m_end);
  uint64_t _sb97 = (uint64_t)(1ULL);
  __auto_type arms_u = fn_u__count_uses_cf(((_sa94 < _sb95) ? (uint64_t)0 : (uint64_t)(_sa94 - _sb95)), 1ULL, ts, ((uint64_t)((uint64_t)(mb) + (uint64_t)(1ULL))), ((_sa96 < _sb97) ? (uint64_t)0 : (uint64_t)(_sa96 - _sb97)), vname, 0ULL);
  uint64_t _sa98 = (uint64_t)(fuel);
  uint64_t _sb99 = (uint64_t)(1ULL);
  __auto_type _ta100 = ((_sa98 < _sb99) ? (uint64_t)0 : (uint64_t)(_sa98 - _sb99));
  __auto_type _ta101 = 0ULL;
  __auto_type _ta102 = ts;
  __auto_type _ta103 = m_end;
  __auto_type _ta104 = end_pos;
  __auto_type _ta105 = vname;
  __auto_type _ta106 = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(acc) + (uint64_t)(s_u)))) + (uint64_t)(arms_u)));
  fuel = _ta100;
  mode = _ta101;
  ts = _ta102;
  pos = _ta103;
  end_pos = _ta104;
  vname = _ta105;
  acc = _ta106;
  goto _tco;
    _if155 = (uint64_t){0};
  } else {
  uint64_t _if154 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa107 = (uint64_t)(end_pos);
  uint64_t _sb108 = (uint64_t)(pos);
  __auto_type b_end = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa107 < _sb108) ? (uint64_t)0 : (uint64_t)(_sa107 - _sb108))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa109 = (uint64_t)(fuel);
  uint64_t _sb110 = (uint64_t)(1ULL);
  uint64_t _sa111 = (uint64_t)(b_end);
  uint64_t _sb112 = (uint64_t)(1ULL);
  __auto_type b_u = fn_u__count_uses_cf(((_sa109 < _sb110) ? (uint64_t)0 : (uint64_t)(_sa109 - _sb110)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), ((_sa111 < _sb112) ? (uint64_t)0 : (uint64_t)(_sa111 - _sb112)), vname, 0ULL);
  uint64_t _sa113 = (uint64_t)(fuel);
  uint64_t _sb114 = (uint64_t)(1ULL);
  __auto_type _ta115 = ((_sa113 < _sb114) ? (uint64_t)0 : (uint64_t)(_sa113 - _sb114));
  __auto_type _ta116 = 0ULL;
  __auto_type _ta117 = ts;
  __auto_type _ta118 = b_end;
  __auto_type _ta119 = end_pos;
  __auto_type _ta120 = vname;
  __auto_type _ta121 = ((uint64_t)((uint64_t)(acc) + (uint64_t)(b_u)));
  fuel = _ta115;
  mode = _ta116;
  ts = _ta117;
  pos = _ta118;
  end_pos = _ta119;
  vname = _ta120;
  acc = _ta121;
  goto _tco;
    _if154 = (uint64_t){0};
  } else {
  uint64_t _if153 = {0};
  if (((k == 1ULL) && dirt_str_eq(txt, vname))) {
  uint64_t _if124 = {0};
  if ((pos > 0ULL)) {
  uint64_t _sa122 = (uint64_t)(pos);
  uint64_t _sb123 = (uint64_t)(1ULL);
    _if124 = dirt_array_get_u64((ts).kinds, ((_sa122 < _sb123) ? (uint64_t)0 : (uint64_t)(_sa122 - _sb123)));
  } else {
    _if124 = 0ULL;
  }
  __auto_type prev_k = _if124;
  __auto_type next_k = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  uint64_t _if143 = {0};
  if (((prev_k == 14ULL) || (next_k == 11ULL))) {
  uint64_t _sa125 = (uint64_t)(fuel);
  uint64_t _sb126 = (uint64_t)(1ULL);
  __auto_type _ta127 = ((_sa125 < _sb126) ? (uint64_t)0 : (uint64_t)(_sa125 - _sb126));
  __auto_type _ta128 = 0ULL;
  __auto_type _ta129 = ts;
  __auto_type _ta130 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta131 = end_pos;
  __auto_type _ta132 = vname;
  __auto_type _ta133 = acc;
  fuel = _ta127;
  mode = _ta128;
  ts = _ta129;
  pos = _ta130;
  end_pos = _ta131;
  vname = _ta132;
  acc = _ta133;
  goto _tco;
    _if143 = (uint64_t){0};
  } else {
  uint64_t _sa134 = (uint64_t)(fuel);
  uint64_t _sb135 = (uint64_t)(1ULL);
  __auto_type _ta136 = ((_sa134 < _sb135) ? (uint64_t)0 : (uint64_t)(_sa134 - _sb135));
  __auto_type _ta137 = 0ULL;
  __auto_type _ta138 = ts;
  __auto_type _ta139 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta140 = end_pos;
  __auto_type _ta141 = vname;
  __auto_type _ta142 = ((uint64_t)((uint64_t)(acc) + (uint64_t)(1ULL)));
  fuel = _ta136;
  mode = _ta137;
  ts = _ta138;
  pos = _ta139;
  end_pos = _ta140;
  vname = _ta141;
  acc = _ta142;
  goto _tco;
    _if143 = (uint64_t){0};
  }
    _if153 = _if143;
  } else {
  uint64_t _sa144 = (uint64_t)(fuel);
  uint64_t _sb145 = (uint64_t)(1ULL);
  __auto_type _ta146 = ((_sa144 < _sb145) ? (uint64_t)0 : (uint64_t)(_sa144 - _sb145));
  __auto_type _ta147 = 0ULL;
  __auto_type _ta148 = ts;
  __auto_type _ta149 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta150 = end_pos;
  __auto_type _ta151 = vname;
  __auto_type _ta152 = acc;
  fuel = _ta146;
  mode = _ta147;
  ts = _ta148;
  pos = _ta149;
  end_pos = _ta150;
  vname = _ta151;
  acc = _ta152;
  goto _tco;
    _if153 = (uint64_t){0};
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
  return _if159;
}

static const char* fn_u__validate_manual_proof(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* lname, SymTables syms, bool has_witness) {
_tco:;
  const char* _if14 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
  const char* _if1 = {0};
  if (has_witness) {
    _if1 = "";
  } else {
    _if1 = dirt_str_concat(dirt_str_concat("InvalidProof: proof for '", lname), "' must contain {==}, rewrite, or match induction");
  }
    _if14 = _if1;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  const char* _if13 = {0};
  if ((k == 28ULL)) {
    _if13 = fn_u__fmt_diag("InvalidProof", ts, pos, "typed hole forbidden inside proof", "complete the proof term");
  } else {
  const char* _if12 = {0};
  if ((dirt_str_eq(txt, "provide") && (dirt_map_get_u64((syms).layer_extern, dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))))) == 1ULL))) {
    _if12 = fn_u__fmt_diag("InvalidProof", ts, pos, "extern layer forbidden inside proof", "use a pure layer");
  } else {
  const char* _if11 = {0};
  if (((k == 1ULL) && dirt_str_eq(txt, lname))) {
    _if11 = fn_u__fmt_diag("CircularProof", ts, pos, dirt_str_concat(dirt_str_concat("proof for '", lname), "' cannot invoke its own law"), "use structural induction or an earlier lemma");
  } else {
  __auto_type nw = (((has_witness || ((((k == 6ULL) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 18ULL)) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 7ULL)))) || dirt_str_eq(txt, "rewrite")) || dirt_str_eq(txt, "match"));
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = ts;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta7 = end_pos;
  __auto_type _ta8 = lname;
  __auto_type _ta9 = syms;
  __auto_type _ta10 = nw;
  rem = _ta4;
  ts = _ta5;
  pos = _ta6;
  end_pos = _ta7;
  lname = _ta8;
  syms = _ta9;
  has_witness = _ta10;
  goto _tco;
    _if11 = (const char*){0};
  }
    _if12 = _if11;
  }
    _if13 = _if12;
  }
    _if14 = _if13;
  }
  return _if14;
}

static uint64_t fn_u__count_var_uses(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos, const char* vname, uint64_t count, uint64_t depth) {
  return ((uint64_t)((uint64_t)(count) + (uint64_t)(fn_u__count_uses_cf(((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(rem) * (uint64_t)(4ULL)))) + (uint64_t)(16ULL))), 0ULL, ts, pos, end_pos, vname, 0ULL))));
}

static ExprRes fn_u__emit_smt_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* aux_s) {
_tco:;
  ExprRes _if403 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "";
  _st1.ty = "";
  _st1.counter = counter;
  _st1.err = "SkipSmt";
    _if403 = _st1;
  } else {
  ExprRes _if402 = {0};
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
  __auto_type nvt = dirt_map_insert(vtypes, vname, (uint64_t)(uintptr_t)(fn_u__resolve_concrete_ty((vr).ty)));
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
    _if402 = _if23;
  } else {
  ExprRes _if401 = {0};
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
    _if401 = _if38;
  } else {
  ExprRes _if400 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if64 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa39 = (uint64_t)(fuel);
  uint64_t _sb40 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_smt_expr(((_sa39 < _sb40) ? (uint64_t)0 : (uint64_t)(_sa39 - _sb40)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if62 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if62 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa41 = (uint64_t)(fuel);
  uint64_t _sb42 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_smt_expr(((_sa41 < _sb42) ? (uint64_t)0 : (uint64_t)(_sa41 - _sb42)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if61 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if61 = rr2;
  } else {
  ExprRes _if60 = {0};
  if (((((k == 18ULL) || (k == 19ULL))) && ((dirt_str_eq(lhs_ty, "F64") || dirt_str_eq((rr2).ty, "F64"))))) {
  ExprRes _st43 = {0};
  _st43.pos = pos;
  _st43.stmts = "";
  _st43.expr = "";
  _st43.ty = "";
  _st43.counter = (rr2).counter;
  _st43.err = fn_u__fmt_diag("FloatEqInLaw", ts, pos, "F64 excluded from propositional == in laws", "use F64.eq_bits");
    _if60 = _st43;
  } else {
  ExprRes _if59 = {0};
  if ((fn_u__check_binop_ok(k, lhs_ty, (rr2).ty) == false)) {
  const char* _if44 = {0};
  if ((k == 24ULL)) {
    _if44 = "bare '+' is only for Nat; use wrap_add, sat_add, or checked_add";
  } else {
    _if44 = "use explicit conversion (.to_u8/.to_u32/.to_u64/.to_i64)";
  }
  __auto_type hint = _if44;
  ExprRes _st45 = {0};
  _st45.pos = pos;
  _st45.stmts = "";
  _st45.expr = "";
  _st45.ty = "";
  _st45.counter = (rr2).counter;
  _st45.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("incompatible binary operand types '", lhs_ty), "' and '"), (rr2).ty), "'"), hint);
    _if59 = _st45;
  } else {
  __auto_type comb = fn_u__emit_binop_smt(k, lhs_expr, (rr2).expr);
  const char* _if46 = {0};
  if ((k == 24ULL)) {
    _if46 = "Nat";
  } else {
    _if46 = "Bool";
  }
  __auto_type rty = _if46;
  uint64_t _sa47 = (uint64_t)(fuel);
  uint64_t _sb48 = (uint64_t)(1ULL);
  __auto_type _ta49 = ((_sa47 < _sb48) ? (uint64_t)0 : (uint64_t)(_sa47 - _sb48));
  __auto_type _ta50 = 10ULL;
  __auto_type _ta51 = ts;
  __auto_type _ta52 = (rr2).pos;
  __auto_type _ta53 = syms;
  __auto_type _ta54 = vtypes;
  __auto_type _ta55 = (rr2).counter;
  __auto_type _ta56 = comb;
  __auto_type _ta57 = rty;
  __auto_type _ta58 = aux_s;
  fuel = _ta49;
  mode = _ta50;
  ts = _ta51;
  pos = _ta52;
  syms = _ta53;
  vtypes = _ta54;
  counter = _ta55;
  lhs_expr = _ta56;
  lhs_ty = _ta57;
  aux_s = _ta58;
  goto _tco;
    _if59 = (ExprRes){0};
  }
    _if60 = _if59;
  }
    _if61 = _if60;
  }
    _if62 = _if61;
  }
    _if64 = _if62;
  } else {
  ExprRes _st63 = {0};
  _st63.pos = pos;
  _st63.stmts = "";
  _st63.expr = lhs_expr;
  _st63.ty = lhs_ty;
  _st63.counter = counter;
  _st63.err = "";
    _if64 = _st63;
  }
    _if400 = _if64;
  } else {
  ExprRes _if399 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa65 = (uint64_t)(fuel);
  uint64_t _sb66 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_smt_expr(((_sa65 < _sb66) ? (uint64_t)0 : (uint64_t)(_sa65 - _sb66)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if79 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if79 = pr;
  } else {
  uint64_t _sa67 = (uint64_t)(fuel);
  uint64_t _sb68 = (uint64_t)(1ULL);
  __auto_type _ta69 = ((_sa67 < _sb68) ? (uint64_t)0 : (uint64_t)(_sa67 - _sb68));
  __auto_type _ta70 = 11ULL;
  __auto_type _ta71 = ts;
  __auto_type _ta72 = (pr).pos;
  __auto_type _ta73 = syms;
  __auto_type _ta74 = vtypes;
  __auto_type _ta75 = (pr).counter;
  __auto_type _ta76 = (pr).expr;
  __auto_type _ta77 = (pr).ty;
  __auto_type _ta78 = "";
  fuel = _ta69;
  mode = _ta70;
  ts = _ta71;
  pos = _ta72;
  syms = _ta73;
  vtypes = _ta74;
  counter = _ta75;
  lhs_expr = _ta76;
  lhs_ty = _ta77;
  aux_s = _ta78;
  goto _tco;
    _if79 = (ExprRes){0};
  }
    _if399 = _if79;
  } else {
  ExprRes _if398 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if251 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if249 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  ExprRes _if247 = {0};
  if ((((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL)))) == 5ULL) && dirt_str_eq(mname, "value")) && dirt_map_contains((syms).struct_fields, dirt_str_concat("$ref_base:", lhs_ty)))) {
  __auto_type bty = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$ref_base:", lhs_ty));
  uint64_t _sa80 = (uint64_t)(fuel);
  uint64_t _sb81 = (uint64_t)(1ULL);
  __auto_type _ta82 = ((_sa80 < _sb81) ? (uint64_t)0 : (uint64_t)(_sa80 - _sb81));
  __auto_type _ta83 = 11ULL;
  __auto_type _ta84 = ts;
  __auto_type _ta85 = ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(2ULL)));
  __auto_type _ta86 = syms;
  __auto_type _ta87 = vtypes;
  __auto_type _ta88 = counter;
  __auto_type _ta89 = lhs_expr;
  __auto_type _ta90 = bty;
  __auto_type _ta91 = "";
  fuel = _ta82;
  mode = _ta83;
  ts = _ta84;
  pos = _ta85;
  syms = _ta86;
  vtypes = _ta87;
  counter = _ta88;
  lhs_expr = _ta89;
  lhs_ty = _ta90;
  aux_s = _ta91;
  goto _tco;
    _if247 = (ExprRes){0};
  } else {
  ExprRes _if246 = {0};
  if ((((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL)))) == 5ULL) && fn_u__is_int_type(lhs_ty)) && (((((dirt_str_eq(mname, "to_u8") || dirt_str_eq(mname, "to_u32")) || dirt_str_eq(mname, "to_u64")) || dirt_str_eq(mname, "to_i64")) || dirt_str_eq(mname, "to_nat"))))) {
  __auto_type p_next = ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(2ULL)));
  ExprRes _if155 = {0};
  if (dirt_str_eq(mname, "to_u8")) {
  uint64_t _sa92 = (uint64_t)(fuel);
  uint64_t _sb93 = (uint64_t)(1ULL);
  __auto_type _ta94 = ((_sa92 < _sb93) ? (uint64_t)0 : (uint64_t)(_sa92 - _sb93));
  __auto_type _ta95 = 11ULL;
  __auto_type _ta96 = ts;
  __auto_type _ta97 = p_next;
  __auto_type _ta98 = syms;
  __auto_type _ta99 = vtypes;
  __auto_type _ta100 = counter;
  __auto_type _ta101 = dirt_str_concat(dirt_str_concat("(mod ", lhs_expr), " 256)");
  __auto_type _ta102 = "U8";
  __auto_type _ta103 = "";
  fuel = _ta94;
  mode = _ta95;
  ts = _ta96;
  pos = _ta97;
  syms = _ta98;
  vtypes = _ta99;
  counter = _ta100;
  lhs_expr = _ta101;
  lhs_ty = _ta102;
  aux_s = _ta103;
  goto _tco;
    _if155 = (ExprRes){0};
  } else {
  ExprRes _if154 = {0};
  if (dirt_str_eq(mname, "to_u32")) {
  uint64_t _sa104 = (uint64_t)(fuel);
  uint64_t _sb105 = (uint64_t)(1ULL);
  __auto_type _ta106 = ((_sa104 < _sb105) ? (uint64_t)0 : (uint64_t)(_sa104 - _sb105));
  __auto_type _ta107 = 11ULL;
  __auto_type _ta108 = ts;
  __auto_type _ta109 = p_next;
  __auto_type _ta110 = syms;
  __auto_type _ta111 = vtypes;
  __auto_type _ta112 = counter;
  __auto_type _ta113 = dirt_str_concat(dirt_str_concat("(mod ", lhs_expr), " 4294967296)");
  __auto_type _ta114 = "U32";
  __auto_type _ta115 = "";
  fuel = _ta106;
  mode = _ta107;
  ts = _ta108;
  pos = _ta109;
  syms = _ta110;
  vtypes = _ta111;
  counter = _ta112;
  lhs_expr = _ta113;
  lhs_ty = _ta114;
  aux_s = _ta115;
  goto _tco;
    _if154 = (ExprRes){0};
  } else {
  ExprRes _if153 = {0};
  if (dirt_str_eq(mname, "to_u64")) {
  uint64_t _sa116 = (uint64_t)(fuel);
  uint64_t _sb117 = (uint64_t)(1ULL);
  __auto_type _ta118 = ((_sa116 < _sb117) ? (uint64_t)0 : (uint64_t)(_sa116 - _sb117));
  __auto_type _ta119 = 11ULL;
  __auto_type _ta120 = ts;
  __auto_type _ta121 = p_next;
  __auto_type _ta122 = syms;
  __auto_type _ta123 = vtypes;
  __auto_type _ta124 = counter;
  __auto_type _ta125 = dirt_str_concat(dirt_str_concat("(mod ", lhs_expr), " 18446744073709551616)");
  __auto_type _ta126 = "U64";
  __auto_type _ta127 = "";
  fuel = _ta118;
  mode = _ta119;
  ts = _ta120;
  pos = _ta121;
  syms = _ta122;
  vtypes = _ta123;
  counter = _ta124;
  lhs_expr = _ta125;
  lhs_ty = _ta126;
  aux_s = _ta127;
  goto _tco;
    _if153 = (ExprRes){0};
  } else {
  ExprRes _if152 = {0};
  if (dirt_str_eq(mname, "to_i64")) {
  __auto_type e = dirt_str_concat(dirt_str_concat("(let ((_sm (mod ", lhs_expr), " 18446744073709551616))) (ite (>= _sm 9223372036854775808) (- _sm 18446744073709551616) _sm))");
  uint64_t _sa128 = (uint64_t)(fuel);
  uint64_t _sb129 = (uint64_t)(1ULL);
  __auto_type _ta130 = ((_sa128 < _sb129) ? (uint64_t)0 : (uint64_t)(_sa128 - _sb129));
  __auto_type _ta131 = 11ULL;
  __auto_type _ta132 = ts;
  __auto_type _ta133 = p_next;
  __auto_type _ta134 = syms;
  __auto_type _ta135 = vtypes;
  __auto_type _ta136 = counter;
  __auto_type _ta137 = e;
  __auto_type _ta138 = "I64";
  __auto_type _ta139 = "";
  fuel = _ta130;
  mode = _ta131;
  ts = _ta132;
  pos = _ta133;
  syms = _ta134;
  vtypes = _ta135;
  counter = _ta136;
  lhs_expr = _ta137;
  lhs_ty = _ta138;
  aux_s = _ta139;
  goto _tco;
    _if152 = (ExprRes){0};
  } else {
  uint64_t _sa140 = (uint64_t)(fuel);
  uint64_t _sb141 = (uint64_t)(1ULL);
  __auto_type _ta142 = ((_sa140 < _sb141) ? (uint64_t)0 : (uint64_t)(_sa140 - _sb141));
  __auto_type _ta143 = 11ULL;
  __auto_type _ta144 = ts;
  __auto_type _ta145 = p_next;
  __auto_type _ta146 = syms;
  __auto_type _ta147 = vtypes;
  __auto_type _ta148 = counter;
  __auto_type _ta149 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (< ", lhs_expr), " 0) 0 "), lhs_expr), ")");
  __auto_type _ta150 = "Nat";
  __auto_type _ta151 = "";
  fuel = _ta142;
  mode = _ta143;
  ts = _ta144;
  pos = _ta145;
  syms = _ta146;
  vtypes = _ta147;
  counter = _ta148;
  lhs_expr = _ta149;
  lhs_ty = _ta150;
  aux_s = _ta151;
  goto _tco;
    _if152 = (ExprRes){0};
  }
    _if153 = _if152;
  }
    _if154 = _if153;
  }
    _if155 = _if154;
  }
    _if246 = _if155;
  } else {
  uint64_t _sa156 = (uint64_t)(fuel);
  uint64_t _sb157 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa156 < _sb157) ? (uint64_t)0 : (uint64_t)(_sa156 - _sb157)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if245 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if245 = ar;
  } else {
  ExprRes _if244 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) != 5ULL)) {
  ExprRes _st158 = {0};
  _st158.pos = (ar).pos;
  _st158.stmts = "";
  _st158.expr = "";
  _st158.ty = "";
  _st158.counter = (ar).counter;
  _st158.err = "SkipSmt";
    _if244 = _st158;
  } else {
  ExprRes _if243 = {0};
  if ((fn_u__types_compat(lhs_ty, (ar).ty) == false)) {
  ExprRes _st159 = {0};
  _st159.pos = pos;
  _st159.stmts = "";
  _st159.expr = "";
  _st159.ty = "";
  _st159.counter = (ar).counter;
  _st159.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("method '", mname), "' operand type '"), (ar).ty), "' does not match receiver '"), lhs_ty), "'"), "");
    _if243 = _st159;
  } else {
  __auto_type r_ty = fn_u__resolve_concrete_ty(lhs_ty);
  const char* _if161 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if161 = "256";
  } else {
  const char* _if160 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if160 = "4294967296";
  } else {
    _if160 = "18446744073709551616";
  }
    _if161 = _if160;
  }
  __auto_type modulus = _if161;
  const char* _if163 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if163 = "255";
  } else {
  const char* _if162 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if162 = "4294967295";
  } else {
    _if162 = "18446744073709551615";
  }
    _if163 = _if162;
  }
  __auto_type maxv = _if163;
  ExprRes _if242 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ ", lhs_expr), " "), (ar).expr), ") "), modulus), ")");
  uint64_t _sa164 = (uint64_t)(fuel);
  uint64_t _sb165 = (uint64_t)(1ULL);
  __auto_type _ta166 = ((_sa164 < _sb165) ? (uint64_t)0 : (uint64_t)(_sa164 - _sb165));
  __auto_type _ta167 = 11ULL;
  __auto_type _ta168 = ts;
  __auto_type _ta169 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta170 = syms;
  __auto_type _ta171 = vtypes;
  __auto_type _ta172 = (ar).counter;
  __auto_type _ta173 = e;
  __auto_type _ta174 = r_ty;
  __auto_type _ta175 = "";
  fuel = _ta166;
  mode = _ta167;
  ts = _ta168;
  pos = _ta169;
  syms = _ta170;
  vtypes = _ta171;
  counter = _ta172;
  lhs_expr = _ta173;
  lhs_ty = _ta174;
  aux_s = _ta175;
  goto _tco;
    _if242 = (ExprRes){0};
  } else {
  ExprRes _if241 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ (- ", lhs_expr), " "), (ar).expr), ") "), modulus), ") "), modulus), ")");
  uint64_t _sa176 = (uint64_t)(fuel);
  uint64_t _sb177 = (uint64_t)(1ULL);
  __auto_type _ta178 = ((_sa176 < _sb177) ? (uint64_t)0 : (uint64_t)(_sa176 - _sb177));
  __auto_type _ta179 = 11ULL;
  __auto_type _ta180 = ts;
  __auto_type _ta181 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta182 = syms;
  __auto_type _ta183 = vtypes;
  __auto_type _ta184 = (ar).counter;
  __auto_type _ta185 = e;
  __auto_type _ta186 = r_ty;
  __auto_type _ta187 = "";
  fuel = _ta178;
  mode = _ta179;
  ts = _ta180;
  pos = _ta181;
  syms = _ta182;
  vtypes = _ta183;
  counter = _ta184;
  lhs_expr = _ta185;
  lhs_ty = _ta186;
  aux_s = _ta187;
  goto _tco;
    _if241 = (ExprRes){0};
  } else {
  ExprRes _if240 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (> (+ ", lhs_expr), " "), (ar).expr), ") "), maxv), ") "), maxv), " (+ "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa188 = (uint64_t)(fuel);
  uint64_t _sb189 = (uint64_t)(1ULL);
  __auto_type _ta190 = ((_sa188 < _sb189) ? (uint64_t)0 : (uint64_t)(_sa188 - _sb189));
  __auto_type _ta191 = 11ULL;
  __auto_type _ta192 = ts;
  __auto_type _ta193 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta194 = syms;
  __auto_type _ta195 = vtypes;
  __auto_type _ta196 = (ar).counter;
  __auto_type _ta197 = e;
  __auto_type _ta198 = r_ty;
  __auto_type _ta199 = "";
  fuel = _ta190;
  mode = _ta191;
  ts = _ta192;
  pos = _ta193;
  syms = _ta194;
  vtypes = _ta195;
  counter = _ta196;
  lhs_expr = _ta197;
  lhs_ty = _ta198;
  aux_s = _ta199;
  goto _tco;
    _if240 = (ExprRes){0};
  } else {
  ExprRes _if239 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (< (- ", lhs_expr), " "), (ar).expr), ") 0) 0 (- "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa200 = (uint64_t)(fuel);
  uint64_t _sb201 = (uint64_t)(1ULL);
  __auto_type _ta202 = ((_sa200 < _sb201) ? (uint64_t)0 : (uint64_t)(_sa200 - _sb201));
  __auto_type _ta203 = 11ULL;
  __auto_type _ta204 = ts;
  __auto_type _ta205 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta206 = syms;
  __auto_type _ta207 = vtypes;
  __auto_type _ta208 = (ar).counter;
  __auto_type _ta209 = e;
  __auto_type _ta210 = r_ty;
  __auto_type _ta211 = "";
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
    _if239 = (ExprRes){0};
  } else {
  ExprRes _if238 = {0};
  if (dirt_str_eq(mname, "wrap_div")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (= ", (ar).expr), " 0) 0 (div "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa212 = (uint64_t)(fuel);
  uint64_t _sb213 = (uint64_t)(1ULL);
  __auto_type _ta214 = ((_sa212 < _sb213) ? (uint64_t)0 : (uint64_t)(_sa212 - _sb213));
  __auto_type _ta215 = 11ULL;
  __auto_type _ta216 = ts;
  __auto_type _ta217 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta218 = syms;
  __auto_type _ta219 = vtypes;
  __auto_type _ta220 = (ar).counter;
  __auto_type _ta221 = e;
  __auto_type _ta222 = r_ty;
  __auto_type _ta223 = "";
  fuel = _ta214;
  mode = _ta215;
  ts = _ta216;
  pos = _ta217;
  syms = _ta218;
  vtypes = _ta219;
  counter = _ta220;
  lhs_expr = _ta221;
  lhs_ty = _ta222;
  aux_s = _ta223;
  goto _tco;
    _if238 = (ExprRes){0};
  } else {
  ExprRes _if237 = {0};
  if (dirt_str_eq(mname, "wrap_rem")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (= ", (ar).expr), " 0) 0 (mod "), lhs_expr), " "), (ar).expr), "))");
  uint64_t _sa224 = (uint64_t)(fuel);
  uint64_t _sb225 = (uint64_t)(1ULL);
  __auto_type _ta226 = ((_sa224 < _sb225) ? (uint64_t)0 : (uint64_t)(_sa224 - _sb225));
  __auto_type _ta227 = 11ULL;
  __auto_type _ta228 = ts;
  __auto_type _ta229 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta230 = syms;
  __auto_type _ta231 = vtypes;
  __auto_type _ta232 = (ar).counter;
  __auto_type _ta233 = e;
  __auto_type _ta234 = r_ty;
  __auto_type _ta235 = "";
  fuel = _ta226;
  mode = _ta227;
  ts = _ta228;
  pos = _ta229;
  syms = _ta230;
  vtypes = _ta231;
  counter = _ta232;
  lhs_expr = _ta233;
  lhs_ty = _ta234;
  aux_s = _ta235;
  goto _tco;
    _if237 = (ExprRes){0};
  } else {
  ExprRes _st236 = {0};
  _st236.pos = (ar).pos;
  _st236.stmts = "";
  _st236.expr = "";
  _st236.ty = "";
  _st236.counter = (ar).counter;
  _st236.err = "SkipSmt";
    _if237 = _st236;
  }
    _if238 = _if237;
  }
    _if239 = _if238;
  }
    _if240 = _if239;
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
    _if249 = _if247;
  } else {
  ExprRes _st248 = {0};
  _st248.pos = pos;
  _st248.stmts = "";
  _st248.expr = "";
  _st248.ty = "";
  _st248.counter = counter;
  _st248.err = "SkipSmt";
    _if249 = _st248;
  }
    _if251 = _if249;
  } else {
  ExprRes _st250 = {0};
  _st250.pos = pos;
  _st250.stmts = "";
  _st250.expr = lhs_expr;
  _st250.ty = lhs_ty;
  _st250.counter = counter;
  _st250.err = "";
    _if251 = _st250;
  }
    _if398 = _if251;
  } else {
  ExprRes _if397 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if270 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st252 = {0};
  _st252.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st252.stmts = "";
  _st252.expr = lhs_expr;
  _st252.ty = "";
  _st252.counter = counter;
  _st252.err = "";
    _if270 = _st252;
  } else {
  uint64_t _sa253 = (uint64_t)(fuel);
  uint64_t _sb254 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa253 < _sb254) ? (uint64_t)0 : (uint64_t)(_sa253 - _sb254)), 1ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if269 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if269 = ar;
  } else {
  const char* _if255 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if255 = "";
  } else {
    _if255 = " ";
  }
  __auto_type sep = _if255;
  uint64_t _if256 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if256 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if256 = (ar).pos;
  }
  __auto_type p1 = _if256;
  uint64_t _sa257 = (uint64_t)(fuel);
  uint64_t _sb258 = (uint64_t)(1ULL);
  __auto_type _ta259 = ((_sa257 < _sb258) ? (uint64_t)0 : (uint64_t)(_sa257 - _sb258));
  __auto_type _ta260 = 13ULL;
  __auto_type _ta261 = ts;
  __auto_type _ta262 = p1;
  __auto_type _ta263 = syms;
  __auto_type _ta264 = vtypes;
  __auto_type _ta265 = (ar).counter;
  __auto_type _ta266 = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  __auto_type _ta267 = "";
  __auto_type _ta268 = "";
  fuel = _ta259;
  mode = _ta260;
  ts = _ta261;
  pos = _ta262;
  syms = _ta263;
  vtypes = _ta264;
  counter = _ta265;
  lhs_expr = _ta266;
  lhs_ty = _ta267;
  aux_s = _ta268;
  goto _tco;
    _if269 = (ExprRes){0};
  }
    _if270 = _if269;
  }
    _if397 = _if270;
  } else {
  ExprRes _if396 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if298 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st271 = {0};
  _st271.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st271.stmts = "";
  _st271.expr = lhs_expr;
  _st271.ty = lhs_ty;
  _st271.counter = counter;
  _st271.err = "";
    _if298 = _st271;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  ExprRes _if297 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  uint64_t _sa272 = (uint64_t)(fuel);
  uint64_t _sb273 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa272 < _sb273) ? (uint64_t)0 : (uint64_t)(_sa272 - _sb273)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if277 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if277 = br;
  } else {
  uint64_t _if274 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if274 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if274 = (br).pos;
  }
  __auto_type p1 = _if274;
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  const char* _if275 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if275 = (br).ty;
  } else {
    _if275 = lhs_ty;
  }
  __auto_type rty = _if275;
  ExprRes _st276 = {0};
  _st276.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st276.stmts = "";
  _st276.expr = closed;
  _st276.ty = rty;
  _st276.counter = 0ULL;
  _st276.err = "";
    _if277 = _st276;
  }
    _if297 = _if277;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa278 = (uint64_t)(fuel);
  uint64_t _sb279 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa278 < _sb279) ? (uint64_t)0 : (uint64_t)(_sa278 - _sb279)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if296 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if296 = br;
  } else {
  uint64_t _if280 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if280 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if280 = (br).pos;
  }
  __auto_type p1 = _if280;
  const char* _if281 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if281 = (br).ty;
  } else {
    _if281 = lhs_ty;
  }
  __auto_type rty = _if281;
  ExprRes _if295 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 7ULL)) {
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  ExprRes _st282 = {0};
  _st282.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st282.stmts = "";
  _st282.expr = closed;
  _st282.ty = rty;
  _st282.counter = 0ULL;
  _st282.err = "";
    _if295 = _st282;
  } else {
  __auto_type cond = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(= ", aux_s), " dt__"), p_tok), "__"), vname), ")");
  __auto_type piece = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", cond), " "), (br).expr), " ");
  uint64_t _sa283 = (uint64_t)(fuel);
  uint64_t _sb284 = (uint64_t)(1ULL);
  __auto_type _ta285 = ((_sa283 < _sb284) ? (uint64_t)0 : (uint64_t)(_sa283 - _sb284));
  __auto_type _ta286 = 15ULL;
  __auto_type _ta287 = ts;
  __auto_type _ta288 = p1;
  __auto_type _ta289 = syms;
  __auto_type _ta290 = vtypes;
  __auto_type _ta291 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta292 = dirt_str_concat(lhs_expr, piece);
  __auto_type _ta293 = rty;
  __auto_type _ta294 = aux_s;
  fuel = _ta285;
  mode = _ta286;
  ts = _ta287;
  pos = _ta288;
  syms = _ta289;
  vtypes = _ta290;
  counter = _ta291;
  lhs_expr = _ta292;
  lhs_ty = _ta293;
  aux_s = _ta294;
  goto _tco;
    _if295 = (ExprRes){0};
  }
    _if296 = _if295;
  }
    _if297 = _if296;
  }
    _if298 = _if297;
  }
    _if396 = _if298;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if395 = {0};
  if ((k == 2ULL)) {
  ExprRes _st299 = {0};
  _st299.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st299.stmts = "";
  _st299.expr = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  _st299.ty = "IntLit";
  _st299.counter = counter;
  _st299.err = "";
    _if395 = _st299;
  } else {
  ExprRes _if394 = {0};
  if ((k == 34ULL)) {
  ExprRes _st300 = {0};
  _st300.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st300.stmts = "";
  _st300.expr = txt;
  _st300.ty = "F64";
  _st300.counter = counter;
  _st300.err = "";
    _if394 = _st300;
  } else {
  ExprRes _if393 = {0};
  if ((k == 29ULL)) {
  uint64_t _sa301 = (uint64_t)(fuel);
  uint64_t _sb302 = (uint64_t)(1ULL);
  __auto_type ur = fn_u__emit_smt_expr(((_sa301 < _sb302) ? (uint64_t)0 : (uint64_t)(_sa301 - _sb302)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if304 = {0};
  if ((!dirt_str_eq((ur).err, ""))) {
    _if304 = ur;
  } else {
  ExprRes _st303 = {0};
  _st303.pos = (ur).pos;
  _st303.stmts = "";
  _st303.expr = dirt_str_concat(dirt_str_concat("(not ", (ur).expr), ")");
  _st303.ty = "Bool";
  _st303.counter = (ur).counter;
  _st303.err = "";
    _if304 = _st303;
  }
    _if393 = _if304;
  } else {
  ExprRes _if392 = {0};
  if ((k == 28ULL)) {
  ExprRes _st305 = {0};
  _st305.pos = pos;
  _st305.stmts = "";
  _st305.expr = "";
  _st305.ty = "";
  _st305.counter = counter;
  _st305.err = fn_u__fmt_diag("HoleInLaw", ts, pos, "typed hole ?name cannot inhabit a law", "replace hole with a concrete term");
    _if392 = _st305;
  } else {
  ExprRes _if391 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st306 = {0};
  _st306.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st306.stmts = "";
  _st306.expr = dirt_str_concat(dirt_str_concat("(- ", num), ")");
  _st306.ty = "I64";
  _st306.counter = counter;
  _st306.err = "";
    _if391 = _st306;
  } else {
  ExprRes _if390 = {0};
  if ((k == 4ULL)) {
  uint64_t _sa307 = (uint64_t)(fuel);
  uint64_t _sb308 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_smt_expr(((_sa307 < _sb308) ? (uint64_t)0 : (uint64_t)(_sa307 - _sb308)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if312 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if312 = ir;
  } else {
  ExprRes _if311 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st309 = {0};
  _st309.pos = (ir).pos;
  _st309.stmts = "";
  _st309.expr = "";
  _st309.ty = "";
  _st309.counter = (ir).counter;
  _st309.err = "SkipSmt";
    _if311 = _st309;
  } else {
  ExprRes _st310 = {0};
  _st310.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st310.stmts = "";
  _st310.expr = (ir).expr;
  _st310.ty = (ir).ty;
  _st310.counter = (ir).counter;
  _st310.err = "";
    _if311 = _st310;
  }
    _if312 = _if311;
  }
    _if390 = _if312;
  } else {
  ExprRes _if389 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa313 = (uint64_t)(fuel);
  uint64_t _sb314 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa313 < _sb314) ? (uint64_t)0 : (uint64_t)(_sa313 - _sb314)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if318 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if318 = br;
  } else {
  ExprRes _if317 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st315 = {0};
  _st315.pos = (br).pos;
  _st315.stmts = "";
  _st315.expr = "";
  _st315.ty = "";
  _st315.counter = (br).counter;
  _st315.err = "SkipSmt";
    _if317 = _st315;
  } else {
  ExprRes _st316 = {0};
  _st316.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st316.stmts = "";
  _st316.expr = (br).expr;
  _st316.ty = (br).ty;
  _st316.counter = (br).counter;
  _st316.err = "";
    _if317 = _st316;
  }
    _if318 = _if317;
  }
    _if389 = _if318;
  } else {
  ExprRes _if388 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st319 = {0};
  _st319.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st319.stmts = "";
  _st319.expr = txt;
  _st319.ty = "Bool";
  _st319.counter = counter;
  _st319.err = "";
    _if388 = _st319;
  } else {
  ExprRes _if387 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa320 = (uint64_t)(fuel);
  uint64_t _sb321 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_smt_expr(((_sa320 < _sb321) ? (uint64_t)0 : (uint64_t)(_sa320 - _sb321)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if333 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if333 = cr;
  } else {
  uint64_t _sa322 = (uint64_t)(fuel);
  uint64_t _sb323 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_smt_expr(((_sa322 < _sb323) ? (uint64_t)0 : (uint64_t)(_sa322 - _sb323)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vtypes, (cr).counter, "", "", "");
  ExprRes _if332 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if332 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if329 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa324 = (uint64_t)(fuel);
  uint64_t _sb325 = (uint64_t)(1ULL);
    _if329 = fn_u__emit_smt_expr(((_sa324 < _sb325) ? (uint64_t)0 : (uint64_t)(_sa324 - _sb325)), 3ULL, ts, p_else, syms, vtypes, (tr).counter, "", "", "");
  } else {
  uint64_t _sa326 = (uint64_t)(fuel);
  uint64_t _sb327 = (uint64_t)(1ULL);
  __auto_type ei = fn_u__emit_smt_expr(((_sa326 < _sb327) ? (uint64_t)0 : (uint64_t)(_sa326 - _sb327)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vtypes, (tr).counter, "", "", "");
  ExprRes _st328 = {0};
  _st328.pos = ((uint64_t)((uint64_t)((ei).pos) + (uint64_t)(1ULL)));
  _st328.stmts = "";
  _st328.expr = (ei).expr;
  _st328.ty = (ei).ty;
  _st328.counter = (ei).counter;
  _st328.err = (ei).err;
    _if329 = _st328;
  }
  __auto_type er = _if329;
  ExprRes _if331 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if331 = er;
  } else {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", (cr).expr), " "), (tr).expr), " "), (er).expr), ")");
  ExprRes _st330 = {0};
  _st330.pos = (er).pos;
  _st330.stmts = "";
  _st330.expr = e;
  _st330.ty = (tr).ty;
  _st330.counter = (er).counter;
  _st330.err = "";
    _if331 = _st330;
  }
    _if332 = _if331;
  }
    _if333 = _if332;
  }
    _if387 = _if333;
  } else {
  ExprRes _if386 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa334 = (uint64_t)(fuel);
  uint64_t _sb335 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_smt_expr(((_sa334 < _sb335) ? (uint64_t)0 : (uint64_t)(_sa334 - _sb335)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if348 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if348 = sr;
  } else {
  uint64_t _sa336 = (uint64_t)(fuel);
  uint64_t _sb337 = (uint64_t)(1ULL);
  __auto_type _ta338 = ((_sa336 < _sb337) ? (uint64_t)0 : (uint64_t)(_sa336 - _sb337));
  __auto_type _ta339 = 15ULL;
  __auto_type _ta340 = ts;
  __auto_type _ta341 = ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL)));
  __auto_type _ta342 = syms;
  __auto_type _ta343 = vtypes;
  __auto_type _ta344 = 0ULL;
  __auto_type _ta345 = "";
  __auto_type _ta346 = "";
  __auto_type _ta347 = (sr).expr;
  fuel = _ta338;
  mode = _ta339;
  ts = _ta340;
  pos = _ta341;
  syms = _ta342;
  vtypes = _ta343;
  counter = _ta344;
  lhs_expr = _ta345;
  lhs_ty = _ta346;
  aux_s = _ta347;
  goto _tco;
    _if348 = (ExprRes){0};
  }
    _if386 = _if348;
  } else {
  ExprRes _if385 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  ExprRes _if354 = {0};
  if ((is_ext == 1ULL)) {
  ExprRes _st349 = {0};
  _st349.pos = pos;
  _st349.stmts = "";
  _st349.expr = "";
  _st349.ty = "";
  _st349.counter = counter;
  _st349.err = "ExternLayerInPure";
    _if354 = _st349;
  } else {
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type nvt = dirt_map_insert(vtypes, dirt_str_concat("$layer:", ename), (uint64_t)(uintptr_t)(lname));
  dirt_rc_retain(nvt);
  uint64_t _sa350 = (uint64_t)(fuel);
  uint64_t _sb351 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa350 < _sb351) ? (uint64_t)0 : (uint64_t)(_sa350 - _sb351)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, counter, "", "", "");
  ExprRes _if353 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if353 = br;
  } else {
  ExprRes _st352 = {0};
  _st352.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st352.stmts = "";
  _st352.expr = (br).expr;
  _st352.ty = (br).ty;
  _st352.counter = (br).counter;
  _st352.err = "";
    _if353 = _st352;
  }
    _if354 = _if353;
  }
    _if385 = _if354;
  } else {
  ExprRes _if384 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if382 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if357 = {0};
  if (dirt_map_contains((syms).enum_set, txt)) {
  ExprRes _st355 = {0};
  _st355.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st355.stmts = "";
  _st355.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat("dt__", txt), "__"), vname);
  _st355.ty = txt;
  _st355.counter = counter;
  _st355.err = "";
    _if357 = _st355;
  } else {
  ExprRes _st356 = {0};
  _st356.pos = pos;
  _st356.stmts = "";
  _st356.expr = "";
  _st356.ty = "";
  _st356.counter = counter;
  _st356.err = "SkipSmt";
    _if357 = _st356;
  }
    _if382 = _if357;
  } else {
  ExprRes _if381 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  __auto_type lname = dirt_map_get_str(vtypes, dirt_str_concat("$layer:", txt));
  ExprRes _if364 = {0};
  if (dirt_str_eq(lname, "")) {
  ExprRes _st358 = {0};
  _st358.pos = pos;
  _st358.stmts = "";
  _st358.expr = "";
  _st358.ty = "";
  _st358.counter = counter;
  _st358.err = "SkipSmt";
    _if364 = _st358;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa359 = (uint64_t)(fuel);
  uint64_t _sb360 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa359 < _sb360) ? (uint64_t)0 : (uint64_t)(_sa359 - _sb360)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if363 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if363 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  __auto_type sym = dirt_str_concat(dirt_str_concat(dirt_str_concat("lm__", lname), "__"), mname);
  const char* _if361 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if361 = sym;
  } else {
    _if361 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(", sym), " "), (ar).expr), ")");
  }
  __auto_type e = _if361;
  ExprRes _st362 = {0};
  _st362.pos = (ar).pos;
  _st362.stmts = "";
  _st362.expr = e;
  _st362.ty = rty;
  _st362.counter = (ar).counter;
  _st362.err = "";
    _if363 = _st362;
  }
    _if364 = _if363;
  }
    _if381 = _if364;
  } else {
  ExprRes _if380 = {0};
  if (((k1 == 4ULL) && dirt_map_contains((syms).fn_ret, txt))) {
  uint64_t _sa365 = (uint64_t)(fuel);
  uint64_t _sb366 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa365 < _sb366) ? (uint64_t)0 : (uint64_t)(_sa365 - _sb366)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if374 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if374 = ar;
  } else {
  ExprRes _if373 = {0};
  if ((((!dirt_str_eq(dirt_map_get_str((syms).fn_needs, txt), "")) && dirt_str_eq((ar).expr, "")) && dirt_map_contains((syms).struct_fields, dirt_str_concat("$fn_bpos:", txt)))) {
  __auto_type bpos = fn_u__str_to_u64(dirt_map_get_str((syms).struct_fields, dirt_str_concat("$fn_bpos:", txt)));
  uint64_t _sa367 = (uint64_t)(fuel);
  uint64_t _sb368 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_smt_expr(((_sa367 < _sb368) ? (uint64_t)0 : (uint64_t)(_sa367 - _sb368)), 0ULL, ts, bpos, syms, vtypes, (ar).counter, "", "", "");
  ExprRes _if370 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if370 = ir;
  } else {
  ExprRes _st369 = {0};
  _st369.pos = (ar).pos;
  _st369.stmts = "";
  _st369.expr = (ir).expr;
  _st369.ty = dirt_map_get_str((syms).fn_ret, txt);
  _st369.counter = (ir).counter;
  _st369.err = "";
    _if370 = _st369;
  }
    _if373 = _if370;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if371 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if371 = dirt_str_concat("fn__", txt);
  } else {
    _if371 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(fn__", txt), " "), (ar).expr), ")");
  }
  __auto_type e = _if371;
  ExprRes _st372 = {0};
  _st372.pos = (ar).pos;
  _st372.stmts = "";
  _st372.expr = e;
  _st372.ty = rty;
  _st372.counter = (ar).counter;
  _st372.err = "";
    _if373 = _st372;
  }
    _if374 = _if373;
  }
    _if380 = _if374;
  } else {
  ExprRes _if379 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  ExprRes _st375 = {0};
  _st375.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st375.stmts = "";
  _st375.expr = dirt_str_concat("v__", txt);
  _st375.ty = dirt_map_get_str(vtypes, txt);
  _st375.counter = counter;
  _st375.err = "";
    _if379 = _st375;
  } else {
  ExprRes _if378 = {0};
  if (dirt_map_contains((syms).struct_fields, dirt_str_concat("$const:", txt))) {
  ExprRes _st376 = {0};
  _st376.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st376.stmts = "";
  _st376.expr = dirt_str_concat("const__", txt);
  _st376.ty = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$const:", txt));
  _st376.counter = counter;
  _st376.err = "";
    _if378 = _st376;
  } else {
  ExprRes _st377 = {0};
  _st377.pos = pos;
  _st377.stmts = "";
  _st377.expr = "";
  _st377.ty = "";
  _st377.counter = counter;
  _st377.err = "SkipSmt";
    _if378 = _st377;
  }
    _if379 = _if378;
  }
    _if380 = _if379;
  }
    _if381 = _if380;
  }
    _if382 = _if381;
  }
    _if384 = _if382;
  } else {
  ExprRes _st383 = {0};
  _st383.pos = pos;
  _st383.stmts = "";
  _st383.expr = "";
  _st383.ty = "";
  _st383.counter = counter;
  _st383.err = "SkipSmt";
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
    _if402 = _if401;
  }
    _if403 = _if402;
  }
  return _if403;
}

static ExprRes fn_u__emit_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* lhs_stmts, const char* aux_s) {
_tco:;
  ExprRes _if1635 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "0";
  _st1.ty = "U64";
  _st1.counter = counter;
  _st1.err = "FuelExhausted";
    _if1635 = _st1;
  } else {
  ExprRes _if1634 = {0};
  if ((mode == 0ULL)) {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  ExprRes _if52 = {0};
  if (dirt_str_eq(kw, "let")) {
  ExprRes _if38 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 4ULL)) {
  __auto_type n0 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type n1 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))));
  uint64_t _sa2 = (uint64_t)(fuel);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type vr = fn_u__emit_expr(((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(7ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if8 = {0};
  if ((!dirt_str_eq((vr).err, ""))) {
    _if8 = vr;
  } else {
  __auto_type tv = dirt_str_concat("_td", dirt_u64_to_str((uint64_t)((vr).counter)));
  __auto_type t0 = fn_u__tup_first((vr).ty);
  __auto_type t1 = fn_u__tup_second((vr).ty);
  uint64_t _if4 = {0};
  if ((dirt_array_get_u64((ts).kinds, (vr).pos) == 13ULL)) {
    _if4 = ((uint64_t)((uint64_t)((vr).pos) + (uint64_t)(1ULL)));
  } else {
    _if4 = (vr).pos;
  }
  __auto_type p_body = _if4;
  __auto_type st0 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((vr).stmts, "  __auto_type "), tv), " = "), (vr).expr), ";\n"), "  __auto_type "), n0), " = "), tv), "._0;\n"), "  __auto_type "), n1), " = "), tv), "._1;\n");
  __auto_type nvt = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, n0, (uint64_t)(uintptr_t)(t0)), dirt_str_concat("$reuse:", n0), (uint64_t)(uintptr_t)("1")), n1, (uint64_t)(uintptr_t)(t1)), dirt_str_concat("$reuse:", n1), (uint64_t)(uintptr_t)("1"));
  dirt_rc_retain(nvt);
  uint64_t _sa5 = (uint64_t)(fuel);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)), 0ULL, ts, p_body, syms, nvt, ((uint64_t)((uint64_t)((vr).counter) + (uint64_t)(1ULL))), "", "", "", "");
  ExprRes _st7 = {0};
  _st7.pos = (br).pos;
  _st7.stmts = dirt_str_concat(st0, (br).stmts);
  _st7.expr = (br).expr;
  _st7.ty = (br).ty;
  _st7.counter = (br).counter;
  _st7.err = (br).err;
    _if8 = _st7;
  }
    _if38 = _if8;
  } else {
  __auto_type is_s0 = ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 26ULL) && ((dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))), "secret") || dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))), "public"))));
  __auto_type is_pub0 = ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))), "public"));
  uint64_t _if9 = {0};
  if (is_s0) {
    _if9 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  } else {
    _if9 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_r = _if9;
  __auto_type is_reuse = (dirt_array_get_u64((ts).kinds, p_r) == 24ULL);
  uint64_t _if10 = {0};
  if (is_reuse) {
    _if10 = ((uint64_t)((uint64_t)(p_r) + (uint64_t)(1ULL)));
  } else {
    _if10 = p_r;
  }
  __auto_type p_s1 = _if10;
  __auto_type is_s1 = ((dirt_array_get_u64((ts).kinds, p_s1) == 26ULL) && ((dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(1ULL)))), "secret") || dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(1ULL)))), "public"))));
  __auto_type is_pub1 = ((dirt_array_get_u64((ts).kinds, p_s1) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(1ULL)))), "public"));
  uint64_t _if11 = {0};
  if (is_s1) {
    _if11 = ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(2ULL)));
  } else {
    _if11 = p_s1;
  }
  __auto_type p_name = _if11;
  __auto_type is_pub = (is_pub0 || is_pub1);
  __auto_type is_sec = (((is_s0 || is_s1)) && (is_pub == false));
  __auto_type vname = dirt_array_get_str((ts).texts, p_name);
  __auto_type rhs_tok = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_name) + (uint64_t)(2ULL))));
  __auto_type rhs_sec = (is_sec || dirt_map_contains(vtypes, dirt_str_concat("$secret:", rhs_tok)));
  __auto_type rhs_pub = (is_pub && (rhs_sec == false));
  uint64_t _sa12 = (uint64_t)(fuel);
  uint64_t _sb13 = (uint64_t)(1ULL);
  __auto_type vr = fn_u__emit_expr(((_sa12 < _sb13) ? (uint64_t)0 : (uint64_t)(_sa12 - _sb13)), 1ULL, ts, ((uint64_t)((uint64_t)(p_name) + (uint64_t)(2ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if37 = {0};
  if ((!dirt_str_eq((vr).err, ""))) {
    _if37 = vr;
  } else {
  __auto_type vty = fn_u__resolve_concrete_ty((vr).ty);
  uint64_t _if14 = {0};
  if ((dirt_array_get_u64((ts).kinds, (vr).pos) == 13ULL)) {
    _if14 = ((uint64_t)((uint64_t)((vr).pos) + (uint64_t)(1ULL)));
  } else {
    _if14 = (vr).pos;
  }
  __auto_type p_body = _if14;
  ExprRes _if36 = {0};
  if ((dirt_str_starts_with(vname, "_") && dirt_str_starts_with(vty, "Result<"))) {
  ExprRes _st15 = {0};
  _st15.pos = p_name;
  _st15.stmts = "";
  _st15.expr = "0";
  _st15.ty = "U64";
  _st15.counter = (vr).counter;
  _st15.err = fn_u__fmt_diag("DroppedResult", ts, p_name, dirt_str_concat(dirt_str_concat("cannot discard Result '", vty), "' with '_' binding"), "handle with match or propagate with '?'");
    _if36 = _st15;
  } else {
  uint64_t _if18 = {0};
  if ((is_reuse || fn_u__is_copy_type(vty))) {
    _if18 = 0ULL;
  } else {
  __auto_type end_blk = fn_u__skip_braced(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, p_body, 1ULL);
  uint64_t _sa16 = (uint64_t)(end_blk);
  uint64_t _sb17 = (uint64_t)(p_body);
    _if18 = fn_u__count_var_uses(((uint64_t)((uint64_t)(((_sa16 < _sb17) ? (uint64_t)0 : (uint64_t)(_sa16 - _sb17))) + (uint64_t)(1ULL))), ts, p_body, end_blk, vname, 0ULL, 0ULL);
  }
  __auto_type uses = _if18;
  ExprRes _if35 = {0};
  if ((uses > 1ULL)) {
  ExprRes _st19 = {0};
  _st19.pos = p_name;
  _st19.stmts = "";
  _st19.expr = "0";
  _st19.ty = "U64";
  _st19.counter = (vr).counter;
  _st19.err = fn_u__fmt_diag("AffineMoveError", ts, p_name, dirt_str_concat(dirt_str_concat("non-copy binding '", vname), "' used more than once"), dirt_str_concat(dirt_str_concat("mark binding reusable with 'let +", vname), "'"));
    _if35 = _st19;
  } else {
  __auto_type is_shadow = dirt_map_contains(vtypes, vname);
  const char* _if20 = {0};
  if (is_shadow) {
    _if20 = dirt_str_concat("_sh", dirt_u64_to_str((uint64_t)((vr).counter)));
  } else {
    _if20 = vname;
  }
  __auto_type cname = _if20;
  uint64_t _if21 = {0};
  if (is_shadow) {
    _if21 = ((uint64_t)((uint64_t)((vr).counter) + (uint64_t)(1ULL)));
  } else {
    _if21 = (vr).counter;
  }
  __auto_type c_next = _if21;
  __auto_type is_rc_ty = ((((dirt_str_eq(vty, "Array") || dirt_str_starts_with(vty, "Array<")) || dirt_str_eq(vty, "Map")) || dirt_str_starts_with(vty, "Map<")) || dirt_str_eq(vty, "Bytes"));
  __auto_type vdecl = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((vr).stmts, "  __auto_type "), cname), " = "), (vr).expr), ";\n");
  const char* _if22 = {0};
  if ((is_reuse && is_rc_ty)) {
    _if22 = dirt_str_concat(dirt_str_concat("  dirt_rc_retain(", cname), ");\n");
  } else {
    _if22 = "";
  }
  __auto_type ret_stmt = _if22;
  __auto_type nvt0 = dirt_map_insert(vtypes, vname, (uint64_t)(uintptr_t)(vty));
  dirt_rc_retain(nvt0);
  DirtMap* _if23 = {0};
  if (dirt_str_eq(vname, dirt_map_get_str(vtypes, "$p0"))) {
    _if23 = dirt_map_insert(dirt_map_insert(nvt0, "$p0", (uint64_t)(uintptr_t)("")), dirt_str_concat("$nonzero:", vname), (uint64_t)(uintptr_t)(""));
  } else {
    _if23 = nvt0;
  }
  __auto_type nvt0b = _if23;
  dirt_rc_retain(nvt0b);
  DirtMap* _if25 = {0};
  if (rhs_sec) {
    _if25 = dirt_map_insert(nvt0b, dirt_str_concat("$secret:", vname), (uint64_t)(uintptr_t)("1"));
  } else {
  DirtMap* _if24 = {0};
  if (rhs_pub) {
    _if24 = dirt_map_insert(nvt0b, dirt_str_concat("$public:", vname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if24 = nvt0b;
  }
    _if25 = _if24;
  }
  __auto_type nvt_s = _if25;
  dirt_rc_retain(nvt_s);
  DirtMap* _if26 = {0};
  if (is_shadow) {
    _if26 = dirt_map_insert(nvt_s, dirt_str_concat("$cvar:", vname), (uint64_t)(uintptr_t)(cname));
  } else {
    _if26 = nvt_s;
  }
  __auto_type nvt1 = _if26;
  dirt_rc_retain(nvt1);
  DirtMap* _if27 = {0};
  if ((is_reuse || fn_u__is_copy_type(vty))) {
    _if27 = dirt_map_insert(nvt1, dirt_str_concat("$reuse:", vname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if27 = nvt1;
  }
  __auto_type nvt = _if27;
  dirt_rc_retain(nvt);
  uint64_t _sa28 = (uint64_t)(fuel);
  uint64_t _sb29 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa28 < _sb29) ? (uint64_t)0 : (uint64_t)(_sa28 - _sb29)), 0ULL, ts, p_body, syms, nvt, c_next, "", "", "", "");
  ExprRes _if34 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if34 = br;
  } else {
  ExprRes _if33 = {0};
  if ((((is_reuse && is_rc_ty) && fn_u__is_copy_type((br).ty)) && (dirt_str_contains((br).stmts, "goto _tco;") == false))) {
  __auto_type rv = dirt_str_concat("_rv", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type is_fresh = ((dirt_str_eq((vr).expr, "dirt_array_new()") || dirt_str_eq((vr).expr, "dirt_map_new()")) || dirt_str_starts_with((vr).expr, "dirt_bytes_from_str("));
  const char* _if30 = {0};
  if (is_fresh) {
    _if30 = dirt_str_concat(dirt_str_concat("  dirt_rc_release(", cname), ");\n");
  } else {
    _if30 = "";
  }
  __auto_type rel2 = _if30;
  __auto_type full_st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vdecl, ret_stmt), (br).stmts), "  __auto_type "), rv), " = "), (br).expr), ";\n"), "  dirt_rc_release("), cname), ");\n"), rel2);
  ExprRes _st31 = {0};
  _st31.pos = (br).pos;
  _st31.stmts = full_st;
  _st31.expr = rv;
  _st31.ty = (br).ty;
  _st31.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  _st31.err = "";
    _if33 = _st31;
  } else {
  ExprRes _st32 = {0};
  _st32.pos = (br).pos;
  _st32.stmts = dirt_str_concat(dirt_str_concat(vdecl, ret_stmt), (br).stmts);
  _st32.expr = (br).expr;
  _st32.ty = (br).ty;
  _st32.counter = (br).counter;
  _st32.err = (br).err;
    _if33 = _st32;
  }
    _if34 = _if33;
  }
    _if35 = _if34;
  }
    _if36 = _if35;
  }
    _if37 = _if36;
  }
    _if38 = _if37;
  }
    _if52 = _if38;
  } else {
  uint64_t _sa39 = (uint64_t)(fuel);
  uint64_t _sb40 = (uint64_t)(1ULL);
  __auto_type _ta41 = ((_sa39 < _sb40) ? (uint64_t)0 : (uint64_t)(_sa39 - _sb40));
  __auto_type _ta42 = 1ULL;
  __auto_type _ta43 = ts;
  __auto_type _ta44 = pos;
  __auto_type _ta45 = syms;
  __auto_type _ta46 = vtypes;
  __auto_type _ta47 = counter;
  __auto_type _ta48 = "";
  __auto_type _ta49 = "";
  __auto_type _ta50 = "";
  __auto_type _ta51 = "";
  fuel = _ta41;
  mode = _ta42;
  ts = _ta43;
  pos = _ta44;
  syms = _ta45;
  vtypes = _ta46;
  counter = _ta47;
  lhs_expr = _ta48;
  lhs_ty = _ta49;
  lhs_stmts = _ta50;
  aux_s = _ta51;
  goto _tco;
    _if52 = (ExprRes){0};
  }
    _if1634 = _if52;
  } else {
  ExprRes _if1633 = {0};
  if ((mode == 1ULL)) {
  uint64_t _sa53 = (uint64_t)(fuel);
  uint64_t _sb54 = (uint64_t)(1ULL);
  __auto_type lr = fn_u__emit_expr(((_sa53 < _sb54) ? (uint64_t)0 : (uint64_t)(_sa53 - _sb54)), 2ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if68 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
    _if68 = lr;
  } else {
  uint64_t _sa55 = (uint64_t)(fuel);
  uint64_t _sb56 = (uint64_t)(1ULL);
  __auto_type _ta57 = ((_sa55 < _sb56) ? (uint64_t)0 : (uint64_t)(_sa55 - _sb56));
  __auto_type _ta58 = 10ULL;
  __auto_type _ta59 = ts;
  __auto_type _ta60 = (lr).pos;
  __auto_type _ta61 = syms;
  __auto_type _ta62 = vtypes;
  __auto_type _ta63 = (lr).counter;
  __auto_type _ta64 = (lr).expr;
  __auto_type _ta65 = (lr).ty;
  __auto_type _ta66 = (lr).stmts;
  __auto_type _ta67 = "1";
  fuel = _ta57;
  mode = _ta58;
  ts = _ta59;
  pos = _ta60;
  syms = _ta61;
  vtypes = _ta62;
  counter = _ta63;
  lhs_expr = _ta64;
  lhs_ty = _ta65;
  lhs_stmts = _ta66;
  aux_s = _ta67;
  goto _tco;
    _if68 = (ExprRes){0};
  }
    _if1633 = _if68;
  } else {
  ExprRes _if1632 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if93 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa69 = (uint64_t)(fuel);
  uint64_t _sb70 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_expr(((_sa69 < _sb70) ? (uint64_t)0 : (uint64_t)(_sa69 - _sb70)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if91 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if91 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa71 = (uint64_t)(fuel);
  uint64_t _sb72 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_expr(((_sa71 < _sb72) ? (uint64_t)0 : (uint64_t)(_sa71 - _sb72)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, (rr).stmts, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if90 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if90 = rr2;
  } else {
  ExprRes _if89 = {0};
  if (fn_u__check_binop_ok(k, lhs_ty, (rr2).ty)) {
  __auto_type is_en = (dirt_map_contains((syms).enum_set, lhs_ty) || dirt_map_contains((syms).enum_set, (rr2).ty));
  __auto_type comb = fn_u__emit_binop_c(k, lhs_expr, lhs_ty, (rr2).expr, (rr2).ty, is_en);
  const char* _if73 = {0};
  if ((k == 24ULL)) {
    _if73 = "Nat";
  } else {
    _if73 = "Bool";
  }
  __auto_type rty = _if73;
  uint64_t _sa74 = (uint64_t)(fuel);
  uint64_t _sb75 = (uint64_t)(1ULL);
  __auto_type _ta76 = ((_sa74 < _sb75) ? (uint64_t)0 : (uint64_t)(_sa74 - _sb75));
  __auto_type _ta77 = 10ULL;
  __auto_type _ta78 = ts;
  __auto_type _ta79 = (rr2).pos;
  __auto_type _ta80 = syms;
  __auto_type _ta81 = vtypes;
  __auto_type _ta82 = (rr2).counter;
  __auto_type _ta83 = comb;
  __auto_type _ta84 = rty;
  __auto_type _ta85 = dirt_str_concat(lhs_stmts, (rr2).stmts);
  __auto_type _ta86 = aux_s;
  fuel = _ta76;
  mode = _ta77;
  ts = _ta78;
  pos = _ta79;
  syms = _ta80;
  vtypes = _ta81;
  counter = _ta82;
  lhs_expr = _ta83;
  lhs_ty = _ta84;
  lhs_stmts = _ta85;
  aux_s = _ta86;
  goto _tco;
    _if89 = (ExprRes){0};
  } else {
  const char* _if87 = {0};
  if ((k == 24ULL)) {
    _if87 = "bare '+' is only for Nat; use .wrap_add(), .sat_add(), or .checked_add()";
  } else {
    _if87 = "use explicit conversion (.to_u8/.to_u32/.to_u64/.to_i64)";
  }
  __auto_type hint = _if87;
  ExprRes _st88 = {0};
  _st88.pos = pos;
  _st88.stmts = "";
  _st88.expr = "0";
  _st88.ty = "U64";
  _st88.counter = (rr2).counter;
  _st88.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("incompatible binary operand types '", lhs_ty), "' and '"), (rr2).ty), "'"), hint);
    _if89 = _st88;
  }
    _if90 = _if89;
  }
    _if91 = _if90;
  }
    _if93 = _if91;
  } else {
  ExprRes _st92 = {0};
  _st92.pos = pos;
  _st92.stmts = lhs_stmts;
  _st92.expr = lhs_expr;
  _st92.ty = lhs_ty;
  _st92.counter = counter;
  _st92.err = "";
    _if93 = _st92;
  }
    _if1632 = _if93;
  } else {
  ExprRes _if1631 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa94 = (uint64_t)(fuel);
  uint64_t _sb95 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_expr(((_sa94 < _sb95) ? (uint64_t)0 : (uint64_t)(_sa94 - _sb95)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if109 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if109 = pr;
  } else {
  uint64_t _sa96 = (uint64_t)(fuel);
  uint64_t _sb97 = (uint64_t)(1ULL);
  __auto_type _ta98 = ((_sa96 < _sb97) ? (uint64_t)0 : (uint64_t)(_sa96 - _sb97));
  __auto_type _ta99 = 11ULL;
  __auto_type _ta100 = ts;
  __auto_type _ta101 = (pr).pos;
  __auto_type _ta102 = syms;
  __auto_type _ta103 = vtypes;
  __auto_type _ta104 = (pr).counter;
  __auto_type _ta105 = (pr).expr;
  __auto_type _ta106 = (pr).ty;
  __auto_type _ta107 = (pr).stmts;
  __auto_type _ta108 = "";
  fuel = _ta98;
  mode = _ta99;
  ts = _ta100;
  pos = _ta101;
  syms = _ta102;
  vtypes = _ta103;
  counter = _ta104;
  lhs_expr = _ta105;
  lhs_ty = _ta106;
  lhs_stmts = _ta107;
  aux_s = _ta108;
  goto _tco;
    _if109 = (ExprRes){0};
  }
    _if1631 = _if109;
  } else {
  ExprRes _if1630 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if999 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if977 = {0};
  if ((((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL) && ((dirt_str_eq(lhs_ty, "Array") || dirt_str_starts_with(lhs_ty, "Array<")))) && (((dirt_str_eq(mname, "map") || dirt_str_eq(mname, "filter")) || dirt_str_eq(mname, "fold"))))) {
  const char* _if110 = {0};
  if (dirt_str_starts_with(lhs_ty, "Array<")) {
    _if110 = fn_u__arr_inner(lhs_ty);
  } else {
    _if110 = "U64";
  }
  __auto_type ety = _if110;
  __auto_type esrc = dirt_str_concat("_hs", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type ei = dirt_str_concat("_hi", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))))));
  const char* _if112 = {0};
  if (dirt_str_eq(ety, "String")) {
    _if112 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", esrc), ", "), ei), ")");
  } else {
  const char* _if111 = {0};
  if (fn_u__is_boxed_elem_ty(ety)) {
    _if111 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(*(", fn_u__c_type_of(ety)), "*)(uintptr_t)dirt_array_get_u64("), esrc), ", "), ei), "))");
  } else {
    _if111 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", fn_u__c_type_of(ety)), ")dirt_array_get_u64("), esrc), ", "), ei), "))");
  }
    _if112 = _if111;
  }
  __auto_type eget = _if112;
  ExprRes _if166 = {0};
  if ((dirt_str_eq(mname, "map") || dirt_str_eq(mname, "filter"))) {
  __auto_type p_pipe = ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL)));
  __auto_type vparam = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_pipe) + (uint64_t)(1ULL))));
  __auto_type p_body = ((uint64_t)((uint64_t)(p_pipe) + (uint64_t)(3ULL)));
  __auto_type bvt = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, vparam, (uint64_t)(uintptr_t)(ety)), dirt_str_concat("$reuse:", vparam), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(bvt);
  uint64_t _sa113 = (uint64_t)(fuel);
  uint64_t _sb114 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa113 < _sb114) ? (uint64_t)0 : (uint64_t)(_sa113 - _sb114)), 1ULL, ts, p_body, syms, bvt, ((uint64_t)((uint64_t)(counter) + (uint64_t)(2ULL))), "", "", "", "");
  ExprRes _if144 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if144 = br;
  } else {
  uint64_t _if115 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 5ULL)) {
    _if115 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if115 = (br).pos;
  }
  __auto_type p_end = _if115;
  __auto_type out_v = dirt_str_concat("_ho", dirt_u64_to_str((uint64_t)((br).counter)));
  ExprRes _if143 = {0};
  if (dirt_str_eq(mname, "map")) {
  __auto_type rty = fn_u__resolve_concrete_ty((br).ty);
  const char* _if116 = {0};
  if (fn_u__is_boxed_elem_ty(rty)) {
  __auto_type bx = dirt_str_concat("_hbx", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL))))));
    _if116 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    ", fn_u__c_type_of(rty)), "* "), bx), " = ("), fn_u__c_type_of(rty)), "*)dirt_rc_alloc_drop(sizeof("), fn_u__c_type_of(rty)), "), NULL); *"), bx), " = "), (br).expr), "; "), out_v), " = dirt_array_push("), out_v), ", (uint64_t)(uintptr_t)"), bx), ");\n");
  } else {
    _if116 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    ", out_v), " = dirt_array_push("), out_v), ", (uint64_t)(uintptr_t)("), (br).expr), "));\n");
  }
  __auto_type push_st = _if116;
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, "  DirtArray* "), esrc), " = "), lhs_expr), ";\n"), "  DirtArray* "), out_v), " = dirt_array_new();\n"), "  for (uint64_t "), ei), " = 0; "), ei), " < dirt_array_len("), esrc), "); "), ei), "++) {\n"), "    "), fn_u__c_type_of(ety)), " "), vparam), " = "), eget), ";\n"), (br).stmts), push_st), "  }\n");
  uint64_t _sa117 = (uint64_t)(fuel);
  uint64_t _sb118 = (uint64_t)(1ULL);
  __auto_type _ta119 = ((_sa117 < _sb118) ? (uint64_t)0 : (uint64_t)(_sa117 - _sb118));
  __auto_type _ta120 = 11ULL;
  __auto_type _ta121 = ts;
  __auto_type _ta122 = p_end;
  __auto_type _ta123 = syms;
  __auto_type _ta124 = vtypes;
  __auto_type _ta125 = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(2ULL)));
  __auto_type _ta126 = out_v;
  __auto_type _ta127 = dirt_str_concat(dirt_str_concat("Array<", rty), ">");
  __auto_type _ta128 = code;
  __auto_type _ta129 = "";
  fuel = _ta119;
  mode = _ta120;
  ts = _ta121;
  pos = _ta122;
  syms = _ta123;
  vtypes = _ta124;
  counter = _ta125;
  lhs_expr = _ta126;
  lhs_ty = _ta127;
  lhs_stmts = _ta128;
  aux_s = _ta129;
  goto _tco;
    _if143 = (ExprRes){0};
  } else {
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, "  DirtArray* "), esrc), " = "), lhs_expr), ";\n"), "  DirtArray* "), out_v), " = dirt_array_new();\n"), "  for (uint64_t "), ei), " = 0; "), ei), " < dirt_array_len("), esrc), "); "), ei), "++) {\n"), "    "), fn_u__c_type_of(ety)), " "), vparam), " = "), eget), ";\n"), (br).stmts), "    if ("), (br).expr), ") "), out_v), " = dirt_array_push("), out_v), ", dirt_array_get_u64("), esrc), ", "), ei), "));\n  }\n");
  uint64_t _sa130 = (uint64_t)(fuel);
  uint64_t _sb131 = (uint64_t)(1ULL);
  __auto_type _ta132 = ((_sa130 < _sb131) ? (uint64_t)0 : (uint64_t)(_sa130 - _sb131));
  __auto_type _ta133 = 11ULL;
  __auto_type _ta134 = ts;
  __auto_type _ta135 = p_end;
  __auto_type _ta136 = syms;
  __auto_type _ta137 = vtypes;
  __auto_type _ta138 = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  __auto_type _ta139 = out_v;
  __auto_type _ta140 = lhs_ty;
  __auto_type _ta141 = code;
  __auto_type _ta142 = "";
  fuel = _ta132;
  mode = _ta133;
  ts = _ta134;
  pos = _ta135;
  syms = _ta136;
  vtypes = _ta137;
  counter = _ta138;
  lhs_expr = _ta139;
  lhs_ty = _ta140;
  lhs_stmts = _ta141;
  aux_s = _ta142;
  goto _tco;
    _if143 = (ExprRes){0};
  }
    _if144 = _if143;
  }
    _if166 = _if144;
  } else {
  uint64_t _sa145 = (uint64_t)(fuel);
  uint64_t _sb146 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_expr(((_sa145 < _sb146) ? (uint64_t)0 : (uint64_t)(_sa145 - _sb146)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), ((uint64_t)((uint64_t)(counter) + (uint64_t)(2ULL))), "", "", "", "");
  ExprRes _if165 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if165 = ir;
  } else {
  uint64_t _if147 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) == 10ULL)) {
    _if147 = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  } else {
    _if147 = (ir).pos;
  }
  __auto_type p_pipe = _if147;
  __auto_type aparam = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_pipe) + (uint64_t)(1ULL))));
  __auto_type eparam = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_pipe) + (uint64_t)(3ULL))));
  __auto_type p_body = ((uint64_t)((uint64_t)(p_pipe) + (uint64_t)(5ULL)));
  __auto_type aty = fn_u__resolve_concrete_ty((ir).ty);
  __auto_type bvt = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, aparam, (uint64_t)(uintptr_t)(aty)), dirt_str_concat("$reuse:", aparam), (uint64_t)(uintptr_t)("1")), eparam, (uint64_t)(uintptr_t)(ety)), dirt_str_concat("$reuse:", eparam), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(bvt);
  uint64_t _sa148 = (uint64_t)(fuel);
  uint64_t _sb149 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa148 < _sb149) ? (uint64_t)0 : (uint64_t)(_sa148 - _sb149)), 1ULL, ts, p_body, syms, bvt, (ir).counter, "", "", "", "");
  ExprRes _if164 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if164 = br;
  } else {
  uint64_t _if150 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 5ULL)) {
    _if150 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if150 = (br).pos;
  }
  __auto_type p_end = _if150;
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, (ir).stmts), "  DirtArray* "), esrc), " = "), lhs_expr), ";\n"), "  "), fn_u__c_type_of(aty)), " "), aparam), " = "), (ir).expr), ";\n"), "  for (uint64_t "), ei), " = 0; "), ei), " < dirt_array_len("), esrc), "); "), ei), "++) {\n"), "    "), fn_u__c_type_of(ety)), " "), eparam), " = "), eget), ";\n"), (br).stmts), "    "), aparam), " = "), (br).expr), ";\n  }\n");
  uint64_t _sa151 = (uint64_t)(fuel);
  uint64_t _sb152 = (uint64_t)(1ULL);
  __auto_type _ta153 = ((_sa151 < _sb152) ? (uint64_t)0 : (uint64_t)(_sa151 - _sb152));
  __auto_type _ta154 = 11ULL;
  __auto_type _ta155 = ts;
  __auto_type _ta156 = p_end;
  __auto_type _ta157 = syms;
  __auto_type _ta158 = vtypes;
  __auto_type _ta159 = (br).counter;
  __auto_type _ta160 = aparam;
  __auto_type _ta161 = aty;
  __auto_type _ta162 = code;
  __auto_type _ta163 = "";
  fuel = _ta153;
  mode = _ta154;
  ts = _ta155;
  pos = _ta156;
  syms = _ta157;
  vtypes = _ta158;
  counter = _ta159;
  lhs_expr = _ta160;
  lhs_ty = _ta161;
  lhs_stmts = _ta162;
  aux_s = _ta163;
  goto _tco;
    _if164 = (ExprRes){0};
  }
    _if165 = _if164;
  }
    _if166 = _if165;
  }
    _if977 = _if166;
  } else {
  ExprRes _if976 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  uint64_t _sa167 = (uint64_t)(fuel);
  uint64_t _sb168 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa167 < _sb168) ? (uint64_t)0 : (uint64_t)(_sa167 - _sb168)), 12ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if947 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if947 = ar;
  } else {
  __auto_type st = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type a0 = (ar).expr;
  __auto_type a1 = (ar).ty;
  ExprRes _if946 = {0};
  if (dirt_str_eq(mname, "len")) {
  const char* _if172 = {0};
  if (dirt_str_eq(lhs_ty, "String")) {
    _if172 = dirt_str_concat(dirt_str_concat("dirt_str_len(", lhs_expr), ")");
  } else {
  const char* _if171 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if171 = dirt_str_concat(dirt_str_concat("dirt_map_len(", lhs_expr), ")");
  } else {
  const char* _if170 = {0};
  if (dirt_str_eq(lhs_ty, "Bytes")) {
    _if170 = dirt_str_concat(dirt_str_concat("dirt_bytes_len(", lhs_expr), ")");
  } else {
  const char* _if169 = {0};
  if (dirt_str_eq(lhs_ty, "StrBuf")) {
    _if169 = dirt_str_concat(dirt_str_concat("dirt_strbuf_len(", lhs_expr), ")");
  } else {
    _if169 = dirt_str_concat(dirt_str_concat("dirt_array_len(", lhs_expr), ")");
  }
    _if170 = _if169;
  }
    _if171 = _if170;
  }
    _if172 = _if171;
  }
  __auto_type call = _if172;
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
  __auto_type _ta183 = "U64";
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
    _if946 = (ExprRes){0};
  } else {
  ExprRes _if945 = {0};
  if ((dirt_str_eq(lhs_ty, "StrBuf") && ((dirt_str_eq(mname, "push") || dirt_str_eq(mname, "finish"))))) {
  ExprRes _if212 = {0};
  if (dirt_str_eq(mname, "push")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_strbuf_push(", lhs_expr), ", "), a0), ")");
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
  __auto_type _ta196 = "StrBuf";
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
    _if212 = (ExprRes){0};
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_strbuf_finish(", lhs_expr), ")");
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
  __auto_type _ta209 = "String";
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
    _if212 = (ExprRes){0};
  }
    _if945 = _if212;
  } else {
  ExprRes _if944 = {0};
  if ((dirt_str_eq(mname, "is_valid_utf8") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_is_valid_utf8(", lhs_expr), ")");
  uint64_t _sa213 = (uint64_t)(fuel);
  uint64_t _sb214 = (uint64_t)(1ULL);
  __auto_type _ta215 = ((_sa213 < _sb214) ? (uint64_t)0 : (uint64_t)(_sa213 - _sb214));
  __auto_type _ta216 = 11ULL;
  __auto_type _ta217 = ts;
  __auto_type _ta218 = (ar).pos;
  __auto_type _ta219 = syms;
  __auto_type _ta220 = vtypes;
  __auto_type _ta221 = (ar).counter;
  __auto_type _ta222 = call;
  __auto_type _ta223 = "Bool";
  __auto_type _ta224 = st;
  __auto_type _ta225 = "";
  fuel = _ta215;
  mode = _ta216;
  ts = _ta217;
  pos = _ta218;
  syms = _ta219;
  vtypes = _ta220;
  counter = _ta221;
  lhs_expr = _ta222;
  lhs_ty = _ta223;
  lhs_stmts = _ta224;
  aux_s = _ta225;
  goto _tco;
    _if944 = (ExprRes){0};
  } else {
  ExprRes _if943 = {0};
  if ((dirt_str_eq(mname, "blake3") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_blake3_hex(", lhs_expr), ")");
  uint64_t _sa226 = (uint64_t)(fuel);
  uint64_t _sb227 = (uint64_t)(1ULL);
  __auto_type _ta228 = ((_sa226 < _sb227) ? (uint64_t)0 : (uint64_t)(_sa226 - _sb227));
  __auto_type _ta229 = 11ULL;
  __auto_type _ta230 = ts;
  __auto_type _ta231 = (ar).pos;
  __auto_type _ta232 = syms;
  __auto_type _ta233 = vtypes;
  __auto_type _ta234 = (ar).counter;
  __auto_type _ta235 = call;
  __auto_type _ta236 = "String";
  __auto_type _ta237 = st;
  __auto_type _ta238 = "";
  fuel = _ta228;
  mode = _ta229;
  ts = _ta230;
  pos = _ta231;
  syms = _ta232;
  vtypes = _ta233;
  counter = _ta234;
  lhs_expr = _ta235;
  lhs_ty = _ta236;
  lhs_stmts = _ta237;
  aux_s = _ta238;
  goto _tco;
    _if943 = (ExprRes){0};
  } else {
  ExprRes _if942 = {0};
  if ((dirt_str_eq(mname, "trim") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_trim(", lhs_expr), ")");
  uint64_t _sa239 = (uint64_t)(fuel);
  uint64_t _sb240 = (uint64_t)(1ULL);
  __auto_type _ta241 = ((_sa239 < _sb240) ? (uint64_t)0 : (uint64_t)(_sa239 - _sb240));
  __auto_type _ta242 = 11ULL;
  __auto_type _ta243 = ts;
  __auto_type _ta244 = (ar).pos;
  __auto_type _ta245 = syms;
  __auto_type _ta246 = vtypes;
  __auto_type _ta247 = (ar).counter;
  __auto_type _ta248 = call;
  __auto_type _ta249 = "String";
  __auto_type _ta250 = st;
  __auto_type _ta251 = "";
  fuel = _ta241;
  mode = _ta242;
  ts = _ta243;
  pos = _ta244;
  syms = _ta245;
  vtypes = _ta246;
  counter = _ta247;
  lhs_expr = _ta248;
  lhs_ty = _ta249;
  lhs_stmts = _ta250;
  aux_s = _ta251;
  goto _tco;
    _if942 = (ExprRes){0};
  } else {
  ExprRes _if941 = {0};
  if ((dirt_str_eq(mname, "replace") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_replace(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa252 = (uint64_t)(fuel);
  uint64_t _sb253 = (uint64_t)(1ULL);
  __auto_type _ta254 = ((_sa252 < _sb253) ? (uint64_t)0 : (uint64_t)(_sa252 - _sb253));
  __auto_type _ta255 = 11ULL;
  __auto_type _ta256 = ts;
  __auto_type _ta257 = (ar).pos;
  __auto_type _ta258 = syms;
  __auto_type _ta259 = vtypes;
  __auto_type _ta260 = (ar).counter;
  __auto_type _ta261 = call;
  __auto_type _ta262 = "String";
  __auto_type _ta263 = st;
  __auto_type _ta264 = "";
  fuel = _ta254;
  mode = _ta255;
  ts = _ta256;
  pos = _ta257;
  syms = _ta258;
  vtypes = _ta259;
  counter = _ta260;
  lhs_expr = _ta261;
  lhs_ty = _ta262;
  lhs_stmts = _ta263;
  aux_s = _ta264;
  goto _tco;
    _if941 = (ExprRes){0};
  } else {
  ExprRes _if940 = {0};
  if ((dirt_str_eq(mname, "split") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_split(", lhs_expr), ", "), a0), ")");
  uint64_t _sa265 = (uint64_t)(fuel);
  uint64_t _sb266 = (uint64_t)(1ULL);
  __auto_type _ta267 = ((_sa265 < _sb266) ? (uint64_t)0 : (uint64_t)(_sa265 - _sb266));
  __auto_type _ta268 = 11ULL;
  __auto_type _ta269 = ts;
  __auto_type _ta270 = (ar).pos;
  __auto_type _ta271 = syms;
  __auto_type _ta272 = vtypes;
  __auto_type _ta273 = (ar).counter;
  __auto_type _ta274 = call;
  __auto_type _ta275 = "Array<String>";
  __auto_type _ta276 = st;
  __auto_type _ta277 = "";
  fuel = _ta267;
  mode = _ta268;
  ts = _ta269;
  pos = _ta270;
  syms = _ta271;
  vtypes = _ta272;
  counter = _ta273;
  lhs_expr = _ta274;
  lhs_ty = _ta275;
  lhs_stmts = _ta276;
  aux_s = _ta277;
  goto _tco;
    _if940 = (ExprRes){0};
  } else {
  ExprRes _if939 = {0};
  if ((dirt_str_eq(mname, "parse_u64") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type ov = dirt_str_concat("_pu", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__U64 "), ov), " = {0}; { uint64_t _pv = 0; if (dirt_str_parse_u64("), lhs_expr), ", &_pv)) { "), ov), ".is_some = true; "), ov), ".val = _pv; } }\n");
  uint64_t _sa278 = (uint64_t)(fuel);
  uint64_t _sb279 = (uint64_t)(1ULL);
  __auto_type _ta280 = ((_sa278 < _sb279) ? (uint64_t)0 : (uint64_t)(_sa278 - _sb279));
  __auto_type _ta281 = 11ULL;
  __auto_type _ta282 = ts;
  __auto_type _ta283 = (ar).pos;
  __auto_type _ta284 = syms;
  __auto_type _ta285 = vtypes;
  __auto_type _ta286 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta287 = ov;
  __auto_type _ta288 = "Option<U64>";
  __auto_type _ta289 = st2;
  __auto_type _ta290 = "";
  fuel = _ta280;
  mode = _ta281;
  ts = _ta282;
  pos = _ta283;
  syms = _ta284;
  vtypes = _ta285;
  counter = _ta286;
  lhs_expr = _ta287;
  lhs_ty = _ta288;
  lhs_stmts = _ta289;
  aux_s = _ta290;
  goto _tco;
    _if939 = (ExprRes){0};
  } else {
  ExprRes _if938 = {0};
  if ((dirt_str_eq(mname, "byte_at") && dirt_str_eq(lhs_ty, "Bytes"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_bytes_byte_at(", lhs_expr), ", "), a0), ")");
  uint64_t _sa291 = (uint64_t)(fuel);
  uint64_t _sb292 = (uint64_t)(1ULL);
  __auto_type _ta293 = ((_sa291 < _sb292) ? (uint64_t)0 : (uint64_t)(_sa291 - _sb292));
  __auto_type _ta294 = 11ULL;
  __auto_type _ta295 = ts;
  __auto_type _ta296 = (ar).pos;
  __auto_type _ta297 = syms;
  __auto_type _ta298 = vtypes;
  __auto_type _ta299 = (ar).counter;
  __auto_type _ta300 = call;
  __auto_type _ta301 = "U8";
  __auto_type _ta302 = st;
  __auto_type _ta303 = "";
  fuel = _ta293;
  mode = _ta294;
  ts = _ta295;
  pos = _ta296;
  syms = _ta297;
  vtypes = _ta298;
  counter = _ta299;
  lhs_expr = _ta300;
  lhs_ty = _ta301;
  lhs_stmts = _ta302;
  aux_s = _ta303;
  goto _tco;
    _if938 = (ExprRes){0};
  } else {
  ExprRes _if937 = {0};
  if ((fn_u__is_int_type(lhs_ty) && (((((dirt_str_eq(mname, "to_u8") || dirt_str_eq(mname, "to_u32")) || dirt_str_eq(mname, "to_u64")) || dirt_str_eq(mname, "to_i64")) || dirt_str_eq(mname, "to_nat"))))) {
  ExprRes _if372 = {0};
  if (dirt_str_eq(mname, "to_u8")) {
  uint64_t _sa304 = (uint64_t)(fuel);
  uint64_t _sb305 = (uint64_t)(1ULL);
  __auto_type _ta306 = ((_sa304 < _sb305) ? (uint64_t)0 : (uint64_t)(_sa304 - _sb305));
  __auto_type _ta307 = 11ULL;
  __auto_type _ta308 = ts;
  __auto_type _ta309 = (ar).pos;
  __auto_type _ta310 = syms;
  __auto_type _ta311 = vtypes;
  __auto_type _ta312 = (ar).counter;
  __auto_type _ta313 = dirt_str_concat(dirt_str_concat("((uint8_t)(", lhs_expr), "))");
  __auto_type _ta314 = "U8";
  __auto_type _ta315 = st;
  __auto_type _ta316 = "";
  fuel = _ta306;
  mode = _ta307;
  ts = _ta308;
  pos = _ta309;
  syms = _ta310;
  vtypes = _ta311;
  counter = _ta312;
  lhs_expr = _ta313;
  lhs_ty = _ta314;
  lhs_stmts = _ta315;
  aux_s = _ta316;
  goto _tco;
    _if372 = (ExprRes){0};
  } else {
  ExprRes _if371 = {0};
  if (dirt_str_eq(mname, "to_u32")) {
  uint64_t _sa317 = (uint64_t)(fuel);
  uint64_t _sb318 = (uint64_t)(1ULL);
  __auto_type _ta319 = ((_sa317 < _sb318) ? (uint64_t)0 : (uint64_t)(_sa317 - _sb318));
  __auto_type _ta320 = 11ULL;
  __auto_type _ta321 = ts;
  __auto_type _ta322 = (ar).pos;
  __auto_type _ta323 = syms;
  __auto_type _ta324 = vtypes;
  __auto_type _ta325 = (ar).counter;
  __auto_type _ta326 = dirt_str_concat(dirt_str_concat("((uint32_t)(", lhs_expr), "))");
  __auto_type _ta327 = "U32";
  __auto_type _ta328 = st;
  __auto_type _ta329 = "";
  fuel = _ta319;
  mode = _ta320;
  ts = _ta321;
  pos = _ta322;
  syms = _ta323;
  vtypes = _ta324;
  counter = _ta325;
  lhs_expr = _ta326;
  lhs_ty = _ta327;
  lhs_stmts = _ta328;
  aux_s = _ta329;
  goto _tco;
    _if371 = (ExprRes){0};
  } else {
  ExprRes _if370 = {0};
  if (dirt_str_eq(mname, "to_u64")) {
  uint64_t _sa330 = (uint64_t)(fuel);
  uint64_t _sb331 = (uint64_t)(1ULL);
  __auto_type _ta332 = ((_sa330 < _sb331) ? (uint64_t)0 : (uint64_t)(_sa330 - _sb331));
  __auto_type _ta333 = 11ULL;
  __auto_type _ta334 = ts;
  __auto_type _ta335 = (ar).pos;
  __auto_type _ta336 = syms;
  __auto_type _ta337 = vtypes;
  __auto_type _ta338 = (ar).counter;
  __auto_type _ta339 = dirt_str_concat(dirt_str_concat("((uint64_t)(", lhs_expr), "))");
  __auto_type _ta340 = "U64";
  __auto_type _ta341 = st;
  __auto_type _ta342 = "";
  fuel = _ta332;
  mode = _ta333;
  ts = _ta334;
  pos = _ta335;
  syms = _ta336;
  vtypes = _ta337;
  counter = _ta338;
  lhs_expr = _ta339;
  lhs_ty = _ta340;
  lhs_stmts = _ta341;
  aux_s = _ta342;
  goto _tco;
    _if370 = (ExprRes){0};
  } else {
  ExprRes _if369 = {0};
  if (dirt_str_eq(mname, "to_i64")) {
  uint64_t _sa343 = (uint64_t)(fuel);
  uint64_t _sb344 = (uint64_t)(1ULL);
  __auto_type _ta345 = ((_sa343 < _sb344) ? (uint64_t)0 : (uint64_t)(_sa343 - _sb344));
  __auto_type _ta346 = 11ULL;
  __auto_type _ta347 = ts;
  __auto_type _ta348 = (ar).pos;
  __auto_type _ta349 = syms;
  __auto_type _ta350 = vtypes;
  __auto_type _ta351 = (ar).counter;
  __auto_type _ta352 = dirt_str_concat(dirt_str_concat("((int64_t)(", lhs_expr), "))");
  __auto_type _ta353 = "I64";
  __auto_type _ta354 = st;
  __auto_type _ta355 = "";
  fuel = _ta345;
  mode = _ta346;
  ts = _ta347;
  pos = _ta348;
  syms = _ta349;
  vtypes = _ta350;
  counter = _ta351;
  lhs_expr = _ta352;
  lhs_ty = _ta353;
  lhs_stmts = _ta354;
  aux_s = _ta355;
  goto _tco;
    _if369 = (ExprRes){0};
  } else {
  uint64_t _sa356 = (uint64_t)(fuel);
  uint64_t _sb357 = (uint64_t)(1ULL);
  __auto_type _ta358 = ((_sa356 < _sb357) ? (uint64_t)0 : (uint64_t)(_sa356 - _sb357));
  __auto_type _ta359 = 11ULL;
  __auto_type _ta360 = ts;
  __auto_type _ta361 = (ar).pos;
  __auto_type _ta362 = syms;
  __auto_type _ta363 = vtypes;
  __auto_type _ta364 = (ar).counter;
  __auto_type _ta365 = dirt_str_concat(dirt_str_concat("((uint64_t)(", lhs_expr), "))");
  __auto_type _ta366 = "Nat";
  __auto_type _ta367 = st;
  __auto_type _ta368 = "";
  fuel = _ta358;
  mode = _ta359;
  ts = _ta360;
  pos = _ta361;
  syms = _ta362;
  vtypes = _ta363;
  counter = _ta364;
  lhs_expr = _ta365;
  lhs_ty = _ta366;
  lhs_stmts = _ta367;
  aux_s = _ta368;
  goto _tco;
    _if369 = (ExprRes){0};
  }
    _if370 = _if369;
  }
    _if371 = _if370;
  }
    _if372 = _if371;
  }
    _if937 = _if372;
  } else {
  ExprRes _if936 = {0};
  if (dirt_str_eq(mname, "concat")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_concat(", lhs_expr), ", "), a0), ")");
  uint64_t _sa373 = (uint64_t)(fuel);
  uint64_t _sb374 = (uint64_t)(1ULL);
  __auto_type _ta375 = ((_sa373 < _sb374) ? (uint64_t)0 : (uint64_t)(_sa373 - _sb374));
  __auto_type _ta376 = 11ULL;
  __auto_type _ta377 = ts;
  __auto_type _ta378 = (ar).pos;
  __auto_type _ta379 = syms;
  __auto_type _ta380 = vtypes;
  __auto_type _ta381 = (ar).counter;
  __auto_type _ta382 = call;
  __auto_type _ta383 = "String";
  __auto_type _ta384 = st;
  __auto_type _ta385 = "";
  fuel = _ta375;
  mode = _ta376;
  ts = _ta377;
  pos = _ta378;
  syms = _ta379;
  vtypes = _ta380;
  counter = _ta381;
  lhs_expr = _ta382;
  lhs_ty = _ta383;
  lhs_stmts = _ta384;
  aux_s = _ta385;
  goto _tco;
    _if936 = (ExprRes){0};
  } else {
  ExprRes _if935 = {0};
  if (dirt_str_eq(mname, "slice")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_slice(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa386 = (uint64_t)(fuel);
  uint64_t _sb387 = (uint64_t)(1ULL);
  __auto_type _ta388 = ((_sa386 < _sb387) ? (uint64_t)0 : (uint64_t)(_sa386 - _sb387));
  __auto_type _ta389 = 11ULL;
  __auto_type _ta390 = ts;
  __auto_type _ta391 = (ar).pos;
  __auto_type _ta392 = syms;
  __auto_type _ta393 = vtypes;
  __auto_type _ta394 = (ar).counter;
  __auto_type _ta395 = call;
  __auto_type _ta396 = "String";
  __auto_type _ta397 = st;
  __auto_type _ta398 = "";
  fuel = _ta388;
  mode = _ta389;
  ts = _ta390;
  pos = _ta391;
  syms = _ta392;
  vtypes = _ta393;
  counter = _ta394;
  lhs_expr = _ta395;
  lhs_ty = _ta396;
  lhs_stmts = _ta397;
  aux_s = _ta398;
  goto _tco;
    _if935 = (ExprRes){0};
  } else {
  ExprRes _if934 = {0};
  if (dirt_str_eq(mname, "contains")) {
  const char* _if399 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if399 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_contains(", lhs_expr), ", "), a0), ")");
  } else {
    _if399 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_contains(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if399;
  uint64_t _sa400 = (uint64_t)(fuel);
  uint64_t _sb401 = (uint64_t)(1ULL);
  __auto_type _ta402 = ((_sa400 < _sb401) ? (uint64_t)0 : (uint64_t)(_sa400 - _sb401));
  __auto_type _ta403 = 11ULL;
  __auto_type _ta404 = ts;
  __auto_type _ta405 = (ar).pos;
  __auto_type _ta406 = syms;
  __auto_type _ta407 = vtypes;
  __auto_type _ta408 = (ar).counter;
  __auto_type _ta409 = call;
  __auto_type _ta410 = "Bool";
  __auto_type _ta411 = st;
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
    _if934 = (ExprRes){0};
  } else {
  ExprRes _if933 = {0};
  if (dirt_str_eq(mname, "starts_with")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_starts_with(", lhs_expr), ", "), a0), ")");
  uint64_t _sa413 = (uint64_t)(fuel);
  uint64_t _sb414 = (uint64_t)(1ULL);
  __auto_type _ta415 = ((_sa413 < _sb414) ? (uint64_t)0 : (uint64_t)(_sa413 - _sb414));
  __auto_type _ta416 = 11ULL;
  __auto_type _ta417 = ts;
  __auto_type _ta418 = (ar).pos;
  __auto_type _ta419 = syms;
  __auto_type _ta420 = vtypes;
  __auto_type _ta421 = (ar).counter;
  __auto_type _ta422 = call;
  __auto_type _ta423 = "Bool";
  __auto_type _ta424 = st;
  __auto_type _ta425 = "";
  fuel = _ta415;
  mode = _ta416;
  ts = _ta417;
  pos = _ta418;
  syms = _ta419;
  vtypes = _ta420;
  counter = _ta421;
  lhs_expr = _ta422;
  lhs_ty = _ta423;
  lhs_stmts = _ta424;
  aux_s = _ta425;
  goto _tco;
    _if933 = (ExprRes){0};
  } else {
  ExprRes _if932 = {0};
  if (dirt_str_eq(mname, "strip_quoted")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_strip_quoted(", lhs_expr), ")");
  uint64_t _sa426 = (uint64_t)(fuel);
  uint64_t _sb427 = (uint64_t)(1ULL);
  __auto_type _ta428 = ((_sa426 < _sb427) ? (uint64_t)0 : (uint64_t)(_sa426 - _sb427));
  __auto_type _ta429 = 11ULL;
  __auto_type _ta430 = ts;
  __auto_type _ta431 = (ar).pos;
  __auto_type _ta432 = syms;
  __auto_type _ta433 = vtypes;
  __auto_type _ta434 = (ar).counter;
  __auto_type _ta435 = call;
  __auto_type _ta436 = "String";
  __auto_type _ta437 = st;
  __auto_type _ta438 = "";
  fuel = _ta428;
  mode = _ta429;
  ts = _ta430;
  pos = _ta431;
  syms = _ta432;
  vtypes = _ta433;
  counter = _ta434;
  lhs_expr = _ta435;
  lhs_ty = _ta436;
  lhs_stmts = _ta437;
  aux_s = _ta438;
  goto _tco;
    _if932 = (ExprRes){0};
  } else {
  ExprRes _if931 = {0};
  if (dirt_str_eq(mname, "is_uint")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_is_uint(", lhs_expr), ")");
  uint64_t _sa439 = (uint64_t)(fuel);
  uint64_t _sb440 = (uint64_t)(1ULL);
  __auto_type _ta441 = ((_sa439 < _sb440) ? (uint64_t)0 : (uint64_t)(_sa439 - _sb440));
  __auto_type _ta442 = 11ULL;
  __auto_type _ta443 = ts;
  __auto_type _ta444 = (ar).pos;
  __auto_type _ta445 = syms;
  __auto_type _ta446 = vtypes;
  __auto_type _ta447 = (ar).counter;
  __auto_type _ta448 = call;
  __auto_type _ta449 = "Bool";
  __auto_type _ta450 = st;
  __auto_type _ta451 = "";
  fuel = _ta441;
  mode = _ta442;
  ts = _ta443;
  pos = _ta444;
  syms = _ta445;
  vtypes = _ta446;
  counter = _ta447;
  lhs_expr = _ta448;
  lhs_ty = _ta449;
  lhs_stmts = _ta450;
  aux_s = _ta451;
  goto _tco;
    _if931 = (ExprRes){0};
  } else {
  ExprRes _if930 = {0};
  if (dirt_str_eq(mname, "extract_between")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_extract_between(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa452 = (uint64_t)(fuel);
  uint64_t _sb453 = (uint64_t)(1ULL);
  __auto_type _ta454 = ((_sa452 < _sb453) ? (uint64_t)0 : (uint64_t)(_sa452 - _sb453));
  __auto_type _ta455 = 11ULL;
  __auto_type _ta456 = ts;
  __auto_type _ta457 = (ar).pos;
  __auto_type _ta458 = syms;
  __auto_type _ta459 = vtypes;
  __auto_type _ta460 = (ar).counter;
  __auto_type _ta461 = call;
  __auto_type _ta462 = "String";
  __auto_type _ta463 = st;
  __auto_type _ta464 = "";
  fuel = _ta454;
  mode = _ta455;
  ts = _ta456;
  pos = _ta457;
  syms = _ta458;
  vtypes = _ta459;
  counter = _ta460;
  lhs_expr = _ta461;
  lhs_ty = _ta462;
  lhs_stmts = _ta463;
  aux_s = _ta464;
  goto _tco;
    _if930 = (ExprRes){0};
  } else {
  ExprRes _if929 = {0};
  if (dirt_str_eq(mname, "byte_at")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_byte_at(", lhs_expr), ", "), a0), ")");
  uint64_t _sa465 = (uint64_t)(fuel);
  uint64_t _sb466 = (uint64_t)(1ULL);
  __auto_type _ta467 = ((_sa465 < _sb466) ? (uint64_t)0 : (uint64_t)(_sa465 - _sb466));
  __auto_type _ta468 = 11ULL;
  __auto_type _ta469 = ts;
  __auto_type _ta470 = (ar).pos;
  __auto_type _ta471 = syms;
  __auto_type _ta472 = vtypes;
  __auto_type _ta473 = (ar).counter;
  __auto_type _ta474 = call;
  __auto_type _ta475 = "U64";
  __auto_type _ta476 = st;
  __auto_type _ta477 = "";
  fuel = _ta467;
  mode = _ta468;
  ts = _ta469;
  pos = _ta470;
  syms = _ta471;
  vtypes = _ta472;
  counter = _ta473;
  lhs_expr = _ta474;
  lhs_ty = _ta475;
  lhs_stmts = _ta476;
  aux_s = _ta477;
  goto _tco;
    _if929 = (ExprRes){0};
  } else {
  ExprRes _if928 = {0};
  if (dirt_str_eq(mname, "escape_c")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_escape_c(", lhs_expr), ")");
  uint64_t _sa478 = (uint64_t)(fuel);
  uint64_t _sb479 = (uint64_t)(1ULL);
  __auto_type _ta480 = ((_sa478 < _sb479) ? (uint64_t)0 : (uint64_t)(_sa478 - _sb479));
  __auto_type _ta481 = 11ULL;
  __auto_type _ta482 = ts;
  __auto_type _ta483 = (ar).pos;
  __auto_type _ta484 = syms;
  __auto_type _ta485 = vtypes;
  __auto_type _ta486 = (ar).counter;
  __auto_type _ta487 = call;
  __auto_type _ta488 = "String";
  __auto_type _ta489 = st;
  __auto_type _ta490 = "";
  fuel = _ta480;
  mode = _ta481;
  ts = _ta482;
  pos = _ta483;
  syms = _ta484;
  vtypes = _ta485;
  counter = _ta486;
  lhs_expr = _ta487;
  lhs_ty = _ta488;
  lhs_stmts = _ta489;
  aux_s = _ta490;
  goto _tco;
    _if928 = (ExprRes){0};
  } else {
  ExprRes _if927 = {0};
  if (dirt_str_eq(mname, "json_escape")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_json_escape(", lhs_expr), ")");
  uint64_t _sa491 = (uint64_t)(fuel);
  uint64_t _sb492 = (uint64_t)(1ULL);
  __auto_type _ta493 = ((_sa491 < _sb492) ? (uint64_t)0 : (uint64_t)(_sa491 - _sb492));
  __auto_type _ta494 = 11ULL;
  __auto_type _ta495 = ts;
  __auto_type _ta496 = (ar).pos;
  __auto_type _ta497 = syms;
  __auto_type _ta498 = vtypes;
  __auto_type _ta499 = (ar).counter;
  __auto_type _ta500 = call;
  __auto_type _ta501 = "String";
  __auto_type _ta502 = st;
  __auto_type _ta503 = "";
  fuel = _ta493;
  mode = _ta494;
  ts = _ta495;
  pos = _ta496;
  syms = _ta497;
  vtypes = _ta498;
  counter = _ta499;
  lhs_expr = _ta500;
  lhs_ty = _ta501;
  lhs_stmts = _ta502;
  aux_s = _ta503;
  goto _tco;
    _if927 = (ExprRes){0};
  } else {
  ExprRes _if926 = {0};
  if (dirt_str_eq(mname, "to_str")) {
  const char* _if504 = {0};
  if (dirt_str_eq(lhs_ty, "F64")) {
    _if504 = dirt_str_concat(dirt_str_concat("dirt_f64_to_str(", lhs_expr), ")");
  } else {
    _if504 = dirt_str_concat(dirt_str_concat("dirt_u64_to_str((uint64_t)(", lhs_expr), "))");
  }
  __auto_type call = _if504;
  uint64_t _sa505 = (uint64_t)(fuel);
  uint64_t _sb506 = (uint64_t)(1ULL);
  __auto_type _ta507 = ((_sa505 < _sb506) ? (uint64_t)0 : (uint64_t)(_sa505 - _sb506));
  __auto_type _ta508 = 11ULL;
  __auto_type _ta509 = ts;
  __auto_type _ta510 = (ar).pos;
  __auto_type _ta511 = syms;
  __auto_type _ta512 = vtypes;
  __auto_type _ta513 = (ar).counter;
  __auto_type _ta514 = call;
  __auto_type _ta515 = "String";
  __auto_type _ta516 = st;
  __auto_type _ta517 = "";
  fuel = _ta507;
  mode = _ta508;
  ts = _ta509;
  pos = _ta510;
  syms = _ta511;
  vtypes = _ta512;
  counter = _ta513;
  lhs_expr = _ta514;
  lhs_ty = _ta515;
  lhs_stmts = _ta516;
  aux_s = _ta517;
  goto _tco;
    _if926 = (ExprRes){0};
  } else {
  ExprRes _if925 = {0};
  if ((dirt_str_eq(lhs_ty, "Tape") && (((dirt_str_eq(mname, "next_u64") || dirt_str_eq(mname, "next_bool")) || dirt_str_eq(mname, "next_u8"))))) {
  ExprRes _if558 = {0};
  if (dirt_str_eq(mname, "next_u64")) {
  uint64_t _sa518 = (uint64_t)(fuel);
  uint64_t _sb519 = (uint64_t)(1ULL);
  __auto_type _ta520 = ((_sa518 < _sb519) ? (uint64_t)0 : (uint64_t)(_sa518 - _sb519));
  __auto_type _ta521 = 11ULL;
  __auto_type _ta522 = ts;
  __auto_type _ta523 = (ar).pos;
  __auto_type _ta524 = syms;
  __auto_type _ta525 = vtypes;
  __auto_type _ta526 = (ar).counter;
  __auto_type _ta527 = dirt_str_concat(dirt_str_concat("dirt_tape_next_u64(", lhs_expr), ")");
  __auto_type _ta528 = "U64";
  __auto_type _ta529 = st;
  __auto_type _ta530 = "";
  fuel = _ta520;
  mode = _ta521;
  ts = _ta522;
  pos = _ta523;
  syms = _ta524;
  vtypes = _ta525;
  counter = _ta526;
  lhs_expr = _ta527;
  lhs_ty = _ta528;
  lhs_stmts = _ta529;
  aux_s = _ta530;
  goto _tco;
    _if558 = (ExprRes){0};
  } else {
  ExprRes _if557 = {0};
  if (dirt_str_eq(mname, "next_bool")) {
  uint64_t _sa531 = (uint64_t)(fuel);
  uint64_t _sb532 = (uint64_t)(1ULL);
  __auto_type _ta533 = ((_sa531 < _sb532) ? (uint64_t)0 : (uint64_t)(_sa531 - _sb532));
  __auto_type _ta534 = 11ULL;
  __auto_type _ta535 = ts;
  __auto_type _ta536 = (ar).pos;
  __auto_type _ta537 = syms;
  __auto_type _ta538 = vtypes;
  __auto_type _ta539 = (ar).counter;
  __auto_type _ta540 = dirt_str_concat(dirt_str_concat("dirt_tape_next_bool(", lhs_expr), ")");
  __auto_type _ta541 = "Bool";
  __auto_type _ta542 = st;
  __auto_type _ta543 = "";
  fuel = _ta533;
  mode = _ta534;
  ts = _ta535;
  pos = _ta536;
  syms = _ta537;
  vtypes = _ta538;
  counter = _ta539;
  lhs_expr = _ta540;
  lhs_ty = _ta541;
  lhs_stmts = _ta542;
  aux_s = _ta543;
  goto _tco;
    _if557 = (ExprRes){0};
  } else {
  uint64_t _sa544 = (uint64_t)(fuel);
  uint64_t _sb545 = (uint64_t)(1ULL);
  __auto_type _ta546 = ((_sa544 < _sb545) ? (uint64_t)0 : (uint64_t)(_sa544 - _sb545));
  __auto_type _ta547 = 11ULL;
  __auto_type _ta548 = ts;
  __auto_type _ta549 = (ar).pos;
  __auto_type _ta550 = syms;
  __auto_type _ta551 = vtypes;
  __auto_type _ta552 = (ar).counter;
  __auto_type _ta553 = dirt_str_concat(dirt_str_concat("dirt_tape_next_u8(", lhs_expr), ")");
  __auto_type _ta554 = "U8";
  __auto_type _ta555 = st;
  __auto_type _ta556 = "";
  fuel = _ta546;
  mode = _ta547;
  ts = _ta548;
  pos = _ta549;
  syms = _ta550;
  vtypes = _ta551;
  counter = _ta552;
  lhs_expr = _ta553;
  lhs_ty = _ta554;
  lhs_stmts = _ta555;
  aux_s = _ta556;
  goto _tco;
    _if557 = (ExprRes){0};
  }
    _if558 = _if557;
  }
    _if925 = _if558;
  } else {
  ExprRes _if924 = {0};
  if (dirt_str_eq(mname, "unbox")) {
  ExprRes _if573 = {0};
  if ((dirt_str_starts_with(lhs_ty, "Box<") == false)) {
  ExprRes _st559 = {0};
  _st559.pos = (ar).pos;
  _st559.stmts = "";
  _st559.expr = "0";
  _st559.ty = "U64";
  _st559.counter = (ar).counter;
  _st559.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("unbox() requires Box<T>, got '", lhs_ty), "'"), "");
    _if573 = _st559;
  } else {
  __auto_type inner = fn_u__box_inner(lhs_ty);
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(*(", fn_u__c_type_of(inner)), "*)("), lhs_expr), "))");
  uint64_t _sa560 = (uint64_t)(fuel);
  uint64_t _sb561 = (uint64_t)(1ULL);
  __auto_type _ta562 = ((_sa560 < _sb561) ? (uint64_t)0 : (uint64_t)(_sa560 - _sb561));
  __auto_type _ta563 = 11ULL;
  __auto_type _ta564 = ts;
  __auto_type _ta565 = (ar).pos;
  __auto_type _ta566 = syms;
  __auto_type _ta567 = vtypes;
  __auto_type _ta568 = (ar).counter;
  __auto_type _ta569 = call;
  __auto_type _ta570 = inner;
  __auto_type _ta571 = st;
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
    _if924 = _if573;
  } else {
  ExprRes _if923 = {0};
  if (dirt_str_eq(mname, "trace")) {
  ExprRes _if588 = {0};
  if ((dirt_map_contains((syms).struct_fields, dirt_str_concat("$err_root:", lhs_ty)) == false)) {
  ExprRes _st574 = {0};
  _st574.pos = (ar).pos;
  _st574.stmts = "";
  _st574.expr = "0";
  _st574.ty = "U64";
  _st574.counter = (ar).counter;
  _st574.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("trace() requires an error value, got '", lhs_ty), "'"), "");
    _if588 = _st574;
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_trace_format((", lhs_expr), ")._trace_node)");
  uint64_t _sa575 = (uint64_t)(fuel);
  uint64_t _sb576 = (uint64_t)(1ULL);
  __auto_type _ta577 = ((_sa575 < _sb576) ? (uint64_t)0 : (uint64_t)(_sa575 - _sb576));
  __auto_type _ta578 = 11ULL;
  __auto_type _ta579 = ts;
  __auto_type _ta580 = (ar).pos;
  __auto_type _ta581 = syms;
  __auto_type _ta582 = vtypes;
  __auto_type _ta583 = (ar).counter;
  __auto_type _ta584 = call;
  __auto_type _ta585 = "String";
  __auto_type _ta586 = st;
  __auto_type _ta587 = "";
  fuel = _ta577;
  mode = _ta578;
  ts = _ta579;
  pos = _ta580;
  syms = _ta581;
  vtypes = _ta582;
  counter = _ta583;
  lhs_expr = _ta584;
  lhs_ty = _ta585;
  lhs_stmts = _ta586;
  aux_s = _ta587;
  goto _tco;
    _if588 = (ExprRes){0};
  }
    _if923 = _if588;
  } else {
  ExprRes _if922 = {0};
  if ((dirt_str_eq(mname, "ctx") && dirt_str_starts_with(lhs_ty, "Result<"))) {
  __auto_type arg_pos = ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL)));
  __auto_type arg_k = dirt_array_get_u64((ts).kinds, arg_pos);
  __auto_type arg_tok = dirt_array_get_str((ts).texts, arg_pos);
  __auto_type is_safe_lit = (arg_k == 3ULL);
  __auto_type is_pub_arg = (dirt_map_contains(vtypes, dirt_str_concat("$public:", arg_tok)) && (dirt_map_contains(vtypes, dirt_str_concat("$secret:", arg_tok)) == false));
  const char* _if589 = {0};
  if ((is_safe_lit || is_pub_arg)) {
    _if589 = a0;
  } else {
    _if589 = "\"<REDACTED>\"";
  }
  __auto_type msg_expr = _if589;
  __auto_type cv = dirt_str_concat("_ctx", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type cfn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type cln = dirt_u64_to_str((uint64_t)(dirt_array_get_u64((ts).lines, pos)));
  __auto_type cst = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  __auto_type "), cv), " = "), lhs_expr), ";\n"), "  if (!"), cv), ".is_ok) { "), cv), ".data.err._trace_node = dirt_trace_push("), cv), ".data.err._trace_node, \""), cfn), "\", "), cln), "U, "), msg_expr), "); }\n");
  uint64_t _sa590 = (uint64_t)(fuel);
  uint64_t _sb591 = (uint64_t)(1ULL);
  __auto_type _ta592 = ((_sa590 < _sb591) ? (uint64_t)0 : (uint64_t)(_sa590 - _sb591));
  __auto_type _ta593 = 11ULL;
  __auto_type _ta594 = ts;
  __auto_type _ta595 = (ar).pos;
  __auto_type _ta596 = syms;
  __auto_type _ta597 = vtypes;
  __auto_type _ta598 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta599 = cv;
  __auto_type _ta600 = lhs_ty;
  __auto_type _ta601 = cst;
  __auto_type _ta602 = "";
  fuel = _ta592;
  mode = _ta593;
  ts = _ta594;
  pos = _ta595;
  syms = _ta596;
  vtypes = _ta597;
  counter = _ta598;
  lhs_expr = _ta599;
  lhs_ty = _ta600;
  lhs_stmts = _ta601;
  aux_s = _ta602;
  goto _tco;
    _if922 = (ExprRes){0};
  } else {
  ExprRes _if921 = {0};
  if ((dirt_str_eq(lhs_ty, "F64") && (((((dirt_str_eq(mname, "add") || dirt_str_eq(mname, "sub")) || dirt_str_eq(mname, "mul")) || dirt_str_eq(mname, "div")) || dirt_str_eq(mname, "eq_bits"))))) {
  ExprRes _if632 = {0};
  if (dirt_str_eq(mname, "eq_bits")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_f64_eq_bits(", lhs_expr), ", "), a0), ")");
  uint64_t _sa603 = (uint64_t)(fuel);
  uint64_t _sb604 = (uint64_t)(1ULL);
  __auto_type _ta605 = ((_sa603 < _sb604) ? (uint64_t)0 : (uint64_t)(_sa603 - _sb604));
  __auto_type _ta606 = 11ULL;
  __auto_type _ta607 = ts;
  __auto_type _ta608 = (ar).pos;
  __auto_type _ta609 = syms;
  __auto_type _ta610 = vtypes;
  __auto_type _ta611 = (ar).counter;
  __auto_type _ta612 = call;
  __auto_type _ta613 = "Bool";
  __auto_type _ta614 = st;
  __auto_type _ta615 = "";
  fuel = _ta605;
  mode = _ta606;
  ts = _ta607;
  pos = _ta608;
  syms = _ta609;
  vtypes = _ta610;
  counter = _ta611;
  lhs_expr = _ta612;
  lhs_ty = _ta613;
  lhs_stmts = _ta614;
  aux_s = _ta615;
  goto _tco;
    _if632 = (ExprRes){0};
  } else {
  const char* _if618 = {0};
  if (dirt_str_eq(mname, "add")) {
    _if618 = "+";
  } else {
  const char* _if617 = {0};
  if (dirt_str_eq(mname, "sub")) {
    _if617 = "-";
  } else {
  const char* _if616 = {0};
  if (dirt_str_eq(mname, "mul")) {
    _if616 = "*";
  } else {
    _if616 = "/";
  }
    _if617 = _if616;
  }
    _if618 = _if617;
  }
  __auto_type op = _if618;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", lhs_expr), ") "), op), " ("), a0), "))");
  uint64_t _sa619 = (uint64_t)(fuel);
  uint64_t _sb620 = (uint64_t)(1ULL);
  __auto_type _ta621 = ((_sa619 < _sb620) ? (uint64_t)0 : (uint64_t)(_sa619 - _sb620));
  __auto_type _ta622 = 11ULL;
  __auto_type _ta623 = ts;
  __auto_type _ta624 = (ar).pos;
  __auto_type _ta625 = syms;
  __auto_type _ta626 = vtypes;
  __auto_type _ta627 = (ar).counter;
  __auto_type _ta628 = call;
  __auto_type _ta629 = "F64";
  __auto_type _ta630 = st;
  __auto_type _ta631 = "";
  fuel = _ta621;
  mode = _ta622;
  ts = _ta623;
  pos = _ta624;
  syms = _ta625;
  vtypes = _ta626;
  counter = _ta627;
  lhs_expr = _ta628;
  lhs_ty = _ta629;
  lhs_stmts = _ta630;
  aux_s = _ta631;
  goto _tco;
    _if632 = (ExprRes){0};
  }
    _if921 = _if632;
  } else {
  ExprRes _if920 = {0};
  if ((dirt_str_eq(mname, "value") && dirt_map_contains((syms).struct_fields, dirt_str_concat("$ref_base:", lhs_ty)))) {
  __auto_type bty = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$ref_base:", lhs_ty));
  uint64_t _sa633 = (uint64_t)(fuel);
  uint64_t _sb634 = (uint64_t)(1ULL);
  __auto_type _ta635 = ((_sa633 < _sb634) ? (uint64_t)0 : (uint64_t)(_sa633 - _sb634));
  __auto_type _ta636 = 11ULL;
  __auto_type _ta637 = ts;
  __auto_type _ta638 = (ar).pos;
  __auto_type _ta639 = syms;
  __auto_type _ta640 = vtypes;
  __auto_type _ta641 = (ar).counter;
  __auto_type _ta642 = lhs_expr;
  __auto_type _ta643 = bty;
  __auto_type _ta644 = st;
  __auto_type _ta645 = "";
  fuel = _ta635;
  mode = _ta636;
  ts = _ta637;
  pos = _ta638;
  syms = _ta639;
  vtypes = _ta640;
  counter = _ta641;
  lhs_expr = _ta642;
  lhs_ty = _ta643;
  lhs_stmts = _ta644;
  aux_s = _ta645;
  goto _tco;
    _if920 = (ExprRes){0};
  } else {
  ExprRes _if919 = {0};
  if (dirt_str_eq(mname, "push")) {
  uint64_t _sa646 = (uint64_t)(fuel);
  uint64_t _sb647 = (uint64_t)(1ULL);
  __auto_type p_elem = fn_u__emit_expr(((_sa646 < _sb647) ? (uint64_t)0 : (uint64_t)(_sa646 - _sb647)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  __auto_type pe_ty = fn_u__resolve_concrete_ty((p_elem).ty);
  const char* _if648 = {0};
  if (dirt_str_eq(lhs_ty, "Array")) {
    _if648 = dirt_str_concat(dirt_str_concat("Array<", pe_ty), ">");
  } else {
    _if648 = lhs_ty;
  }
  __auto_type out_arr_ty = _if648;
  ExprRes _if677 = {0};
  if ((((!dirt_str_eq(lhs_ty, "Array")) && (!dirt_str_eq(lhs_ty, dirt_str_concat(dirt_str_concat("Array<", pe_ty), ">")))) && (((dirt_str_eq(lhs_ty, "Array<U64>") && fn_u__types_compat("U64", (p_elem).ty))) == false))) {
  ExprRes _st649 = {0};
  _st649.pos = (ar).pos;
  _st649.stmts = "";
  _st649.expr = "0";
  _st649.ty = "U64";
  _st649.counter = (ar).counter;
  _st649.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("push element type '", (p_elem).ty), "' does not match '"), lhs_ty), "'"), "");
    _if677 = _st649;
  } else {
  ExprRes _if676 = {0};
  if (fn_u__is_boxed_elem_ty(pe_ty)) {
  __auto_type bx = dirt_str_concat("_abx", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type ecty = fn_u__c_type_of(pe_ty);
  __auto_type bst = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  "), ecty), "* "), bx), " = ("), ecty), "*)dirt_rc_alloc_drop(sizeof("), ecty), "), NULL); *"), bx), " = "), a0), ";\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_push(", lhs_expr), ", (uint64_t)(uintptr_t)"), bx), ")");
  uint64_t _sa650 = (uint64_t)(fuel);
  uint64_t _sb651 = (uint64_t)(1ULL);
  __auto_type _ta652 = ((_sa650 < _sb651) ? (uint64_t)0 : (uint64_t)(_sa650 - _sb651));
  __auto_type _ta653 = 11ULL;
  __auto_type _ta654 = ts;
  __auto_type _ta655 = (ar).pos;
  __auto_type _ta656 = syms;
  __auto_type _ta657 = vtypes;
  __auto_type _ta658 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta659 = call;
  __auto_type _ta660 = out_arr_ty;
  __auto_type _ta661 = bst;
  __auto_type _ta662 = "";
  fuel = _ta652;
  mode = _ta653;
  ts = _ta654;
  pos = _ta655;
  syms = _ta656;
  vtypes = _ta657;
  counter = _ta658;
  lhs_expr = _ta659;
  lhs_ty = _ta660;
  lhs_stmts = _ta661;
  aux_s = _ta662;
  goto _tco;
    _if676 = (ExprRes){0};
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_push(", lhs_expr), ", (uint64_t)(uintptr_t)("), a0), "))");
  uint64_t _sa663 = (uint64_t)(fuel);
  uint64_t _sb664 = (uint64_t)(1ULL);
  __auto_type _ta665 = ((_sa663 < _sb664) ? (uint64_t)0 : (uint64_t)(_sa663 - _sb664));
  __auto_type _ta666 = 11ULL;
  __auto_type _ta667 = ts;
  __auto_type _ta668 = (ar).pos;
  __auto_type _ta669 = syms;
  __auto_type _ta670 = vtypes;
  __auto_type _ta671 = (ar).counter;
  __auto_type _ta672 = call;
  __auto_type _ta673 = out_arr_ty;
  __auto_type _ta674 = st;
  __auto_type _ta675 = "";
  fuel = _ta665;
  mode = _ta666;
  ts = _ta667;
  pos = _ta668;
  syms = _ta669;
  vtypes = _ta670;
  counter = _ta671;
  lhs_expr = _ta672;
  lhs_ty = _ta673;
  lhs_stmts = _ta674;
  aux_s = _ta675;
  goto _tco;
    _if676 = (ExprRes){0};
  }
    _if677 = _if676;
  }
    _if919 = _if677;
  } else {
  ExprRes _if918 = {0};
  if (dirt_str_eq(mname, "set")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_set(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa678 = (uint64_t)(fuel);
  uint64_t _sb679 = (uint64_t)(1ULL);
  __auto_type _ta680 = ((_sa678 < _sb679) ? (uint64_t)0 : (uint64_t)(_sa678 - _sb679));
  __auto_type _ta681 = 11ULL;
  __auto_type _ta682 = ts;
  __auto_type _ta683 = (ar).pos;
  __auto_type _ta684 = syms;
  __auto_type _ta685 = vtypes;
  __auto_type _ta686 = (ar).counter;
  __auto_type _ta687 = call;
  __auto_type _ta688 = lhs_ty;
  __auto_type _ta689 = st;
  __auto_type _ta690 = "";
  fuel = _ta680;
  mode = _ta681;
  ts = _ta682;
  pos = _ta683;
  syms = _ta684;
  vtypes = _ta685;
  counter = _ta686;
  lhs_expr = _ta687;
  lhs_ty = _ta688;
  lhs_stmts = _ta689;
  aux_s = _ta690;
  goto _tco;
    _if918 = (ExprRes){0};
  } else {
  ExprRes _if917 = {0};
  if (dirt_str_eq(mname, "insert")) {
  uint64_t _sa691 = (uint64_t)(fuel);
  uint64_t _sb692 = (uint64_t)(1ULL);
  __auto_type p_k = fn_u__emit_expr(((_sa691 < _sb692) ? (uint64_t)0 : (uint64_t)(_sa691 - _sb692)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  uint64_t _sa693 = (uint64_t)(fuel);
  uint64_t _sb694 = (uint64_t)(1ULL);
  uint64_t _if695 = {0};
  if ((dirt_array_get_u64((ts).kinds, (p_k).pos) == 10ULL)) {
    _if695 = ((uint64_t)((uint64_t)((p_k).pos) + (uint64_t)(1ULL)));
  } else {
    _if695 = (p_k).pos;
  }
  __auto_type p_v = fn_u__emit_expr(((_sa693 < _sb694) ? (uint64_t)0 : (uint64_t)(_sa693 - _sb694)), 1ULL, ts, _if695, syms, vtypes, (p_k).counter, "", "", "", "");
  __auto_type pv_ty = fn_u__resolve_concrete_ty((p_v).ty);
  const char* _if696 = {0};
  if (dirt_str_eq(lhs_ty, "Map")) {
    _if696 = dirt_str_concat(dirt_str_concat("Map<String,", pv_ty), ">");
  } else {
    _if696 = lhs_ty;
  }
  __auto_type out_mty = _if696;
  ExprRes _if723 = {0};
  if (fn_u__is_boxed_elem_ty(pv_ty)) {
  __auto_type bx = dirt_str_concat("_mbx", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vcty = fn_u__c_type_of(pv_ty);
  __auto_type bst = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  "), vcty), "* "), bx), " = ("), vcty), "*)dirt_rc_alloc_drop(sizeof("), vcty), "), NULL); *"), bx), " = "), a1), ";\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_insert(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)"), bx), ")");
  uint64_t _sa697 = (uint64_t)(fuel);
  uint64_t _sb698 = (uint64_t)(1ULL);
  __auto_type _ta699 = ((_sa697 < _sb698) ? (uint64_t)0 : (uint64_t)(_sa697 - _sb698));
  __auto_type _ta700 = 11ULL;
  __auto_type _ta701 = ts;
  __auto_type _ta702 = (ar).pos;
  __auto_type _ta703 = syms;
  __auto_type _ta704 = vtypes;
  __auto_type _ta705 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta706 = call;
  __auto_type _ta707 = out_mty;
  __auto_type _ta708 = bst;
  __auto_type _ta709 = "";
  fuel = _ta699;
  mode = _ta700;
  ts = _ta701;
  pos = _ta702;
  syms = _ta703;
  vtypes = _ta704;
  counter = _ta705;
  lhs_expr = _ta706;
  lhs_ty = _ta707;
  lhs_stmts = _ta708;
  aux_s = _ta709;
  goto _tco;
    _if723 = (ExprRes){0};
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_insert(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa710 = (uint64_t)(fuel);
  uint64_t _sb711 = (uint64_t)(1ULL);
  __auto_type _ta712 = ((_sa710 < _sb711) ? (uint64_t)0 : (uint64_t)(_sa710 - _sb711));
  __auto_type _ta713 = 11ULL;
  __auto_type _ta714 = ts;
  __auto_type _ta715 = (ar).pos;
  __auto_type _ta716 = syms;
  __auto_type _ta717 = vtypes;
  __auto_type _ta718 = (ar).counter;
  __auto_type _ta719 = call;
  __auto_type _ta720 = out_mty;
  __auto_type _ta721 = st;
  __auto_type _ta722 = "";
  fuel = _ta712;
  mode = _ta713;
  ts = _ta714;
  pos = _ta715;
  syms = _ta716;
  vtypes = _ta717;
  counter = _ta718;
  lhs_expr = _ta719;
  lhs_ty = _ta720;
  lhs_stmts = _ta721;
  aux_s = _ta722;
  goto _tco;
    _if723 = (ExprRes){0};
  }
    _if917 = _if723;
  } else {
  ExprRes _if916 = {0};
  if ((dirt_str_eq(mname, "get") && ((dirt_str_starts_with(lhs_ty, "Array<") || dirt_str_starts_with(lhs_ty, "Map<"))))) {
  __auto_type is_m = dirt_str_starts_with(lhs_ty, "Map<");
  const char* _if724 = {0};
  if (is_m) {
    _if724 = fn_u__map_val_ty(lhs_ty);
  } else {
    _if724 = fn_u__arr_inner(lhs_ty);
  }
  __auto_type ety = _if724;
  const char* _if725 = {0};
  if (is_m) {
    _if725 = "dirt_map_get_u64(";
  } else {
    _if725 = "dirt_array_get_u64(";
  }
  __auto_type raw_fn = _if725;
  const char* _if726 = {0};
  if (is_m) {
    _if726 = "dirt_map_get_str(";
  } else {
    _if726 = "dirt_array_get_str(";
  }
  __auto_type str_fn = _if726;
  const char* _if728 = {0};
  if (dirt_str_eq(ety, "String")) {
    _if728 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(str_fn, lhs_expr), ", "), a0), ")");
  } else {
  const char* _if727 = {0};
  if (fn_u__is_boxed_elem_ty(ety)) {
    _if727 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(*(", fn_u__c_type_of(ety)), "*)(uintptr_t)"), raw_fn), lhs_expr), ", "), a0), "))");
  } else {
    _if727 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", fn_u__c_type_of(ety)), ")"), raw_fn), lhs_expr), ", "), a0), "))");
  }
    _if728 = _if727;
  }
  __auto_type call = _if728;
  uint64_t _sa729 = (uint64_t)(fuel);
  uint64_t _sb730 = (uint64_t)(1ULL);
  __auto_type _ta731 = ((_sa729 < _sb730) ? (uint64_t)0 : (uint64_t)(_sa729 - _sb730));
  __auto_type _ta732 = 11ULL;
  __auto_type _ta733 = ts;
  __auto_type _ta734 = (ar).pos;
  __auto_type _ta735 = syms;
  __auto_type _ta736 = vtypes;
  __auto_type _ta737 = (ar).counter;
  __auto_type _ta738 = call;
  __auto_type _ta739 = ety;
  __auto_type _ta740 = st;
  __auto_type _ta741 = "";
  fuel = _ta731;
  mode = _ta732;
  ts = _ta733;
  pos = _ta734;
  syms = _ta735;
  vtypes = _ta736;
  counter = _ta737;
  lhs_expr = _ta738;
  lhs_ty = _ta739;
  lhs_stmts = _ta740;
  aux_s = _ta741;
  goto _tco;
    _if916 = (ExprRes){0};
  } else {
  ExprRes _if915 = {0};
  if (dirt_str_eq(mname, "get_opt_u64")) {
  ExprRes _if757 = {0};
  if ((dirt_str_eq(lhs_ty, "Array<String>") || dirt_str_eq(lhs_ty, "Map<String,String>"))) {
  ExprRes _st742 = {0};
  _st742.pos = (ar).pos;
  _st742.stmts = "";
  _st742.expr = "0";
  _st742.ty = "U64";
  _st742.counter = (ar).counter;
  _st742.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_opt_u64 called on String collection '", lhs_ty), "'"), "use get_opt_str");
    _if757 = _st742;
  } else {
  __auto_type ov = dirt_str_concat("_go", dirt_u64_to_str((uint64_t)((ar).counter)));
  const char* _if743 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if743 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__U64 "), ov), " = {0}; if (dirt_map_contains("), lhs_expr), ", "), a0), ")) { "), ov), ".is_some = true; "), ov), ".val = dirt_map_get_u64("), lhs_expr), ", "), a0), "); }\n");
  } else {
    _if743 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__U64 "), ov), " = {0}; if ((uint64_t)("), a0), ") < dirt_array_len("), lhs_expr), ")) { "), ov), ".is_some = true; "), ov), ".val = dirt_array_get_u64("), lhs_expr), ", "), a0), "); }\n");
  }
  __auto_type st2 = _if743;
  uint64_t _sa744 = (uint64_t)(fuel);
  uint64_t _sb745 = (uint64_t)(1ULL);
  __auto_type _ta746 = ((_sa744 < _sb745) ? (uint64_t)0 : (uint64_t)(_sa744 - _sb745));
  __auto_type _ta747 = 11ULL;
  __auto_type _ta748 = ts;
  __auto_type _ta749 = (ar).pos;
  __auto_type _ta750 = syms;
  __auto_type _ta751 = vtypes;
  __auto_type _ta752 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta753 = ov;
  __auto_type _ta754 = "Option<U64>";
  __auto_type _ta755 = st2;
  __auto_type _ta756 = "";
  fuel = _ta746;
  mode = _ta747;
  ts = _ta748;
  pos = _ta749;
  syms = _ta750;
  vtypes = _ta751;
  counter = _ta752;
  lhs_expr = _ta753;
  lhs_ty = _ta754;
  lhs_stmts = _ta755;
  aux_s = _ta756;
  goto _tco;
    _if757 = (ExprRes){0};
  }
    _if915 = _if757;
  } else {
  ExprRes _if914 = {0};
  if (dirt_str_eq(mname, "get_opt_str")) {
  ExprRes _if773 = {0};
  if ((((dirt_str_eq(lhs_ty, "Array<U64>") || dirt_str_eq(lhs_ty, "Array<U32>")) || dirt_str_eq(lhs_ty, "Array<U8>")) || dirt_str_eq(lhs_ty, "Map<String,U64>"))) {
  ExprRes _st758 = {0};
  _st758.pos = (ar).pos;
  _st758.stmts = "";
  _st758.expr = "0";
  _st758.ty = "U64";
  _st758.counter = (ar).counter;
  _st758.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_opt_str called on integer collection '", lhs_ty), "'"), "use get_opt_u64");
    _if773 = _st758;
  } else {
  __auto_type ov = dirt_str_concat("_go", dirt_u64_to_str((uint64_t)((ar).counter)));
  const char* _if759 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if759 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__String "), ov), " = {0}; if (dirt_map_contains("), lhs_expr), ", "), a0), ")) { "), ov), ".is_some = true; "), ov), ".val = dirt_map_get_str("), lhs_expr), ", "), a0), "); }\n");
  } else {
    _if759 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__String "), ov), " = {0}; if ((uint64_t)("), a0), ") < dirt_array_len("), lhs_expr), ")) { "), ov), ".is_some = true; "), ov), ".val = dirt_array_get_str("), lhs_expr), ", "), a0), "); }\n");
  }
  __auto_type st2 = _if759;
  uint64_t _sa760 = (uint64_t)(fuel);
  uint64_t _sb761 = (uint64_t)(1ULL);
  __auto_type _ta762 = ((_sa760 < _sb761) ? (uint64_t)0 : (uint64_t)(_sa760 - _sb761));
  __auto_type _ta763 = 11ULL;
  __auto_type _ta764 = ts;
  __auto_type _ta765 = (ar).pos;
  __auto_type _ta766 = syms;
  __auto_type _ta767 = vtypes;
  __auto_type _ta768 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta769 = ov;
  __auto_type _ta770 = "Option<String>";
  __auto_type _ta771 = st2;
  __auto_type _ta772 = "";
  fuel = _ta762;
  mode = _ta763;
  ts = _ta764;
  pos = _ta765;
  syms = _ta766;
  vtypes = _ta767;
  counter = _ta768;
  lhs_expr = _ta769;
  lhs_ty = _ta770;
  lhs_stmts = _ta771;
  aux_s = _ta772;
  goto _tco;
    _if773 = (ExprRes){0};
  }
    _if914 = _if773;
  } else {
  ExprRes _if913 = {0};
  if (dirt_str_eq(mname, "get_u64")) {
  ExprRes _if789 = {0};
  if ((dirt_str_eq(lhs_ty, "Array<String>") || dirt_str_eq(lhs_ty, "Map<String,String>"))) {
  ExprRes _st774 = {0};
  _st774.pos = (ar).pos;
  _st774.stmts = "";
  _st774.expr = "0";
  _st774.ty = "U64";
  _st774.counter = (ar).counter;
  _st774.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_u64 called on String collection '", lhs_ty), "'"), "use get_str");
    _if789 = _st774;
  } else {
  const char* _if775 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if775 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_u64(", lhs_expr), ", "), a0), ")");
  } else {
    _if775 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_u64(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if775;
  uint64_t _sa776 = (uint64_t)(fuel);
  uint64_t _sb777 = (uint64_t)(1ULL);
  __auto_type _ta778 = ((_sa776 < _sb777) ? (uint64_t)0 : (uint64_t)(_sa776 - _sb777));
  __auto_type _ta779 = 11ULL;
  __auto_type _ta780 = ts;
  __auto_type _ta781 = (ar).pos;
  __auto_type _ta782 = syms;
  __auto_type _ta783 = vtypes;
  __auto_type _ta784 = (ar).counter;
  __auto_type _ta785 = call;
  __auto_type _ta786 = "U64";
  __auto_type _ta787 = st;
  __auto_type _ta788 = "";
  fuel = _ta778;
  mode = _ta779;
  ts = _ta780;
  pos = _ta781;
  syms = _ta782;
  vtypes = _ta783;
  counter = _ta784;
  lhs_expr = _ta785;
  lhs_ty = _ta786;
  lhs_stmts = _ta787;
  aux_s = _ta788;
  goto _tco;
    _if789 = (ExprRes){0};
  }
    _if913 = _if789;
  } else {
  ExprRes _if912 = {0};
  if (dirt_str_eq(mname, "get_str")) {
  ExprRes _if805 = {0};
  if ((((dirt_str_eq(lhs_ty, "Array<U64>") || dirt_str_eq(lhs_ty, "Array<U32>")) || dirt_str_eq(lhs_ty, "Array<U8>")) || dirt_str_eq(lhs_ty, "Map<String,U64>"))) {
  ExprRes _st790 = {0};
  _st790.pos = (ar).pos;
  _st790.stmts = "";
  _st790.expr = "0";
  _st790.ty = "U64";
  _st790.counter = (ar).counter;
  _st790.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_str called on integer collection '", lhs_ty), "'"), "use get_u64");
    _if805 = _st790;
  } else {
  const char* _if791 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if791 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_str(", lhs_expr), ", "), a0), ")");
  } else {
    _if791 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if791;
  uint64_t _sa792 = (uint64_t)(fuel);
  uint64_t _sb793 = (uint64_t)(1ULL);
  __auto_type _ta794 = ((_sa792 < _sb793) ? (uint64_t)0 : (uint64_t)(_sa792 - _sb793));
  __auto_type _ta795 = 11ULL;
  __auto_type _ta796 = ts;
  __auto_type _ta797 = (ar).pos;
  __auto_type _ta798 = syms;
  __auto_type _ta799 = vtypes;
  __auto_type _ta800 = (ar).counter;
  __auto_type _ta801 = call;
  __auto_type _ta802 = "String";
  __auto_type _ta803 = st;
  __auto_type _ta804 = "";
  fuel = _ta794;
  mode = _ta795;
  ts = _ta796;
  pos = _ta797;
  syms = _ta798;
  vtypes = _ta799;
  counter = _ta800;
  lhs_expr = _ta801;
  lhs_ty = _ta802;
  lhs_stmts = _ta803;
  aux_s = _ta804;
  goto _tco;
    _if805 = (ExprRes){0};
  }
    _if912 = _if805;
  } else {
  ExprRes _if911 = {0};
  if (((((((((((((((((dirt_str_eq(mname, "wrap_add") || dirt_str_eq(mname, "wrap_sub")) || dirt_str_eq(mname, "wrap_mul")) || dirt_str_eq(mname, "wrap_div")) || dirt_str_eq(mname, "wrap_rem")) || dirt_str_eq(mname, "sat_add")) || dirt_str_eq(mname, "sat_sub")) || dirt_str_eq(mname, "checked_add")) || dirt_str_eq(mname, "checked_sub")) || dirt_str_eq(mname, "checked_mul")) || dirt_str_eq(mname, "checked_div")) || dirt_str_eq(mname, "checked_rem")) || dirt_str_eq(mname, "bit_xor")) || dirt_str_eq(mname, "bit_and")) || dirt_str_eq(mname, "bit_or")) || dirt_str_eq(mname, "shl")) || dirt_str_eq(mname, "shr"))) {
  ExprRes _if909 = {0};
  if (fn_u__is_int_type(lhs_ty)) {
  __auto_type r_ty = fn_u__resolve_concrete_ty(lhs_ty);
  const char* _if808 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if808 = "uint8_t";
  } else {
  const char* _if807 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if807 = "uint32_t";
  } else {
  const char* _if806 = {0};
  if (dirt_str_eq(r_ty, "I64")) {
    _if806 = "int64_t";
  } else {
    _if806 = "uint64_t";
  }
    _if807 = _if806;
  }
    _if808 = _if807;
  }
  __auto_type cty = _if808;
  const char* _if810 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if810 = "UINT8_MAX";
  } else {
  const char* _if809 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if809 = "UINT32_MAX";
  } else {
    _if809 = "UINT64_MAX";
  }
    _if810 = _if809;
  }
  __auto_type max_lit = _if810;
  const char* _if812 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if812 = "7U";
  } else {
  const char* _if811 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if811 = "31U";
  } else {
    _if811 = "63U";
  }
    _if812 = _if811;
  }
  __auto_type smask = _if812;
  ExprRes _if907 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " < "), vb), ") ? ("), cty), ")0 : ("), cty), ")("), va), " - "), vb), "))");
  uint64_t _sa813 = (uint64_t)(fuel);
  uint64_t _sb814 = (uint64_t)(1ULL);
  __auto_type _ta815 = ((_sa813 < _sb814) ? (uint64_t)0 : (uint64_t)(_sa813 - _sb814));
  __auto_type _ta816 = 11ULL;
  __auto_type _ta817 = ts;
  __auto_type _ta818 = (ar).pos;
  __auto_type _ta819 = syms;
  __auto_type _ta820 = vtypes;
  __auto_type _ta821 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta822 = call;
  __auto_type _ta823 = r_ty;
  __auto_type _ta824 = dirt_str_concat(st, mat);
  __auto_type _ta825 = "";
  fuel = _ta815;
  mode = _ta816;
  ts = _ta817;
  pos = _ta818;
  syms = _ta819;
  vtypes = _ta820;
  counter = _ta821;
  lhs_expr = _ta822;
  lhs_ty = _ta823;
  lhs_stmts = _ta824;
  aux_s = _ta825;
  goto _tco;
    _if907 = (ExprRes){0};
  } else {
  ExprRes _if906 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " > ("), cty), ")("), max_lit), " - "), vb), ")) ? ("), cty), ")"), max_lit), " : ("), cty), ")("), va), " + "), vb), "))");
  uint64_t _sa826 = (uint64_t)(fuel);
  uint64_t _sb827 = (uint64_t)(1ULL);
  __auto_type _ta828 = ((_sa826 < _sb827) ? (uint64_t)0 : (uint64_t)(_sa826 - _sb827));
  __auto_type _ta829 = 11ULL;
  __auto_type _ta830 = ts;
  __auto_type _ta831 = (ar).pos;
  __auto_type _ta832 = syms;
  __auto_type _ta833 = vtypes;
  __auto_type _ta834 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta835 = call;
  __auto_type _ta836 = r_ty;
  __auto_type _ta837 = dirt_str_concat(st, mat);
  __auto_type _ta838 = "";
  fuel = _ta828;
  mode = _ta829;
  ts = _ta830;
  pos = _ta831;
  syms = _ta832;
  vtypes = _ta833;
  counter = _ta834;
  lhs_expr = _ta835;
  lhs_ty = _ta836;
  lhs_stmts = _ta837;
  aux_s = _ta838;
  goto _tco;
    _if906 = (ExprRes){0};
  } else {
  ExprRes _if905 = {0};
  if ((dirt_str_eq(mname, "wrap_div") || dirt_str_eq(mname, "wrap_rem"))) {
  __auto_type va = dirt_str_concat("_da", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_db", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  const char* _if839 = {0};
  if (dirt_str_eq(mname, "wrap_div")) {
    _if839 = "/";
  } else {
    _if839 = "%";
  }
  __auto_type op = _if839;
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", vb), " == 0) ? ("), cty), ")0 : ("), cty), ")("), va), " "), op), " "), vb), "))");
  uint64_t _sa840 = (uint64_t)(fuel);
  uint64_t _sb841 = (uint64_t)(1ULL);
  __auto_type _ta842 = ((_sa840 < _sb841) ? (uint64_t)0 : (uint64_t)(_sa840 - _sb841));
  __auto_type _ta843 = 11ULL;
  __auto_type _ta844 = ts;
  __auto_type _ta845 = (ar).pos;
  __auto_type _ta846 = syms;
  __auto_type _ta847 = vtypes;
  __auto_type _ta848 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta849 = call;
  __auto_type _ta850 = r_ty;
  __auto_type _ta851 = dirt_str_concat(st, mat);
  __auto_type _ta852 = "";
  fuel = _ta842;
  mode = _ta843;
  ts = _ta844;
  pos = _ta845;
  syms = _ta846;
  vtypes = _ta847;
  counter = _ta848;
  lhs_expr = _ta849;
  lhs_ty = _ta850;
  lhs_stmts = _ta851;
  aux_s = _ta852;
  goto _tco;
    _if905 = (ExprRes){0};
  } else {
  ExprRes _if904 = {0};
  if (dirt_str_starts_with(mname, "checked_")) {
  __auto_type va = dirt_str_concat("_ca", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_cb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type co = dirt_str_concat("_co", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL))))));
  const char* _if853 = {0};
  if (dirt_str_eq(r_ty, "Nat")) {
    _if853 = "U64";
  } else {
    _if853 = r_ty;
  }
  __auto_type norm_ty = _if853;
  __auto_type oty = dirt_str_concat(dirt_str_concat("Option<", norm_ty), ">");
  __auto_type octy = fn_u__c_type_of(oty);
  __auto_type mat0 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n  "), octy), " "), co), " = {0};\n");
  const char* _if857 = {0};
  if (dirt_str_eq(mname, "checked_add")) {
    _if857 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (!__builtin_add_overflow(", va), ", "), vb), ", &"), co), ".val)) "), co), ".is_some = true;\n");
  } else {
  const char* _if856 = {0};
  if (dirt_str_eq(mname, "checked_sub")) {
    _if856 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (!__builtin_sub_overflow(", va), ", "), vb), ", &"), co), ".val)) "), co), ".is_some = true;\n");
  } else {
  const char* _if855 = {0};
  if (dirt_str_eq(mname, "checked_mul")) {
    _if855 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (!__builtin_mul_overflow(", va), ", "), vb), ", &"), co), ".val)) "), co), ".is_some = true;\n");
  } else {
  const char* _if854 = {0};
  if (dirt_str_eq(mname, "checked_div")) {
    _if854 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (", vb), " != 0) { "), co), ".is_some = true; "), co), ".val = ("), cty), ")("), va), " / "), vb), "); }\n");
  } else {
    _if854 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (", vb), " != 0) { "), co), ".is_some = true; "), co), ".val = ("), cty), ")("), va), " % "), vb), "); }\n");
  }
    _if855 = _if854;
  }
    _if856 = _if855;
  }
    _if857 = _if856;
  }
  __auto_type chk = _if857;
  uint64_t _sa858 = (uint64_t)(fuel);
  uint64_t _sb859 = (uint64_t)(1ULL);
  __auto_type _ta860 = ((_sa858 < _sb859) ? (uint64_t)0 : (uint64_t)(_sa858 - _sb859));
  __auto_type _ta861 = 11ULL;
  __auto_type _ta862 = ts;
  __auto_type _ta863 = (ar).pos;
  __auto_type _ta864 = syms;
  __auto_type _ta865 = vtypes;
  __auto_type _ta866 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(3ULL)));
  __auto_type _ta867 = co;
  __auto_type _ta868 = oty;
  __auto_type _ta869 = dirt_str_concat(dirt_str_concat(st, mat0), chk);
  __auto_type _ta870 = "";
  fuel = _ta860;
  mode = _ta861;
  ts = _ta862;
  pos = _ta863;
  syms = _ta864;
  vtypes = _ta865;
  counter = _ta866;
  lhs_expr = _ta867;
  lhs_ty = _ta868;
  lhs_stmts = _ta869;
  aux_s = _ta870;
  goto _tco;
    _if904 = (ExprRes){0};
  } else {
  ExprRes _if903 = {0};
  if ((dirt_str_eq(mname, "shl") || dirt_str_eq(mname, "shr"))) {
  const char* _if871 = {0};
  if (dirt_str_eq(mname, "shl")) {
    _if871 = "<<";
  } else {
    _if871 = ">>";
  }
  __auto_type op = _if871;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " (("), a0), ") & "), smask), ")))");
  uint64_t _sa872 = (uint64_t)(fuel);
  uint64_t _sb873 = (uint64_t)(1ULL);
  __auto_type _ta874 = ((_sa872 < _sb873) ? (uint64_t)0 : (uint64_t)(_sa872 - _sb873));
  __auto_type _ta875 = 11ULL;
  __auto_type _ta876 = ts;
  __auto_type _ta877 = (ar).pos;
  __auto_type _ta878 = syms;
  __auto_type _ta879 = vtypes;
  __auto_type _ta880 = (ar).counter;
  __auto_type _ta881 = call;
  __auto_type _ta882 = r_ty;
  __auto_type _ta883 = st;
  __auto_type _ta884 = "";
  fuel = _ta874;
  mode = _ta875;
  ts = _ta876;
  pos = _ta877;
  syms = _ta878;
  vtypes = _ta879;
  counter = _ta880;
  lhs_expr = _ta881;
  lhs_ty = _ta882;
  lhs_stmts = _ta883;
  aux_s = _ta884;
  goto _tco;
    _if903 = (ExprRes){0};
  } else {
  const char* _if889 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
    _if889 = "+";
  } else {
  const char* _if888 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
    _if888 = "-";
  } else {
  const char* _if887 = {0};
  if (dirt_str_eq(mname, "wrap_mul")) {
    _if887 = "*";
  } else {
  const char* _if886 = {0};
  if (dirt_str_eq(mname, "bit_xor")) {
    _if886 = "^";
  } else {
  const char* _if885 = {0};
  if (dirt_str_eq(mname, "bit_and")) {
    _if885 = "&";
  } else {
    _if885 = "|";
  }
    _if886 = _if885;
  }
    _if887 = _if886;
  }
    _if888 = _if887;
  }
    _if889 = _if888;
  }
  __auto_type op = _if889;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " ("), cty), ")("), a0), ")))");
  uint64_t _sa890 = (uint64_t)(fuel);
  uint64_t _sb891 = (uint64_t)(1ULL);
  __auto_type _ta892 = ((_sa890 < _sb891) ? (uint64_t)0 : (uint64_t)(_sa890 - _sb891));
  __auto_type _ta893 = 11ULL;
  __auto_type _ta894 = ts;
  __auto_type _ta895 = (ar).pos;
  __auto_type _ta896 = syms;
  __auto_type _ta897 = vtypes;
  __auto_type _ta898 = (ar).counter;
  __auto_type _ta899 = call;
  __auto_type _ta900 = r_ty;
  __auto_type _ta901 = st;
  __auto_type _ta902 = "";
  fuel = _ta892;
  mode = _ta893;
  ts = _ta894;
  pos = _ta895;
  syms = _ta896;
  vtypes = _ta897;
  counter = _ta898;
  lhs_expr = _ta899;
  lhs_ty = _ta900;
  lhs_stmts = _ta901;
  aux_s = _ta902;
  goto _tco;
    _if903 = (ExprRes){0};
  }
    _if904 = _if903;
  }
    _if905 = _if904;
  }
    _if906 = _if905;
  }
    _if907 = _if906;
  }
    _if909 = _if907;
  } else {
  ExprRes _st908 = {0};
  _st908.pos = (ar).pos;
  _st908.stmts = "";
  _st908.expr = "0";
  _st908.ty = "U64";
  _st908.counter = (ar).counter;
  _st908.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("integer method '", mname), "' requires integer receiver, got '"), lhs_ty), "'"), "");
    _if909 = _st908;
  }
    _if911 = _if909;
  } else {
  ExprRes _st910 = {0};
  _st910.pos = (ar).pos;
  _st910.stmts = "";
  _st910.expr = "0";
  _st910.ty = "U64";
  _st910.counter = (ar).counter;
  _st910.err = fn_u__fmt_diag("UnknownMethod", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("unknown method '", mname), "' on '"), lhs_ty), "'"), "");
    _if911 = _st910;
  }
    _if912 = _if911;
  }
    _if913 = _if912;
  }
    _if914 = _if913;
  }
    _if915 = _if914;
  }
    _if916 = _if915;
  }
    _if917 = _if916;
  }
    _if918 = _if917;
  }
    _if919 = _if918;
  }
    _if920 = _if919;
  }
    _if921 = _if920;
  }
    _if922 = _if921;
  }
    _if923 = _if922;
  }
    _if924 = _if923;
  }
    _if925 = _if924;
  }
    _if926 = _if925;
  }
    _if927 = _if926;
  }
    _if928 = _if927;
  }
    _if929 = _if928;
  }
    _if930 = _if929;
  }
    _if931 = _if930;
  }
    _if932 = _if931;
  }
    _if933 = _if932;
  }
    _if934 = _if933;
  }
    _if935 = _if934;
  }
    _if936 = _if935;
  }
    _if937 = _if936;
  }
    _if938 = _if937;
  }
    _if939 = _if938;
  }
    _if940 = _if939;
  }
    _if941 = _if940;
  }
    _if942 = _if941;
  }
    _if943 = _if942;
  }
    _if944 = _if943;
  }
    _if945 = _if944;
  }
    _if946 = _if945;
  }
    _if947 = _if946;
  }
    _if976 = _if947;
  } else {
  ExprRes _if975 = {0};
  if ((dirt_str_starts_with(lhs_ty, "Tuple<") && ((dirt_str_eq(mname, "0") || dirt_str_eq(mname, "1"))))) {
  const char* _if948 = {0};
  if (dirt_str_eq(mname, "0")) {
    _if948 = fn_u__tup_first(lhs_ty);
  } else {
    _if948 = fn_u__tup_second(lhs_ty);
  }
  __auto_type fty = _if948;
  __auto_type fexpr = dirt_str_concat(dirt_str_concat(dirt_str_concat("(", lhs_expr), ")._"), mname);
  uint64_t _sa949 = (uint64_t)(fuel);
  uint64_t _sb950 = (uint64_t)(1ULL);
  __auto_type _ta951 = ((_sa949 < _sb950) ? (uint64_t)0 : (uint64_t)(_sa949 - _sb950));
  __auto_type _ta952 = 11ULL;
  __auto_type _ta953 = ts;
  __auto_type _ta954 = p_after_m;
  __auto_type _ta955 = syms;
  __auto_type _ta956 = vtypes;
  __auto_type _ta957 = counter;
  __auto_type _ta958 = fexpr;
  __auto_type _ta959 = fty;
  __auto_type _ta960 = lhs_stmts;
  __auto_type _ta961 = "";
  fuel = _ta951;
  mode = _ta952;
  ts = _ta953;
  pos = _ta954;
  syms = _ta955;
  vtypes = _ta956;
  counter = _ta957;
  lhs_expr = _ta958;
  lhs_ty = _ta959;
  lhs_stmts = _ta960;
  aux_s = _ta961;
  goto _tco;
    _if975 = (ExprRes){0};
  } else {
  __auto_type key = dirt_str_concat(dirt_str_concat(lhs_ty, "."), mname);
  __auto_type fty = dirt_map_get_str((syms).struct_fields, key);
  __auto_type fexpr = dirt_str_concat(dirt_str_concat(dirt_str_concat("(", lhs_expr), ")."), mname);
  uint64_t _sa962 = (uint64_t)(fuel);
  uint64_t _sb963 = (uint64_t)(1ULL);
  __auto_type _ta964 = ((_sa962 < _sb963) ? (uint64_t)0 : (uint64_t)(_sa962 - _sb963));
  __auto_type _ta965 = 11ULL;
  __auto_type _ta966 = ts;
  __auto_type _ta967 = p_after_m;
  __auto_type _ta968 = syms;
  __auto_type _ta969 = vtypes;
  __auto_type _ta970 = counter;
  __auto_type _ta971 = fexpr;
  __auto_type _ta972 = fty;
  __auto_type _ta973 = lhs_stmts;
  __auto_type _ta974 = "";
  fuel = _ta964;
  mode = _ta965;
  ts = _ta966;
  pos = _ta967;
  syms = _ta968;
  vtypes = _ta969;
  counter = _ta970;
  lhs_expr = _ta971;
  lhs_ty = _ta972;
  lhs_stmts = _ta973;
  aux_s = _ta974;
  goto _tco;
    _if975 = (ExprRes){0};
  }
    _if976 = _if975;
  }
    _if977 = _if976;
  }
    _if999 = _if977;
  } else {
  ExprRes _if998 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 28ULL)) {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _if996 = {0};
  if ((dirt_str_starts_with(lhs_ty, "Result<") == false)) {
  ExprRes _st978 = {0};
  _st978.pos = pos;
  _st978.stmts = "";
  _st978.expr = "0";
  _st978.ty = "U64";
  _st978.counter = counter;
  _st978.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("'?' requires Result<T, E>, got '", lhs_ty), "'"), "");
    _if996 = _st978;
  } else {
  ExprRes _if995 = {0};
  if ((dirt_str_starts_with(cur_ret, "Result<") == false)) {
  ExprRes _st979 = {0};
  _st979.pos = pos;
  _st979.stmts = "";
  _st979.expr = "0";
  _st979.ty = "U64";
  _st979.counter = counter;
  _st979.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("'?' requires enclosing fn to return Result<..., E>, got '", cur_ret), "'"), "");
    _if995 = _st979;
  } else {
  ExprRes _if994 = {0};
  if ((!dirt_str_eq(fn_u__res_err_ty(lhs_ty), fn_u__res_err_ty(cur_ret)))) {
  ExprRes _st980 = {0};
  _st980.pos = pos;
  _st980.stmts = "";
  _st980.expr = "0";
  _st980.ty = "U64";
  _st980.counter = counter;
  _st980.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("'?' error type '", fn_u__res_err_ty(lhs_ty)), "' does not match fn error type '"), fn_u__res_err_ty(cur_ret)), "'"), "");
    _if994 = _st980;
  } else {
  __auto_type tv = dirt_str_concat("_try", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type ev = dirt_str_concat("_terr", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type unw = dirt_map_get_str(vtypes, "$prov_unwind");
  __auto_type cfn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type cln = dirt_u64_to_str((uint64_t)(dirt_array_get_u64((ts).lines, pos)));
  __auto_type ok_ty = fn_u__res_ok_ty(lhs_ty);
  __auto_type try_st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, "  __auto_type "), tv), " = "), lhs_expr), ";\n"), "  if (!"), tv), ".is_ok) {\n"), unw), "    "), fn_u__c_type_of(cur_ret)), " "), ev), " = {0};\n"), "    "), ev), ".is_ok = false;\n"), "    "), ev), ".data.err = "), tv), ".data.err;\n"), "    "), ev), ".data.err._trace_node = dirt_trace_push("), tv), ".data.err._trace_node, \""), cfn), "\", "), cln), "U, \"\");\n"), "    return "), ev), ";\n  }\n");
  uint64_t _sa981 = (uint64_t)(fuel);
  uint64_t _sb982 = (uint64_t)(1ULL);
  __auto_type _ta983 = ((_sa981 < _sb982) ? (uint64_t)0 : (uint64_t)(_sa981 - _sb982));
  __auto_type _ta984 = 11ULL;
  __auto_type _ta985 = ts;
  __auto_type _ta986 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta987 = syms;
  __auto_type _ta988 = vtypes;
  __auto_type _ta989 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta990 = dirt_str_concat(tv, ".data.ok");
  __auto_type _ta991 = ok_ty;
  __auto_type _ta992 = try_st;
  __auto_type _ta993 = "";
  fuel = _ta983;
  mode = _ta984;
  ts = _ta985;
  pos = _ta986;
  syms = _ta987;
  vtypes = _ta988;
  counter = _ta989;
  lhs_expr = _ta990;
  lhs_ty = _ta991;
  lhs_stmts = _ta992;
  aux_s = _ta993;
  goto _tco;
    _if994 = (ExprRes){0};
  }
    _if995 = _if994;
  }
    _if996 = _if995;
  }
    _if998 = _if996;
  } else {
  ExprRes _st997 = {0};
  _st997.pos = pos;
  _st997.stmts = lhs_stmts;
  _st997.expr = lhs_expr;
  _st997.ty = lhs_ty;
  _st997.counter = counter;
  _st997.err = "";
    _if998 = _st997;
  }
    _if999 = _if998;
  }
    _if1630 = _if999;
  } else {
  ExprRes _if1629 = {0};
  if ((mode == 12ULL)) {
  ExprRes _if1012 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st1000 = {0};
  _st1000.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1000.stmts = lhs_stmts;
  _st1000.expr = lhs_expr;
  _st1000.ty = lhs_ty;
  _st1000.counter = counter;
  _st1000.err = "";
    _if1012 = _st1000;
  } else {
  __auto_type ntv = dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(ntv);
  uint64_t _sa1001 = (uint64_t)(fuel);
  uint64_t _sb1002 = (uint64_t)(1ULL);
  __auto_type r0 = fn_u__emit_expr(((_sa1001 < _sb1002) ? (uint64_t)0 : (uint64_t)(_sa1001 - _sb1002)), 1ULL, ts, pos, syms, ntv, counter, "", "", "", "");
  ExprRes _if1011 = {0};
  if ((!dirt_str_eq((r0).err, ""))) {
    _if1011 = r0;
  } else {
  uint64_t _if1003 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r0).pos) == 10ULL)) {
    _if1003 = ((uint64_t)((uint64_t)((r0).pos) + (uint64_t)(1ULL)));
  } else {
    _if1003 = (r0).pos;
  }
  __auto_type p1 = _if1003;
  ExprRes _if1010 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 5ULL)) {
  ExprRes _st1004 = {0};
  _st1004.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st1004.stmts = (r0).stmts;
  _st1004.expr = (r0).expr;
  _st1004.ty = "";
  _st1004.counter = (r0).counter;
  _st1004.err = "";
    _if1010 = _st1004;
  } else {
  uint64_t _sa1005 = (uint64_t)(fuel);
  uint64_t _sb1006 = (uint64_t)(1ULL);
  __auto_type r1 = fn_u__emit_expr(((_sa1005 < _sb1006) ? (uint64_t)0 : (uint64_t)(_sa1005 - _sb1006)), 1ULL, ts, p1, syms, ntv, (r0).counter, "", "", "", "");
  ExprRes _if1009 = {0};
  if ((!dirt_str_eq((r1).err, ""))) {
    _if1009 = r1;
  } else {
  uint64_t _if1007 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r1).pos) == 10ULL)) {
    _if1007 = ((uint64_t)((uint64_t)((r1).pos) + (uint64_t)(1ULL)));
  } else {
    _if1007 = (r1).pos;
  }
  __auto_type p2 = _if1007;
  ExprRes _st1008 = {0};
  _st1008.pos = ((uint64_t)((uint64_t)(p2) + (uint64_t)(1ULL)));
  _st1008.stmts = dirt_str_concat((r0).stmts, (r1).stmts);
  _st1008.expr = (r0).expr;
  _st1008.ty = (r1).expr;
  _st1008.counter = (r1).counter;
  _st1008.err = "";
    _if1009 = _st1008;
  }
    _if1010 = _if1009;
  }
    _if1011 = _if1010;
  }
    _if1012 = _if1011;
  }
    _if1629 = _if1012;
  } else {
  ExprRes _if1628 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if1041 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _if1015 = {0};
  if (((!dirt_str_eq(aux_s, "")) && (!dirt_str_eq(aux_s, "$ANY")))) {
  ExprRes _st1013 = {0};
  _st1013.pos = pos;
  _st1013.stmts = "";
  _st1013.expr = "0";
  _st1013.ty = "U64";
  _st1013.counter = counter;
  _st1013.err = fn_u__fmt_diag("ArityMismatch", ts, pos, dirt_str_concat(dirt_str_concat("too few arguments in call (missing '", aux_s), "')"), "");
    _if1015 = _st1013;
  } else {
  ExprRes _st1014 = {0};
  _st1014.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1014.stmts = lhs_stmts;
  _st1014.expr = lhs_expr;
  _st1014.ty = "";
  _st1014.counter = counter;
  _st1014.err = "";
    _if1015 = _st1014;
  }
    _if1041 = _if1015;
  } else {
  uint64_t _sa1016 = (uint64_t)(fuel);
  uint64_t _sb1017 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1016 < _sb1017) ? (uint64_t)0 : (uint64_t)(_sa1016 - _sb1017)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1040 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1040 = ar;
  } else {
  ExprRes _if1039 = {0};
  if (dirt_str_eq(aux_s, "")) {
  ExprRes _st1018 = {0};
  _st1018.pos = pos;
  _st1018.stmts = "";
  _st1018.expr = "0";
  _st1018.ty = "U64";
  _st1018.counter = (ar).counter;
  _st1018.err = fn_u__fmt_diag("ArityMismatch", ts, pos, "too many arguments in function call", "");
    _if1039 = _st1018;
  } else {
  bool _if1019 = {0};
  if (dirt_str_eq(aux_s, "$ANY")) {
    _if1019 = true;
  } else {
  __auto_type si = fn_u__scan_semi_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  __auto_type exp_ty = dirt_str_slice(aux_s, 0ULL, si);
    _if1019 = fn_u__types_compat((ar).ty, exp_ty);
  }
  __auto_type check_ok = _if1019;
  ExprRes _if1038 = {0};
  if ((check_ok == false)) {
  __auto_type si = fn_u__scan_semi_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  __auto_type exp_ty = dirt_str_slice(aux_s, 0ULL, si);
  ExprRes _st1020 = {0};
  _st1020.pos = pos;
  _st1020.stmts = "";
  _st1020.expr = "0";
  _st1020.ty = "U64";
  _st1020.counter = (ar).counter;
  _st1020.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("argument type '", (ar).ty), "' does not match parameter type '"), exp_ty), "'"), "");
    _if1038 = _st1020;
  } else {
  const char* _if1022 = {0};
  if (dirt_str_eq(aux_s, "$ANY")) {
    _if1022 = "$ANY";
  } else {
  __auto_type si = fn_u__scan_semi_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  const char* _if1021 = {0};
  if ((si < dirt_str_len(aux_s))) {
    _if1021 = dirt_str_slice(aux_s, ((uint64_t)((uint64_t)(si) + (uint64_t)(1ULL))), dirt_str_len(aux_s));
  } else {
    _if1021 = "";
  }
    _if1022 = _if1021;
  }
  __auto_type rest_ptys = _if1022;
  const char* _if1023 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if1023 = "";
  } else {
    _if1023 = ", ";
  }
  __auto_type sep = _if1023;
  __auto_type next_csv = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  uint64_t _if1024 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if1024 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if1024 = (ar).pos;
  }
  __auto_type p1 = _if1024;
  uint64_t _sa1025 = (uint64_t)(fuel);
  uint64_t _sb1026 = (uint64_t)(1ULL);
  __auto_type _ta1027 = ((_sa1025 < _sb1026) ? (uint64_t)0 : (uint64_t)(_sa1025 - _sb1026));
  __auto_type _ta1028 = 13ULL;
  __auto_type _ta1029 = ts;
  __auto_type _ta1030 = p1;
  __auto_type _ta1031 = syms;
  __auto_type _ta1032 = vtypes;
  __auto_type _ta1033 = (ar).counter;
  __auto_type _ta1034 = next_csv;
  __auto_type _ta1035 = "";
  __auto_type _ta1036 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta1037 = rest_ptys;
  fuel = _ta1027;
  mode = _ta1028;
  ts = _ta1029;
  pos = _ta1030;
  syms = _ta1031;
  vtypes = _ta1032;
  counter = _ta1033;
  lhs_expr = _ta1034;
  lhs_ty = _ta1035;
  lhs_stmts = _ta1036;
  aux_s = _ta1037;
  goto _tco;
    _if1038 = (ExprRes){0};
  }
    _if1039 = _if1038;
  }
    _if1040 = _if1039;
  }
    _if1041 = _if1040;
  }
    _if1628 = _if1041;
  } else {
  ExprRes _if1627 = {0};
  if ((mode == 16ULL)) {
  ExprRes _if1061 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st1042 = {0};
  _st1042.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1042.stmts = dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, lhs_expr), lhs_ty), "  goto _tco;\n");
  _st1042.expr = "";
  _st1042.ty = "";
  _st1042.counter = counter;
  _st1042.err = "";
    _if1061 = _st1042;
  } else {
  uint64_t _sa1043 = (uint64_t)(fuel);
  uint64_t _sb1044 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1043 < _sb1044) ? (uint64_t)0 : (uint64_t)(_sa1043 - _sb1044)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1060 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1060 = ar;
  } else {
  __auto_type end_c = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  __auto_type pname = dirt_str_slice(aux_s, 0ULL, end_c);
  const char* _if1045 = {0};
  if ((end_c < dirt_str_len(aux_s))) {
    _if1045 = dirt_str_slice(aux_s, ((uint64_t)((uint64_t)(end_c) + (uint64_t)(1ULL))), dirt_str_len(aux_s));
  } else {
    _if1045 = "";
  }
  __auto_type rest_p = _if1045;
  __auto_type tv = dirt_str_concat("_ta", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type ntemps = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_expr, "  __auto_type "), tv), " = "), (ar).expr), ";\n");
  __auto_type nasgns = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_ty, "  "), pname), " = "), tv), ";\n");
  uint64_t _if1046 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if1046 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if1046 = (ar).pos;
  }
  __auto_type p1 = _if1046;
  uint64_t _sa1047 = (uint64_t)(fuel);
  uint64_t _sb1048 = (uint64_t)(1ULL);
  __auto_type _ta1049 = ((_sa1047 < _sb1048) ? (uint64_t)0 : (uint64_t)(_sa1047 - _sb1048));
  __auto_type _ta1050 = 16ULL;
  __auto_type _ta1051 = ts;
  __auto_type _ta1052 = p1;
  __auto_type _ta1053 = syms;
  __auto_type _ta1054 = vtypes;
  __auto_type _ta1055 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta1056 = ntemps;
  __auto_type _ta1057 = nasgns;
  __auto_type _ta1058 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta1059 = rest_p;
  fuel = _ta1049;
  mode = _ta1050;
  ts = _ta1051;
  pos = _ta1052;
  syms = _ta1053;
  vtypes = _ta1054;
  counter = _ta1055;
  lhs_expr = _ta1056;
  lhs_ty = _ta1057;
  lhs_stmts = _ta1058;
  aux_s = _ta1059;
  goto _tco;
    _if1060 = (ExprRes){0};
  }
    _if1061 = _if1060;
  }
    _if1627 = _if1061;
  } else {
  ExprRes _if1626 = {0};
  if ((mode == 14ULL)) {
  ExprRes _if1096 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st1062 = {0};
  _st1062.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1062.stmts = lhs_stmts;
  _st1062.expr = lhs_expr;
  _st1062.ty = "";
  _st1062.counter = counter;
  _st1062.err = "";
    _if1096 = _st1062;
  } else {
  __auto_type fname = dirt_array_get_str((ts).texts, pos);
  __auto_type p_after_f = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  ExprRes _if1095 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 11ULL)) {
  uint64_t _sa1063 = (uint64_t)(fuel);
  uint64_t _sb1064 = (uint64_t)(1ULL);
  __auto_type fv = fn_u__emit_expr(((_sa1063 < _sb1064) ? (uint64_t)0 : (uint64_t)(_sa1063 - _sb1064)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1079 = {0};
  if ((!dirt_str_eq((fv).err, ""))) {
    _if1079 = fv;
  } else {
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), (fv).expr), ";\n");
  uint64_t _if1065 = {0};
  if ((dirt_array_get_u64((ts).kinds, (fv).pos) == 10ULL)) {
    _if1065 = ((uint64_t)((uint64_t)((fv).pos) + (uint64_t)(1ULL)));
  } else {
    _if1065 = (fv).pos;
  }
  __auto_type p1 = _if1065;
  uint64_t _sa1066 = (uint64_t)(fuel);
  uint64_t _sb1067 = (uint64_t)(1ULL);
  __auto_type _ta1068 = ((_sa1066 < _sb1067) ? (uint64_t)0 : (uint64_t)(_sa1066 - _sb1067));
  __auto_type _ta1069 = 14ULL;
  __auto_type _ta1070 = ts;
  __auto_type _ta1071 = p1;
  __auto_type _ta1072 = syms;
  __auto_type _ta1073 = vtypes;
  __auto_type _ta1074 = (fv).counter;
  __auto_type _ta1075 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta1076 = "";
  __auto_type _ta1077 = dirt_str_concat(lhs_stmts, (fv).stmts);
  __auto_type _ta1078 = aux_s;
  fuel = _ta1068;
  mode = _ta1069;
  ts = _ta1070;
  pos = _ta1071;
  syms = _ta1072;
  vtypes = _ta1073;
  counter = _ta1074;
  lhs_expr = _ta1075;
  lhs_ty = _ta1076;
  lhs_stmts = _ta1077;
  aux_s = _ta1078;
  goto _tco;
    _if1079 = (ExprRes){0};
  }
    _if1095 = _if1079;
  } else {
  const char* _if1080 = {0};
  if (dirt_map_contains(vtypes, dirt_str_concat("$cvar:", fname))) {
    _if1080 = dirt_map_get_str(vtypes, dirt_str_concat("$cvar:", fname));
  } else {
    _if1080 = fname;
  }
  __auto_type cval = _if1080;
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), cval), ";\n");
  uint64_t _if1081 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 10ULL)) {
    _if1081 = ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL)));
  } else {
    _if1081 = p_after_f;
  }
  __auto_type p1 = _if1081;
  uint64_t _sa1082 = (uint64_t)(fuel);
  uint64_t _sb1083 = (uint64_t)(1ULL);
  __auto_type _ta1084 = ((_sa1082 < _sb1083) ? (uint64_t)0 : (uint64_t)(_sa1082 - _sb1083));
  __auto_type _ta1085 = 14ULL;
  __auto_type _ta1086 = ts;
  __auto_type _ta1087 = p1;
  __auto_type _ta1088 = syms;
  __auto_type _ta1089 = vtypes;
  __auto_type _ta1090 = counter;
  __auto_type _ta1091 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta1092 = "";
  __auto_type _ta1093 = lhs_stmts;
  __auto_type _ta1094 = aux_s;
  fuel = _ta1084;
  mode = _ta1085;
  ts = _ta1086;
  pos = _ta1087;
  syms = _ta1088;
  vtypes = _ta1089;
  counter = _ta1090;
  lhs_expr = _ta1091;
  lhs_ty = _ta1092;
  lhs_stmts = _ta1093;
  aux_s = _ta1094;
  goto _tco;
    _if1095 = (ExprRes){0};
  }
    _if1096 = _if1095;
  }
    _if1626 = _if1096;
  } else {
  ExprRes _if1625 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if1321 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st1097 = {0};
  _st1097.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1097.stmts = lhs_stmts;
  _st1097.expr = lhs_expr;
  _st1097.ty = lhs_ty;
  _st1097.counter = counter;
  _st1097.err = "";
    _if1321 = _st1097;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  __auto_type pk = dirt_array_get_u64((ts).kinds, pos);
  __auto_type is_first = dirt_str_eq(lhs_stmts, "");
  const char* _if1098 = {0};
  if (is_first) {
    _if1098 = "if";
  } else {
    _if1098 = "else if";
  }
  __auto_type pfx = _if1098;
  ExprRes _if1320 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  DirtMap* _if1099 = {0};
  if ((((!dirt_str_eq(p0, "")) && dirt_str_eq(dirt_map_get_str(vtypes, "$scr_var"), p0)) && dirt_str_eq(dirt_map_get_str(vtypes, "$scr_has_zero"), "1"))) {
    _if1099 = dirt_map_insert(vtypes, dirt_str_concat("$nonzero:", p0), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1099 = vtypes;
  }
  __auto_type avt = _if1099;
  dirt_rc_retain(avt);
  uint64_t _sa1100 = (uint64_t)(fuel);
  uint64_t _sb1101 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1100 < _sb1101) ? (uint64_t)0 : (uint64_t)(_sa1100 - _sb1101)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if1120 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1120 = br;
  } else {
  ExprRes _if1119 = {0};
  if (((!dirt_str_eq(lhs_ty, "")) && (fn_u__types_compat(lhs_ty, (br).ty) == false))) {
  ExprRes _st1102 = {0};
  _st1102.pos = pos;
  _st1102.stmts = "";
  _st1102.expr = "0";
  _st1102.ty = "U64";
  _st1102.counter = (br).counter;
  _st1102.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("match arm type '", (br).ty), "' does not match previous arm '"), lhs_ty), "'"), "");
    _if1119 = _st1102;
  } else {
  const char* _if1103 = {0};
  if (is_first) {
    _if1103 = "  {\n";
  } else {
    _if1103 = "  else {\n";
  }
  __auto_type hdr = _if1103;
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(hdr, (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1104 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1104 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1104 = (br).pos;
  }
  __auto_type p1 = _if1104;
  const char* _if1105 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1105 = (br).ty;
  } else {
    _if1105 = fn_u__unify_types(lhs_ty, (br).ty);
  }
  __auto_type rty = _if1105;
  uint64_t _sa1106 = (uint64_t)(fuel);
  uint64_t _sb1107 = (uint64_t)(1ULL);
  __auto_type _ta1108 = ((_sa1106 < _sb1107) ? (uint64_t)0 : (uint64_t)(_sa1106 - _sb1107));
  __auto_type _ta1109 = 15ULL;
  __auto_type _ta1110 = ts;
  __auto_type _ta1111 = p1;
  __auto_type _ta1112 = syms;
  __auto_type _ta1113 = vtypes;
  __auto_type _ta1114 = (br).counter;
  __auto_type _ta1115 = lhs_expr;
  __auto_type _ta1116 = rty;
  __auto_type _ta1117 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1118 = aux_s;
  fuel = _ta1108;
  mode = _ta1109;
  ts = _ta1110;
  pos = _ta1111;
  syms = _ta1112;
  vtypes = _ta1113;
  counter = _ta1114;
  lhs_expr = _ta1115;
  lhs_ty = _ta1116;
  lhs_stmts = _ta1117;
  aux_s = _ta1118;
  goto _tco;
    _if1119 = (ExprRes){0};
  }
    _if1120 = _if1119;
  }
    _if1320 = _if1120;
  } else {
  ExprRes _if1319 = {0};
  if ((pk == 2ULL)) {
  __auto_type nnum = fn_u__str_to_u64(p_tok);
  __auto_type nval = dirt_u64_to_str((uint64_t)(nnum));
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  DirtMap* _if1121 = {0};
  if ((((!dirt_str_eq(p0, "")) && dirt_str_eq(dirt_map_get_str(vtypes, "$scr_var"), p0)) && (nnum >= 1ULL))) {
    _if1121 = dirt_map_insert(vtypes, dirt_str_concat("$nonzero:", p0), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1121 = vtypes;
  }
  __auto_type avt = _if1121;
  dirt_rc_retain(avt);
  DirtMap* _if1122 = {0};
  if ((nnum == 0ULL)) {
    _if1122 = dirt_map_insert(vtypes, "$scr_has_zero", (uint64_t)(uintptr_t)("1"));
  } else {
    _if1122 = vtypes;
  }
  __auto_type next_vt = _if1122;
  dirt_rc_retain(next_vt);
  uint64_t _sa1123 = (uint64_t)(fuel);
  uint64_t _sb1124 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1123 < _sb1124) ? (uint64_t)0 : (uint64_t)(_sa1123 - _sb1124)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if1142 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1142 = br;
  } else {
  ExprRes _if1141 = {0};
  if (((!dirt_str_eq(lhs_ty, "")) && (fn_u__types_compat(lhs_ty, (br).ty) == false))) {
  ExprRes _st1125 = {0};
  _st1125.pos = pos;
  _st1125.stmts = "";
  _st1125.expr = "0";
  _st1125.ty = "U64";
  _st1125.counter = (br).counter;
  _st1125.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("match arm type '", (br).ty), "' does not match previous arm '"), lhs_ty), "'"), "");
    _if1141 = _st1125;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), " == "), nval), "ULL) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1126 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1126 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1126 = (br).pos;
  }
  __auto_type p1 = _if1126;
  const char* _if1127 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1127 = (br).ty;
  } else {
    _if1127 = fn_u__unify_types(lhs_ty, (br).ty);
  }
  __auto_type rty = _if1127;
  uint64_t _sa1128 = (uint64_t)(fuel);
  uint64_t _sb1129 = (uint64_t)(1ULL);
  __auto_type _ta1130 = ((_sa1128 < _sb1129) ? (uint64_t)0 : (uint64_t)(_sa1128 - _sb1129));
  __auto_type _ta1131 = 15ULL;
  __auto_type _ta1132 = ts;
  __auto_type _ta1133 = p1;
  __auto_type _ta1134 = syms;
  __auto_type _ta1135 = next_vt;
  __auto_type _ta1136 = (br).counter;
  __auto_type _ta1137 = lhs_expr;
  __auto_type _ta1138 = rty;
  __auto_type _ta1139 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1140 = aux_s;
  fuel = _ta1130;
  mode = _ta1131;
  ts = _ta1132;
  pos = _ta1133;
  syms = _ta1134;
  vtypes = _ta1135;
  counter = _ta1136;
  lhs_expr = _ta1137;
  lhs_ty = _ta1138;
  lhs_stmts = _ta1139;
  aux_s = _ta1140;
  goto _tco;
    _if1141 = (ExprRes){0};
  }
    _if1142 = _if1141;
  }
    _if1319 = _if1142;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type scr_ty = dirt_map_get_str(vtypes, "$scr_ty");
  ExprRes _if1318 = {0};
  if (((dirt_str_eq(p_tok, "Option") && dirt_str_eq(vname, "Some")) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 4ULL))) {
  __auto_type bname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))));
  __auto_type ity = fn_u__opt_inner(scr_ty);
  __auto_type avt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(ity));
  dirt_rc_retain(avt0);
  DirtMap* _if1143 = {0};
  if (fn_u__is_copy_type(ity)) {
    _if1143 = dirt_map_insert(avt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1143 = avt0;
  }
  __auto_type avt = _if1143;
  dirt_rc_retain(avt);
  uint64_t _sa1144 = (uint64_t)(fuel);
  uint64_t _sb1145 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1144 < _sb1145) ? (uint64_t)0 : (uint64_t)(_sa1144 - _sb1145)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(7ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if1161 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1161 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".is_some) {\n    __auto_type "), bname), " = "), lhs_expr), ".val;\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1146 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1146 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1146 = (br).pos;
  }
  __auto_type p1 = _if1146;
  const char* _if1147 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1147 = (br).ty;
  } else {
    _if1147 = lhs_ty;
  }
  __auto_type rty = _if1147;
  uint64_t _sa1148 = (uint64_t)(fuel);
  uint64_t _sb1149 = (uint64_t)(1ULL);
  __auto_type _ta1150 = ((_sa1148 < _sb1149) ? (uint64_t)0 : (uint64_t)(_sa1148 - _sb1149));
  __auto_type _ta1151 = 15ULL;
  __auto_type _ta1152 = ts;
  __auto_type _ta1153 = p1;
  __auto_type _ta1154 = syms;
  __auto_type _ta1155 = vtypes;
  __auto_type _ta1156 = (br).counter;
  __auto_type _ta1157 = lhs_expr;
  __auto_type _ta1158 = rty;
  __auto_type _ta1159 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1160 = aux_s;
  fuel = _ta1150;
  mode = _ta1151;
  ts = _ta1152;
  pos = _ta1153;
  syms = _ta1154;
  vtypes = _ta1155;
  counter = _ta1156;
  lhs_expr = _ta1157;
  lhs_ty = _ta1158;
  lhs_stmts = _ta1159;
  aux_s = _ta1160;
  goto _tco;
    _if1161 = (ExprRes){0};
  }
    _if1318 = _if1161;
  } else {
  ExprRes _if1317 = {0};
  if ((dirt_str_eq(p_tok, "Option") && dirt_str_eq(vname, "None"))) {
  uint64_t _sa1162 = (uint64_t)(fuel);
  uint64_t _sb1163 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1162 < _sb1163) ? (uint64_t)0 : (uint64_t)(_sa1162 - _sb1163)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if1179 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1179 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " (!"), lhs_expr), ".is_some) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1164 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1164 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1164 = (br).pos;
  }
  __auto_type p1 = _if1164;
  const char* _if1165 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1165 = (br).ty;
  } else {
    _if1165 = lhs_ty;
  }
  __auto_type rty = _if1165;
  uint64_t _sa1166 = (uint64_t)(fuel);
  uint64_t _sb1167 = (uint64_t)(1ULL);
  __auto_type _ta1168 = ((_sa1166 < _sb1167) ? (uint64_t)0 : (uint64_t)(_sa1166 - _sb1167));
  __auto_type _ta1169 = 15ULL;
  __auto_type _ta1170 = ts;
  __auto_type _ta1171 = p1;
  __auto_type _ta1172 = syms;
  __auto_type _ta1173 = vtypes;
  __auto_type _ta1174 = (br).counter;
  __auto_type _ta1175 = lhs_expr;
  __auto_type _ta1176 = rty;
  __auto_type _ta1177 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1178 = aux_s;
  fuel = _ta1168;
  mode = _ta1169;
  ts = _ta1170;
  pos = _ta1171;
  syms = _ta1172;
  vtypes = _ta1173;
  counter = _ta1174;
  lhs_expr = _ta1175;
  lhs_ty = _ta1176;
  lhs_stmts = _ta1177;
  aux_s = _ta1178;
  goto _tco;
    _if1179 = (ExprRes){0};
  }
    _if1317 = _if1179;
  } else {
  ExprRes _if1316 = {0};
  if (((dirt_str_eq(p_tok, "Result") && ((dirt_str_eq(vname, "Ok") || dirt_str_eq(vname, "Err")))) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 4ULL))) {
  __auto_type is_ok_arm = dirt_str_eq(vname, "Ok");
  const char* _if1180 = {0};
  if (is_ok_arm) {
    _if1180 = fn_u__res_ok_ty(scr_ty);
  } else {
    _if1180 = fn_u__res_err_ty(scr_ty);
  }
  __auto_type ity = _if1180;
  const char* _if1181 = {0};
  if (is_ok_arm) {
    _if1181 = dirt_str_concat(lhs_expr, ".is_ok");
  } else {
    _if1181 = dirt_str_concat(dirt_str_concat("!", lhs_expr), ".is_ok");
  }
  __auto_type cond = _if1181;
  const char* _if1182 = {0};
  if (is_ok_arm) {
    _if1182 = ".data.ok";
  } else {
    _if1182 = ".data.err";
  }
  __auto_type fld = _if1182;
  __auto_type p_in = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  ExprRes _if1240 = {0};
  if ((dirt_str_eq(dirt_array_get_str((ts).texts, p_in), "Option") && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(p_in) + (uint64_t)(1ULL)))) == 12ULL))) {
  __auto_type ov = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_in) + (uint64_t)(2ULL))));
  ExprRes _if1220 = {0};
  if ((dirt_str_eq(ov, "Some") && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(p_in) + (uint64_t)(3ULL)))) == 4ULL))) {
  __auto_type bname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_in) + (uint64_t)(4ULL))));
  __auto_type oity = fn_u__opt_inner(ity);
  __auto_type avt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(oity));
  dirt_rc_retain(avt0);
  DirtMap* _if1183 = {0};
  if (fn_u__is_copy_type(oity)) {
    _if1183 = dirt_map_insert(avt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1183 = avt0;
  }
  __auto_type avt = _if1183;
  dirt_rc_retain(avt);
  uint64_t _sa1184 = (uint64_t)(fuel);
  uint64_t _sb1185 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1184 < _sb1185) ? (uint64_t)0 : (uint64_t)(_sa1184 - _sb1185)), 1ULL, ts, ((uint64_t)((uint64_t)(p_in) + (uint64_t)(8ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if1201 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1201 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), cond), " && "), lhs_expr), fld), ".is_some) {\n    __auto_type "), bname), " = "), lhs_expr), fld), ".val;\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1186 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1186 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1186 = (br).pos;
  }
  __auto_type p1 = _if1186;
  const char* _if1187 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1187 = (br).ty;
  } else {
    _if1187 = lhs_ty;
  }
  __auto_type rty = _if1187;
  uint64_t _sa1188 = (uint64_t)(fuel);
  uint64_t _sb1189 = (uint64_t)(1ULL);
  __auto_type _ta1190 = ((_sa1188 < _sb1189) ? (uint64_t)0 : (uint64_t)(_sa1188 - _sb1189));
  __auto_type _ta1191 = 15ULL;
  __auto_type _ta1192 = ts;
  __auto_type _ta1193 = p1;
  __auto_type _ta1194 = syms;
  __auto_type _ta1195 = vtypes;
  __auto_type _ta1196 = (br).counter;
  __auto_type _ta1197 = lhs_expr;
  __auto_type _ta1198 = rty;
  __auto_type _ta1199 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1200 = aux_s;
  fuel = _ta1190;
  mode = _ta1191;
  ts = _ta1192;
  pos = _ta1193;
  syms = _ta1194;
  vtypes = _ta1195;
  counter = _ta1196;
  lhs_expr = _ta1197;
  lhs_ty = _ta1198;
  lhs_stmts = _ta1199;
  aux_s = _ta1200;
  goto _tco;
    _if1201 = (ExprRes){0};
  }
    _if1220 = _if1201;
  } else {
  uint64_t _sa1202 = (uint64_t)(fuel);
  uint64_t _sb1203 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1202 < _sb1203) ? (uint64_t)0 : (uint64_t)(_sa1202 - _sb1203)), 1ULL, ts, ((uint64_t)((uint64_t)(p_in) + (uint64_t)(5ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if1219 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1219 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), cond), " && !"), lhs_expr), fld), ".is_some) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1204 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1204 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1204 = (br).pos;
  }
  __auto_type p1 = _if1204;
  const char* _if1205 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1205 = (br).ty;
  } else {
    _if1205 = lhs_ty;
  }
  __auto_type rty = _if1205;
  uint64_t _sa1206 = (uint64_t)(fuel);
  uint64_t _sb1207 = (uint64_t)(1ULL);
  __auto_type _ta1208 = ((_sa1206 < _sb1207) ? (uint64_t)0 : (uint64_t)(_sa1206 - _sb1207));
  __auto_type _ta1209 = 15ULL;
  __auto_type _ta1210 = ts;
  __auto_type _ta1211 = p1;
  __auto_type _ta1212 = syms;
  __auto_type _ta1213 = vtypes;
  __auto_type _ta1214 = (br).counter;
  __auto_type _ta1215 = lhs_expr;
  __auto_type _ta1216 = rty;
  __auto_type _ta1217 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1218 = aux_s;
  fuel = _ta1208;
  mode = _ta1209;
  ts = _ta1210;
  pos = _ta1211;
  syms = _ta1212;
  vtypes = _ta1213;
  counter = _ta1214;
  lhs_expr = _ta1215;
  lhs_ty = _ta1216;
  lhs_stmts = _ta1217;
  aux_s = _ta1218;
  goto _tco;
    _if1219 = (ExprRes){0};
  }
    _if1220 = _if1219;
  }
    _if1240 = _if1220;
  } else {
  __auto_type bname = dirt_array_get_str((ts).texts, p_in);
  __auto_type avt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(ity));
  dirt_rc_retain(avt0);
  DirtMap* _if1221 = {0};
  if (fn_u__is_copy_type(ity)) {
    _if1221 = dirt_map_insert(avt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1221 = avt0;
  }
  __auto_type avt = _if1221;
  dirt_rc_retain(avt);
  uint64_t _sa1222 = (uint64_t)(fuel);
  uint64_t _sb1223 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1222 < _sb1223) ? (uint64_t)0 : (uint64_t)(_sa1222 - _sb1223)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(7ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if1239 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1239 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), cond), ") {\n    __auto_type "), bname), " = "), lhs_expr), fld), ";\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1224 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1224 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1224 = (br).pos;
  }
  __auto_type p1 = _if1224;
  const char* _if1225 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1225 = (br).ty;
  } else {
    _if1225 = lhs_ty;
  }
  __auto_type rty = _if1225;
  uint64_t _sa1226 = (uint64_t)(fuel);
  uint64_t _sb1227 = (uint64_t)(1ULL);
  __auto_type _ta1228 = ((_sa1226 < _sb1227) ? (uint64_t)0 : (uint64_t)(_sa1226 - _sb1227));
  __auto_type _ta1229 = 15ULL;
  __auto_type _ta1230 = ts;
  __auto_type _ta1231 = p1;
  __auto_type _ta1232 = syms;
  __auto_type _ta1233 = vtypes;
  __auto_type _ta1234 = (br).counter;
  __auto_type _ta1235 = lhs_expr;
  __auto_type _ta1236 = rty;
  __auto_type _ta1237 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1238 = aux_s;
  fuel = _ta1228;
  mode = _ta1229;
  ts = _ta1230;
  pos = _ta1231;
  syms = _ta1232;
  vtypes = _ta1233;
  counter = _ta1234;
  lhs_expr = _ta1235;
  lhs_ty = _ta1236;
  lhs_stmts = _ta1237;
  aux_s = _ta1238;
  goto _tco;
    _if1239 = (ExprRes){0};
  }
    _if1240 = _if1239;
  }
    _if1316 = _if1240;
  } else {
  ExprRes _if1315 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 8ULL)) {
  __auto_type gtr = fn_u__parse_type_ref(ts, pos);
  __auto_type gvname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)((gtr).pos) + (uint64_t)(1ULL))));
  __auto_type p_after_v = ((uint64_t)((uint64_t)((gtr).pos) + (uint64_t)(2ULL)));
  ExprRes _if1277 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_v) == 6ULL)) {
  __auto_type pr = fn_u__parse_pat_fields(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(p_after_v) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat((gtr).bty, "::"), gvname), lhs_expr, gvname, syms, vtypes, "");
  uint64_t _sa1241 = (uint64_t)(fuel);
  uint64_t _sb1242 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1241 < _sb1242) ? (uint64_t)0 : (uint64_t)(_sa1241 - _sb1242)), 1ULL, ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, counter, "", "", "", "");
  ExprRes _if1258 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1258 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), (gtr).cty), "__"), gvname), ") {\n"), (pr).stmts), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1243 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1243 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1243 = (br).pos;
  }
  __auto_type p1 = _if1243;
  const char* _if1244 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1244 = (br).ty;
  } else {
    _if1244 = lhs_ty;
  }
  __auto_type rty = _if1244;
  uint64_t _sa1245 = (uint64_t)(fuel);
  uint64_t _sb1246 = (uint64_t)(1ULL);
  __auto_type _ta1247 = ((_sa1245 < _sb1246) ? (uint64_t)0 : (uint64_t)(_sa1245 - _sb1246));
  __auto_type _ta1248 = 15ULL;
  __auto_type _ta1249 = ts;
  __auto_type _ta1250 = p1;
  __auto_type _ta1251 = syms;
  __auto_type _ta1252 = vtypes;
  __auto_type _ta1253 = (br).counter;
  __auto_type _ta1254 = lhs_expr;
  __auto_type _ta1255 = rty;
  __auto_type _ta1256 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1257 = aux_s;
  fuel = _ta1247;
  mode = _ta1248;
  ts = _ta1249;
  pos = _ta1250;
  syms = _ta1251;
  vtypes = _ta1252;
  counter = _ta1253;
  lhs_expr = _ta1254;
  lhs_ty = _ta1255;
  lhs_stmts = _ta1256;
  aux_s = _ta1257;
  goto _tco;
    _if1258 = (ExprRes){0};
  }
    _if1277 = _if1258;
  } else {
  uint64_t _sa1259 = (uint64_t)(fuel);
  uint64_t _sb1260 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1259 < _sb1260) ? (uint64_t)0 : (uint64_t)(_sa1259 - _sb1260)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_v) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if1276 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1276 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), (gtr).cty), "__"), gvname), ") {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1261 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1261 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1261 = (br).pos;
  }
  __auto_type p1 = _if1261;
  const char* _if1262 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1262 = (br).ty;
  } else {
    _if1262 = lhs_ty;
  }
  __auto_type rty = _if1262;
  uint64_t _sa1263 = (uint64_t)(fuel);
  uint64_t _sb1264 = (uint64_t)(1ULL);
  __auto_type _ta1265 = ((_sa1263 < _sb1264) ? (uint64_t)0 : (uint64_t)(_sa1263 - _sb1264));
  __auto_type _ta1266 = 15ULL;
  __auto_type _ta1267 = ts;
  __auto_type _ta1268 = p1;
  __auto_type _ta1269 = syms;
  __auto_type _ta1270 = vtypes;
  __auto_type _ta1271 = (br).counter;
  __auto_type _ta1272 = lhs_expr;
  __auto_type _ta1273 = rty;
  __auto_type _ta1274 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1275 = aux_s;
  fuel = _ta1265;
  mode = _ta1266;
  ts = _ta1267;
  pos = _ta1268;
  syms = _ta1269;
  vtypes = _ta1270;
  counter = _ta1271;
  lhs_expr = _ta1272;
  lhs_ty = _ta1273;
  lhs_stmts = _ta1274;
  aux_s = _ta1275;
  goto _tco;
    _if1276 = (ExprRes){0};
  }
    _if1277 = _if1276;
  }
    _if1315 = _if1277;
  } else {
  ExprRes _if1314 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 6ULL)) {
  __auto_type pr = fn_u__parse_pat_fields(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), dirt_str_concat(dirt_str_concat(p_tok, "::"), vname), lhs_expr, vname, syms, vtypes, "");
  uint64_t _sa1278 = (uint64_t)(fuel);
  uint64_t _sb1279 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1278 < _sb1279) ? (uint64_t)0 : (uint64_t)(_sa1278 - _sb1279)), 1ULL, ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, counter, "", "", "", "");
  ExprRes _if1295 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1295 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (pr).stmts), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1280 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1280 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1280 = (br).pos;
  }
  __auto_type p1 = _if1280;
  const char* _if1281 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1281 = (br).ty;
  } else {
    _if1281 = lhs_ty;
  }
  __auto_type rty = _if1281;
  uint64_t _sa1282 = (uint64_t)(fuel);
  uint64_t _sb1283 = (uint64_t)(1ULL);
  __auto_type _ta1284 = ((_sa1282 < _sb1283) ? (uint64_t)0 : (uint64_t)(_sa1282 - _sb1283));
  __auto_type _ta1285 = 15ULL;
  __auto_type _ta1286 = ts;
  __auto_type _ta1287 = p1;
  __auto_type _ta1288 = syms;
  __auto_type _ta1289 = vtypes;
  __auto_type _ta1290 = (br).counter;
  __auto_type _ta1291 = lhs_expr;
  __auto_type _ta1292 = rty;
  __auto_type _ta1293 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1294 = aux_s;
  fuel = _ta1284;
  mode = _ta1285;
  ts = _ta1286;
  pos = _ta1287;
  syms = _ta1288;
  vtypes = _ta1289;
  counter = _ta1290;
  lhs_expr = _ta1291;
  lhs_ty = _ta1292;
  lhs_stmts = _ta1293;
  aux_s = _ta1294;
  goto _tco;
    _if1295 = (ExprRes){0};
  }
    _if1314 = _if1295;
  } else {
  uint64_t _sa1296 = (uint64_t)(fuel);
  uint64_t _sb1297 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1296 < _sb1297) ? (uint64_t)0 : (uint64_t)(_sa1296 - _sb1297)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if1313 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1313 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1298 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1298 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1298 = (br).pos;
  }
  __auto_type p1 = _if1298;
  const char* _if1299 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1299 = (br).ty;
  } else {
    _if1299 = lhs_ty;
  }
  __auto_type rty = _if1299;
  uint64_t _sa1300 = (uint64_t)(fuel);
  uint64_t _sb1301 = (uint64_t)(1ULL);
  __auto_type _ta1302 = ((_sa1300 < _sb1301) ? (uint64_t)0 : (uint64_t)(_sa1300 - _sb1301));
  __auto_type _ta1303 = 15ULL;
  __auto_type _ta1304 = ts;
  __auto_type _ta1305 = p1;
  __auto_type _ta1306 = syms;
  __auto_type _ta1307 = vtypes;
  __auto_type _ta1308 = (br).counter;
  __auto_type _ta1309 = lhs_expr;
  __auto_type _ta1310 = rty;
  __auto_type _ta1311 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1312 = aux_s;
  fuel = _ta1302;
  mode = _ta1303;
  ts = _ta1304;
  pos = _ta1305;
  syms = _ta1306;
  vtypes = _ta1307;
  counter = _ta1308;
  lhs_expr = _ta1309;
  lhs_ty = _ta1310;
  lhs_stmts = _ta1311;
  aux_s = _ta1312;
  goto _tco;
    _if1313 = (ExprRes){0};
  }
    _if1314 = _if1313;
  }
    _if1315 = _if1314;
  }
    _if1316 = _if1315;
  }
    _if1317 = _if1316;
  }
    _if1318 = _if1317;
  }
    _if1319 = _if1318;
  }
    _if1320 = _if1319;
  }
    _if1321 = _if1320;
  }
    _if1625 = _if1321;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if1624 = {0};
  if ((k == 2ULL)) {
  __auto_type canon = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  ExprRes _st1322 = {0};
  _st1322.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1322.stmts = "";
  _st1322.expr = dirt_str_concat(canon, "ULL");
  _st1322.ty = "IntLit";
  _st1322.counter = counter;
  _st1322.err = "";
    _if1624 = _st1322;
  } else {
  ExprRes _if1623 = {0};
  if ((k == 34ULL)) {
  ExprRes _st1323 = {0};
  _st1323.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1323.stmts = "";
  _st1323.expr = txt;
  _st1323.ty = "F64";
  _st1323.counter = counter;
  _st1323.err = "";
    _if1623 = _st1323;
  } else {
  ExprRes _if1622 = {0};
  if ((k == 29ULL)) {
  uint64_t _sa1324 = (uint64_t)(fuel);
  uint64_t _sb1325 = (uint64_t)(1ULL);
  __auto_type ur = fn_u__emit_expr(((_sa1324 < _sb1325) ? (uint64_t)0 : (uint64_t)(_sa1324 - _sb1325)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1329 = {0};
  if ((!dirt_str_eq((ur).err, ""))) {
    _if1329 = ur;
  } else {
  ExprRes _if1328 = {0};
  if ((!dirt_str_eq((ur).ty, "Bool"))) {
  ExprRes _st1326 = {0};
  _st1326.pos = pos;
  _st1326.stmts = "";
  _st1326.expr = "0";
  _st1326.ty = "U64";
  _st1326.counter = (ur).counter;
  _st1326.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("unary '!' requires Bool, got '", (ur).ty), "'"), "");
    _if1328 = _st1326;
  } else {
  ExprRes _st1327 = {0};
  _st1327.pos = (ur).pos;
  _st1327.stmts = (ur).stmts;
  _st1327.expr = dirt_str_concat(dirt_str_concat("(!(", (ur).expr), "))");
  _st1327.ty = "Bool";
  _st1327.counter = (ur).counter;
  _st1327.err = "";
    _if1328 = _st1327;
  }
    _if1329 = _if1328;
  }
    _if1622 = _if1329;
  } else {
  ExprRes _if1621 = {0};
  if ((k == 28ULL)) {
  __auto_type hname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _st1330 = {0};
  _st1330.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st1330.stmts = "";
  _st1330.expr = "0";
  _st1330.ty = "U64";
  _st1330.counter = counter;
  _st1330.err = fn_u__fmt_diag("HoleGoal", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typed hole ?", hname), " in fn '"), dirt_map_get_str(vtypes, "$cur_fn")), "' (expected '"), cur_ret), "')"), dirt_str_concat(dirt_str_concat(dirt_str_concat("replace ?", hname), " with a value of type "), cur_ret));
    _if1621 = _st1330;
  } else {
  ExprRes _if1620 = {0};
  if (dirt_str_eq(txt, "while")) {
  ExprRes _if1341 = {0};
  if ((dirt_map_contains(vtypes, "$eff:Diverge") == false)) {
  ExprRes _st1331 = {0};
  _st1331.pos = pos;
  _st1331.stmts = "";
  _st1331.expr = "0";
  _st1331.ty = "U64";
  _st1331.counter = counter;
  _st1331.err = fn_u__fmt_diag("MissingCapability", ts, pos, "'while' loop requires capability 'Diverge'", "add 'needs { Diverge }' (forbidden in pure fns and laws)");
    _if1341 = _st1331;
  } else {
  uint64_t _sa1332 = (uint64_t)(fuel);
  uint64_t _sb1333 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_expr(((_sa1332 < _sb1333) ? (uint64_t)0 : (uint64_t)(_sa1332 - _sb1333)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1340 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if1340 = cr;
  } else {
  ExprRes _if1339 = {0};
  if ((!dirt_str_eq((cr).ty, "Bool"))) {
  ExprRes _st1334 = {0};
  _st1334.pos = pos;
  _st1334.stmts = "";
  _st1334.expr = "0";
  _st1334.ty = "U64";
  _st1334.counter = (cr).counter;
  _st1334.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("while condition must be Bool, got '", (cr).ty), "'"), "");
    _if1339 = _st1334;
  } else {
  uint64_t _sa1335 = (uint64_t)(fuel);
  uint64_t _sb1336 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1335 < _sb1336) ? (uint64_t)0 : (uint64_t)(_sa1335 - _sb1336)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), (cr).counter, "", "", "", "");
  ExprRes _if1338 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1338 = br;
  } else {
  __auto_type wcode = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  while (1) {\n", (cr).stmts), "    if (!("), (cr).expr), ")) break;\n"), (br).stmts), "    (void)("), (br).expr), ");\n  }\n");
  ExprRes _st1337 = {0};
  _st1337.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1337.stmts = wcode;
  _st1337.expr = "0";
  _st1337.ty = "Unit";
  _st1337.counter = (br).counter;
  _st1337.err = "";
    _if1338 = _st1337;
  }
    _if1339 = _if1338;
  }
    _if1340 = _if1339;
  }
    _if1341 = _if1340;
  }
    _if1620 = _if1341;
  } else {
  ExprRes _if1619 = {0};
  if (dirt_str_eq(txt, "for")) {
  __auto_type has_acc = (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 17ULL);
  const char* _if1342 = {0};
  if (has_acc) {
    _if1342 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  } else {
    _if1342 = "";
  }
  __auto_type acc_name = _if1342;
  ExprRes _if1346 = {0};
  if (has_acc) {
  uint64_t _sa1343 = (uint64_t)(fuel);
  uint64_t _sb1344 = (uint64_t)(1ULL);
    _if1346 = fn_u__emit_expr(((_sa1343 < _sb1344) ? (uint64_t)0 : (uint64_t)(_sa1343 - _sb1344)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  } else {
  ExprRes _st1345 = {0};
  _st1345.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1345.stmts = "";
  _st1345.expr = "0";
  _st1345.ty = "Unit";
  _st1345.counter = counter;
  _st1345.err = "";
    _if1346 = _st1345;
  }
  __auto_type init_r = _if1346;
  ExprRes _if1374 = {0};
  if ((!dirt_str_eq((init_r).err, ""))) {
    _if1374 = init_r;
  } else {
  uint64_t _if1347 = {0};
  if ((has_acc && (dirt_array_get_u64((ts).kinds, (init_r).pos) == 13ULL))) {
    _if1347 = ((uint64_t)((uint64_t)((init_r).pos) + (uint64_t)(1ULL)));
  } else {
    _if1347 = (init_r).pos;
  }
  __auto_type p_iter = _if1347;
  __auto_type ivar = dirt_array_get_str((ts).texts, p_iter);
  uint64_t _sa1348 = (uint64_t)(fuel);
  uint64_t _sb1349 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_expr(((_sa1348 < _sb1349) ? (uint64_t)0 : (uint64_t)(_sa1348 - _sb1349)), 1ULL, ts, ((uint64_t)((uint64_t)(p_iter) + (uint64_t)(2ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), (init_r).counter, "", "", "", "");
  ExprRes _if1373 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if1373 = sr;
  } else {
  ExprRes _if1372 = {0};
  if ((dirt_array_get_u64((ts).kinds, (sr).pos) == 33ULL)) {
  uint64_t _sa1350 = (uint64_t)(fuel);
  uint64_t _sb1351 = (uint64_t)(1ULL);
  __auto_type er = fn_u__emit_expr(((_sa1350 < _sb1351) ? (uint64_t)0 : (uint64_t)(_sa1350 - _sb1351)), 1ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), (sr).counter, "", "", "", "");
  ExprRes _if1360 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if1360 = er;
  } else {
  __auto_type acc_ty = fn_u__resolve_concrete_ty((init_r).ty);
  __auto_type fvt0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, ivar, (uint64_t)(uintptr_t)("U64")), dirt_str_concat("$reuse:", ivar), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(fvt0);
  DirtMap* _if1352 = {0};
  if (has_acc) {
    _if1352 = dirt_map_insert(dirt_map_insert(fvt0, acc_name, (uint64_t)(uintptr_t)(acc_ty)), dirt_str_concat("$reuse:", acc_name), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1352 = fvt0;
  }
  __auto_type fvt = _if1352;
  dirt_rc_retain(fvt);
  uint64_t _sa1353 = (uint64_t)(fuel);
  uint64_t _sb1354 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1353 < _sb1354) ? (uint64_t)0 : (uint64_t)(_sa1353 - _sb1354)), 0ULL, ts, ((uint64_t)((uint64_t)((er).pos) + (uint64_t)(1ULL))), syms, fvt, (er).counter, "", "", "", "");
  ExprRes _if1359 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1359 = br;
  } else {
  __auto_type fs = dirt_str_concat("_fs", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type fe = dirt_str_concat("_fe", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL))))));
  const char* _if1355 = {0};
  if (has_acc) {
    _if1355 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((init_r).stmts, "  "), fn_u__c_type_of(acc_ty)), " "), acc_name), " = "), (init_r).expr), ";\n");
  } else {
    _if1355 = "";
  }
  __auto_type acc_decl = _if1355;
  const char* _if1356 = {0};
  if (has_acc) {
    _if1356 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    ", acc_name), " = "), (br).expr), ";\n");
  } else {
    _if1356 = dirt_str_concat(dirt_str_concat("    (void)(", (br).expr), ");\n");
  }
  __auto_type upd = _if1356;
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(acc_decl, (sr).stmts), (er).stmts), "  uint64_t "), fs), " = (uint64_t)("), (sr).expr), ");\n"), "  uint64_t "), fe), " = (uint64_t)("), (er).expr), ");\n"), "  for (uint64_t "), ivar), " = "), fs), "; "), ivar), " < "), fe), "; "), ivar), "++) {\n"), (br).stmts), upd), "  }\n");
  const char* _if1357 = {0};
  if (has_acc) {
    _if1357 = acc_name;
  } else {
    _if1357 = "0";
  }
  __auto_type out_e = _if1357;
  ExprRes _st1358 = {0};
  _st1358.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1358.stmts = code;
  _st1358.expr = out_e;
  _st1358.ty = acc_ty;
  _st1358.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(2ULL)));
  _st1358.err = "";
    _if1359 = _st1358;
  }
    _if1360 = _if1359;
  }
    _if1372 = _if1360;
  } else {
  __auto_type acc_ty = fn_u__resolve_concrete_ty((init_r).ty);
  const char* _if1361 = {0};
  if (dirt_str_starts_with((sr).ty, "Array<")) {
    _if1361 = fn_u__arr_inner((sr).ty);
  } else {
    _if1361 = "U64";
  }
  __auto_type ety = _if1361;
  __auto_type fvt0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, ivar, (uint64_t)(uintptr_t)(ety)), dirt_str_concat("$reuse:", ivar), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(fvt0);
  DirtMap* _if1362 = {0};
  if (has_acc) {
    _if1362 = dirt_map_insert(dirt_map_insert(fvt0, acc_name, (uint64_t)(uintptr_t)(acc_ty)), dirt_str_concat("$reuse:", acc_name), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1362 = fvt0;
  }
  __auto_type fvt = _if1362;
  dirt_rc_retain(fvt);
  uint64_t _sa1363 = (uint64_t)(fuel);
  uint64_t _sb1364 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1363 < _sb1364) ? (uint64_t)0 : (uint64_t)(_sa1363 - _sb1364)), 0ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, fvt, (sr).counter, "", "", "", "");
  ExprRes _if1371 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1371 = br;
  } else {
  __auto_type fa = dirt_str_concat("_fa", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type fi = dirt_str_concat("_fi", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL))))));
  const char* _if1365 = {0};
  if (has_acc) {
    _if1365 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((init_r).stmts, "  "), fn_u__c_type_of(acc_ty)), " "), acc_name), " = "), (init_r).expr), ";\n");
  } else {
    _if1365 = "";
  }
  __auto_type acc_decl = _if1365;
  const char* _if1367 = {0};
  if (dirt_str_eq(ety, "String")) {
    _if1367 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", fa), ", "), fi), ")");
  } else {
  const char* _if1366 = {0};
  if (fn_u__is_boxed_elem_ty(ety)) {
    _if1366 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(*(", fn_u__c_type_of(ety)), "*)(uintptr_t)dirt_array_get_u64("), fa), ", "), fi), "))");
  } else {
    _if1366 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", fn_u__c_type_of(ety)), ")dirt_array_get_u64("), fa), ", "), fi), "))");
  }
    _if1367 = _if1366;
  }
  __auto_type getter = _if1367;
  const char* _if1368 = {0};
  if (has_acc) {
    _if1368 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    ", acc_name), " = "), (br).expr), ";\n");
  } else {
    _if1368 = dirt_str_concat(dirt_str_concat("    (void)(", (br).expr), ");\n");
  }
  __auto_type upd = _if1368;
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(acc_decl, (sr).stmts), "  DirtArray* "), fa), " = "), (sr).expr), ";\n"), "  for (uint64_t "), fi), " = 0; "), fi), " < dirt_array_len("), fa), "); "), fi), "++) {\n"), "    "), fn_u__c_type_of(ety)), " "), ivar), " = "), getter), ";\n"), (br).stmts), upd), "  }\n");
  const char* _if1369 = {0};
  if (has_acc) {
    _if1369 = acc_name;
  } else {
    _if1369 = "0";
  }
  __auto_type out_e = _if1369;
  ExprRes _st1370 = {0};
  _st1370.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1370.stmts = code;
  _st1370.expr = out_e;
  _st1370.ty = acc_ty;
  _st1370.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(2ULL)));
  _st1370.err = "";
    _if1371 = _st1370;
  }
    _if1372 = _if1371;
  }
    _if1373 = _if1372;
  }
    _if1374 = _if1373;
  }
    _if1619 = _if1374;
  } else {
  ExprRes _if1618 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st1375 = {0};
  _st1375.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st1375.stmts = "";
  _st1375.expr = dirt_str_concat(dirt_str_concat("(-", num), "LL)");
  _st1375.ty = "I64";
  _st1375.counter = counter;
  _st1375.err = "";
    _if1618 = _st1375;
  } else {
  ExprRes _if1617 = {0};
  if ((k == 3ULL)) {
  ExprRes _st1376 = {0};
  _st1376.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1376.stmts = "";
  _st1376.expr = txt;
  _st1376.ty = "String";
  _st1376.counter = counter;
  _st1376.err = "";
    _if1617 = _st1376;
  } else {
  ExprRes _if1616 = {0};
  if ((k == 4ULL)) {
  ExprRes _if1391 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 5ULL)) {
  ExprRes _st1377 = {0};
  _st1377.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st1377.stmts = "";
  _st1377.expr = "0";
  _st1377.ty = "Unit";
  _st1377.counter = counter;
  _st1377.err = "";
    _if1391 = _st1377;
  } else {
  uint64_t _sa1378 = (uint64_t)(fuel);
  uint64_t _sb1379 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_expr(((_sa1378 < _sb1379) ? (uint64_t)0 : (uint64_t)(_sa1378 - _sb1379)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1390 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if1390 = ir;
  } else {
  ExprRes _if1389 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) == 10ULL)) {
  uint64_t _sa1380 = (uint64_t)(fuel);
  uint64_t _sb1381 = (uint64_t)(1ULL);
  __auto_type ir2 = fn_u__emit_expr(((_sa1380 < _sb1381) ? (uint64_t)0 : (uint64_t)(_sa1380 - _sb1381)), 1ULL, ts, ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), (ir).counter, "", "", "", "");
  ExprRes _if1385 = {0};
  if ((!dirt_str_eq((ir2).err, ""))) {
    _if1385 = ir2;
  } else {
  ExprRes _if1384 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir2).pos) != 5ULL)) {
  ExprRes _st1382 = {0};
  _st1382.pos = (ir2).pos;
  _st1382.stmts = "";
  _st1382.expr = "0";
  _st1382.ty = "U64";
  _st1382.counter = (ir2).counter;
  _st1382.err = "SyntaxError";
    _if1384 = _st1382;
  } else {
  __auto_type t0 = fn_u__resolve_concrete_ty((ir).ty);
  __auto_type t1 = fn_u__resolve_concrete_ty((ir2).ty);
  __auto_type tty = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("Tuple<", t0), ","), t1), ">");
  __auto_type tv = dirt_str_concat("_tup", dirt_u64_to_str((uint64_t)((ir2).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ir).stmts, (ir2).stmts), "  "), fn_u__c_type_of(tty)), " "), tv), " = { ._0 = "), (ir).expr), ", ._1 = "), (ir2).expr), " };\n");
  ExprRes _st1383 = {0};
  _st1383.pos = ((uint64_t)((uint64_t)((ir2).pos) + (uint64_t)(1ULL)));
  _st1383.stmts = st;
  _st1383.expr = tv;
  _st1383.ty = tty;
  _st1383.counter = ((uint64_t)((uint64_t)((ir2).counter) + (uint64_t)(1ULL)));
  _st1383.err = "";
    _if1384 = _st1383;
  }
    _if1385 = _if1384;
  }
    _if1389 = _if1385;
  } else {
  ExprRes _if1388 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st1386 = {0};
  _st1386.pos = (ir).pos;
  _st1386.stmts = "";
  _st1386.expr = "0";
  _st1386.ty = "U64";
  _st1386.counter = (ir).counter;
  _st1386.err = "SyntaxError";
    _if1388 = _st1386;
  } else {
  ExprRes _st1387 = {0};
  _st1387.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st1387.stmts = (ir).stmts;
  _st1387.expr = dirt_str_concat(dirt_str_concat("(", (ir).expr), ")");
  _st1387.ty = (ir).ty;
  _st1387.counter = (ir).counter;
  _st1387.err = "";
    _if1388 = _st1387;
  }
    _if1389 = _if1388;
  }
    _if1390 = _if1389;
  }
    _if1391 = _if1390;
  }
    _if1616 = _if1391;
  } else {
  ExprRes _if1615 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa1392 = (uint64_t)(fuel);
  uint64_t _sb1393 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1392 < _sb1393) ? (uint64_t)0 : (uint64_t)(_sa1392 - _sb1393)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if1397 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1397 = br;
  } else {
  ExprRes _if1396 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st1394 = {0};
  _st1394.pos = (br).pos;
  _st1394.stmts = "";
  _st1394.expr = "0";
  _st1394.ty = "U64";
  _st1394.counter = (br).counter;
  _st1394.err = "SyntaxError";
    _if1396 = _st1394;
  } else {
  ExprRes _st1395 = {0};
  _st1395.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1395.stmts = (br).stmts;
  _st1395.expr = (br).expr;
  _st1395.ty = (br).ty;
  _st1395.counter = (br).counter;
  _st1395.err = "";
    _if1396 = _st1395;
  }
    _if1397 = _if1396;
  }
    _if1615 = _if1397;
  } else {
  ExprRes _if1614 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st1398 = {0};
  _st1398.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1398.stmts = "";
  _st1398.expr = txt;
  _st1398.ty = "Bool";
  _st1398.counter = counter;
  _st1398.err = "";
    _if1614 = _st1398;
  } else {
  ExprRes _if1613 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa1399 = (uint64_t)(fuel);
  uint64_t _sb1400 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_expr(((_sa1399 < _sb1400) ? (uint64_t)0 : (uint64_t)(_sa1399 - _sb1400)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1418 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if1418 = cr;
  } else {
  ExprRes _if1417 = {0};
  if ((!dirt_str_eq((cr).ty, "Bool"))) {
  ExprRes _st1401 = {0};
  _st1401.pos = (cr).pos;
  _st1401.stmts = "";
  _st1401.expr = "0";
  _st1401.ty = "U64";
  _st1401.counter = (cr).counter;
  _st1401.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("if condition must be Bool, got '", (cr).ty), "'"), "");
    _if1417 = _st1401;
  } else {
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  __auto_type zg = fn_u__cond_proves_zero_guard(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), (cr).pos, p0);
  DirtMap* _if1402 = {0};
  if (((zg == 1ULL) && (!dirt_str_eq(p0, "")))) {
    _if1402 = dirt_map_insert(vtypes, dirt_str_concat("$nonzero:", p0), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1402 = vtypes;
  }
  __auto_type vt_then = _if1402;
  dirt_rc_retain(vt_then);
  DirtMap* _if1403 = {0};
  if (((zg == 2ULL) && (!dirt_str_eq(p0, "")))) {
    _if1403 = dirt_map_insert(vtypes, dirt_str_concat("$nonzero:", p0), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1403 = vtypes;
  }
  __auto_type vt_else = _if1403;
  dirt_rc_retain(vt_else);
  uint64_t _sa1404 = (uint64_t)(fuel);
  uint64_t _sb1405 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa1404 < _sb1405) ? (uint64_t)0 : (uint64_t)(_sa1404 - _sb1405)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vt_then, (cr).counter, "", "", "", "");
  ExprRes _if1416 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if1416 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if1411 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa1406 = (uint64_t)(fuel);
  uint64_t _sb1407 = (uint64_t)(1ULL);
    _if1411 = fn_u__emit_expr(((_sa1406 < _sb1407) ? (uint64_t)0 : (uint64_t)(_sa1406 - _sb1407)), 3ULL, ts, p_else, syms, vt_else, (tr).counter, "", "", "", "");
  } else {
  uint64_t _sa1408 = (uint64_t)(fuel);
  uint64_t _sb1409 = (uint64_t)(1ULL);
  __auto_type e_inner = fn_u__emit_expr(((_sa1408 < _sb1409) ? (uint64_t)0 : (uint64_t)(_sa1408 - _sb1409)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vt_else, (tr).counter, "", "", "", "");
  ExprRes _st1410 = {0};
  _st1410.pos = ((uint64_t)((uint64_t)((e_inner).pos) + (uint64_t)(1ULL)));
  _st1410.stmts = (e_inner).stmts;
  _st1410.expr = (e_inner).expr;
  _st1410.ty = (e_inner).ty;
  _st1410.counter = (e_inner).counter;
  _st1410.err = (e_inner).err;
    _if1411 = _st1410;
  }
  __auto_type er = _if1411;
  ExprRes _if1415 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if1415 = er;
  } else {
  ExprRes _if1414 = {0};
  if ((fn_u__types_compat((tr).ty, (er).ty) == false)) {
  ExprRes _st1412 = {0};
  _st1412.pos = pos;
  _st1412.stmts = "";
  _st1412.expr = "0";
  _st1412.ty = "U64";
  _st1412.counter = (er).counter;
  _st1412.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("if branches have incompatible types '", (tr).ty), "' and '"), (er).ty), "'"), "");
    _if1414 = _st1412;
  } else {
  __auto_type ity = fn_u__unify_types((tr).ty, (er).ty);
  __auto_type mvar = dirt_str_concat("_if", dirt_u64_to_str((uint64_t)((er).counter)));
  __auto_type cty = fn_u__c_type_of(ity);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((cr).stmts, "  "), cty), " "), mvar), " = {0};\n"), "  if ("), (cr).expr), ") {\n"), (tr).stmts), "    "), mvar), " = "), (tr).expr), ";\n  } else {\n"), (er).stmts), "    "), mvar), " = "), (er).expr), ";\n  }\n");
  ExprRes _st1413 = {0};
  _st1413.pos = (er).pos;
  _st1413.stmts = code;
  _st1413.expr = mvar;
  _st1413.ty = ity;
  _st1413.counter = ((uint64_t)((uint64_t)((er).counter) + (uint64_t)(1ULL)));
  _st1413.err = "";
    _if1414 = _st1413;
  }
    _if1415 = _if1414;
  }
    _if1416 = _if1415;
  }
    _if1417 = _if1416;
  }
    _if1418 = _if1417;
  }
    _if1613 = _if1418;
  } else {
  ExprRes _if1612 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa1419 = (uint64_t)(fuel);
  uint64_t _sb1420 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_expr(((_sa1419 < _sb1420) ? (uint64_t)0 : (uint64_t)(_sa1419 - _sb1420)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1432 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if1432 = sr;
  } else {
  __auto_type scr_v = dirt_str_concat("_scr", dirt_u64_to_str((uint64_t)((sr).counter)));
  __auto_type out_v = dirt_str_concat("_m", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(1ULL))))));
  const char* _if1421 = {0};
  if (((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 1ULL) && ((sr).pos == ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))))) {
    _if1421 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  } else {
    _if1421 = "";
  }
  __auto_type svar = _if1421;
  __auto_type mvt = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, "$scr_ty", (uint64_t)(uintptr_t)((sr).ty)), "$scr_var", (uint64_t)(uintptr_t)(svar)), "$scr_has_zero", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(mvt);
  uint64_t _sa1422 = (uint64_t)(fuel);
  uint64_t _sb1423 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1422 < _sb1423) ? (uint64_t)0 : (uint64_t)(_sa1422 - _sb1423)), 15ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, mvt, ((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(2ULL))), scr_v, "", "", out_v);
  ExprRes _if1431 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1431 = ar;
  } else {
  ExprRes _if1430 = {0};
  if ((((fn_u__is_int_type((sr).ty) || dirt_str_eq((sr).ty, "String"))) && (dirt_str_contains((ar).stmts, "else {") == false))) {
  ExprRes _st1424 = {0};
  _st1424.pos = (ar).pos;
  _st1424.stmts = "";
  _st1424.expr = "0";
  _st1424.ty = "U64";
  _st1424.counter = (ar).counter;
  _st1424.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, dirt_str_concat(dirt_str_concat("match on '", (sr).ty), "' requires wildcard '_' arm"), "add '_ => ...'");
    _if1430 = _st1424;
  } else {
  ExprRes _if1429 = {0};
  if (((dirt_str_starts_with((sr).ty, "Option<") && (dirt_str_contains((ar).stmts, "else {") == false)) && (((dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(", scr_v), ".is_some)")) == false) || (dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(!", scr_v), ".is_some)")) == false))))) {
  ExprRes _st1425 = {0};
  _st1425.pos = (ar).pos;
  _st1425.stmts = "";
  _st1425.expr = "0";
  _st1425.ty = "U64";
  _st1425.counter = (ar).counter;
  _st1425.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, "match on Option must cover Some and None", "add Option::Some(...) and Option::None");
    _if1429 = _st1425;
  } else {
  ExprRes _if1428 = {0};
  if (((dirt_str_starts_with((sr).ty, "Result<") && (dirt_str_contains((ar).stmts, "else {") == false)) && ((((((dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(", scr_v), ".is_ok)")) || ((dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(", scr_v), ".is_ok && "), scr_v), ".data.ok.is_some)")) && dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(", scr_v), ".is_ok && !"), scr_v), ".data.ok.is_some)")))))) == false)) || (dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(!", scr_v), ".is_ok)")) == false))))) {
  ExprRes _st1426 = {0};
  _st1426.pos = (ar).pos;
  _st1426.stmts = "";
  _st1426.expr = "0";
  _st1426.ty = "U64";
  _st1426.counter = (ar).counter;
  _st1426.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, "match on Result must cover Ok and Err", "add Result::Ok(...) and Result::Err(...)");
    _if1428 = _st1426;
  } else {
  __auto_type cty = fn_u__c_type_of((ar).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((sr).stmts, "  __auto_type "), scr_v), " = "), (sr).expr), ";\n"), "  "), cty), " "), out_v), " = {0};\n"), (ar).stmts);
  ExprRes _st1427 = {0};
  _st1427.pos = (ar).pos;
  _st1427.stmts = code;
  _st1427.expr = out_v;
  _st1427.ty = (ar).ty;
  _st1427.counter = (ar).counter;
  _st1427.err = "";
    _if1428 = _st1427;
  }
    _if1429 = _if1428;
  }
    _if1430 = _if1429;
  }
    _if1431 = _if1430;
  }
    _if1432 = _if1431;
  }
    _if1612 = _if1432;
  } else {
  ExprRes _if1611 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  uint64_t _if1433 = {0};
  if (dirt_map_contains((syms).struct_fields, dirt_str_concat("$ffi_lib:", lname))) {
    _if1433 = 2ULL;
  } else {
    _if1433 = dirt_map_get_u64((syms).layer_extern, lname);
  }
  __auto_type is_ext = _if1433;
  __auto_type mlist = dirt_map_get_str((syms).eff_methods, ename);
  __auto_type pr = fn_u__emit_provide_setup(((uint64_t)((uint64_t)(dirt_str_len(mlist)) + (uint64_t)(2ULL))), mlist, 0ULL, ename, lname, is_ext, counter, "", "");
  ExprRes _if1442 = {0};
  if (dirt_str_eq(ename, "")) {
  ExprRes _st1434 = {0};
  _st1434.pos = pos;
  _st1434.stmts = "";
  _st1434.expr = "0";
  _st1434.ty = "U64";
  _st1434.counter = counter;
  _st1434.err = fn_u__fmt_diag("UnknownLayer", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_str_concat(dirt_str_concat("unknown layer '", lname), "' in provide"), dirt_str_concat(dirt_str_concat("declare 'layer ", lname), " : Effect { ... }' or use a std layer (RealFs, ScopedFs, MemFs, RealHttp, MemHttp, ...)"));
    _if1442 = _st1434;
  } else {
  ExprRes _if1441 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if1441 = pr;
  } else {
  __auto_type prev_unw = dirt_map_get_str(vtypes, "$prov_unwind");
  __auto_type nvt = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, dirt_str_concat("$eff:", ename), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0")), "$prov_unwind", (uint64_t)(uintptr_t)(dirt_str_concat((pr).expr, prev_unw)));
  dirt_rc_retain(nvt);
  uint64_t _sa1435 = (uint64_t)(fuel);
  uint64_t _sb1436 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1435 < _sb1436) ? (uint64_t)0 : (uint64_t)(_sa1435 - _sb1436)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, (pr).counter, "", "", "", "");
  ExprRes _if1440 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1440 = br;
  } else {
  ExprRes _if1439 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st1437 = {0};
  _st1437.pos = (br).pos;
  _st1437.stmts = "";
  _st1437.expr = "0";
  _st1437.ty = "U64";
  _st1437.counter = (br).counter;
  _st1437.err = "SyntaxError";
    _if1439 = _st1437;
  } else {
  __auto_type pv = dirt_str_concat("_prov", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((pr).stmts, (br).stmts), "  __auto_type "), pv), " = "), (br).expr), ";\n"), (pr).expr);
  ExprRes _st1438 = {0};
  _st1438.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1438.stmts = code;
  _st1438.expr = pv;
  _st1438.ty = (br).ty;
  _st1438.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  _st1438.err = "";
    _if1439 = _st1438;
  }
    _if1440 = _if1439;
  }
    _if1441 = _if1440;
  }
    _if1442 = _if1441;
  }
    _if1611 = _if1442;
  } else {
  ExprRes _if1610 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if1608 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if1534 = {0};
  if ((dirt_str_eq(txt, "Array") && dirt_str_eq(vname, "new"))) {
  ExprRes _st1443 = {0};
  _st1443.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1443.stmts = "";
  _st1443.expr = "dirt_array_new()";
  _st1443.ty = "Array";
  _st1443.counter = counter;
  _st1443.err = "";
    _if1534 = _st1443;
  } else {
  ExprRes _if1533 = {0};
  if ((dirt_str_eq(txt, "Map") && dirt_str_eq(vname, "new"))) {
  ExprRes _st1444 = {0};
  _st1444.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1444.stmts = "";
  _st1444.expr = "dirt_map_new()";
  _st1444.ty = "Map";
  _st1444.counter = counter;
  _st1444.err = "";
    _if1533 = _st1444;
  } else {
  ExprRes _if1532 = {0};
  if ((dirt_str_eq(txt, "Bytes") && dirt_str_eq(vname, "from_str"))) {
  uint64_t _sa1445 = (uint64_t)(fuel);
  uint64_t _sb1446 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1445 < _sb1446) ? (uint64_t)0 : (uint64_t)(_sa1445 - _sb1446)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1447 = {0};
  _st1447.pos = (ar).pos;
  _st1447.stmts = (ar).stmts;
  _st1447.expr = dirt_str_concat(dirt_str_concat("dirt_bytes_from_str(", (ar).expr), ")");
  _st1447.ty = "Bytes";
  _st1447.counter = (ar).counter;
  _st1447.err = (ar).err;
    _if1532 = _st1447;
  } else {
  ExprRes _if1531 = {0};
  if ((dirt_str_eq(txt, "Bytes") && dirt_str_eq(vname, "from_utf8"))) {
  uint64_t _sa1448 = (uint64_t)(fuel);
  uint64_t _sb1449 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1448 < _sb1449) ? (uint64_t)0 : (uint64_t)(_sa1448 - _sb1449)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  __auto_type ov = dirt_str_concat("_bu", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  Opt__String "), ov), " = {0}; { const char* _bs = dirt_bytes_to_utf8("), (ar).expr), "); if (_bs) { "), ov), ".is_some = true; "), ov), ".val = _bs; } }\n");
  ExprRes _st1450 = {0};
  _st1450.pos = (ar).pos;
  _st1450.stmts = st;
  _st1450.expr = ov;
  _st1450.ty = "Option<String>";
  _st1450.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1450.err = (ar).err;
    _if1531 = _st1450;
  } else {
  ExprRes _if1530 = {0};
  if ((dirt_str_eq(txt, "Arena") && dirt_str_eq(vname, "mark"))) {
  ExprRes _st1451 = {0};
  _st1451.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1451.stmts = "";
  _st1451.expr = "dirt_arena_mark()";
  _st1451.ty = "U64";
  _st1451.counter = counter;
  _st1451.err = "";
    _if1530 = _st1451;
  } else {
  ExprRes _if1529 = {0};
  if ((dirt_str_eq(txt, "Arena") && dirt_str_eq(vname, "reset"))) {
  uint64_t _sa1452 = (uint64_t)(fuel);
  uint64_t _sb1453 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1452 < _sb1453) ? (uint64_t)0 : (uint64_t)(_sa1452 - _sb1453)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1454 = {0};
  _st1454.pos = (ar).pos;
  _st1454.stmts = dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  dirt_arena_reset("), (ar).expr), ");\n");
  _st1454.expr = "0";
  _st1454.ty = "Unit";
  _st1454.counter = (ar).counter;
  _st1454.err = (ar).err;
    _if1529 = _st1454;
  } else {
  ExprRes _if1528 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "get_str"))) {
  uint64_t _sa1455 = (uint64_t)(fuel);
  uint64_t _sb1456 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1455 < _sb1456) ? (uint64_t)0 : (uint64_t)(_sa1455 - _sb1456)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  __auto_type ov = dirt_str_concat("_js", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  Opt__String "), ov), " = {0}; { const char* _jv = dirt_json_get_str("), (ar).expr), ", "), (ar).ty), "); if (_jv) { "), ov), ".is_some = true; "), ov), ".val = _jv; } }\n");
  ExprRes _st1457 = {0};
  _st1457.pos = (ar).pos;
  _st1457.stmts = st;
  _st1457.expr = ov;
  _st1457.ty = "Option<String>";
  _st1457.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1457.err = (ar).err;
    _if1528 = _st1457;
  } else {
  ExprRes _if1527 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "get_u64"))) {
  uint64_t _sa1458 = (uint64_t)(fuel);
  uint64_t _sb1459 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1458 < _sb1459) ? (uint64_t)0 : (uint64_t)(_sa1458 - _sb1459)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  __auto_type ov = dirt_str_concat("_ju", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  Opt__U64 "), ov), " = {0}; { uint64_t _jv = 0; if (dirt_json_get_u64("), (ar).expr), ", "), (ar).ty), ", &_jv)) { "), ov), ".is_some = true; "), ov), ".val = _jv; } }\n");
  ExprRes _st1460 = {0};
  _st1460.pos = (ar).pos;
  _st1460.stmts = st;
  _st1460.expr = ov;
  _st1460.ty = "Option<U64>";
  _st1460.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1460.err = (ar).err;
    _if1527 = _st1460;
  } else {
  ExprRes _if1526 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "kv_str"))) {
  uint64_t _sa1461 = (uint64_t)(fuel);
  uint64_t _sb1462 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1461 < _sb1462) ? (uint64_t)0 : (uint64_t)(_sa1461 - _sb1462)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1463 = {0};
  _st1463.pos = (ar).pos;
  _st1463.stmts = (ar).stmts;
  _st1463.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_json_kv_str(", (ar).expr), ", "), (ar).ty), ")");
  _st1463.ty = "String";
  _st1463.counter = (ar).counter;
  _st1463.err = (ar).err;
    _if1526 = _st1463;
  } else {
  ExprRes _if1525 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "kv_u64"))) {
  uint64_t _sa1464 = (uint64_t)(fuel);
  uint64_t _sb1465 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1464 < _sb1465) ? (uint64_t)0 : (uint64_t)(_sa1464 - _sb1465)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1466 = {0};
  _st1466.pos = (ar).pos;
  _st1466.stmts = (ar).stmts;
  _st1466.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_json_kv_u64(", (ar).expr), ", "), (ar).ty), ")");
  _st1466.ty = "String";
  _st1466.counter = (ar).counter;
  _st1466.err = (ar).err;
    _if1525 = _st1466;
  } else {
  ExprRes _if1524 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "obj"))) {
  uint64_t _sa1467 = (uint64_t)(fuel);
  uint64_t _sb1468 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1467 < _sb1468) ? (uint64_t)0 : (uint64_t)(_sa1467 - _sb1468)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1469 = {0};
  _st1469.pos = (ar).pos;
  _st1469.stmts = (ar).stmts;
  _st1469.expr = dirt_str_concat(dirt_str_concat("dirt_str_concat(\"{\", dirt_str_concat(", (ar).expr), ", \"}\"))");
  _st1469.ty = "String";
  _st1469.counter = (ar).counter;
  _st1469.err = (ar).err;
    _if1524 = _st1469;
  } else {
  ExprRes _if1523 = {0};
  if ((dirt_str_eq(txt, "MemStats") && dirt_str_eq(vname, "str_count"))) {
  ExprRes _st1470 = {0};
  _st1470.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1470.stmts = "";
  _st1470.expr = "g_dirt_str_count";
  _st1470.ty = "U64";
  _st1470.counter = counter;
  _st1470.err = "";
    _if1523 = _st1470;
  } else {
  ExprRes _if1522 = {0};
  if ((dirt_str_eq(txt, "Tape") && dirt_str_eq(vname, "new"))) {
  uint64_t _sa1471 = (uint64_t)(fuel);
  uint64_t _sb1472 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1471 < _sb1472) ? (uint64_t)0 : (uint64_t)(_sa1471 - _sb1472)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1473 = {0};
  _st1473.pos = (ar).pos;
  _st1473.stmts = (ar).stmts;
  _st1473.expr = dirt_str_concat(dirt_str_concat("dirt_tape_new(", (ar).expr), ")");
  _st1473.ty = "Tape";
  _st1473.counter = (ar).counter;
  _st1473.err = (ar).err;
    _if1522 = _st1473;
  } else {
  ExprRes _if1521 = {0};
  if ((dirt_str_eq(txt, "StrBuf") && dirt_str_eq(vname, "new"))) {
  ExprRes _st1474 = {0};
  _st1474.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1474.stmts = "";
  _st1474.expr = "dirt_strbuf_new()";
  _st1474.ty = "StrBuf";
  _st1474.counter = counter;
  _st1474.err = "";
    _if1521 = _st1474;
  } else {
  ExprRes _if1520 = {0};
  if ((dirt_str_eq(txt, "MemStats") && dirt_str_eq(vname, "reuse_count"))) {
  ExprRes _st1475 = {0};
  _st1475.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1475.stmts = "";
  _st1475.expr = "g_dirt_reuse_count";
  _st1475.ty = "U64";
  _st1475.counter = counter;
  _st1475.err = "";
    _if1520 = _st1475;
  } else {
  ExprRes _if1519 = {0};
  if ((dirt_str_eq(txt, "MemStats") && dirt_str_eq(vname, "free_count"))) {
  ExprRes _st1476 = {0};
  _st1476.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1476.stmts = "";
  _st1476.expr = "g_dirt_free_count";
  _st1476.ty = "U64";
  _st1476.counter = counter;
  _st1476.err = "";
    _if1519 = _st1476;
  } else {
  ExprRes _if1518 = {0};
  if ((dirt_str_eq(txt, "MemStats") && dirt_str_eq(vname, "alloc_count"))) {
  ExprRes _st1477 = {0};
  _st1477.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1477.stmts = "";
  _st1477.expr = "g_dirt_alloc_count";
  _st1477.ty = "U64";
  _st1477.counter = counter;
  _st1477.err = "";
    _if1518 = _st1477;
  } else {
  ExprRes _if1517 = {0};
  if ((dirt_str_eq(txt, "Box") && dirt_str_eq(vname, "new"))) {
  uint64_t _sa1478 = (uint64_t)(fuel);
  uint64_t _sb1479 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1478 < _sb1479) ? (uint64_t)0 : (uint64_t)(_sa1478 - _sb1479)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1481 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1481 = ar;
  } else {
  __auto_type bv = dirt_str_concat("_box", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type cty = fn_u__c_type_of((ar).ty);
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), cty), "* "), bv), " = ("), cty), "*)dirt_rc_alloc_drop(sizeof("), cty), "), NULL);\n"), "  *"), bv), " = "), (ar).expr), ";\n");
  ExprRes _st1480 = {0};
  _st1480.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st1480.stmts = st;
  _st1480.expr = dirt_str_concat("(void*)", bv);
  _st1480.ty = dirt_str_concat(dirt_str_concat("Box<", (ar).ty), ">");
  _st1480.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1480.err = "";
    _if1481 = _st1480;
  }
    _if1517 = _if1481;
  } else {
  ExprRes _if1516 = {0};
  if ((dirt_str_eq(txt, "Option") && dirt_str_eq(vname, "Some"))) {
  uint64_t _sa1482 = (uint64_t)(fuel);
  uint64_t _sb1483 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1482 < _sb1483) ? (uint64_t)0 : (uint64_t)(_sa1482 - _sb1483)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1486 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1486 = ar;
  } else {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  const char* _if1484 = {0};
  if ((dirt_str_starts_with(cur_ret, "Option<") && fn_u__types_compat((ar).ty, fn_u__opt_inner(cur_ret)))) {
    _if1484 = cur_ret;
  } else {
    _if1484 = dirt_str_concat(dirt_str_concat("Option<", fn_u__resolve_concrete_ty((ar).ty)), ">");
  }
  __auto_type oty = _if1484;
  __auto_type ov = dirt_str_concat("_opt", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), fn_u__c_type_of(oty)), " "), ov), " = {0}; "), ov), ".is_some = true; "), ov), ".val = "), (ar).expr), ";\n");
  ExprRes _st1485 = {0};
  _st1485.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st1485.stmts = st;
  _st1485.expr = ov;
  _st1485.ty = oty;
  _st1485.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1485.err = "";
    _if1486 = _st1485;
  }
    _if1516 = _if1486;
  } else {
  ExprRes _if1515 = {0};
  if ((dirt_str_eq(txt, "Option") && dirt_str_eq(vname, "None"))) {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _if1489 = {0};
  if ((dirt_str_starts_with(cur_ret, "Option<") == false)) {
  ExprRes _st1487 = {0};
  _st1487.pos = pos;
  _st1487.stmts = "";
  _st1487.expr = "0";
  _st1487.ty = "U64";
  _st1487.counter = counter;
  _st1487.err = fn_u__fmt_diag("TypeMismatch", ts, pos, "Option::None requires Option<T> return context", "");
    _if1489 = _st1487;
  } else {
  __auto_type ov = dirt_str_concat("_opt", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", fn_u__c_type_of(cur_ret)), " "), ov), " = {0}; "), ov), ".is_some = false;\n");
  ExprRes _st1488 = {0};
  _st1488.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st1488.stmts = st;
  _st1488.expr = ov;
  _st1488.ty = cur_ret;
  _st1488.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st1488.err = "";
    _if1489 = _st1488;
  }
    _if1515 = _if1489;
  } else {
  ExprRes _if1514 = {0};
  if ((dirt_str_eq(txt, "Result") && ((dirt_str_eq(vname, "Ok") || dirt_str_eq(vname, "Err"))))) {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  __auto_type is_ok_c = dirt_str_eq(vname, "Ok");
  const char* _if1491 = {0};
  if (dirt_str_starts_with(cur_ret, "Result<")) {
  const char* _if1490 = {0};
  if (is_ok_c) {
    _if1490 = fn_u__res_ok_ty(cur_ret);
  } else {
    _if1490 = fn_u__res_err_ty(cur_ret);
  }
    _if1491 = _if1490;
  } else {
    _if1491 = "";
  }
  __auto_type exp_ty = _if1491;
  DirtMap* _if1492 = {0};
  if ((!dirt_str_eq(exp_ty, ""))) {
    _if1492 = dirt_map_insert(dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), "$cur_ret", (uint64_t)(uintptr_t)(exp_ty));
  } else {
    _if1492 = dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0"));
  }
  __auto_type ar_vt = _if1492;
  dirt_rc_retain(ar_vt);
  uint64_t _sa1493 = (uint64_t)(fuel);
  uint64_t _sb1494 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1493 < _sb1494) ? (uint64_t)0 : (uint64_t)(_sa1493 - _sb1494)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, ar_vt, counter, "", "", "", "");
  ExprRes _if1502 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1502 = ar;
  } else {
  ExprRes _if1501 = {0};
  if ((dirt_str_starts_with(cur_ret, "Result<") == false)) {
  ExprRes _st1495 = {0};
  _st1495.pos = pos;
  _st1495.stmts = "";
  _st1495.expr = "0";
  _st1495.ty = "U64";
  _st1495.counter = (ar).counter;
  _st1495.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("Result::", vname), " requires Result<T, E> return context"), "");
    _if1501 = _st1495;
  } else {
  ExprRes _if1500 = {0};
  if ((fn_u__types_compat((ar).ty, exp_ty) == false)) {
  ExprRes _st1496 = {0};
  _st1496.pos = pos;
  _st1496.stmts = "";
  _st1496.expr = "0";
  _st1496.ty = "U64";
  _st1496.counter = (ar).counter;
  _st1496.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("Result::", vname), " got '"), (ar).ty), "', expected '"), exp_ty), "'"), "");
    _if1500 = _st1496;
  } else {
  __auto_type rv = dirt_str_concat("_res", dirt_u64_to_str((uint64_t)((ar).counter)));
  const char* _if1497 = {0};
  if (is_ok_c) {
    _if1497 = "true";
  } else {
    _if1497 = "false";
  }
  __auto_type flg = _if1497;
  const char* _if1498 = {0};
  if (is_ok_c) {
    _if1498 = ".data.ok";
  } else {
    _if1498 = ".data.err";
  }
  __auto_type fld = _if1498;
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), fn_u__c_type_of(cur_ret)), " "), rv), " = {0}; "), rv), ".is_ok = "), flg), "; "), rv), fld), " = "), (ar).expr), ";\n");
  ExprRes _st1499 = {0};
  _st1499.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st1499.stmts = st;
  _st1499.expr = rv;
  _st1499.ty = cur_ret;
  _st1499.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1499.err = "";
    _if1500 = _st1499;
  }
    _if1501 = _if1500;
  }
    _if1502 = _if1501;
  }
    _if1514 = _if1502;
  } else {
  ExprRes _if1513 = {0};
  if ((dirt_str_eq(vname, "new") && dirt_map_contains((syms).struct_fields, dirt_str_concat("$ref_base:", txt)))) {
  uint64_t _sa1503 = (uint64_t)(fuel);
  uint64_t _sb1504 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1503 < _sb1504) ? (uint64_t)0 : (uint64_t)(_sa1503 - _sb1504)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1506 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1506 = ar;
  } else {
  ExprRes _st1505 = {0};
  _st1505.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st1505.stmts = (ar).stmts;
  _st1505.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("ref_new__", txt), "("), (ar).expr), ")");
  _st1505.ty = dirt_str_concat(dirt_str_concat("Option<", txt), ">");
  _st1505.counter = (ar).counter;
  _st1505.err = "";
    _if1506 = _st1505;
  }
    _if1513 = _if1506;
  } else {
  ExprRes _if1512 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 6ULL)) {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa1507 = (uint64_t)(fuel);
  uint64_t _sb1508 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa1507 < _sb1508) ? (uint64_t)0 : (uint64_t)(_sa1507 - _sb1508)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", dirt_str_concat(dirt_str_concat(ev, ".data."), vname));
  ExprRes _if1510 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if1510 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n"), (fr).expr);
  ExprRes _st1509 = {0};
  _st1509.pos = (fr).pos;
  _st1509.stmts = st;
  _st1509.expr = ev;
  _st1509.ty = txt;
  _st1509.counter = (fr).counter;
  _st1509.err = "";
    _if1510 = _st1509;
  }
    _if1512 = _if1510;
  } else {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n");
  ExprRes _st1511 = {0};
  _st1511.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st1511.stmts = st;
  _st1511.expr = ev;
  _st1511.ty = txt;
  _st1511.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st1511.err = "";
    _if1512 = _st1511;
  }
    _if1513 = _if1512;
  }
    _if1514 = _if1513;
  }
    _if1515 = _if1514;
  }
    _if1516 = _if1515;
  }
    _if1517 = _if1516;
  }
    _if1518 = _if1517;
  }
    _if1519 = _if1518;
  }
    _if1520 = _if1519;
  }
    _if1521 = _if1520;
  }
    _if1522 = _if1521;
  }
    _if1523 = _if1522;
  }
    _if1524 = _if1523;
  }
    _if1525 = _if1524;
  }
    _if1526 = _if1525;
  }
    _if1527 = _if1526;
  }
    _if1528 = _if1527;
  }
    _if1529 = _if1528;
  }
    _if1530 = _if1529;
  }
    _if1531 = _if1530;
  }
    _if1532 = _if1531;
  }
    _if1533 = _if1532;
  }
    _if1534 = _if1533;
  }
    _if1608 = _if1534;
  } else {
  ExprRes _if1607 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  ExprRes _if1544 = {0};
  if ((dirt_map_contains(vtypes, dirt_str_concat("$eff:", txt)) == false)) {
  ExprRes _st1535 = {0};
  _st1535.pos = pos;
  _st1535.stmts = "";
  _st1535.expr = "0";
  _st1535.ty = "U64";
  _st1535.counter = counter;
  _st1535.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat("effect '", txt), "' not in scope"), dirt_str_concat(dirt_str_concat("add 'needs { ", txt), " }' or 'provide { ... }'"));
    _if1544 = _st1535;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type ekey = dirt_str_concat(dirt_str_concat(txt, "."), mname);
  __auto_type eptys = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$eff_ptys:", ekey));
  ExprRes _if1539 = {0};
  if (dirt_map_contains((syms).eff_ret, ekey)) {
  uint64_t _sa1536 = (uint64_t)(fuel);
  uint64_t _sb1537 = (uint64_t)(1ULL);
    _if1539 = fn_u__emit_expr(((_sa1536 < _sb1537) ? (uint64_t)0 : (uint64_t)(_sa1536 - _sb1537)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", eptys);
  } else {
  ExprRes _st1538 = {0};
  _st1538.pos = pos;
  _st1538.stmts = "";
  _st1538.expr = "0";
  _st1538.ty = "U64";
  _st1538.counter = counter;
  _st1538.err = "";
    _if1539 = _st1538;
  }
  __auto_type ar = _if1539;
  ExprRes _if1543 = {0};
  if ((dirt_map_contains((syms).eff_ret, ekey) == false)) {
  ExprRes _st1540 = {0};
  _st1540.pos = pos;
  _st1540.stmts = "";
  _st1540.expr = "0";
  _st1540.ty = "U64";
  _st1540.counter = counter;
  _st1540.err = fn_u__fmt_diag("UnknownEffectOp", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("effect '", txt), "' has no op '"), mname), "' (ops: "), dirt_map_get_str((syms).eff_methods, txt)), ")"), dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("add 'fn ", mname), "(...) -> T;' to effect "), txt), " or drop your effect decl to use the std prelude"));
    _if1543 = _st1540;
  } else {
  ExprRes _if1542 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1542 = ar;
  } else {
  __auto_type ptr = dirt_str_concat(dirt_str_concat(dirt_str_concat("eff__", txt), "__"), mname);
  __auto_type guard = dirt_str_concat(dirt_str_concat("  if (!", ptr), ") { fprintf(stderr, \"error: MissingProvider\\n\"); exit(1); }\n");
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  ExprRes _st1541 = {0};
  _st1541.pos = (ar).pos;
  _st1541.stmts = dirt_str_concat((ar).stmts, guard);
  _st1541.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(ptr, "("), (ar).expr), ")");
  _st1541.ty = rty;
  _st1541.counter = (ar).counter;
  _st1541.err = "";
    _if1542 = _st1541;
  }
    _if1543 = _if1542;
  }
    _if1544 = _if1543;
  }
    _if1607 = _if1544;
  } else {
  ExprRes _if1606 = {0};
  if ((k1 == 4ULL)) {
  ExprRes _if1566 = {0};
  if (dirt_map_contains((syms).fn_ret, txt)) {
  __auto_type req_effs = dirt_map_get_str((syms).fn_needs, txt);
  __auto_type cur_fn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  ExprRes _if1564 = {0};
  if ((fn_u__check_effs_allowed(((uint64_t)((uint64_t)(dirt_str_len(req_effs)) + (uint64_t)(2ULL))), req_effs, 0ULL, vtypes) == false)) {
  ExprRes _st1545 = {0};
  _st1545.pos = pos;
  _st1545.stmts = "";
  _st1545.expr = "0";
  _st1545.ty = "U64";
  _st1545.counter = counter;
  _st1545.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("callee '", txt), "' requires effects {"), req_effs), "}"), "declare them in needs or provide");
    _if1564 = _st1545;
  } else {
  ExprRes _if1563 = {0};
  if (((dirt_str_eq(cur_fn, txt) && (dirt_map_contains(vtypes, "$eff:Diverge") == false)) && (fn_u__check_structural_descent(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), p0, vtypes) == false))) {
  ExprRes _st1546 = {0};
  _st1546.pos = pos;
  _st1546.stmts = "";
  _st1546.expr = "0";
  _st1546.ty = "U64";
  _st1546.counter = counter;
  _st1546.err = fn_u__fmt_diag("NonTerminatingRecursion", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("recursive call to '", txt), "' must shrink '"), p0), "' via sat_sub(k>=1) or ADT subterm"), dirt_str_concat(dirt_str_concat("pass ", p0), ".sat_sub(1) or declare 'needs { Diverge }'"));
    _if1563 = _st1546;
  } else {
  ExprRes _if1562 = {0};
  if ((dirt_str_eq(cur_fn, txt) && dirt_str_eq(dirt_map_get_str(vtypes, "$tail"), "1"))) {
  __auto_type pnames = dirt_map_get_str(vtypes, "$pnames");
  uint64_t _sa1547 = (uint64_t)(fuel);
  uint64_t _sb1548 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa1547 < _sb1548) ? (uint64_t)0 : (uint64_t)(_sa1547 - _sb1548)), 16ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", pnames);
  ExprRes _if1556 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if1556 = tr;
  } else {
  __auto_type nk = dirt_array_get_u64((ts).kinds, (tr).pos);
  ExprRes _if1555 = {0};
  if ((((fn_u__binop_prec(nk) == 0ULL) && (nk != 14ULL)) && (nk != 28ULL))) {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  __auto_type zero_e = dirt_str_concat(dirt_str_concat("(", fn_u__c_type_of(rty)), "){0}");
  ExprRes _st1549 = {0};
  _st1549.pos = (tr).pos;
  _st1549.stmts = (tr).stmts;
  _st1549.expr = zero_e;
  _st1549.ty = rty;
  _st1549.counter = (tr).counter;
  _st1549.err = "";
    _if1555 = _st1549;
  } else {
  uint64_t _sa1550 = (uint64_t)(fuel);
  uint64_t _sb1551 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1550 < _sb1551) ? (uint64_t)0 : (uint64_t)(_sa1550 - _sb1551)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", dirt_map_get_str((syms).struct_fields, dirt_str_concat("$fn_ptys:", txt)));
  ExprRes _if1554 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1554 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if1552 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if1552 = txt;
  } else {
    _if1552 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if1552;
  ExprRes _st1553 = {0};
  _st1553.pos = (ar).pos;
  _st1553.stmts = (ar).stmts;
  _st1553.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st1553.ty = rty;
  _st1553.counter = (ar).counter;
  _st1553.err = "";
    _if1554 = _st1553;
  }
    _if1555 = _if1554;
  }
    _if1556 = _if1555;
  }
    _if1562 = _if1556;
  } else {
  uint64_t _sa1557 = (uint64_t)(fuel);
  uint64_t _sb1558 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1557 < _sb1558) ? (uint64_t)0 : (uint64_t)(_sa1557 - _sb1558)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", dirt_map_get_str((syms).struct_fields, dirt_str_concat("$fn_ptys:", txt)));
  ExprRes _if1561 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1561 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if1559 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if1559 = txt;
  } else {
    _if1559 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if1559;
  ExprRes _st1560 = {0};
  _st1560.pos = (ar).pos;
  _st1560.stmts = (ar).stmts;
  _st1560.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st1560.ty = rty;
  _st1560.counter = (ar).counter;
  _st1560.err = "";
    _if1561 = _st1560;
  }
    _if1562 = _if1561;
  }
    _if1563 = _if1562;
  }
    _if1564 = _if1563;
  }
    _if1566 = _if1564;
  } else {
  ExprRes _st1565 = {0};
  _st1565.pos = pos;
  _st1565.stmts = "";
  _st1565.expr = "0";
  _st1565.ty = "U64";
  _st1565.counter = counter;
  _st1565.err = fn_u__fmt_diag("UnknownFn", ts, pos, dirt_str_concat(dirt_str_concat("undefined function '", txt), "'"), "");
    _if1566 = _st1565;
  }
    _if1606 = _if1566;
  } else {
  ExprRes _if1605 = {0};
  if (((k1 == 8ULL) && dirt_map_contains((syms).struct_fields, dirt_str_concat("$gstruct_pos:", txt)))) {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  __auto_type sv = dirt_str_concat("_st", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa1567 = (uint64_t)(fuel);
  uint64_t _sb1568 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa1567 < _sb1568) ? (uint64_t)0 : (uint64_t)(_sa1567 - _sb1568)), 14ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", sv);
  ExprRes _if1570 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if1570 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), (tr).cty), " "), sv), " = {0};\n"), (fr).expr);
  ExprRes _st1569 = {0};
  _st1569.pos = (fr).pos;
  _st1569.stmts = st;
  _st1569.expr = sv;
  _st1569.ty = (tr).bty;
  _st1569.counter = (fr).counter;
  _st1569.err = "";
    _if1570 = _st1569;
  }
    _if1605 = _if1570;
  } else {
  ExprRes _if1604 = {0};
  if (((k1 == 8ULL) && dirt_map_contains((syms).struct_fields, dirt_str_concat("$genum_pos:", txt)))) {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))));
  __auto_type p_after_v = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if1576 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_v) == 6ULL)) {
  __auto_type ev = dirt_str_concat("_gev", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa1571 = (uint64_t)(fuel);
  uint64_t _sb1572 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa1571 < _sb1572) ? (uint64_t)0 : (uint64_t)(_sa1571 - _sb1572)), 14ULL, ts, ((uint64_t)((uint64_t)(p_after_v) + (uint64_t)(1ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", dirt_str_concat(dirt_str_concat(ev, ".data."), vname));
  ExprRes _if1574 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if1574 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), (tr).cty), " "), ev), " = {0}; "), ev), ".tag = "), (tr).cty), "__"), vname), ";\n"), (fr).expr);
  ExprRes _st1573 = {0};
  _st1573.pos = (fr).pos;
  _st1573.stmts = st;
  _st1573.expr = ev;
  _st1573.ty = (tr).bty;
  _st1573.counter = (fr).counter;
  _st1573.err = "";
    _if1574 = _st1573;
  }
    _if1576 = _if1574;
  } else {
  __auto_type ev = dirt_str_concat("_gev", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", (tr).cty), " "), ev), " = {0}; "), ev), ".tag = "), (tr).cty), "__"), vname), ";\n");
  ExprRes _st1575 = {0};
  _st1575.pos = p_after_v;
  _st1575.stmts = st;
  _st1575.expr = ev;
  _st1575.ty = (tr).bty;
  _st1575.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st1575.err = "";
    _if1576 = _st1575;
  }
    _if1604 = _if1576;
  } else {
  ExprRes _if1603 = {0};
  if (((k1 == 8ULL) && dirt_map_contains((syms).struct_fields, dirt_str_concat("$gfn_pos:", txt)))) {
  __auto_type ar_ang = fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), 1ULL, "<");
  uint64_t _sa1577 = (uint64_t)(dirt_str_len((ar_ang).expr));
  uint64_t _sb1578 = (uint64_t)(1ULL);
  __auto_type targs = dirt_str_slice((ar_ang).expr, 1ULL, ((_sa1577 < _sb1578) ? (uint64_t)0 : (uint64_t)(_sa1577 - _sb1578)));
  __auto_type tparams = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$gfn_tparams:", txt));
  __auto_type tmap = fn_u__build_tparam_map(16ULL, tparams, 0ULL, targs, 0ULL, fn_u__empty_str_map());
  dirt_rc_retain(tmap);
  __auto_type gpos = fn_u__str_to_u64(dirt_map_get_str((syms).struct_fields, dirt_str_concat("$gfn_pos:", txt)));
  __auto_type gpr = fn_u__parse_params(ts, gpos, (syms).enum_set);
  __auto_type gtr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((gpr).pos) + (uint64_t)(1ULL))));
  __auto_type ret_bty = fn_u__subst_type_name(16ULL, (gtr).bty, tmap);
  __auto_type p_args = ((uint64_t)((uint64_t)((ar_ang).pos) + (uint64_t)(1ULL)));
  uint64_t _sa1579 = (uint64_t)(fuel);
  uint64_t _sb1580 = (uint64_t)(1ULL);
  __auto_type arg_r = fn_u__emit_expr(((_sa1579 < _sb1580) ? (uint64_t)0 : (uint64_t)(_sa1579 - _sb1580)), 12ULL, ts, p_args, syms, vtypes, counter, "", "", "", "");
  ExprRes _if1591 = {0};
  if ((!dirt_str_eq((arg_r).err, ""))) {
    _if1591 = arg_r;
  } else {
  __auto_type pn0 = (gpr).first_param;
  __auto_type ptys = dirt_map_get_str((gpr).vtypes, "$ptys");
  __auto_type si0 = fn_u__scan_semi_item(((uint64_t)((uint64_t)(dirt_str_len(ptys)) + (uint64_t)(1ULL))), ptys, 0ULL);
  __auto_type p0_ty = fn_u__subst_type_name(16ULL, dirt_str_slice(ptys, 0ULL, si0), tmap);
  __auto_type c0 = dirt_str_concat("_gf0_", dirt_u64_to_str((uint64_t)((arg_r).counter)));
  __auto_type gvt0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(fn_u__empty_str_map(), "$cur_fn", (uint64_t)(uintptr_t)(txt)), "$cur_ret", (uint64_t)(uintptr_t)(ret_bty)), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(gvt0);
  DirtMap* _if1581 = {0};
  if ((!dirt_str_eq(pn0, ""))) {
    _if1581 = dirt_map_insert(dirt_map_insert(dirt_map_insert(gvt0, pn0, (uint64_t)(uintptr_t)(p0_ty)), dirt_str_concat("$cvar:", pn0), (uint64_t)(uintptr_t)(c0)), dirt_str_concat("$reuse:", pn0), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1581 = gvt0;
  }
  __auto_type gvt1 = _if1581;
  dirt_rc_retain(gvt1);
  const char* _if1582 = {0};
  if ((!dirt_str_eq(pn0, ""))) {
    _if1582 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((arg_r).stmts, "  "), fn_u__c_type_of(p0_ty)), " "), c0), " = "), (arg_r).expr), ";\n");
  } else {
    _if1582 = (arg_r).stmts;
  }
  __auto_type st0 = _if1582;
  __auto_type c_base = ((uint64_t)((uint64_t)((arg_r).counter) + (uint64_t)(1ULL)));
  __auto_type p_comma = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len((gpr).param_names_csv)) + (uint64_t)(1ULL))), (gpr).param_names_csv, 0ULL);
  __auto_type has_p1 = (p_comma < dirt_str_len((gpr).param_names_csv));
  const char* _if1583 = {0};
  if (has_p1) {
    _if1583 = dirt_str_slice((gpr).param_names_csv, ((uint64_t)((uint64_t)(p_comma) + (uint64_t)(1ULL))), dirt_str_len((gpr).param_names_csv));
  } else {
    _if1583 = "";
  }
  __auto_type pn1 = _if1583;
  const char* _if1584 = {0};
  if ((has_p1 && (si0 < dirt_str_len(ptys)))) {
    _if1584 = fn_u__subst_type_name(16ULL, dirt_str_slice(ptys, ((uint64_t)((uint64_t)(si0) + (uint64_t)(1ULL))), dirt_str_len(ptys)), tmap);
  } else {
    _if1584 = "U64";
  }
  __auto_type p1_ty = _if1584;
  __auto_type c1 = dirt_str_concat("_gf1_", dirt_u64_to_str((uint64_t)(c_base)));
  DirtMap* _if1585 = {0};
  if (has_p1) {
    _if1585 = dirt_map_insert(dirt_map_insert(dirt_map_insert(gvt1, pn1, (uint64_t)(uintptr_t)(p1_ty)), dirt_str_concat("$cvar:", pn1), (uint64_t)(uintptr_t)(c1)), dirt_str_concat("$reuse:", pn1), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1585 = gvt1;
  }
  __auto_type gvt2 = _if1585;
  dirt_rc_retain(gvt2);
  const char* _if1586 = {0};
  if (has_p1) {
    _if1586 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st0, "  "), fn_u__c_type_of(p1_ty)), " "), c1), " = "), (arg_r).ty), ";\n");
  } else {
    _if1586 = st0;
  }
  __auto_type st1 = _if1586;
  uint64_t _sa1587 = (uint64_t)(fuel);
  uint64_t _sb1588 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1587 < _sb1588) ? (uint64_t)0 : (uint64_t)(_sa1587 - _sb1588)), 0ULL, ts, ((uint64_t)((uint64_t)((gtr).pos) + (uint64_t)(1ULL))), syms, gvt2, ((uint64_t)((uint64_t)(c_base) + (uint64_t)(1ULL))), "", "", "", "");
  ExprRes _if1590 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1590 = br;
  } else {
  ExprRes _st1589 = {0};
  _st1589.pos = (arg_r).pos;
  _st1589.stmts = dirt_str_concat(st1, (br).stmts);
  _st1589.expr = (br).expr;
  _st1589.ty = ret_bty;
  _st1589.counter = (br).counter;
  _st1589.err = "";
    _if1590 = _st1589;
  }
    _if1591 = _if1590;
  }
    _if1603 = _if1591;
  } else {
  ExprRes _if1602 = {0};
  if ((((k1 == 6ULL) && fn_u__is_upper(dirt_str_byte_at(txt, 0ULL))) && (dirt_map_contains((syms).struct_fields, dirt_str_concat("$const:", txt)) == false))) {
  __auto_type sv = dirt_str_concat("_st", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa1592 = (uint64_t)(fuel);
  uint64_t _sb1593 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa1592 < _sb1593) ? (uint64_t)0 : (uint64_t)(_sa1592 - _sb1593)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", sv);
  ExprRes _if1595 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if1595 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), sv), " = {0};\n"), (fr).expr);
  ExprRes _st1594 = {0};
  _st1594.pos = (fr).pos;
  _st1594.stmts = st;
  _st1594.expr = sv;
  _st1594.ty = txt;
  _st1594.counter = (fr).counter;
  _st1594.err = "";
    _if1595 = _st1594;
  }
    _if1602 = _if1595;
  } else {
  ExprRes _if1601 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  __auto_type vty = dirt_map_get_str(vtypes, txt);
  const char* _if1596 = {0};
  if (dirt_map_contains(vtypes, dirt_str_concat("$cvar:", txt))) {
    _if1596 = dirt_map_get_str(vtypes, dirt_str_concat("$cvar:", txt));
  } else {
    _if1596 = txt;
  }
  __auto_type ce = _if1596;
  ExprRes _st1597 = {0};
  _st1597.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1597.stmts = "";
  _st1597.expr = ce;
  _st1597.ty = vty;
  _st1597.counter = counter;
  _st1597.err = "";
    _if1601 = _st1597;
  } else {
  ExprRes _if1600 = {0};
  if (dirt_map_contains((syms).struct_fields, dirt_str_concat("$const:", txt))) {
  ExprRes _st1598 = {0};
  _st1598.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1598.stmts = "";
  _st1598.expr = dirt_str_concat("const__", txt);
  _st1598.ty = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$const:", txt));
  _st1598.counter = counter;
  _st1598.err = "";
    _if1600 = _st1598;
  } else {
  ExprRes _st1599 = {0};
  _st1599.pos = pos;
  _st1599.stmts = "";
  _st1599.expr = "0";
  _st1599.ty = "U64";
  _st1599.counter = counter;
  _st1599.err = fn_u__fmt_diag("UnknownVar", ts, pos, dirt_str_concat(dirt_str_concat("undefined variable '", txt), "'"), "");
    _if1600 = _st1599;
  }
    _if1601 = _if1600;
  }
    _if1602 = _if1601;
  }
    _if1603 = _if1602;
  }
    _if1604 = _if1603;
  }
    _if1605 = _if1604;
  }
    _if1606 = _if1605;
  }
    _if1607 = _if1606;
  }
    _if1608 = _if1607;
  }
    _if1610 = _if1608;
  } else {
  ExprRes _st1609 = {0};
  _st1609.pos = pos;
  _st1609.stmts = "";
  _st1609.expr = "0";
  _st1609.ty = "U64";
  _st1609.counter = counter;
  _st1609.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected token in expression", "");
    _if1610 = _st1609;
  }
    _if1611 = _if1610;
  }
    _if1612 = _if1611;
  }
    _if1613 = _if1612;
  }
    _if1614 = _if1613;
  }
    _if1615 = _if1614;
  }
    _if1616 = _if1615;
  }
    _if1617 = _if1616;
  }
    _if1618 = _if1617;
  }
    _if1619 = _if1618;
  }
    _if1620 = _if1619;
  }
    _if1621 = _if1620;
  }
    _if1622 = _if1621;
  }
    _if1623 = _if1622;
  }
    _if1624 = _if1623;
  }
    _if1625 = _if1624;
  }
    _if1626 = _if1625;
  }
    _if1627 = _if1626;
  }
    _if1628 = _if1627;
  }
    _if1629 = _if1628;
  }
    _if1630 = _if1629;
  }
    _if1631 = _if1630;
  }
    _if1632 = _if1631;
  }
    _if1633 = _if1632;
  }
    _if1634 = _if1633;
  }
    _if1635 = _if1634;
  }
  return _if1635;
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

static const char* fn_u__find_law_layer(uint64_t rem, TokStream ts, uint64_t pos, uint64_t end_pos) {
_tco:;
  const char* _if8 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if8 = "proved(z3)";
  } else {
  const char* _if7 = {0};
  if ((dirt_str_eq(dirt_array_get_str((ts).texts, pos), "provide") && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 6ULL))) {
    _if7 = dirt_str_concat(dirt_str_concat("proved_under(", dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))))), ")");
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta6 = end_pos;
  rem = _ta3;
  ts = _ta4;
  pos = _ta5;
  end_pos = _ta6;
  goto _tco;
    _if7 = (const char*){0};
  }
    _if8 = _if7;
  }
  return _if8;
}

static bool fn_u__tok_seq_eq(uint64_t rem, TokStream ts, uint64_t a, uint64_t b, uint64_t len) {
_tco:;
  bool _if11 = {0};
  if (((rem == 0ULL) || (len == 0ULL))) {
    _if11 = true;
  } else {
  bool _if10 = {0};
  if (((dirt_array_get_u64((ts).kinds, a) != dirt_array_get_u64((ts).kinds, b)) || (!dirt_str_eq(dirt_array_get_str((ts).texts, a), dirt_array_get_str((ts).texts, b))))) {
    _if10 = false;
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  uint64_t _sa7 = (uint64_t)(len);
  uint64_t _sb8 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(a) + (uint64_t)(1ULL)));
  __auto_type _ta6 = ((uint64_t)((uint64_t)(b) + (uint64_t)(1ULL)));
  __auto_type _ta9 = ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8));
  rem = _ta3;
  ts = _ta4;
  a = _ta5;
  b = _ta6;
  len = _ta9;
  goto _tco;
    _if10 = (bool){0};
  }
    _if11 = _if10;
  }
  return _if11;
}

static bool fn_u__is_reflexive_law_body(TokStream ts, uint64_t p_brace, uint64_t next_pos) {
  uint64_t _sa1 = (uint64_t)(next_pos);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type b_end = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  uint64_t _sa3 = (uint64_t)(b_end);
  uint64_t _sb4 = (uint64_t)(p_brace);
  __auto_type eq_p = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4))) + (uint64_t)(1ULL))), ts, p_brace, b_end, 18ULL);
  bool _if9 = {0};
  if ((((eq_p == 0ULL) || (eq_p <= p_brace)) || (((uint64_t)((uint64_t)(eq_p) + (uint64_t)(1ULL))) >= b_end))) {
    _if9 = false;
  } else {
  uint64_t _sa5 = (uint64_t)(eq_p);
  uint64_t _sb6 = (uint64_t)(p_brace);
  __auto_type llen = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  uint64_t _sa7 = (uint64_t)(b_end);
  uint64_t _sb8 = (uint64_t)(((uint64_t)((uint64_t)(eq_p) + (uint64_t)(1ULL))));
  __auto_type rlen = ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8));
    _if9 = ((llen == rlen) && fn_u__tok_seq_eq(((uint64_t)((uint64_t)(llen) + (uint64_t)(1ULL))), ts, p_brace, ((uint64_t)((uint64_t)(eq_p) + (uint64_t)(1ULL))), llen));
  }
  return _if9;
}

static ParamsRes fn_u__parse_law_params_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, const char* smt_decls, DirtMap* vtypes) {
_tco:;
  ParamsRes _if17 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 5ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ParamsRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.c_params = "";
  _st1.c_types = "";
  _st1.smt_params = "";
  _st1.smt_decls = smt_decls;
  _st1.first_param = "";
  _st1.param_names_csv = "";
  _st1.vtypes = vtypes;
    _if17 = _st1;
  } else {
  uint64_t _if2 = {0};
  if (((dirt_array_get_u64((ts).kinds, pos) == 24ULL) || (dirt_array_get_u64((ts).kinds, pos) == 25ULL))) {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  } else {
    _if2 = pos;
  }
  __auto_type pa = _if2;
  __auto_type pname = dirt_array_get_str((ts).texts, pa);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pa) + (uint64_t)(2ULL))));
  __auto_type bty = (tr).bty;
  __auto_type is_ref = dirt_map_contains((syms).struct_fields, dirt_str_concat("$ref_base:", bty));
  const char* _if3 = {0};
  if (is_ref) {
    _if3 = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$ref_base:", bty));
  } else {
    _if3 = bty;
  }
  __auto_type base_bty = _if3;
  __auto_type ssort = fn_u__smt_sort_of(base_bty, (syms).enum_set);
  const char* _if6 = {0};
  if (is_ref) {
  __auto_type pstart = fn_u__str_to_u64(dirt_map_get_str((syms).struct_fields, dirt_str_concat("$ref_pstart:", bty)));
  const char* _if5 = {0};
  if ((pstart > 0ULL)) {
  __auto_type pr = fn_u__emit_smt_expr(((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(4ULL)))) + (uint64_t)(32ULL))), 1ULL, ts, pstart, syms, dirt_map_insert(fn_u__empty_str_map(), "self", (uint64_t)(uintptr_t)(base_bty)), 0ULL, "", "", "");
  const char* _if4 = {0};
  if (dirt_str_eq((pr).err, "")) {
    _if4 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(assert (let ((v__self v__", pname), ")) "), (pr).expr), "))\n");
  } else {
    _if4 = "";
  }
    _if5 = _if4;
  } else {
    _if5 = "";
  }
    _if6 = _if5;
  } else {
    _if6 = "";
  }
  __auto_type ref_assert = _if6;
  const char* _if7 = {0};
  if ((dirt_str_eq(ssort, "") || dirt_str_eq(smt_decls, "SKIP"))) {
    _if7 = "SKIP";
  } else {
    _if7 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_decls, "(declare-const v__"), pname), " "), ssort), ")\n"), fn_u__smt_range_assert(pname, base_bty)), ref_assert);
  }
  __auto_type nsd = _if7;
  uint64_t _if8 = {0};
  if ((dirt_array_get_u64((ts).kinds, (tr).pos) == 10ULL)) {
    _if8 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL)));
  } else {
    _if8 = (tr).pos;
  }
  __auto_type p_after = _if8;
  uint64_t _sa9 = (uint64_t)(rem);
  uint64_t _sb10 = (uint64_t)(1ULL);
  __auto_type _ta11 = ((_sa9 < _sb10) ? (uint64_t)0 : (uint64_t)(_sa9 - _sb10));
  __auto_type _ta12 = ts;
  __auto_type _ta13 = p_after;
  __auto_type _ta14 = syms;
  __auto_type _ta15 = nsd;
  __auto_type _ta16 = dirt_map_insert(vtypes, pname, (uint64_t)(uintptr_t)(bty));
  rem = _ta11;
  ts = _ta12;
  pos = _ta13;
  syms = _ta14;
  smt_decls = _ta15;
  vtypes = _ta16;
  goto _tco;
    _if17 = (ParamsRes){0};
  }
  return _if17;
}

static CompileRes fn_u__emit_fns_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, const char* acc, const char* wasm_acc, const char* smt_fns, DirtArray* law_names, DirtArray* law_smts, DirtArray* law_labels) {
_tco:;
  CompileRes _if237 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  CompileRes _st1 = {0};
  _st1.c_code = acc;
  _st1.wasm_code = wasm_acc;
  _st1.law_names = law_names;
  _st1.law_smts = law_smts;
  _st1.law_labels = law_labels;
  _st1.err = "";
    _if237 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  CompileRes _if236 = {0};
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
  __auto_type _ta14 = law_labels;
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  syms = _ta8;
  acc = _ta9;
  wasm_acc = _ta10;
  smt_fns = _ta11;
  law_names = _ta12;
  law_smts = _ta13;
  law_labels = _ta14;
  goto _tco;
    _if236 = (CompileRes){0};
  } else {
  CompileRes _if235 = {0};
  if (dirt_str_eq(kw, "type")) {
  __auto_type tname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type btr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  __auto_type p_semi = fn_u__find_tok_kind(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, (btr).pos, dirt_array_len((ts).kinds), 13ULL);
  uint64_t _if15 = {0};
  if ((p_semi == 0ULL)) {
    _if15 = ((uint64_t)((uint64_t)((btr).pos) + (uint64_t)(2ULL)));
  } else {
    _if15 = ((uint64_t)((uint64_t)(p_semi) + (uint64_t)(1ULL)));
  }
  __auto_type next_pos = _if15;
  __auto_type pstart = fn_u__str_to_u64(dirt_map_get_str((syms).struct_fields, dirt_str_concat("$ref_pstart:", tname)));
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  ExprRes _if17 = {0};
  if ((pstart > 0ULL)) {
    _if17 = fn_u__emit_expr(fuel, 1ULL, ts, pstart, syms, dirt_map_insert(dirt_map_insert(fn_u__empty_str_map(), "self", (uint64_t)(uintptr_t)((btr).bty)), "$reuse:self", (uint64_t)(uintptr_t)("1")), 1ULL, "", "", "", "");
  } else {
  ExprRes _st16 = {0};
  _st16.pos = 0ULL;
  _st16.stmts = "";
  _st16.expr = "true";
  _st16.ty = "Bool";
  _st16.counter = 1ULL;
  _st16.err = "";
    _if17 = _st16;
  }
  __auto_type pr = _if17;
  CompileRes _if31 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
  CompileRes _st18 = {0};
  _st18.c_code = "";
  _st18.wasm_code = "";
  _st18.law_names = law_names;
  _st18.law_smts = law_smts;
  _st18.law_labels = law_labels;
  _st18.err = (pr).err;
    _if31 = _st18;
  } else {
  __auto_type fn_c = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("static Opt__", tname), " ref_new__"), tname), "("), (btr).cty), " self) {\n"), (pr).stmts), "  Opt__"), tname), " _o = {0};\n  if ("), (pr).expr), ") { _o.is_some = true; _o.val = self; }\n  return _o;\n}\n\n");
  uint64_t _sa19 = (uint64_t)(rem);
  uint64_t _sb20 = (uint64_t)(1ULL);
  __auto_type _ta21 = ((_sa19 < _sb20) ? (uint64_t)0 : (uint64_t)(_sa19 - _sb20));
  __auto_type _ta22 = ts;
  __auto_type _ta23 = next_pos;
  __auto_type _ta24 = syms;
  __auto_type _ta25 = dirt_str_concat(acc, fn_c);
  __auto_type _ta26 = wasm_acc;
  __auto_type _ta27 = smt_fns;
  __auto_type _ta28 = law_names;
  __auto_type _ta29 = law_smts;
  __auto_type _ta30 = law_labels;
  rem = _ta21;
  ts = _ta22;
  pos = _ta23;
  syms = _ta24;
  acc = _ta25;
  wasm_acc = _ta26;
  smt_fns = _ta27;
  law_names = _ta28;
  law_smts = _ta29;
  law_labels = _ta30;
  goto _tco;
    _if31 = (CompileRes){0};
  }
    _if235 = _if31;
  } else {
  CompileRes _if234 = {0};
  if ((dirt_str_eq(kw, "enum") || dirt_str_eq(kw, "effect"))) {
  uint64_t _if32 = {0};
  if ((dirt_str_eq(kw, "enum") && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL))) {
    _if32 = ((uint64_t)((uint64_t)((fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<")).pos) + (uint64_t)(1ULL)));
  } else {
    _if32 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  }
  __auto_type p_b = _if32;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_b, 1ULL);
  uint64_t _sa33 = (uint64_t)(rem);
  uint64_t _sb34 = (uint64_t)(1ULL);
  __auto_type _ta35 = ((_sa33 < _sb34) ? (uint64_t)0 : (uint64_t)(_sa33 - _sb34));
  __auto_type _ta36 = ts;
  __auto_type _ta37 = next_pos;
  __auto_type _ta38 = syms;
  __auto_type _ta39 = acc;
  __auto_type _ta40 = wasm_acc;
  __auto_type _ta41 = smt_fns;
  __auto_type _ta42 = law_names;
  __auto_type _ta43 = law_smts;
  __auto_type _ta44 = law_labels;
  rem = _ta35;
  ts = _ta36;
  pos = _ta37;
  syms = _ta38;
  acc = _ta39;
  wasm_acc = _ta40;
  smt_fns = _ta41;
  law_names = _ta42;
  law_smts = _ta43;
  law_labels = _ta44;
  goto _tco;
    _if234 = (CompileRes){0};
  } else {
  CompileRes _if233 = {0};
  if (dirt_str_eq(kw, "struct")) {
  uint64_t _if45 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
    _if45 = ((uint64_t)((uint64_t)((fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<")).pos) + (uint64_t)(1ULL)));
  } else {
    _if45 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  }
  __auto_type p_b = _if45;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_b, 1ULL);
  uint64_t _sa46 = (uint64_t)(rem);
  uint64_t _sb47 = (uint64_t)(1ULL);
  __auto_type _ta48 = ((_sa46 < _sb47) ? (uint64_t)0 : (uint64_t)(_sa46 - _sb47));
  __auto_type _ta49 = ts;
  __auto_type _ta50 = next_pos;
  __auto_type _ta51 = syms;
  __auto_type _ta52 = acc;
  __auto_type _ta53 = wasm_acc;
  __auto_type _ta54 = smt_fns;
  __auto_type _ta55 = law_names;
  __auto_type _ta56 = law_smts;
  __auto_type _ta57 = law_labels;
  rem = _ta48;
  ts = _ta49;
  pos = _ta50;
  syms = _ta51;
  acc = _ta52;
  wasm_acc = _ta53;
  smt_fns = _ta54;
  law_names = _ta55;
  law_smts = _ta56;
  law_labels = _ta57;
  goto _tco;
    _if233 = (CompileRes){0};
  } else {
  CompileRes _if232 = {0};
  if (dirt_str_eq(kw, "const")) {
  __auto_type cname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type er = fn_u__emit_expr(fuel, 1ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, fn_u__empty_str_map(), 1ULL, "", "", "", "");
  CompileRes _if74 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
  CompileRes _st58 = {0};
  _st58.c_code = "";
  _st58.wasm_code = "";
  _st58.law_names = law_names;
  _st58.law_smts = law_smts;
  _st58.law_labels = law_labels;
  _st58.err = (er).err;
    _if74 = _st58;
  } else {
  uint64_t _if59 = {0};
  if ((dirt_array_get_u64((ts).kinds, (er).pos) == 13ULL)) {
    _if59 = ((uint64_t)((uint64_t)((er).pos) + (uint64_t)(1ULL)));
  } else {
    _if59 = (er).pos;
  }
  __auto_type next_pos = _if59;
  __auto_type cd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("static const ", (tr).cty), " const__"), cname), " = "), (er).expr), ";\n");
  __auto_type rsort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if61 = {0};
  if ((!dirt_str_eq(rsort, ""))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 1ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, fn_u__empty_str_map(), 0ULL, "", "", "");
  const char* _if60 = {0};
  if (dirt_str_eq((sf).err, "")) {
    _if60 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_fns, "(define-fun const__"), cname), " () "), rsort), " "), (sf).expr), ")\n");
  } else {
    _if60 = smt_fns;
  }
    _if61 = _if60;
  } else {
    _if61 = smt_fns;
  }
  __auto_type nsmt = _if61;
  uint64_t _sa62 = (uint64_t)(rem);
  uint64_t _sb63 = (uint64_t)(1ULL);
  __auto_type _ta64 = ((_sa62 < _sb63) ? (uint64_t)0 : (uint64_t)(_sa62 - _sb63));
  __auto_type _ta65 = ts;
  __auto_type _ta66 = next_pos;
  __auto_type _ta67 = syms;
  __auto_type _ta68 = dirt_str_concat(acc, cd);
  __auto_type _ta69 = dirt_str_concat(wasm_acc, cd);
  __auto_type _ta70 = nsmt;
  __auto_type _ta71 = law_names;
  __auto_type _ta72 = law_smts;
  __auto_type _ta73 = law_labels;
  rem = _ta64;
  ts = _ta65;
  pos = _ta66;
  syms = _ta67;
  acc = _ta68;
  wasm_acc = _ta69;
  smt_fns = _ta70;
  law_names = _ta71;
  law_smts = _ta72;
  law_labels = _ta73;
  goto _tco;
    _if74 = (CompileRes){0};
  }
    _if232 = _if74;
  } else {
  CompileRes _if231 = {0};
  if (dirt_str_eq(kw, "error")) {
  uint64_t _if75 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL)) {
    _if75 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if75 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_brace = _if75;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p_brace) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa76 = (uint64_t)(rem);
  uint64_t _sb77 = (uint64_t)(1ULL);
  __auto_type _ta78 = ((_sa76 < _sb77) ? (uint64_t)0 : (uint64_t)(_sa76 - _sb77));
  __auto_type _ta79 = ts;
  __auto_type _ta80 = next_pos;
  __auto_type _ta81 = syms;
  __auto_type _ta82 = acc;
  __auto_type _ta83 = wasm_acc;
  __auto_type _ta84 = smt_fns;
  __auto_type _ta85 = law_names;
  __auto_type _ta86 = law_smts;
  __auto_type _ta87 = law_labels;
  rem = _ta78;
  ts = _ta79;
  pos = _ta80;
  syms = _ta81;
  acc = _ta82;
  wasm_acc = _ta83;
  smt_fns = _ta84;
  law_names = _ta85;
  law_smts = _ta86;
  law_labels = _ta87;
  goto _tco;
    _if231 = (CompileRes){0};
  } else {
  CompileRes _if230 = {0};
  if (dirt_str_eq(kw, "extern")) {
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  uint64_t _sa88 = (uint64_t)(rem);
  uint64_t _sb89 = (uint64_t)(1ULL);
  __auto_type _ta90 = ((_sa88 < _sb89) ? (uint64_t)0 : (uint64_t)(_sa88 - _sb89));
  __auto_type _ta91 = ts;
  __auto_type _ta92 = next_pos;
  __auto_type _ta93 = syms;
  __auto_type _ta94 = acc;
  __auto_type _ta95 = wasm_acc;
  __auto_type _ta96 = smt_fns;
  __auto_type _ta97 = law_names;
  __auto_type _ta98 = law_smts;
  __auto_type _ta99 = law_labels;
  rem = _ta90;
  ts = _ta91;
  pos = _ta92;
  syms = _ta93;
  acc = _ta94;
  wasm_acc = _ta95;
  smt_fns = _ta96;
  law_names = _ta97;
  law_smts = _ta98;
  law_labels = _ta99;
  goto _tco;
    _if230 = (CompileRes){0};
  } else {
  CompileRes _if229 = {0};
  if (dirt_str_eq(kw, "layer")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type lr = fn_u__emit_layer_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), lname, syms, "", "");
  CompileRes _if113 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
  CompileRes _st100 = {0};
  _st100.c_code = "";
  _st100.wasm_code = "";
  _st100.law_names = law_names;
  _st100.law_smts = law_smts;
  _st100.law_labels = law_labels;
  _st100.err = (lr).err;
    _if113 = _st100;
  } else {
  uint64_t _sa101 = (uint64_t)(rem);
  uint64_t _sb102 = (uint64_t)(1ULL);
  __auto_type _ta103 = ((_sa101 < _sb102) ? (uint64_t)0 : (uint64_t)(_sa101 - _sb102));
  __auto_type _ta104 = ts;
  __auto_type _ta105 = (lr).pos;
  __auto_type _ta106 = syms;
  __auto_type _ta107 = dirt_str_concat(acc, (lr).expr);
  __auto_type _ta108 = wasm_acc;
  __auto_type _ta109 = dirt_str_concat(smt_fns, (lr).stmts);
  __auto_type _ta110 = law_names;
  __auto_type _ta111 = law_smts;
  __auto_type _ta112 = law_labels;
  rem = _ta103;
  ts = _ta104;
  pos = _ta105;
  syms = _ta106;
  acc = _ta107;
  wasm_acc = _ta108;
  smt_fns = _ta109;
  law_names = _ta110;
  law_smts = _ta111;
  law_labels = _ta112;
  goto _tco;
    _if113 = (CompileRes){0};
  }
    _if229 = _if113;
  } else {
  CompileRes _if228 = {0};
  if (dirt_str_eq(kw, "proof")) {
  __auto_type pname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if114 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if114 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if114 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if114;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa115 = (uint64_t)(next_pos);
  uint64_t _sb116 = (uint64_t)(p_brace);
  __auto_type perr = fn_u__validate_manual_proof(((uint64_t)((uint64_t)(((_sa115 < _sb116) ? (uint64_t)0 : (uint64_t)(_sa115 - _sb116))) + (uint64_t)(1ULL))), ts, p_brace, next_pos, pname, syms, false);
  CompileRes _if130 = {0};
  if ((!dirt_str_eq(perr, ""))) {
  CompileRes _st117 = {0};
  _st117.c_code = "";
  _st117.wasm_code = "";
  _st117.law_names = law_names;
  _st117.law_smts = law_smts;
  _st117.law_labels = law_labels;
  _st117.err = perr;
    _if130 = _st117;
  } else {
  uint64_t _sa118 = (uint64_t)(rem);
  uint64_t _sb119 = (uint64_t)(1ULL);
  __auto_type _ta120 = ((_sa118 < _sb119) ? (uint64_t)0 : (uint64_t)(_sa118 - _sb119));
  __auto_type _ta121 = ts;
  __auto_type _ta122 = next_pos;
  __auto_type _ta123 = syms;
  __auto_type _ta124 = acc;
  __auto_type _ta125 = wasm_acc;
  __auto_type _ta126 = smt_fns;
  __auto_type _ta127 = law_names;
  __auto_type _ta128 = law_smts;
  __auto_type _ta129 = law_labels;
  rem = _ta120;
  ts = _ta121;
  pos = _ta122;
  syms = _ta123;
  acc = _ta124;
  wasm_acc = _ta125;
  smt_fns = _ta126;
  law_names = _ta127;
  law_smts = _ta128;
  law_labels = _ta129;
  goto _tco;
    _if130 = (CompileRes){0};
  }
    _if228 = _if130;
  } else {
  CompileRes _if227 = {0};
  if (dirt_str_eq(kw, "law")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_law_params_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), syms, "", fn_u__empty_str_map());
  uint64_t _if131 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if131 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if131 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if131;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  __auto_type has_manual = dirt_map_contains((syms).struct_fields, dirt_str_concat("$proof_pos:", lname));
  CompileRes _if182 = {0};
  if (dirt_str_eq((pr).smt_decls, "SKIP")) {
  CompileRes _if147 = {0};
  if ((has_manual && fn_u__is_reflexive_law_body(ts, p_brace, next_pos))) {
  uint64_t _sa132 = (uint64_t)(rem);
  uint64_t _sb133 = (uint64_t)(1ULL);
  __auto_type _ta134 = ((_sa132 < _sb133) ? (uint64_t)0 : (uint64_t)(_sa132 - _sb133));
  __auto_type _ta135 = ts;
  __auto_type _ta136 = next_pos;
  __auto_type _ta137 = syms;
  __auto_type _ta138 = acc;
  __auto_type _ta139 = wasm_acc;
  __auto_type _ta140 = smt_fns;
  __auto_type _ta141 = dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname));
  __auto_type _ta142 = dirt_array_push(law_smts, (uint64_t)(uintptr_t)(dirt_str_concat("REFL:", lname)));
  __auto_type _ta143 = dirt_array_push(law_labels, (uint64_t)(uintptr_t)("proved(refl)"));
  rem = _ta134;
  ts = _ta135;
  pos = _ta136;
  syms = _ta137;
  acc = _ta138;
  wasm_acc = _ta139;
  smt_fns = _ta140;
  law_names = _ta141;
  law_smts = _ta142;
  law_labels = _ta143;
  goto _tco;
    _if147 = (CompileRes){0};
  } else {
  CompileRes _if146 = {0};
  if (has_manual) {
  CompileRes _st144 = {0};
  _st144.c_code = "";
  _st144.wasm_code = "";
  _st144.law_names = law_names;
  _st144.law_smts = law_smts;
  _st144.law_labels = law_labels;
  _st144.err = fn_u__fmt_diag("ProofUnverified", ts, pos, dirt_str_concat(dirt_str_concat("manual proof for '", lname), "' could not be discharged by definitional equality or SMT"), "simplify law or provide a verifiable proposition");
    _if146 = _st144;
  } else {
  CompileRes _st145 = {0};
  _st145.c_code = "";
  _st145.wasm_code = "";
  _st145.law_names = law_names;
  _st145.law_smts = law_smts;
  _st145.law_labels = law_labels;
  _st145.err = "SmtUnsupported";
    _if146 = _st145;
  }
    _if147 = _if146;
  }
    _if182 = _if147;
  } else {
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type sr = fn_u__emit_smt_expr(fuel, 0ULL, ts, p_brace, syms, (pr).vtypes, 0ULL, "", "", "");
  CompileRes _if181 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  CompileRes _if163 = {0};
  if (((has_manual && dirt_str_eq((sr).err, "SkipSmt")) && fn_u__is_reflexive_law_body(ts, p_brace, next_pos))) {
  uint64_t _sa148 = (uint64_t)(rem);
  uint64_t _sb149 = (uint64_t)(1ULL);
  __auto_type _ta150 = ((_sa148 < _sb149) ? (uint64_t)0 : (uint64_t)(_sa148 - _sb149));
  __auto_type _ta151 = ts;
  __auto_type _ta152 = next_pos;
  __auto_type _ta153 = syms;
  __auto_type _ta154 = acc;
  __auto_type _ta155 = wasm_acc;
  __auto_type _ta156 = smt_fns;
  __auto_type _ta157 = dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname));
  __auto_type _ta158 = dirt_array_push(law_smts, (uint64_t)(uintptr_t)(dirt_str_concat("REFL:", lname)));
  __auto_type _ta159 = dirt_array_push(law_labels, (uint64_t)(uintptr_t)("proved(refl)"));
  rem = _ta150;
  ts = _ta151;
  pos = _ta152;
  syms = _ta153;
  acc = _ta154;
  wasm_acc = _ta155;
  smt_fns = _ta156;
  law_names = _ta157;
  law_smts = _ta158;
  law_labels = _ta159;
  goto _tco;
    _if163 = (CompileRes){0};
  } else {
  CompileRes _if162 = {0};
  if ((has_manual && dirt_str_eq((sr).err, "SkipSmt"))) {
  CompileRes _st160 = {0};
  _st160.c_code = "";
  _st160.wasm_code = "";
  _st160.law_names = law_names;
  _st160.law_smts = law_smts;
  _st160.law_labels = law_labels;
  _st160.err = fn_u__fmt_diag("ProofUnverified", ts, pos, dirt_str_concat(dirt_str_concat("manual proof for '", lname), "' could not be discharged by definitional equality or SMT"), "");
    _if162 = _st160;
  } else {
  CompileRes _st161 = {0};
  _st161.c_code = "";
  _st161.wasm_code = "";
  _st161.law_names = law_names;
  _st161.law_smts = law_smts;
  _st161.law_labels = law_labels;
  _st161.err = (sr).err;
    _if162 = _st161;
  }
    _if163 = _if162;
  }
    _if181 = _if163;
  } else {
  uint64_t _sa164 = (uint64_t)(next_pos);
  uint64_t _sb165 = (uint64_t)(p_brace);
  __auto_type base_lbl = fn_u__find_law_layer(((uint64_t)((uint64_t)(((_sa164 < _sb165) ? (uint64_t)0 : (uint64_t)(_sa164 - _sb165))) + (uint64_t)(1ULL))), ts, p_brace, next_pos);
  const char* _if166 = {0};
  if ((has_manual && dirt_str_eq(base_lbl, "proved(z3)"))) {
    _if166 = "proved(manual+z3)";
  } else {
    _if166 = base_lbl;
  }
  __auto_type lbl = _if166;
  const char* _if167 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if167 = "";
  } else {
    _if167 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(declare-datatypes (", (syms).smt_sorts), ") ("), (syms).smt_ctors), "))\n");
  }
  __auto_type dt_hdr = _if167;
  __auto_type raw_script = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(set-logic ALL)\n", dt_hdr), smt_fns), (pr).smt_decls), "(assert (not "), (sr).expr), "))\n(check-sat)\n");
  const char* _if168 = {0};
  if (has_manual) {
    _if168 = dirt_str_concat("Z3H:", raw_script);
  } else {
    _if168 = raw_script;
  }
  __auto_type script = _if168;
  uint64_t _sa169 = (uint64_t)(rem);
  uint64_t _sb170 = (uint64_t)(1ULL);
  __auto_type _ta171 = ((_sa169 < _sb170) ? (uint64_t)0 : (uint64_t)(_sa169 - _sb170));
  __auto_type _ta172 = ts;
  __auto_type _ta173 = next_pos;
  __auto_type _ta174 = syms;
  __auto_type _ta175 = acc;
  __auto_type _ta176 = wasm_acc;
  __auto_type _ta177 = smt_fns;
  __auto_type _ta178 = dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname));
  __auto_type _ta179 = dirt_array_push(law_smts, (uint64_t)(uintptr_t)(script));
  __auto_type _ta180 = dirt_array_push(law_labels, (uint64_t)(uintptr_t)(lbl));
  rem = _ta171;
  ts = _ta172;
  pos = _ta173;
  syms = _ta174;
  acc = _ta175;
  wasm_acc = _ta176;
  smt_fns = _ta177;
  law_names = _ta178;
  law_smts = _ta179;
  law_labels = _ta180;
  goto _tco;
    _if181 = (CompileRes){0};
  }
    _if182 = _if181;
  }
    _if227 = _if182;
  } else {
  CompileRes _if226 = {0};
  if ((dirt_str_eq(kw, "fn") || dirt_str_eq(kw, "host_test"))) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  CompileRes _if224 = {0};
  if ((dirt_str_eq(kw, "fn") && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL))) {
  __auto_type ar = fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<");
  __auto_type pr = fn_u__parse_params(ts, (ar).pos, (syms).enum_set);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa183 = (uint64_t)(rem);
  uint64_t _sb184 = (uint64_t)(1ULL);
  __auto_type _ta185 = ((_sa183 < _sb184) ? (uint64_t)0 : (uint64_t)(_sa183 - _sb184));
  __auto_type _ta186 = ts;
  __auto_type _ta187 = next_pos;
  __auto_type _ta188 = syms;
  __auto_type _ta189 = acc;
  __auto_type _ta190 = wasm_acc;
  __auto_type _ta191 = smt_fns;
  __auto_type _ta192 = law_names;
  __auto_type _ta193 = law_smts;
  __auto_type _ta194 = law_labels;
  rem = _ta185;
  ts = _ta186;
  pos = _ta187;
  syms = _ta188;
  acc = _ta189;
  wasm_acc = _ta190;
  smt_fns = _ta191;
  law_names = _ta192;
  law_smts = _ta193;
  law_labels = _ta194;
  goto _tco;
    _if224 = (CompileRes){0};
  } else {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type has_ret = (dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL);
  TypeRes _if196 = {0};
  if (has_ret) {
    _if196 = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  } else {
  TypeRes _st195 = {0};
  _st195.pos = (pr).pos;
  _st195.bty = "U64";
  _st195.cty = "uint64_t";
    _if196 = _st195;
  }
  __auto_type tr = _if196;
  ExprRes _if198 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if198 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st197 = {0};
  _st197.pos = (tr).pos;
  _st197.stmts = "";
  _st197.expr = "";
  _st197.ty = "";
  _st197.counter = 0ULL;
  _st197.err = "";
    _if198 = _st197;
  }
  __auto_type nr = _if198;
  __auto_type vt0 = fn_u__insert_effs_csv(((uint64_t)((uint64_t)(dirt_str_len((nr).expr)) + (uint64_t)(2ULL))), (nr).expr, 0ULL, (pr).vtypes);
  dirt_rc_retain(vt0);
  __auto_type vt1 = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(vt0, "$cur_fn", (uint64_t)(uintptr_t)(fname)), "$p0", (uint64_t)(uintptr_t)((pr).first_param)), "$pnames", (uint64_t)(uintptr_t)((pr).param_names_csv)), "$cur_ret", (uint64_t)(uintptr_t)((tr).bty)), "$tail", (uint64_t)(uintptr_t)("1"));
  dirt_rc_retain(vt1);
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type br = fn_u__emit_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, vt1, 1ULL, "", "", "", "");
  CompileRes _if223 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
  CompileRes _st199 = {0};
  _st199.c_code = "";
  _st199.wasm_code = "";
  _st199.law_names = law_names;
  _st199.law_smts = law_smts;
  _st199.law_labels = law_labels;
  _st199.err = (br).err;
    _if223 = _st199;
  } else {
  CompileRes _if222 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  CompileRes _st200 = {0};
  _st200.c_code = "";
  _st200.wasm_code = "";
  _st200.law_names = law_names;
  _st200.law_smts = law_smts;
  _st200.law_labels = law_labels;
  _st200.err = fn_u__fmt_diag("SyntaxError", ts, (br).pos, dirt_str_concat(dirt_str_concat("expected '}' at end of fn '", fname), "'"), "");
    _if222 = _st200;
  } else {
  CompileRes _if221 = {0};
  if ((fn_u__types_compat((br).ty, (tr).bty) == false)) {
  CompileRes _st201 = {0};
  _st201.c_code = "";
  _st201.wasm_code = "";
  _st201.law_names = law_names;
  _st201.law_smts = law_smts;
  _st201.law_labels = law_labels;
  _st201.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn '", fname), "' returns '"), (br).ty), "', expected '"), (tr).bty), "'"), "");
    _if221 = _st201;
  } else {
  __auto_type is_exp = dirt_map_get_u64((syms).fn_export, fname);
  const char* _if202 = {0};
  if ((is_exp == 1ULL)) {
    _if202 = "DIRT_EXPORT ";
  } else {
    _if202 = "static ";
  }
  __auto_type vis = _if202;
  const char* _if203 = {0};
  if ((is_exp == 1ULL)) {
    _if203 = fname;
  } else {
    _if203 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if203;
  const char* _if204 = {0};
  if (dirt_str_contains((br).stmts, "goto _tco;")) {
    _if204 = "_tco:;\n";
  } else {
    _if204 = "";
  }
  __auto_type tco_lbl = _if204;
  __auto_type fn_c = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ") {\n"), tco_lbl), (br).stmts), "  return "), (br).expr), ";\n}\n\n");
  const char* _if205 = {0};
  if (((dirt_str_eq(kw, "fn") && dirt_str_eq((nr).expr, "")) && fn_u__is_copy_type((tr).bty))) {
    _if205 = dirt_str_concat(wasm_acc, fn_c);
  } else {
    _if205 = wasm_acc;
  }
  __auto_type nwasm = _if205;
  __auto_type ret_sort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if208 = {0};
  if ((((dirt_str_eq(kw, "fn") && dirt_str_eq((nr).expr, "")) && (!dirt_str_eq(ret_sort, ""))) && (!dirt_str_eq((pr).smt_params, "SKIP")))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, 0ULL, "", "", "");
  const char* _if207 = {0};
  if (dirt_str_eq((sf).err, "")) {
  const char* _if206 = {0};
  if (dirt_str_contains((sf).expr, dirt_str_concat(dirt_str_concat("(fn__", fname), " "))) {
    _if206 = "(define-fun-rec fn__";
  } else {
    _if206 = "(define-fun fn__";
  }
  __auto_type def_kw = _if206;
    _if207 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_fns, def_kw), fname), " ("), (pr).smt_params), ") "), ret_sort), " "), (sf).expr), ")\n");
  } else {
    _if207 = smt_fns;
  }
    _if208 = _if207;
  } else {
    _if208 = smt_fns;
  }
  __auto_type next_smt_fns = _if208;
  uint64_t _sa209 = (uint64_t)(rem);
  uint64_t _sb210 = (uint64_t)(1ULL);
  __auto_type _ta211 = ((_sa209 < _sb210) ? (uint64_t)0 : (uint64_t)(_sa209 - _sb210));
  __auto_type _ta212 = ts;
  __auto_type _ta213 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  __auto_type _ta214 = syms;
  __auto_type _ta215 = dirt_str_concat(acc, fn_c);
  __auto_type _ta216 = nwasm;
  __auto_type _ta217 = next_smt_fns;
  __auto_type _ta218 = law_names;
  __auto_type _ta219 = law_smts;
  __auto_type _ta220 = law_labels;
  rem = _ta211;
  ts = _ta212;
  pos = _ta213;
  syms = _ta214;
  acc = _ta215;
  wasm_acc = _ta216;
  smt_fns = _ta217;
  law_names = _ta218;
  law_smts = _ta219;
  law_labels = _ta220;
  goto _tco;
    _if221 = (CompileRes){0};
  }
    _if222 = _if221;
  }
    _if223 = _if222;
  }
    _if224 = _if223;
  }
    _if226 = _if224;
  } else {
  CompileRes _st225 = {0};
  _st225.c_code = "";
  _st225.wasm_code = "";
  _st225.law_names = law_names;
  _st225.law_smts = law_smts;
  _st225.law_labels = law_labels;
  _st225.err = "SyntaxError";
    _if226 = _st225;
  }
    _if227 = _if226;
  }
    _if228 = _if227;
  }
    _if229 = _if228;
  }
    _if230 = _if229;
  }
    _if231 = _if230;
  }
    _if232 = _if231;
  }
    _if233 = _if232;
  }
    _if234 = _if233;
  }
    _if235 = _if234;
  }
    _if236 = _if235;
  }
    _if237 = _if236;
  }
  return _if237;
}

static const char* fn_u__emit_c_runtime() {
  __auto_type p1 = "#define _POSIX_C_SOURCE 200809L\n#include <stdint.h>\n#include <stdbool.h>\n#include <stdatomic.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdio.h>\n#include <time.h>\n#include <unistd.h>\n#include <fcntl.h>\n#include <pthread.h>\n#include <sys/file.h>\n#include <sys/wait.h>\n#include <sys/socket.h>\n#include <netinet/in.h>\n#include <arpa/inet.h>\n#include <netdb.h>\n#include <dlfcn.h>\n#define DIRT_EXPORT __attribute__((visibility(\"default\")))\n\n";
  __auto_type p2 = "static bool dirt_str_eq(const char* a, const char* b) {\n  if (a == b) return true;\n  if (!a || !b) return false;\n  return strcmp(a, b) == 0;\n}\nstatic uint64_t dirt_str_hash(const char* s) { uint64_t h = 14695981039346656037ULL; if (!s) return h; while (*s) { h = (h ^ (uint8_t)(*s++)) * 1099511628211ULL; } return h ? h : 1ULL; }\nstatic bool dirt_str_is_valid_utf8(const char* s) { if (!s) return true; const unsigned char* p = (const unsigned char*)s; while (*p) { unsigned char c = *p; if (c < 0x80) { p++; } else if ((c & 0xE0) == 0xC0) { if ((p[1] & 0xC0) != 0x80 || c < 0xC2) return false; p += 2; } else if ((c & 0xF0) == 0xE0) { if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return false; if (c == 0xE0 && p[1] < 0xA0) return false; if (c == 0xED && p[1] >= 0xA0) return false; p += 3; } else if ((c & 0xF8) == 0xF0) { if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return false; if (c == 0xF0 && p[1] < 0x90) return false; if (c > 0xF4 || (c == 0xF4 && p[1] >= 0x90)) return false; p += 4; } else { return false; } } return true; }\n";
  __auto_type p3 = "typedef void (*DirtDropFn)(void*);\ntypedef struct DirtRcHeader { _Atomic uint64_t rc; uint64_t size; DirtDropFn drop; struct DirtRcHeader* prev; struct DirtRcHeader* next; } DirtRcHeader;\ntypedef struct DirtStrNode { struct DirtStrNode* next; } DirtStrNode;\nstatic DirtRcHeader* g_dirt_rc_head = NULL;\nstatic DirtStrNode* g_dirt_str_head = NULL;\nstatic bool g_dirt_cleanup_reg = false;\nstatic uint64_t g_dirt_alloc_count = 0;\nstatic uint64_t g_dirt_free_count = 0;\nstatic uint64_t g_dirt_reuse_count = 0;\nstatic uint64_t g_dirt_str_count = 0;\nstatic void dirt_rt_cleanup(void) { while (g_dirt_rc_head) { DirtRcHeader* h = g_dirt_rc_head; g_dirt_rc_head = h->next; if (h->drop) h->drop((void*)(h + 1)); free(h); } while (g_dirt_str_head) { DirtStrNode* s = g_dirt_str_head; g_dirt_str_head = s->next; free(s); } g_dirt_str_count = 0; }\nstatic void dirt_ensure_cleanup(void) { if (!g_dirt_cleanup_reg) { g_dirt_cleanup_reg = true; atexit(dirt_rt_cleanup); } }\nstatic char* dirt_str_alloc(size_t size) { dirt_ensure_cleanup(); DirtStrNode* n = (DirtStrNode*)calloc(1, sizeof(DirtStrNode) + size); if (!n) abort(); n->next = g_dirt_str_head; g_dirt_str_head = n; g_dirt_str_count++; return (char*)(n + 1); }\nstatic void* dirt_rc_alloc_drop(size_t size, DirtDropFn drop) { dirt_ensure_cleanup(); g_dirt_alloc_count++; DirtRcHeader* h = (DirtRcHeader*)calloc(1, sizeof(DirtRcHeader) + size); if (!h) abort(); atomic_init(&h->rc, 1ULL); h->size = (uint64_t)size; h->drop = drop; h->prev = NULL; h->next = g_dirt_rc_head; if (g_dirt_rc_head) g_dirt_rc_head->prev = h; g_dirt_rc_head = h; return (void*)(h + 1); }\n";
  __auto_type p4 = "static inline void dirt_rc_retain(void* p) { if (p) atomic_fetch_add_explicit(&((DirtRcHeader*)p - 1)->rc, 1ULL, memory_order_relaxed); }\nstatic inline bool dirt_rc_is_unique(void* p) { return p && atomic_load_explicit(&((DirtRcHeader*)p - 1)->rc, memory_order_acquire) == 1ULL; }\nstatic inline void dirt_rc_release(void* p) { if (!p) return; DirtRcHeader* h = (DirtRcHeader*)p - 1; uint64_t prev = atomic_fetch_sub_explicit(&h->rc, 1ULL, memory_order_acq_rel); if (prev == 1ULL) { g_dirt_free_count++; if (h->prev) h->prev->next = h->next; else g_dirt_rc_head = h->next; if (h->next) h->next->prev = h->prev; if (h->drop) h->drop(p); free(h); } }\n";
  __auto_type p5 = "typedef struct { uint64_t len; uint64_t cap; uint64_t* data; } DirtArray;\ntypedef struct { uint64_t len; uint8_t* data; } DirtBytes;\ntypedef struct { uint64_t len; uint64_t cap; char* data; } DirtStrBuf;\ntypedef struct { const char* key; uint64_t hash; uint64_t val; } DirtMapEntry;\ntypedef struct { uint64_t len; uint64_t cap; DirtMapEntry* entries; } DirtMap;\nstatic void dirt_array_drop(void* p) { DirtArray* a = (DirtArray*)p; if (a && a->data) { free(a->data); a->data = NULL; } }\nstatic void dirt_bytes_drop(void* p) { DirtBytes* b = (DirtBytes*)p; if (b && b->data) { free(b->data); b->data = NULL; } }\nstatic void dirt_strbuf_drop(void* p) { DirtStrBuf* b = (DirtStrBuf*)p; if (b && b->data) { free(b->data); b->data = NULL; } }\nstatic void dirt_map_drop(void* p) { DirtMap* m = (DirtMap*)p; if (m && m->entries) { free(m->entries); m->entries = NULL; } }\n";
  __auto_type p6 = "static DirtArray* dirt_array_new(void) { DirtArray* a = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); a->len = 0; a->cap = 4; a->data = (uint64_t*)calloc(4, sizeof(uint64_t)); return a; }\nstatic DirtArray* dirt_array_push(DirtArray* a, uint64_t val) { if (dirt_rc_is_unique(a)) { g_dirt_reuse_count++; if (a->len >= a->cap) { a->cap = a->cap ? a->cap * 2 : 4; a->data = (uint64_t*)realloc(a->data, a->cap * sizeof(uint64_t)); } a->data[a->len++] = val; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->cap = a->len + 4; n->len = a->len + 1; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); n->data[a->len] = val; return n; }\n";
  __auto_type p7 = "static uint64_t dirt_array_len(DirtArray* a) { return a ? a->len : 0; }\nstatic uint64_t dirt_array_get_u64(DirtArray* a, uint64_t i) { return (a && i < a->len) ? a->data[i] : 0; }\nstatic const char* dirt_array_get_str(DirtArray* a, uint64_t i) { return (a && i < a->len && a->data[i]) ? (const char*)(uintptr_t)a->data[i] : \"\"; }\nstatic DirtArray* dirt_array_set(DirtArray* a, uint64_t i, uint64_t v) { if (!a) return a; if (dirt_rc_is_unique(a)) { g_dirt_reuse_count++; if (i < a->len) a->data[i] = v; return a; } DirtArray* n = (DirtArray*)dirt_rc_alloc_drop(sizeof(DirtArray), dirt_array_drop); n->len = a->len; n->cap = a->cap; n->data = (uint64_t*)malloc(n->cap * sizeof(uint64_t)); if (a->len > 0) memcpy(n->data, a->data, a->len * sizeof(uint64_t)); if (i < n->len) n->data[i] = v; return n; }\nstatic DirtStrBuf* dirt_strbuf_new(void) { DirtStrBuf* b = (DirtStrBuf*)dirt_rc_alloc_drop(sizeof(DirtStrBuf), dirt_strbuf_drop); b->len = 0; b->cap = 64; b->data = (char*)malloc(64); b->data[0] = '\\0'; return b; }\nstatic DirtStrBuf* dirt_strbuf_push(DirtStrBuf* b, const char* s) { if (!b || !s || !s[0]) return b; size_t sl = strlen(s); if (dirt_rc_is_unique(b)) { g_dirt_reuse_count++; if (b->len + sl + 1 > b->cap) { while (b->len + sl + 1 > b->cap) b->cap *= 2; b->data = (char*)realloc(b->data, b->cap); } memcpy(b->data + b->len, s, sl); b->len += sl; b->data[b->len] = '\\0'; return b; } DirtStrBuf* n = (DirtStrBuf*)dirt_rc_alloc_drop(sizeof(DirtStrBuf), dirt_strbuf_drop); n->cap = b->len + sl + 64; n->len = b->len + sl; n->data = (char*)malloc(n->cap); if (b->len) memcpy(n->data, b->data, b->len); memcpy(n->data + b->len, s, sl); n->data[n->len] = '\\0'; return n; }\nstatic uint64_t dirt_strbuf_len(DirtStrBuf* b) { return b ? b->len : 0; }\nstatic const char* dirt_strbuf_finish(DirtStrBuf* b) { if (!b || b->len == 0) return \"\"; char* r = dirt_str_alloc((size_t)b->len + 1); memcpy(r, b->data, (size_t)b->len); r[b->len] = '\\0'; return r; }\n";
  __auto_type p8 = "static void dirt_map_put_raw(DirtMapEntry* ents, uint64_t cap, const char* k, uint64_t h, uint64_t v, uint64_t* len_ptr) { uint64_t mask = cap - 1; uint64_t idx = h & mask; while (ents[idx].key) { if (ents[idx].hash == h && dirt_str_eq(ents[idx].key, k)) { ents[idx].val = v; return; } idx = (idx + 1) & mask; } ents[idx].key = k; ents[idx].hash = h; ents[idx].val = v; (*len_ptr)++; }\nstatic void dirt_map_grow(DirtMap* m) { uint64_t ncap = m->cap ? m->cap * 2 : 16; DirtMapEntry* nents = (DirtMapEntry*)calloc((size_t)ncap, sizeof(DirtMapEntry)); uint64_t nlen = 0; for (uint64_t i = 0; i < m->cap; i++) { if (m->entries[i].key) dirt_map_put_raw(nents, ncap, m->entries[i].key, m->entries[i].hash, m->entries[i].val, &nlen); } free(m->entries); m->entries = nents; m->cap = ncap; m->len = nlen; }\nstatic DirtMap* dirt_map_new(void) { DirtMap* m = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); m->len = 0; m->cap = 16; m->entries = (DirtMapEntry*)calloc(16, sizeof(DirtMapEntry)); return m; }\nstatic DirtMap* dirt_map_insert(DirtMap* m, const char* k, uint64_t v) { if (!m) m = dirt_map_new(); uint64_t h = dirt_str_hash(k); if (dirt_rc_is_unique(m)) { g_dirt_reuse_count++; if ((m->len + 1) * 10 >= m->cap * 7) dirt_map_grow(m); dirt_map_put_raw(m->entries, m->cap, k, h, v, &m->len); return m; } DirtMap* n = (DirtMap*)dirt_rc_alloc_drop(sizeof(DirtMap), dirt_map_drop); n->cap = m->cap ? m->cap : 16; n->len = m->len; n->entries = (DirtMapEntry*)malloc((size_t)n->cap * sizeof(DirtMapEntry)); memcpy(n->entries, m->entries, (size_t)n->cap * sizeof(DirtMapEntry)); if ((n->len + 1) * 10 >= n->cap * 7) dirt_map_grow(n); dirt_map_put_raw(n->entries, n->cap, k, h, v, &n->len); return n; }\n";
  __auto_type p9 = "static DirtMapEntry* dirt_map_find(DirtMap* m, const char* k) { if (!m || m->cap == 0) return NULL; uint64_t h = dirt_str_hash(k); uint64_t mask = m->cap - 1; uint64_t idx = h & mask; while (m->entries[idx].key) { if (m->entries[idx].hash == h && dirt_str_eq(m->entries[idx].key, k)) return &m->entries[idx]; idx = (idx + 1) & mask; } return NULL; }\nstatic bool dirt_map_contains(DirtMap* m, const char* k) { return dirt_map_find(m, k) != NULL; }\nstatic uint64_t dirt_map_len(DirtMap* m) { return m ? m->len : 0; }\nstatic uint64_t dirt_map_get_u64(DirtMap* m, const char* k) { DirtMapEntry* e = dirt_map_find(m, k); return e ? e->val : 0; }\nstatic const char* dirt_map_get_str(DirtMap* m, const char* k) { DirtMapEntry* e = dirt_map_find(m, k); return (e && e->val) ? (const char*)(uintptr_t)e->val : \"\"; }\n";
  __auto_type p10 = "static DirtBytes* dirt_bytes_from_str(const char* s) { size_t l = s ? strlen(s) : 0; DirtBytes* b = (DirtBytes*)dirt_rc_alloc_drop(sizeof(DirtBytes), dirt_bytes_drop); b->len = (uint64_t)l; b->data = (uint8_t*)malloc(l + 1); if (l) memcpy(b->data, s, l); b->data[l] = 0; return b; }\nstatic uint64_t dirt_bytes_len(DirtBytes* b) { return b ? b->len : 0; }\ntypedef struct { uint64_t state; } DirtTape;\nstatic DirtTape* dirt_tape_new(uint64_t seed) { DirtTape* t = (DirtTape*)dirt_rc_alloc_drop(sizeof(DirtTape), NULL); t->state = seed ? seed : 0x9e3779b97f4a7c15ULL; return t; }\nstatic uint64_t dirt_tape_next_u64(DirtTape* t) { if (!t) return 0; uint64_t z = (t->state += 0x9e3779b97f4a7c15ULL); z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL; z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL; return z ^ (z >> 31); }\nstatic bool dirt_tape_next_bool(DirtTape* t) { return (dirt_tape_next_u64(t) & 1ULL) != 0; }\nstatic uint8_t dirt_tape_next_u8(DirtTape* t) { return (uint8_t)(dirt_tape_next_u64(t) & 255ULL); }\ntypedef struct { const char* ptr; size_t len; } DirtStrLenCache;\nstatic DirtStrLenCache g_dirt_slen_cache[8];\nstatic uint64_t dirt_str_len(const char* s) { if (!s) return 0; size_t slot = (((uintptr_t)s) >> 4) & 7U; if (g_dirt_slen_cache[slot].ptr == s) return (uint64_t)g_dirt_slen_cache[slot].len; size_t l = strlen(s); g_dirt_slen_cache[slot].ptr = s; g_dirt_slen_cache[slot].len = l; return (uint64_t)l; }\nstatic uint64_t dirt_str_byte_at(const char* s, uint64_t i) { if (!s) return 0; uint64_t l = dirt_str_len(s); return i < l ? (uint64_t)(unsigned char)s[i] : 0; }\n";
  __auto_type p11 = "static const char* dirt_u64_to_str(uint64_t n) { char* buf = dirt_str_alloc(32); snprintf(buf, 32, \"%llu\", (unsigned long long)n); return buf; }\nstatic bool dirt_f64_eq_bits(double a, double b) { uint64_t ba = 0, bb = 0; memcpy(&ba, &a, 8); memcpy(&bb, &b, 8); return ba == bb; }\nstatic const char* dirt_f64_to_str(double d) { char* buf = dirt_str_alloc(64); snprintf(buf, 64, \"%.17g\", d); return buf; }\nstatic const char* dirt_str_concat(const char* a, const char* b) { size_t la = a ? (size_t)dirt_str_len(a) : 0, lb = b ? (size_t)dirt_str_len(b) : 0; char* r = dirt_str_alloc(la + lb + 1); if (la) memcpy(r, a, la); if (lb) memcpy(r + la, b, lb); r[la + lb] = '\\0'; return r; }\nstatic const char* dirt_str_slice(const char* s, uint64_t start, uint64_t end) { size_t l = s ? (size_t)dirt_str_len(s) : 0; if (start > l) start = l; if (end > l) end = l; while (start > 0 && start < l && (((unsigned char)s[start]) & 0xC0) == 0x80) start--; while (end > start && end < l && (((unsigned char)s[end]) & 0xC0) == 0x80) end--; if (end < start) end = start; size_t n = (size_t)(end - start); char* r = dirt_str_alloc(n + 1); if (n) memcpy(r, s + start, n); r[n] = '\\0'; return r; }\n";
  __auto_type p11b = "static inline uint32_t dirt_rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32U - n)); }\nstatic void dirt_b3_g(uint32_t s[16], int a, int b, int c, int d, uint32_t mx, uint32_t my) { s[a] += s[b] + mx; s[d] = dirt_rotr32(s[d] ^ s[a], 16); s[c] += s[d]; s[b] = dirt_rotr32(s[b] ^ s[c], 12); s[a] += s[b] + my; s[d] = dirt_rotr32(s[d] ^ s[a], 8); s[c] += s[d]; s[b] = dirt_rotr32(s[b] ^ s[c], 7); }\nstatic void dirt_b3_compress(const uint32_t cv[8], const uint8_t block[64], uint8_t blen, uint64_t ctr, uint32_t flags, uint32_t out[16]) { static const uint32_t IV[8] = {0x6A09E667U,0xBB67AE85U,0x3C6EF372U,0xA54FF53AU,0x510E527FU,0x9B05688CU,0x1F83D9ABU,0x5BE0CD19U}; static const uint8_t P[16] = {2,6,3,10,7,0,4,13,1,11,12,5,9,14,15,8}; uint32_t m[16]; for (int i=0;i<16;i++) m[i] = (uint32_t)block[4*i] | ((uint32_t)block[4*i+1]<<8) | ((uint32_t)block[4*i+2]<<16) | ((uint32_t)block[4*i+3]<<24); uint32_t s[16] = {cv[0],cv[1],cv[2],cv[3],cv[4],cv[5],cv[6],cv[7],IV[0],IV[1],IV[2],IV[3],(uint32_t)ctr,(uint32_t)(ctr>>32),(uint32_t)blen,flags}; for (int r=0;r<7;r++) { dirt_b3_g(s,0,4,8,12,m[0],m[1]); dirt_b3_g(s,1,5,9,13,m[2],m[3]); dirt_b3_g(s,2,6,10,14,m[4],m[5]); dirt_b3_g(s,3,7,11,15,m[6],m[7]); dirt_b3_g(s,0,5,10,15,m[8],m[9]); dirt_b3_g(s,1,6,11,12,m[10],m[11]); dirt_b3_g(s,2,7,8,13,m[12],m[13]); dirt_b3_g(s,3,4,9,14,m[14],m[15]); uint32_t nm[16]; for (int i=0;i<16;i++) nm[i] = m[P[i]]; memcpy(m, nm, sizeof(m)); } for (int i=0;i<8;i++) { out[i] = s[i] ^ s[i+8]; out[i+8] = s[i+8] ^ cv[i]; } }\nstatic void dirt_b3_chunk(const uint8_t* data, size_t len, uint64_t cidx, uint32_t root_flag, uint32_t cv_out[8]) { static const uint32_t IV[8] = {0x6A09E667U,0xBB67AE85U,0x3C6EF372U,0xA54FF53AU,0x510E527FU,0x9B05688CU,0x1F83D9ABU,0x5BE0CD19U}; uint32_t cv[8]; memcpy(cv, IV, sizeof(cv)); size_t off = 0; int bidx = 0; do { uint8_t blk[64]; memset(blk, 0, 64); size_t take = len - off; if (take > 64) take = 64; if (take) memcpy(blk, data + off, take); uint32_t fl = (bidx == 0 ? 1U : 0U) | (off + take >= len ? (2U | root_flag) : 0U); uint32_t out[16]; dirt_b3_compress(cv, blk, (uint8_t)take, cidx, fl, out); memcpy(cv, out, 32); off += take; bidx++; } while (off < len); memcpy(cv_out, cv, 32); }\nstatic void dirt_b3_parent(const uint32_t l[8], const uint32_t r[8], uint32_t root_flag, uint32_t out_cv[8]) { static const uint32_t IV[8] = {0x6A09E667U,0xBB67AE85U,0x3C6EF372U,0xA54FF53AU,0x510E527FU,0x9B05688CU,0x1F83D9ABU,0x5BE0CD19U}; uint8_t blk[64]; for (int i=0;i<8;i++) { blk[4*i]=(uint8_t)l[i]; blk[4*i+1]=(uint8_t)(l[i]>>8); blk[4*i+2]=(uint8_t)(l[i]>>16); blk[4*i+3]=(uint8_t)(l[i]>>24); blk[32+4*i]=(uint8_t)r[i]; blk[32+4*i+1]=(uint8_t)(r[i]>>8); blk[32+4*i+2]=(uint8_t)(r[i]>>16); blk[32+4*i+3]=(uint8_t)(r[i]>>24); } uint32_t out[16]; dirt_b3_compress(IV, blk, 64, 0, 4U | root_flag, out); memcpy(out_cv, out, 32); }\nstatic const char* dirt_blake3_hex(const char* s) { const uint8_t* data = (const uint8_t*)(s ? s : \"\"); size_t len = s ? (size_t)dirt_str_len(s) : 0; uint32_t root_cv[8]; if (len <= 1024) { dirt_b3_chunk(data, len, 0, 8U, root_cv); } else { uint32_t stack[54][8]; int sp = 0; uint64_t cidx = 0; size_t off = 0; while (off < len) { size_t clen = len - off; if (clen > 1024) clen = 1024; uint32_t cv[8]; dirt_b3_chunk(data + off, clen, cidx, 0U, cv); off += clen; cidx++; uint64_t total = cidx; while ((total & 1ULL) == 0ULL && sp > 0 && off < len) { dirt_b3_parent(stack[sp - 1], cv, 0U, cv); sp--; total >>= 1; } if (off < len) { memcpy(stack[sp], cv, 32); sp++; } else { while (sp > 1) { dirt_b3_parent(stack[sp - 1], cv, 0U, cv); sp--; } dirt_b3_parent(stack[0], cv, 8U, root_cv); } } } static const char* H = \"0123456789abcdef\"; char* hex = dirt_str_alloc(65); for (int i=0;i<8;i++) { for (int b=0;b<4;b++) { uint8_t v = (uint8_t)(root_cv[i] >> (8 * b)); hex[(i*4+b)*2] = H[v >> 4]; hex[(i*4+b)*2+1] = H[v & 15]; } } hex[64] = '\\0'; return hex; }\n";
  __auto_type p11c = "static uint64_t dirt_arena_mark(void) { return (uint64_t)(uintptr_t)g_dirt_str_head; }\nstatic void dirt_arena_reset(uint64_t mark) { DirtStrNode* stop = (DirtStrNode*)(uintptr_t)mark; while (g_dirt_str_head && g_dirt_str_head != stop) { DirtStrNode* s = g_dirt_str_head; g_dirt_str_head = s->next; free(s); if (g_dirt_str_count > 0) g_dirt_str_count--; } memset(g_dirt_slen_cache, 0, sizeof(g_dirt_slen_cache)); }\nstatic uint8_t dirt_bytes_byte_at(DirtBytes* b, uint64_t i) { return (b && i < b->len) ? b->data[i] : 0; }\nstatic const char* dirt_bytes_to_utf8(DirtBytes* b) { if (!b) return \"\"; for (uint64_t i = 0; i < b->len; i++) { if (b->data[i] == 0) return NULL; } char* s = dirt_str_alloc((size_t)b->len + 1); if (b->len) memcpy(s, b->data, (size_t)b->len); s[b->len] = '\\0'; if (!dirt_str_is_valid_utf8(s)) return NULL; return s; }\nstatic const char* dirt_str_trim(const char* s) { if (!s) return \"\"; size_t l = (size_t)dirt_str_len(s); size_t a = 0; while (a < l && (s[a] == ' ' || s[a] == '\\t' || s[a] == '\\n' || s[a] == '\\r')) a++; size_t b = l; while (b > a && (s[b-1] == ' ' || s[b-1] == '\\t' || s[b-1] == '\\n' || s[b-1] == '\\r')) b--; char* r = dirt_str_alloc(b - a + 1); if (b > a) memcpy(r, s + a, b - a); r[b - a] = '\\0'; return r; }\nstatic const char* dirt_str_replace(const char* s, const char* old_s, const char* new_s) { if (!s || !old_s || !old_s[0]) return s ? s : \"\"; if (!new_s) new_s = \"\"; size_t ol = strlen(old_s), nl = strlen(new_s); DirtStrBuf* buf = dirt_strbuf_new(); const char* cur = s; while (*cur) { const char* hit = strstr(cur, old_s); if (!hit) { dirt_strbuf_push(buf, cur); break; } if (hit > cur) { size_t n = (size_t)(hit - cur); char* tmp = (char*)malloc(n + 1); memcpy(tmp, cur, n); tmp[n] = '\\0'; dirt_strbuf_push(buf, tmp); free(tmp); } if (nl) dirt_strbuf_push(buf, new_s); cur = hit + ol; } const char* out = dirt_strbuf_finish(buf); dirt_rc_release(buf); return out; }\nstatic DirtArray* dirt_str_split(const char* s, const char* delim) { DirtArray* a = dirt_array_new(); if (!s) return a; if (!delim || !delim[0]) return dirt_array_push(a, (uint64_t)(uintptr_t)s); size_t dl = strlen(delim); const char* cur = s; while (1) { const char* hit = strstr(cur, delim); if (!hit) { char* part = dirt_str_alloc(strlen(cur) + 1); strcpy(part, cur); a = dirt_array_push(a, (uint64_t)(uintptr_t)part); break; } size_t n = (size_t)(hit - cur); char* part = dirt_str_alloc(n + 1); if (n) memcpy(part, cur, n); part[n] = '\\0'; a = dirt_array_push(a, (uint64_t)(uintptr_t)part); cur = hit + dl; } return a; }\nstatic bool dirt_str_parse_u64(const char* s, uint64_t* out) { if (!s || !s[0]) return false; uint64_t v = 0; for (size_t i = 0; s[i]; i++) { if (s[i] < '0' || s[i] > '9') return false; uint64_t d = (uint64_t)(s[i] - '0'); if (v > (UINT64_MAX - d) / 10ULL) return false; v = v * 10ULL + d; } *out = v; return true; }\nstatic const char* dirt_json_find_val(const char* j, const char* key) { if (!j || !key) return NULL; char pat[256]; snprintf(pat, sizeof(pat), \"\\\"%s\\\"\", key); const char* p = strstr(j, pat); if (!p) return NULL; p += strlen(pat); while (*p == ' ' || *p == '\\t' || *p == '\\n' || *p == '\\r') p++; if (*p != ':') return NULL; p++; while (*p == ' ' || *p == '\\t' || *p == '\\n' || *p == '\\r') p++; return p; }\nstatic const char* dirt_json_get_str(const char* j, const char* key) { const char* p = dirt_json_find_val(j, key); if (!p || *p != '\"') return NULL; p++; DirtStrBuf* b = dirt_strbuf_new(); while (*p && *p != '\"') { if (*p == '\\\\' && p[1]) { p++; char ch[2] = { *p == 'n' ? '\\n' : (*p == 't' ? '\\t' : (*p == 'r' ? '\\r' : *p)), '\\0' }; dirt_strbuf_push(b, ch); p++; } else { char ch[2] = { *p++, '\\0' }; dirt_strbuf_push(b, ch); } } const char* out = dirt_strbuf_finish(b); dirt_rc_release(b); return out; }\nstatic bool dirt_json_get_u64(const char* j, const char* key, uint64_t* out) { const char* p = dirt_json_find_val(j, key); if (!p || *p < '0' || *p > '9') return false; uint64_t v = 0; while (*p >= '0' && *p <= '9') { v = v * 10ULL + (uint64_t)(*p - '0'); p++; } *out = v; return true; }\nstatic const char* dirt_json_kv_str(const char* k, const char* v) { const char* ek = dirt_str_json_escape(k); const char* ev = dirt_str_json_escape(v); size_t sz = strlen(ek) + strlen(ev) + 8; char* r = dirt_str_alloc(sz); snprintf(r, sz, \"\\\"%s\\\":\\\"%s\\\"\", ek, ev); return r; }\nstatic const char* dirt_json_kv_u64(const char* k, uint64_t v) { const char* ek = dirt_str_json_escape(k); size_t sz = strlen(ek) + 32; char* r = dirt_str_alloc(sz); snprintf(r, sz, \"\\\"%s\\\":%llu\", ek, (unsigned long long)v); return r; }\n";
  __auto_type p12 = "static bool dirt_str_contains(const char* s, const char* sub) { return s && sub && strstr(s, sub) != NULL; }\nstatic bool dirt_str_starts_with(const char* s, const char* pre) { return s && pre && strncmp(s, pre, strlen(pre)) == 0; }\nstatic const char* dirt_str_json_escape(const char* s) { if (!s) return \"\"; size_t l = strlen(s); char* r = dirt_str_alloc(l * 2 + 2); size_t j = 0; for (size_t i = 0; i < l; i++) { unsigned char c = (unsigned char)s[i]; if (c == '\"') { r[j++] = '\\\\'; r[j++] = '\"'; } else if (c == '\\\\') { r[j++] = '\\\\'; r[j++] = '\\\\'; } else if (c == '\\n') { r[j++] = '\\\\'; r[j++] = 'n'; } else if (c == '\\r') { r[j++] = '\\\\'; r[j++] = 'r'; } else if (c == '\\t') { r[j++] = '\\\\'; r[j++] = 't'; } else if (c >= 32) { r[j++] = (char)c; } } r[j] = '\\0'; return r; }\ntypedef struct { uint32_t prev; const char* def; uint32_t line; const char* ctx; } DirtTraceEntry;\nstatic DirtTraceEntry g_dirt_trace_ring[256];\nstatic uint32_t g_dirt_trace_next = 1;\nstatic uint32_t dirt_trace_push(uint32_t prev, const char* def, uint32_t line, const char* ctx) { uint32_t id = g_dirt_trace_next++; if (id == 0) id = g_dirt_trace_next++; uint32_t slot = id & 255U; g_dirt_trace_ring[slot].prev = prev; g_dirt_trace_ring[slot].def = def ? def : \"\"; g_dirt_trace_ring[slot].line = line; g_dirt_trace_ring[slot].ctx = ctx ? ctx : \"\"; return id; }\nstatic const char* dirt_trace_format(uint32_t id) { char* out = dirt_str_alloc(2048); out[0] = '\\0'; uint32_t cur = id; for (int step = 0; step < 32 && cur != 0; step++) { DirtTraceEntry* e = &g_dirt_trace_ring[cur & 255U]; char lb[256]; if (e->ctx && e->ctx[0]) snprintf(lb, sizeof(lb), \"%s@%s:%u(%s)\", step > 0 ? \" <- \" : \"\", e->def, e->line, e->ctx); else snprintf(lb, sizeof(lb), \"%s@%s:%u\", step > 0 ? \" <- \" : \"\", e->def, e->line); if (strlen(out) + strlen(lb) + 1 < 2048) strcat(out, lb); cur = e->prev; } return out; }\nstatic int g_dirt_argc = 0;\nstatic char** g_dirt_argv = NULL;\nstatic uint64_t dirt_host_arg_count(void) { return (uint64_t)g_dirt_argc; }\nstatic const char* dirt_host_arg(uint64_t idx) { return (idx < (uint64_t)g_dirt_argc && g_dirt_argv) ? g_dirt_argv[idx] : \"\"; }\nstatic bool dirt_host_println(const char* s) { printf(\"%s\\n\", s ? s : \"\"); fflush(stdout); return true; }\nstatic const char* dirt_host_read_line(void) { size_t cap = 4096, len = 0; char* buf = (char*)malloc(cap); if (!buf) abort(); int c = 0; while ((c = fgetc(stdin)) != EOF) { if (c == '\\n') break; if (len + 2 >= cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) abort(); } buf[len++] = (char)c; } if (c == EOF && len == 0) { free(buf); return \"__EOF__\"; } while (len > 0 && buf[len - 1] == '\\r') len--; buf[len] = '\\0'; char* r = dirt_str_alloc(len + 1); memcpy(r, buf, len + 1); free(buf); return r; }\n";
  __auto_type p13 = "static FILE* g_dirt_replay_fp = NULL;\nstatic bool g_dirt_replay_init = false;\nstatic const char* dirt_flight_replay_next(const char* op) { const char* rp = getenv(\"DIRT_REPLAY_PATH\"); if (!rp || !rp[0]) return NULL; if (!g_dirt_replay_init) { g_dirt_replay_init = true; g_dirt_replay_fp = fopen(rp, \"rb\"); } if (!g_dirt_replay_fp) return NULL; char line[4096]; if (!fgets(line, sizeof(line), g_dirt_replay_fp)) return NULL; size_t ll = strlen(line); while (ll > 0 && (line[ll-1] == '\\n' || line[ll-1] == '\\r')) line[--ll] = '\\0'; size_t ol = strlen(op); if (strncmp(line, op, ol) != 0 || line[ol] != '\\t') return NULL; char* v = dirt_str_alloc(ll - ol + 1); memcpy(v, line + ol + 1, ll - ol); v[ll - ol] = '\\0'; return v; }\nstatic void dirt_flight_record(const char* op, const char* val) { const char* wp = getenv(\"DIRT_RECORD_PATH\"); if (!wp || !wp[0]) return; FILE* f = fopen(wp, \"ab\"); if (!f) return; const char* v = val ? val : \"\"; fprintf(f, \"%s\\t\", op); for (size_t i = 0; v[i]; i++) { char c = v[i]; if (c == '\\n' || c == '\\r') fputc(' ', f); else fputc(c, f); } fputc('\\n', f); fclose(f); }\nstatic uint64_t dirt_host_clock_now(void) { const char* rep = dirt_flight_replay_next(\"clock_now\"); if (rep) return (uint64_t)strtoull(rep, NULL, 10); struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); uint64_t ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL); char buf[32]; snprintf(buf, sizeof(buf), \"%llu\", (unsigned long long)ms); dirt_flight_record(\"clock_now\", buf); return ms; }\nstatic const char* dirt_host_env_get(const char* key) { if (!key) return \"\"; const char* rep = dirt_flight_replay_next(\"env_get\"); if (rep) return rep; const char* v = getenv(key); const char* out = v ? v : \"\"; bool is_sec = strstr(key, \"SECRET\") || strstr(key, \"TOKEN\") || strstr(key, \"KEY\") || strstr(key, \"PASS\"); dirt_flight_record(\"env_get\", is_sec ? \"<REDACTED>\" : out); return out; }\nstatic const char* dirt_host_fs_read(const char* path) { const char* rep = dirt_flight_replay_next(\"fs_read\"); if (rep) return rep; FILE* f = fopen(path, \"rb\"); if (!f) { dirt_flight_record(\"fs_read\", \"\"); return \"\"; } fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); char* buf = dirt_str_alloc((size_t)(sz > 0 ? sz : 0) + 1); if (sz > 0) { size_t _rd = fread(buf, 1, (size_t)sz, f); (void)_rd; } buf[sz > 0 ? sz : 0] = '\\0'; fclose(f); dirt_flight_record(\"fs_read\", buf); return buf; }\n";
  __auto_type p14 = "static bool dirt_host_fs_write(const char* path, const char* content) { FILE* f = fopen(path, \"wb\"); if (!f) return false; size_t len = strlen(content); bool ok = fwrite(content, 1, len, f) == len; fclose(f); return ok; }\nstatic int64_t dirt_host_compile_c(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp(\"clang\", \"clang\", \"-O3\", \"-Wno-parentheses-equality\", \"-Wl,--build-id=none\", c_path, \"-lpthread\", \"-o\", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }\nstatic int64_t dirt_host_compile_c_fast(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp(\"clang\", \"clang\", \"-O1\", \"-Wno-parentheses-equality\", \"-Wl,--build-id=none\", c_path, \"-lpthread\", \"-o\", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }\nstatic int64_t dirt_host_compile_wasm(const char* c_path, const char* out_path) { if (!c_path || !out_path) return 1; pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execlp(\"clang\", \"clang\", \"--target=wasm32\", \"-O3\", \"-Wno-parentheses-equality\", \"-nostdlib\", \"-Wl,--no-entry\", \"-Wl,--export-all\", c_path, \"-o\", out_path, (char*)NULL); _exit(127); } int status = 0; if (waitpid(pid, &status, 0) < 0) return 1; return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1; }\n";
  __auto_type p15 = "static uint64_t g_dirt_z3_seq = 0;\nstatic const char* dirt_host_run_z3(const char* smt_in) { if (!smt_in) return \"error\"; const char* rlim = \"rlimit=500000\"; if (strncmp(smt_in, \"Z3H:\", 4) == 0) { smt_in += 4; rlim = \"rlimit=2000000\"; } char tmp_buf[128]; const char* path = smt_in; bool is_tmp = false; if (smt_in[0] == '(') { snprintf(tmp_buf, sizeof(tmp_buf), \"/tmp/dirt_z3_%ld_%llu.smt2\", (long)getpid(), (unsigned long long)(++g_dirt_z3_seq)); FILE* f = fopen(tmp_buf, \"wb\"); if (!f) return \"error\"; size_t sl = strlen(smt_in); bool ok = fwrite(smt_in, 1, sl, f) == sl; fclose(f); if (!ok) { unlink(tmp_buf); return \"error\"; } path = tmp_buf; is_tmp = true; } int pfd[2]; if (pipe(pfd) != 0) { if (is_tmp) unlink(path); return \"error\"; } pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); if (is_tmp) unlink(path); return \"error\"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); close(pfd[0]); close(pfd[1]); execlp(\"z3\", \"z3\", rlim, \"-T:5\", path, (char*)NULL); _exit(127); } close(pfd[1]); char buf[256]; size_t total = 0; ssize_t n = 0; while (total + 1 < sizeof(buf) && (n = read(pfd[0], buf + total, sizeof(buf) - 1 - total)) > 0) total += (size_t)n; close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); if (is_tmp) unlink(path); buf[total] = '\\0'; size_t ll = 0; while (ll < total && buf[ll] != '\\n' && buf[ll] != '\\r') ll++; char* r = dirt_str_alloc(ll + 1); if (ll) memcpy(r, buf, ll); r[ll] = '\\0'; if (strcmp(r, \"sat\") == 0 && smt_in[0] == '(') { snprintf(tmp_buf, sizeof(tmp_buf), \"/tmp/dirt_z3m_%ld_%llu.smt2\", (long)getpid(), (unsigned long long)(++g_dirt_z3_seq)); FILE* fm = fopen(tmp_buf, \"wb\"); if (fm) { fwrite(smt_in, 1, strlen(smt_in), fm); fwrite(\"(get-model)\\n\", 1, 12, fm); fclose(fm); int mp[2]; if (pipe(mp) == 0) { pid_t mpid = fork(); if (mpid == 0) { dup2(mp[1], STDOUT_FILENO); close(mp[0]); close(mp[1]); execlp(\"z3\", \"z3\", rlim, \"-T:5\", tmp_buf, (char*)NULL); _exit(127); } close(mp[1]); char mbuf[1024]; size_t mt = 0; ssize_t mn = 0; while (mt + 1 < sizeof(mbuf) && (mn = read(mp[0], mbuf + mt, sizeof(mbuf) - 1 - mt)) > 0) mt += (size_t)mn; close(mp[0]); (void)waitpid(mpid, &st, 0); mbuf[mt] = '\\0'; for (size_t i = 0; i < mt; i++) { if (mbuf[i] == '\\n' || mbuf[i] == '\\r') mbuf[i] = ' '; } char* mr = dirt_str_alloc(mt + 16); snprintf(mr, mt + 16, \"sat: %s\", mbuf); unlink(tmp_buf); return mr; } unlink(tmp_buf); } } return r; }\n";
  __auto_type p16 = "static const char* dirt_host_run_bin_out(const char* bin, const char* a1, const char* a2, const char* a3, const char* a4, const char* a5) { if (!bin) return \"127\\n\"; int pfd[2]; if (pipe(pfd) != 0) return \"127\\n\"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return \"127\\n\"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); dup2(pfd[1], STDERR_FILENO); close(pfd[0]); close(pfd[1]); char* argv[7]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; if (a3 && a3[0]) argv[k++] = (char*)a3; if (a4 && a4[0]) argv[k++] = (char*)a4; if (a5 && a5[0]) argv[k++] = (char*)a5; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(pfd[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(pfd[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\\0'; } close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, \"%d\\n%s\", code, acc); free(acc); return r; }\nstatic const char* dirt_host_run_bin_stdin(const char* bin, const char* a1, const char* a2, const char* inp) { if (!bin) return \"127\\n\"; int in_p[2], out_p[2]; if (pipe(in_p) != 0) return \"127\\n\"; if (pipe(out_p) != 0) { close(in_p[0]); close(in_p[1]); return \"127\\n\"; } pid_t pid = fork(); if (pid < 0) { close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); return \"127\\n\"; } if (pid == 0) { dup2(in_p[0], STDIN_FILENO); dup2(out_p[1], STDOUT_FILENO); dup2(out_p[1], STDERR_FILENO); close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); char* argv[4]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(in_p[0]); close(out_p[1]); if (inp && inp[0]) { size_t il = strlen(inp); ssize_t _w = write(in_p[1], inp, il); (void)_w; } close(in_p[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(out_p[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\\0'; } close(out_p[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, \"%d\\n%s\", code, acc); free(acc); return r; }\n";
  __auto_type p16b = "static int dirt_exec_argv(char* const argv[]) { pid_t pid = fork(); if (pid < 0) return 1; if (pid == 0) { execvp(argv[0], argv); _exit(127); } int st = 0; if (waitpid(pid, &st, 0) < 0) return 1; return WIFEXITED(st) ? WEXITSTATUS(st) : 1; }\nstatic int64_t dirt_host_git_mirror(const char* path, const char* msg, const char* remote, const char* branch) { if (!path || !path[0] || !remote || !remote[0] || !branch || !branch[0]) return 1; const char* sl = strrchr(path, '/'); const char* dir = \".\"; const char* file = path; char* dbuf = NULL; if (sl) { size_t dl = (size_t)(sl - path); dbuf = (char*)malloc(dl + 2); if (!dbuf) return 1; if (dl == 0) { dbuf[0] = '/'; dbuf[1] = '\\0'; } else { memcpy(dbuf, path, dl); dbuf[dl] = '\\0'; } dir = dbuf; file = sl + 1; } size_t lplen = strlen(dir) + 32; char* lpath = (char*)malloc(lplen); int lfd = -1; if (lpath) { snprintf(lpath, lplen, \"%s/.git/dirt-mirror.lock\", dir); lfd = open(lpath, O_CREAT | O_RDWR, 0600); if (lfd >= 0) (void)flock(lfd, LOCK_EX); free(lpath); } int64_t out_rc = 0; char* a1[] = { (char*)\"git\", (char*)\"-C\", (char*)dir, (char*)\"add\", (char*)\"--\", (char*)file, NULL }; if (dirt_exec_argv(a1) != 0) { out_rc = 2; } else { char* a2[] = { (char*)\"git\", (char*)\"-C\", (char*)dir, (char*)\"diff\", (char*)\"--cached\", (char*)\"--quiet\", (char*)\"--\", (char*)file, NULL }; int drc = dirt_exec_argv(a2); if (drc == 1) { char* a3[] = { (char*)\"git\", (char*)\"-C\", (char*)dir, (char*)\"commit\", (char*)\"-m\", (char*)(msg && msg[0] ? msg : \"dirt: merge main\"), (char*)\"--\", (char*)file, NULL }; if (dirt_exec_argv(a3) != 0) out_rc = 3; } else if (drc != 0) { out_rc = 3; } if (out_rc == 0) { size_t bl = strlen(branch); char* refspec = (char*)malloc(bl + 16); if (!refspec) { out_rc = 4; } else { snprintf(refspec, bl + 16, \"HEAD:%s\", branch); char* a4[] = { (char*)\"git\", (char*)\"-C\", (char*)dir, (char*)\"push\", (char*)remote, refspec, NULL }; int prc = dirt_exec_argv(a4); free(refspec); if (prc != 0) out_rc = 4; } } } if (lfd >= 0) { (void)flock(lfd, LOCK_UN); close(lfd); } free(dbuf); return out_rc; }\n";
  __auto_type p17 = "static const char* dirt_host_pg_exec(const char* conn, const char* sql, const char* p1, const char* p2, const char* p3);\nstatic const char* dirt_host_sqlite_exec(const char* db_path, const char* sql, const char* p1, const char* p2, const char* p3) { if (!db_path || !sql) return \"ERROR\"; if (strncmp(db_path, \"postgres://\", 11) == 0 || strncmp(db_path, \"postgresql://\", 13) == 0) { const char* s = (strncmp(sql, \"RO:\", 3) == 0 || strncmp(sql, \"TX:\", 3) == 0) ? sql + 3 : sql; size_t sl = strlen(s); char* pg_sql = (char*)malloc(sl + 1); for (size_t i = 0; i < sl; i++) { if (s[i] == '?' && i + 1 < sl && s[i+1] >= '1' && s[i+1] <= '9') pg_sql[i] = '$'; else pg_sql[i] = s[i]; } pg_sql[sl] = '\\0'; const char* pr = dirt_host_pg_exec(db_path, pg_sql, p1, p2, p3); free(pg_sql); return pr; } static void* sq_lib = NULL; if (!sq_lib) sq_lib = dlopen(\"libsqlite3.so.0\", RTLD_LAZY); if (!sq_lib) sq_lib = dlopen(\"libsqlite3.so\", RTLD_LAZY); if (!sq_lib) return \"ERROR\"; typedef int (*fn_open)(const char*, void**); typedef int (*fn_open_v2)(const char*, void**, int, const char*); typedef int (*fn_close)(void*); typedef int (*fn_busy)(void*, int); typedef int (*fn_exec)(void*, const char*, void*, void*, char**); typedef int (*fn_prep)(void*, const char*, int, void**, const char**); typedef int (*fn_ro)(void*); typedef int (*fn_bcount)(void*); typedef int (*fn_btext)(void*, int, const char*, int, void(*)(void*)); typedef int (*fn_step)(void*); typedef int (*fn_ccount)(void*); typedef const unsigned char* (*fn_ctext)(void*, int); typedef int (*fn_fin)(void*); fn_open s_open = (fn_open)dlsym(sq_lib, \"sqlite3_open\"); fn_open_v2 s_open_v2 = (fn_open_v2)dlsym(sq_lib, \"sqlite3_open_v2\"); fn_close s_close = (fn_close)dlsym(sq_lib, \"sqlite3_close\"); fn_busy s_busy = (fn_busy)dlsym(sq_lib, \"sqlite3_busy_timeout\"); fn_exec s_exec = (fn_exec)dlsym(sq_lib, \"sqlite3_exec\"); fn_prep s_prep = (fn_prep)dlsym(sq_lib, \"sqlite3_prepare_v2\"); fn_ro s_ro = (fn_ro)dlsym(sq_lib, \"sqlite3_stmt_readonly\"); fn_bcount s_bcount = (fn_bcount)dlsym(sq_lib, \"sqlite3_bind_parameter_count\"); fn_btext s_btext = (fn_btext)dlsym(sq_lib, \"sqlite3_bind_text\"); fn_step s_step = (fn_step)dlsym(sq_lib, \"sqlite3_step\"); fn_ccount s_ccount = (fn_ccount)dlsym(sq_lib, \"sqlite3_column_count\"); fn_ctext s_ctext = (fn_ctext)dlsym(sq_lib, \"sqlite3_column_text\"); fn_fin s_fin = (fn_fin)dlsym(sq_lib, \"sqlite3_finalize\"); if (!s_open || !s_close || !s_prep || !s_bcount || !s_btext || !s_step || !s_ccount || !s_ctext || !s_fin) return \"ERROR\"; bool is_ro = (strncmp(sql, \"RO:\", 3) == 0); if (is_ro) sql += 3; void* db = NULL; if (is_ro) { if (!s_open_v2 || s_open_v2(db_path, &db, 1, NULL) != 0) { if (db) s_close(db); return \"ERROR\"; } if (s_exec && s_exec(db, \"PRAGMA query_only = ON;\", NULL, NULL, NULL) != 0) { s_close(db); return \"ERROR\"; } } else { if (s_open(db_path, &db) != 0) { if (db) s_close(db); return \"ERROR\"; } } if (s_busy) s_busy(db, 5000); const char* ps[3] = { p1 ? p1 : \"\", p2 ? p2 : \"\", p3 ? p3 : \"\" }; if (!is_ro && strncmp(sql, \"TX:\", 3) == 0) { if (!s_exec || s_exec(db, \"BEGIN IMMEDIATE;\", NULL, NULL, NULL) != 0) { s_close(db); return \"ERROR\"; } const char* cur = sql + 3; bool tx_ok = true; while (*cur && tx_ok) { while (*cur == ' ' || *cur == '\\n' || *cur == '\\t' || *cur == ';') cur++; if (!*cur) break; const char* semi = strchr(cur, ';'); size_t slen = semi ? (size_t)(semi - cur) : strlen(cur); char* one = (char*)malloc(slen + 1); memcpy(one, cur, slen); one[slen] = '\\0'; void* st = NULL; if (s_prep(db, one, -1, &st, NULL) != 0) { free(one); tx_ok = false; break; } int bc = s_bcount(st); for (int i = 1; i <= bc && i <= 3; i++) s_btext(st, i, ps[i - 1], -1, NULL); int r = 0; while ((r = s_step(st)) == 100) {} s_fin(st); free(one); if (r != 101) { tx_ok = false; break; } cur = semi ? semi + 1 : cur + slen; } if (tx_ok) { if (s_exec(db, \"COMMIT;\", NULL, NULL, NULL) != 0) { (void)s_exec(db, \"ROLLBACK;\", NULL, NULL, NULL); tx_ok = false; } } else { (void)s_exec(db, \"ROLLBACK;\", NULL, NULL, NULL); } s_close(db); return tx_ok ? \"OK\" : \"ERROR\"; } void* stmt = NULL; const char* tail = NULL; if (s_prep(db, sql, -1, &stmt, &tail) != 0) { s_close(db); return \"ERROR\"; } if (is_ro) { if (!s_ro || !s_ro(stmt)) { s_fin(stmt); s_close(db); return \"ERROR\"; } if (tail) { while (*tail == ' ' || *tail == '\\t' || *tail == '\\n' || *tail == '\\r' || *tail == ';') tail++; if (*tail != '\\0') { s_fin(stmt); s_close(db); return \"ERROR\"; } } } int bc = s_bcount(stmt); for (int i = 1; i <= bc && i <= 3; i++) s_btext(stmt, i, ps[i - 1], -1, NULL); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; int rc = 0; int rows = 0; while ((rc = s_step(stmt)) == 100) { int cc = s_ccount(stmt); if (rows > 0) { if (len + 2 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } acc[len++] = '\\n'; } for (int c = 0; c < cc; c++) { const char* t = (const char*)s_ctext(stmt, c); if (!t) t = \"\"; size_t tl = strlen(t); while (len + tl + 4 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } if (c > 0) acc[len++] = '\\t'; memcpy(acc + len, t, tl); len += tl; } acc[len] = '\\0'; rows++; } s_fin(stmt); s_close(db); if (rc != 101) { free(acc); return \"ERROR\"; } if (rows == 0) { free(acc); return \"OK\"; } char* out = dirt_str_alloc(len + 1); memcpy(out, acc, len + 1); free(acc); return out; }\n\n";
  __auto_type p18 = "static void dirt_sha256_raw(const uint8_t* data, size_t len, uint8_t out[32]) { static const uint32_t K[64] = {0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2}; uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}; size_t pad = ((len + 9 + 63) / 64) * 64; uint8_t* msg = (uint8_t*)calloc(1, pad); if (len) memcpy(msg, data, len); msg[len] = 0x80; uint64_t bits = (uint64_t)len * 8ULL; for (int i=0;i<8;i++) msg[pad - 1 - i] = (uint8_t)(bits >> (8 * i)); for (size_t o=0; o<pad; o+=64) { uint32_t w[64]; for (int i=0;i<16;i++) w[i]=((uint32_t)msg[o+4*i]<<24)|((uint32_t)msg[o+4*i+1]<<16)|((uint32_t)msg[o+4*i+2]<<8)|msg[o+4*i+3]; for (int i=16;i<64;i++) { uint32_t s0=dirt_rotr32(w[i-15],7)^dirt_rotr32(w[i-15],18)^(w[i-15]>>3); uint32_t s1=dirt_rotr32(w[i-2],17)^dirt_rotr32(w[i-2],19)^(w[i-2]>>10); w[i]=w[i-16]+s0+w[i-7]+s1; } uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7]; for (int i=0;i<64;i++) { uint32_t S1=dirt_rotr32(e,6)^dirt_rotr32(e,11)^dirt_rotr32(e,25); uint32_t ch=(e&f)^((~e)&g); uint32_t t1=hh+S1+ch+K[i]+w[i]; uint32_t S0=dirt_rotr32(a,2)^dirt_rotr32(a,13)^dirt_rotr32(a,22); uint32_t maj=(a&b)^(a&c)^(b&c); uint32_t t2=S0+maj; hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2; } h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh; } free(msg); for (int i=0;i<8;i++) { out[4*i]=(uint8_t)(h[i]>>24); out[4*i+1]=(uint8_t)(h[i]>>16); out[4*i+2]=(uint8_t)(h[i]>>8); out[4*i+3]=(uint8_t)h[i]; } }\nstatic const char* dirt_hex32(const uint8_t d[32]) { static const char* H=\"0123456789abcdef\"; char* r=dirt_str_alloc(65); for (int i=0;i<32;i++) { r[2*i]=H[d[i]>>4]; r[2*i+1]=H[d[i]&15]; } r[64]='\\0'; return r; }\nstatic const char* dirt_sha256_hex(const char* s) { uint8_t out[32]; dirt_sha256_raw((const uint8_t*)(s ? s : \"\"), s ? strlen(s) : 0, out); return dirt_hex32(out); }\nstatic const char* dirt_hmac_sha256_hex(const char* key, const char* data) { uint8_t kb[64]; memset(kb, 0, 64); size_t kl = key ? strlen(key) : 0; if (kl > 64) dirt_sha256_raw((const uint8_t*)key, kl, kb); else if (kl) memcpy(kb, key, kl); uint8_t ipad[64], opad[64]; for (int i=0;i<64;i++) { ipad[i]=kb[i]^0x36; opad[i]=kb[i]^0x5c; } size_t dl = data ? strlen(data) : 0; uint8_t* ib = (uint8_t*)malloc(64 + dl); memcpy(ib, ipad, 64); if (dl) memcpy(ib + 64, data, dl); uint8_t ih[32]; dirt_sha256_raw(ib, 64 + dl, ih); free(ib); uint8_t ob[96]; memcpy(ob, opad, 64); memcpy(ob + 64, ih, 32); uint8_t oh[32]; dirt_sha256_raw(ob, 96, oh); return dirt_hex32(oh); }\nstatic uint64_t dirt_host_random_u64(void) { uint64_t v = 0; FILE* f = fopen(\"/dev/urandom\", \"rb\"); if (f) { size_t _r = fread(&v, 1, 8, f); (void)_r; fclose(f); } return v; }\n";
  __auto_type p19 = "static const char* dirt_host_run_bin_env(const char* bin, const char* ek, const char* ev, const char* a1, const char* a2) { if (!bin) return \"127\\n\"; int pfd[2]; if (pipe(pfd) != 0) return \"127\\n\"; pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return \"127\\n\"; } if (pid == 0) { dup2(pfd[1], STDOUT_FILENO); dup2(pfd[1], STDERR_FILENO); close(pfd[0]); close(pfd[1]); if (ek && ek[0]) setenv(ek, ev ? ev : \"\", 1); char* argv[4]; int k = 0; argv[k++] = (char*)bin; if (a1 && a1[0]) argv[k++] = (char*)a1; if (a2 && a2[0]) argv[k++] = (char*)a2; argv[k] = NULL; execvp(bin, argv); _exit(127); } close(pfd[1]); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; ssize_t n = 0; char chunk[1024]; while ((n = read(pfd[0], chunk, sizeof(chunk))) > 0) { while (len + (size_t)n + 32 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } memcpy(acc + len, chunk, (size_t)n); len += (size_t)n; acc[len] = '\\0'; } close(pfd[0]); int st = 0; (void)waitpid(pid, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127; char* r = dirt_str_alloc(len + 32); snprintf(r, len + 32, \"%d\\n%s\", code, acc); free(acc); return r; }\nstatic const char* dirt_host_http_get(const char* url) { if (!url) return \"\"; const char* rep = dirt_flight_replay_next(\"http_get\"); if (rep) return rep; const char* p = strncmp(url, \"http://\", 7) == 0 ? url + 7 : url; const char* sl = strchr(p, '/'); const char* path = sl ? sl : \"/\"; size_t hlen = sl ? (size_t)(sl - p) : strlen(p); char host[256]; char port[16] = \"80\"; const char* col = memchr(p, ':', hlen); if (col) { size_t hl = (size_t)(col - p); if (hl >= sizeof(host)) hl = sizeof(host) - 1; memcpy(host, p, hl); host[hl] = '\\0'; size_t pl = hlen - hl - 1; if (pl >= sizeof(port)) pl = sizeof(port) - 1; memcpy(port, col + 1, pl); port[pl] = '\\0'; } else { if (hlen >= sizeof(host)) hlen = sizeof(host) - 1; memcpy(host, p, hlen); host[hlen] = '\\0'; } struct addrinfo hints, *res = NULL; memset(&hints, 0, sizeof(hints)); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM; if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return \"ERROR:DnsFailed\"; int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol); if (fd < 0) { freeaddrinfo(res); return \"ERROR:SocketFailed\"; } if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) { close(fd); freeaddrinfo(res); return \"ERROR:ConnectFailed\"; } freeaddrinfo(res); char req[1024]; snprintf(req, sizeof(req), \"GET %s HTTP/1.1\\r\\nHost: %s\\r\\nConnection: close\\r\\n\\r\\n\", path, host); ssize_t _w = write(fd, req, strlen(req)); (void)_w; char buf[4096]; size_t tot = 0; ssize_t nr = 0; while (tot + 1 < sizeof(buf) && (nr = read(fd, buf + tot, sizeof(buf) - 1 - tot)) > 0) tot += (size_t)nr; close(fd); buf[tot] = '\\0'; const char* body = strstr(buf, \"\\r\\n\\r\\n\"); const char* out_p = body ? body + 4 : buf; char* r = dirt_str_alloc(strlen(out_p) + 1); strcpy(r, out_p); dirt_flight_record(\"http_get\", r); return r; }\nstatic const char* dirt_host_http_serve_once(uint64_t port, const char* body) { int sfd = socket(AF_INET, SOCK_STREAM, 0); if (sfd < 0) return \"ERROR:SocketFailed\"; int one = 1; setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)); struct sockaddr_in addr; memset(&addr, 0, sizeof(addr)); addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); addr.sin_port = htons((uint16_t)port); if (bind(sfd, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(sfd, 4) != 0) { close(sfd); return \"ERROR:BindFailed\"; } int cfd = accept(sfd, NULL, NULL); if (cfd < 0) { close(sfd); return \"ERROR:AcceptFailed\"; } char req[1024]; ssize_t nr = read(cfd, req, sizeof(req) - 1); req[nr > 0 ? nr : 0] = '\\0'; const char* b = body ? body : \"ok\"; char resp[2048]; snprintf(resp, sizeof(resp), \"HTTP/1.1 200 OK\\r\\nContent-Length: %zu\\r\\nConnection: close\\r\\n\\r\\n%s\", strlen(b), b); ssize_t _w = write(cfd, resp, strlen(resp)); (void)_w; close(cfd); close(sfd); char* nl = strchr(req, '\\r'); if (nl) *nl = '\\0'; char* r = dirt_str_alloc(strlen(req) + 1); strcpy(r, req); return r; }\nstatic const char* dirt_host_pg_exec(const char* conn, const char* sql, const char* p1, const char* p2, const char* p3) { static void* pq = NULL; if (!pq) pq = dlopen(\"libpq.so.5\", RTLD_LAZY); if (!pq) pq = dlopen(\"libpq.so\", RTLD_LAZY); if (!pq) return \"ERROR:LibPqUnavailable\"; typedef void* (*f_conn)(const char*); typedef int (*f_stat)(void*); typedef void (*f_fin)(void*); typedef void* (*f_execp)(void*, const char*, int, const void*, const char* const*, const int*, const int*, int); typedef int (*f_rstat)(void*); typedef int (*f_ntup)(void*); typedef int (*f_nfld)(void*); typedef char* (*f_val)(void*, int, int); typedef void (*f_clr)(void*); f_conn p_conn = (f_conn)dlsym(pq, \"PQconnectdb\"); f_stat p_stat = (f_stat)dlsym(pq, \"PQstatus\"); f_fin p_fin = (f_fin)dlsym(pq, \"PQfinish\"); f_execp p_execp = (f_execp)dlsym(pq, \"PQexecParams\"); f_rstat p_rstat = (f_rstat)dlsym(pq, \"PQresultStatus\"); f_ntup p_ntup = (f_ntup)dlsym(pq, \"PQntuples\"); f_nfld p_nfld = (f_nfld)dlsym(pq, \"PQnfields\"); f_val p_val = (f_val)dlsym(pq, \"PQgetvalue\"); f_clr p_clr = (f_clr)dlsym(pq, \"PQclear\"); if (!p_conn || !p_stat || !p_fin || !p_execp || !p_rstat || !p_ntup || !p_nfld || !p_val || !p_clr) return \"ERROR:LibPqSymbols\"; void* c = p_conn(conn ? conn : \"\"); if (!c || p_stat(c) != 0) { if (c) p_fin(c); return \"ERROR:PgConnectFailed\"; } const char* pv[3] = { p1, p2, p3 }; int np = (p3 && p3[0]) ? 3 : ((p2 && p2[0]) ? 2 : ((p1 && p1[0]) ? 1 : 0)); void* res = p_execp(c, sql ? sql : \"\", np, NULL, pv, NULL, NULL, 0); if (!res) { p_fin(c); return \"ERROR:PgExecFailed\"; } int st = p_rstat(res); if (st != 1 && st != 2) { p_clr(res); p_fin(c); return \"ERROR:PgQueryFailed\"; } int rows = p_ntup(res), cols = p_nfld(res); size_t cap = 4096, len = 0; char* acc = (char*)malloc(cap); acc[0] = '\\0'; for (int r=0; r<rows; r++) { if (r > 0) { if (len + 2 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } acc[len++] = '\\n'; } for (int cl=0; cl<cols; cl++) { const char* v = p_val(res, r, cl); if (!v) v = \"\"; size_t vl = strlen(v); while (len + vl + 4 >= cap) { cap *= 2; acc = (char*)realloc(acc, cap); } if (cl > 0) acc[len++] = '\\t'; memcpy(acc + len, v, vl); len += vl; } acc[len] = '\\0'; } p_clr(res); p_fin(c); if (rows == 0) { free(acc); return \"OK\"; } char* out = dirt_str_alloc(len + 1); memcpy(out, acc, len + 1); free(acc); return out; }\ntypedef struct { pthread_mutex_t mu; pthread_cond_t cv; const char* buf[64]; int head; int tail; int count; } DirtChan;\nstatic DirtChan g_dirt_chans[16];\nstatic _Atomic uint64_t g_dirt_chan_next = 0;\nstatic uint64_t dirt_host_chan_new(void) { uint64_t id = atomic_fetch_add(&g_dirt_chan_next, 1ULL); if (id >= 16) return 0; pthread_mutex_init(&g_dirt_chans[id].mu, NULL); pthread_cond_init(&g_dirt_chans[id].cv, NULL); g_dirt_chans[id].head = g_dirt_chans[id].tail = g_dirt_chans[id].count = 0; return id + 1; }\nstatic bool dirt_host_chan_send(uint64_t cid, const char* msg) { if (cid == 0 || cid > 16) return false; DirtChan* ch = &g_dirt_chans[cid - 1]; pthread_mutex_lock(&ch->mu); while (ch->count >= 64) pthread_cond_wait(&ch->cv, &ch->mu); ch->buf[ch->tail] = msg ? msg : \"\"; ch->tail = (ch->tail + 1) & 63; ch->count++; pthread_cond_signal(&ch->cv); pthread_mutex_unlock(&ch->mu); return true; }\nstatic const char* dirt_host_chan_recv(uint64_t cid) { if (cid == 0 || cid > 16) return \"\"; DirtChan* ch = &g_dirt_chans[cid - 1]; pthread_mutex_lock(&ch->mu); while (ch->count == 0) pthread_cond_wait(&ch->cv, &ch->mu); const char* m = ch->buf[ch->head]; ch->head = (ch->head + 1) & 63; ch->count--; pthread_cond_signal(&ch->cv); pthread_mutex_unlock(&ch->mu); return m; }\ntypedef struct { uint64_t cid; const char* bin; const char* a1; const char* a2; } DirtTaskArg;\nstatic void* dirt_task_worker(void* vp) { DirtTaskArg* ta = (DirtTaskArg*)vp; const char* out = dirt_host_run_bin_out(ta->bin, ta->a1, ta->a2, \"\", \"\", \"\"); dirt_host_chan_send(ta->cid, out); free(ta); return NULL; }\nstatic bool dirt_host_tasks_spawn_exec(uint64_t cid, const char* bin, const char* a1, const char* a2) { DirtTaskArg* ta = (DirtTaskArg*)malloc(sizeof(DirtTaskArg)); ta->cid = cid; ta->bin = bin; ta->a1 = a1; ta->a2 = a2; pthread_t th; if (pthread_create(&th, NULL, dirt_task_worker, ta) != 0) { free(ta); return false; } pthread_detach(th); return true; }\n\n";
  __auto_type p20 = "static const char* dirt_rt_dup(const char* s) { const char* v = s ? s : \"\"; size_t l = strlen(v); char* r = dirt_str_alloc(l + 1); memcpy(r, v, l + 1); return r; }\ntypedef struct { int used; char method[16]; char path[1024]; char* body; } DirtHttpReq;\nstatic DirtHttpReq g_dirt_http_reqs[1024];\nstatic uint64_t dirt_host_http_listen(uint64_t port) { int sfd = socket(AF_INET, SOCK_STREAM, 0); if (sfd < 0) return 0; int one = 1; setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)); struct sockaddr_in a; memset(&a, 0, sizeof(a)); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons((uint16_t)port); if (bind(sfd, (struct sockaddr*)&a, sizeof(a)) != 0 || listen(sfd, 64) != 0) { close(sfd); return 0; } return (uint64_t)sfd + 1; }\nstatic uint64_t dirt_host_http_accept(uint64_t sh) { if (sh == 0) return 0; int cfd = accept((int)(sh - 1), NULL, NULL); if (cfd < 0) return 0; if (cfd >= 1024) { close(cfd); return 0; } DirtHttpReq* r = &g_dirt_http_reqs[cfd]; free(r->body); memset(r, 0, sizeof(*r)); size_t cap = 8192, len = 0; char* buf = (char*)malloc(cap); if (!buf) abort(); buf[0] = '\\0'; char* hend = NULL; while (!hend) { if (len + 1 >= cap) { if (cap >= 65536) break; cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) abort(); } ssize_t n = read(cfd, buf + len, cap - 1 - len); if (n <= 0) break; len += (size_t)n; buf[len] = '\\0'; hend = strstr(buf, \"\\r\\n\\r\\n\"); } if (!hend) { free(buf); close(cfd); return 0; } if (sscanf(buf, \"%15s %1023s\", r->method, r->path) != 2) { free(buf); close(cfd); return 0; } size_t clen = 0; const char* cl = strstr(buf, \"Content-Length:\"); if (!cl) cl = strstr(buf, \"content-length:\"); if (cl && cl < hend) clen = (size_t)strtoull(cl + 15, NULL, 10); if (clen > 1048576) clen = 1048576; size_t have = len - (size_t)(hend + 4 - buf); r->body = (char*)malloc(clen + 1); if (!r->body) abort(); size_t take = have < clen ? have : clen; if (take) memcpy(r->body, hend + 4, take); while (take < clen) { ssize_t n = read(cfd, r->body + take, clen - take); if (n <= 0) break; take += (size_t)n; } r->body[take] = '\\0'; r->used = 1; free(buf); dirt_flight_record(\"http_accept\", r->path); return (uint64_t)cfd + 1; }\nstatic const char* dirt_host_http_req_method(uint64_t ch) { if (ch == 0 || ch > 1024 || !g_dirt_http_reqs[ch - 1].used) return \"\"; return dirt_rt_dup(g_dirt_http_reqs[ch - 1].method); }\nstatic const char* dirt_host_http_req_path(uint64_t ch) { if (ch == 0 || ch > 1024 || !g_dirt_http_reqs[ch - 1].used) return \"\"; return dirt_rt_dup(g_dirt_http_reqs[ch - 1].path); }\nstatic const char* dirt_host_http_req_body(uint64_t ch) { if (ch == 0 || ch > 1024 || !g_dirt_http_reqs[ch - 1].used) return \"\"; return dirt_rt_dup(g_dirt_http_reqs[ch - 1].body); }\nstatic bool dirt_host_http_respond(uint64_t ch, uint64_t status, const char* body) { if (ch == 0 || ch > 1024) return false; int cfd = (int)(ch - 1); const char* b = body ? body : \"\"; const char* reason = status == 200 ? \"OK\" : status == 201 ? \"Created\" : status == 204 ? \"No Content\" : status == 400 ? \"Bad Request\" : status == 401 ? \"Unauthorized\" : status == 403 ? \"Forbidden\" : status == 404 ? \"Not Found\" : status == 500 ? \"Internal Server Error\" : \"Status\"; size_t bl = strlen(b); char hdr[256]; int hl = snprintf(hdr, sizeof(hdr), \"HTTP/1.1 %llu %s\\r\\nContent-Length: %zu\\r\\nConnection: close\\r\\n\\r\\n\", (unsigned long long)status, reason, bl); bool ok = send(cfd, hdr, (size_t)hl, MSG_NOSIGNAL) == (ssize_t)hl; size_t off = 0; while (ok && off < bl) { ssize_t n = send(cfd, b + off, bl - off, MSG_NOSIGNAL); if (n <= 0) { ok = false; break; } off += (size_t)n; } close(cfd); DirtHttpReq* r = &g_dirt_http_reqs[cfd]; free(r->body); memset(r, 0, sizeof(*r)); return ok; }\nstatic bool dirt_host_http_close(uint64_t sh) { if (sh == 0) return false; return close((int)(sh - 1)) == 0; }\nstatic const char* dirt_host_https_get(const char* url) { if (!url || strncmp(url, \"https://\", 8) != 0) return \"ERROR:NotHttps\"; const char* rep = dirt_flight_replay_next(\"https_get\"); if (rep) return rep; static void* ssl = NULL; if (!ssl) ssl = dlopen(\"libssl.so.3\", RTLD_LAZY); if (!ssl) ssl = dlopen(\"libssl.so\", RTLD_LAZY); if (!ssl) return \"ERROR:LibSslUnavailable\"; typedef void* (*f_meth)(void); typedef void* (*f_ctxnew)(void*); typedef int (*f_ctxvp)(void*); typedef void (*f_ctxsv)(void*, int, void*); typedef void* (*f_new)(void*); typedef int (*f_setfd)(void*, int); typedef long (*f_ctrl)(void*, int, long, void*); typedef int (*f_set1host)(void*, const char*); typedef int (*f_conn)(void*); typedef int (*f_rw)(void*, void*, int); typedef void (*f_free)(void*); f_meth p_meth = (f_meth)dlsym(ssl, \"TLS_client_method\"); f_ctxnew p_ctxnew = (f_ctxnew)dlsym(ssl, \"SSL_CTX_new\"); f_ctxvp p_vp = (f_ctxvp)dlsym(ssl, \"SSL_CTX_set_default_verify_paths\"); f_ctxsv p_sv = (f_ctxsv)dlsym(ssl, \"SSL_CTX_set_verify\"); f_new p_new = (f_new)dlsym(ssl, \"SSL_new\"); f_setfd p_setfd = (f_setfd)dlsym(ssl, \"SSL_set_fd\"); f_ctrl p_ctrl = (f_ctrl)dlsym(ssl, \"SSL_ctrl\"); f_set1host p_host = (f_set1host)dlsym(ssl, \"SSL_set1_host\"); f_conn p_conn = (f_conn)dlsym(ssl, \"SSL_connect\"); f_rw p_write = (f_rw)dlsym(ssl, \"SSL_write\"); f_rw p_read = (f_rw)dlsym(ssl, \"SSL_read\"); f_free p_free = (f_free)dlsym(ssl, \"SSL_free\"); f_free p_ctxfree = (f_free)dlsym(ssl, \"SSL_CTX_free\"); if (!p_meth || !p_ctxnew || !p_vp || !p_sv || !p_new || !p_setfd || !p_ctrl || !p_host || !p_conn || !p_write || !p_read || !p_free || !p_ctxfree) return \"ERROR:LibSslSymbols\"; const char* p = url + 8; const char* sl = strchr(p, '/'); const char* path = sl ? sl : \"/\"; size_t hlen = sl ? (size_t)(sl - p) : strlen(p); char host[256]; char port[16] = \"443\"; const char* col = memchr(p, ':', hlen); if (col) { size_t hl = (size_t)(col - p); if (hl >= sizeof(host)) hl = sizeof(host) - 1; memcpy(host, p, hl); host[hl] = '\\0'; size_t pl = hlen - hl - 1; if (pl >= sizeof(port)) pl = sizeof(port) - 1; memcpy(port, col + 1, pl); port[pl] = '\\0'; } else { if (hlen >= sizeof(host)) hlen = sizeof(host) - 1; memcpy(host, p, hlen); host[hlen] = '\\0'; } struct addrinfo hints, *res = NULL; memset(&hints, 0, sizeof(hints)); hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM; if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return \"ERROR:DnsFailed\"; int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol); if (fd < 0) { freeaddrinfo(res); return \"ERROR:SocketFailed\"; } if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) { close(fd); freeaddrinfo(res); return \"ERROR:ConnectFailed\"; } freeaddrinfo(res); void* ctx = p_ctxnew(p_meth()); if (!ctx) { close(fd); return \"ERROR:TlsInitFailed\"; } p_vp(ctx); p_sv(ctx, 1, NULL); void* s = p_new(ctx); if (!s) { p_ctxfree(ctx); close(fd); return \"ERROR:TlsInitFailed\"; } p_setfd(s, fd); p_ctrl(s, 55, 0, (void*)host); p_host(s, host); if (p_conn(s) != 1) { p_free(s); p_ctxfree(ctx); close(fd); return \"ERROR:TlsHandshakeFailed\"; } char req[1536]; int rl = snprintf(req, sizeof(req), \"GET %s HTTP/1.0\\r\\nHost: %s\\r\\nConnection: close\\r\\n\\r\\n\", path, host); if (p_write(s, req, rl) != rl) { p_free(s); p_ctxfree(ctx); close(fd); return \"ERROR:TlsWriteFailed\"; } size_t cap = 8192, len = 0; char* acc = (char*)malloc(cap); if (!acc) abort(); int n = 0; while ((n = p_read(s, acc + len, (int)(cap - 1 - len))) > 0) { len += (size_t)n; if (len + 1 >= cap) { if (cap >= 4194304) break; cap *= 2; acc = (char*)realloc(acc, cap); if (!acc) abort(); } } acc[len] = '\\0'; p_free(s); p_ctxfree(ctx); close(fd); const char* body = strstr(acc, \"\\r\\n\\r\\n\"); const char* out = dirt_rt_dup(body ? body + 4 : acc); free(acc); dirt_flight_record(\"https_get\", out); return out; }\ntypedef struct { char* k; char* v; } DirtMemEnt;\nstatic DirtMemEnt g_dirt_memfs[256];\nstatic DirtMemEnt g_dirt_memkv[256];\nstatic DirtMemEnt g_dirt_memhttp[64];\nstatic uint64_t g_dirt_mem_fail_next = 0;\nstatic bool g_dirt_mem_cleanup_reg = false;\nstatic void dirt_mem_clear(DirtMemEnt* t, size_t n) { for (size_t i = 0; i < n; i++) { free(t[i].k); free(t[i].v); t[i].k = NULL; t[i].v = NULL; } }\nstatic void dirt_mem_cleanup(void) { dirt_mem_clear(g_dirt_memfs, 256); dirt_mem_clear(g_dirt_memkv, 256); dirt_mem_clear(g_dirt_memhttp, 64); }\nstatic DirtMemEnt* dirt_mem_find(DirtMemEnt* t, size_t n, const char* k, bool create) { if (!g_dirt_mem_cleanup_reg) { g_dirt_mem_cleanup_reg = true; atexit(dirt_mem_cleanup); } const char* kk = k ? k : \"\"; for (size_t i = 0; i < n; i++) { if (t[i].k && strcmp(t[i].k, kk) == 0) return &t[i]; } if (!create) return NULL; for (size_t i = 0; i < n; i++) { if (!t[i].k) { t[i].k = strdup(kk); return &t[i]; } } return NULL; }\nstatic bool dirt_mem_should_fail(void) { if (g_dirt_mem_fail_next > 0) { g_dirt_mem_fail_next--; return true; } return false; }\nstatic bool dirt_mem_put(DirtMemEnt* t, size_t n, const char* k, const char* v) { if (dirt_mem_should_fail()) return false; DirtMemEnt* e = dirt_mem_find(t, n, k, true); if (!e) return false; free(e->v); e->v = strdup(v ? v : \"\"); return true; }\nstatic const char* dirt_mem_get(DirtMemEnt* t, size_t n, const char* k) { if (dirt_mem_should_fail()) return \"\"; DirtMemEnt* e = dirt_mem_find(t, n, k, false); return (e && e->v) ? dirt_rt_dup(e->v) : \"\"; }\nstatic const char* dirt_memfs_read(const char* p) { return dirt_mem_get(g_dirt_memfs, 256, p); }\nstatic bool dirt_memfs_write(const char* p, const char* c) { return dirt_mem_put(g_dirt_memfs, 256, p, c); }\nstatic const char* dirt_memkv_get(const char* k) { return dirt_mem_get(g_dirt_memkv, 256, k); }\nstatic bool dirt_memkv_put(const char* k, const char* v) { return dirt_mem_put(g_dirt_memkv, 256, k, v); }\nstatic const char* dirt_memhttp_get(const char* url) { if (dirt_mem_should_fail()) return \"ERROR:InjectedFailure\"; DirtMemEnt* e = dirt_mem_find(g_dirt_memhttp, 64, url, false); return (e && e->v) ? dirt_rt_dup(e->v) : \"ERROR:NoStub\"; }\nstatic bool dirt_memctl_stub_http(const char* url, const char* body) { DirtMemEnt* e = dirt_mem_find(g_dirt_memhttp, 64, url, true); if (!e) return false; free(e->v); e->v = strdup(body ? body : \"\"); return true; }\nstatic bool dirt_memctl_fail_next(uint64_t n) { g_dirt_mem_fail_next = n; return true; }\nstatic const char* dirt_scoped_path(const char* p) { if (!p || !p[0] || p[0] == '/') return NULL; const char* s = p; while (*s) { if (s[0] == '.' && s[1] == '.' && (s[2] == '/' || s[2] == '\\0') && (s == p || s[-1] == '/')) return NULL; s++; } const char* root = getenv(\"DIRT_FS_ROOT\"); if (!root || !root[0]) root = \".\"; size_t rl = strlen(root), pl = strlen(p); char* full = dirt_str_alloc(rl + pl + 2); memcpy(full, root, rl); full[rl] = '/'; memcpy(full + rl + 1, p, pl + 1); return full; }\nstatic const char* dirt_scoped_fs_read(const char* p) { const char* full = dirt_scoped_path(p); if (!full) { fprintf(stderr, \"error: CapabilityDenied (ScopedFs.read_file %s)\\n\", p ? p : \"\"); return \"\"; } return dirt_host_fs_read(full); }\nstatic bool dirt_scoped_fs_write(const char* p, const char* c) { const char* full = dirt_scoped_path(p); if (!full) { fprintf(stderr, \"error: CapabilityDenied (ScopedFs.write_file %s)\\n\", p ? p : \"\"); return false; } return dirt_host_fs_write(full, c ? c : \"\"); }";
  return dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(p1, p2), p3), p4), p5), p6), p7), p8), p9), p10), p11), p11b), p12), p11c), p13), p14), p15), p16), p16b), p17), p18), p19), p20);
}

static const char* fn_u__emit_host_test_calls(uint64_t rem, const char* csv, uint64_t idx, const char* acc) {
_tco:;
  const char* _if8 = {0};
  if (((rem == 0ULL) || (idx >= dirt_str_len(csv)))) {
    _if8 = acc;
  } else {
  __auto_type end = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len(csv)) + (uint64_t)(1ULL))), csv, idx);
  __auto_type tname = dirt_str_slice(csv, idx, end);
  uint64_t _if1 = {0};
  if ((end < dirt_str_len(csv))) {
    _if1 = ((uint64_t)((uint64_t)(end) + (uint64_t)(1ULL)));
  } else {
    _if1 = dirt_str_len(csv);
  }
  __auto_type ni = _if1;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  { uint64_t _tr = fn_u__", tname), "(); if (_tr == 0) printf(\"host_test_pass: "), tname), "\\n\"); else { printf(\"host_test_fail: "), tname), "\\n\"); _fails += _tr; } }\n");
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = csv;
  __auto_type _ta6 = ni;
  __auto_type _ta7 = dirt_str_concat(acc, call);
  rem = _ta4;
  csv = _ta5;
  idx = _ta6;
  acc = _ta7;
  goto _tco;
    _if8 = (const char*){0};
  }
  return _if8;
}

static CompileRes fn_u__compile_dirt_source(const char* src0) {
  __auto_type src = dirt_str_concat(src0, fn_u__std_prelude_for(src0));
  __auto_type ts = fn_u__lex_source(src);
  CompileRes _if16 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  CompileRes _st1 = {0};
  _st1.c_code = "";
  _st1.wasm_code = "";
  _st1.law_names = fn_u__empty_strs();
  _st1.law_smts = fn_u__empty_strs();
  _st1.law_labels = fn_u__empty_strs();
  _st1.err = (ts).err;
    _if16 = _st1;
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
  CompileRes _if15 = {0};
  if ((!dirt_str_eq((syms).err, ""))) {
  CompileRes _st3 = {0};
  _st3.c_code = "";
  _st3.wasm_code = "";
  _st3.law_names = fn_u__empty_strs();
  _st3.law_smts = fn_u__empty_strs();
  _st3.law_labels = fn_u__empty_strs();
  _st3.err = (syms).err;
    _if15 = _st3;
  } else {
  __auto_type cg = fn_u__collect_call_graph_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), ts, 0ULL, (syms).fn_ret, fn_u__empty_str_map());
  dirt_rc_retain(cg);
  __auto_type mrec_err = fn_u__check_mutual_rec_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), ts, 0ULL, cg);
  CompileRes _if14 = {0};
  if ((!dirt_str_eq(mrec_err, ""))) {
  CompileRes _st4 = {0};
  _st4.c_code = "";
  _st4.wasm_code = "";
  _st4.law_names = fn_u__empty_strs();
  _st4.law_smts = fn_u__empty_strs();
  _st4.law_labels = fn_u__empty_strs();
  _st4.err = mrec_err;
    _if14 = _st4;
  } else {
  __auto_type std_opt_pre = "typedef struct { bool is_some; uint8_t val; } Opt__U8;\ntypedef struct { bool is_some; uint32_t val; } Opt__U32;\ntypedef struct { bool is_some; uint64_t val; } Opt__U64;\ntypedef struct { bool is_some; int64_t val; } Opt__I64;\ntypedef struct { bool is_some; const char* val; } Opt__String;\ntypedef struct { uint64_t _0; uint64_t _1; } Tuple__U64__U64;\ntypedef struct { uint64_t _0; const char* _1; } Tuple__U64__String;\ntypedef struct { const char* _0; uint64_t _1; } Tuple__String__U64;\ntypedef struct { const char* _0; const char* _1; } Tuple__String__String;\ntypedef struct { bool _0; uint64_t _1; } Tuple__Bool__U64;\n";
  __auto_type seen0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(fn_u__empty_u64_map(), "Opt__U8", (uint64_t)(uintptr_t)(1ULL)), "Opt__U32", (uint64_t)(uintptr_t)(1ULL)), "Opt__U64", (uint64_t)(uintptr_t)(1ULL)), "Opt__I64", (uint64_t)(uintptr_t)(1ULL)), "Opt__String", (uint64_t)(uintptr_t)(1ULL)), "Tuple__U64__U64", (uint64_t)(uintptr_t)(1ULL)), "Tuple__U64__String", (uint64_t)(uintptr_t)(1ULL)), "Tuple__String__U64", (uint64_t)(uintptr_t)(1ULL)), "Tuple__String__String", (uint64_t)(uintptr_t)(1ULL)), "Tuple__Bool__U64", (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(seen0);
  __auto_type gt = fn_u__collect_generic_typedefs_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), ts, 0ULL, seen0, std_opt_pre, "", (syms).struct_fields);
  CompileRes _if13 = {0};
  if ((!dirt_str_eq((gt).err, ""))) {
  CompileRes _st5 = {0};
  _st5.c_code = "";
  _st5.wasm_code = "";
  _st5.law_names = fn_u__empty_strs();
  _st5.law_smts = fn_u__empty_strs();
  _st5.law_labels = fn_u__empty_strs();
  _st5.err = (gt).err;
    _if13 = _st5;
  } else {
  SymTables _st6 = {0};
  _st6.eff_ret = (syms).eff_ret;
  _st6.eff_methods = (syms).eff_methods;
  _st6.layer_eff = (syms).layer_eff;
  _st6.layer_extern = (syms).layer_extern;
  _st6.fn_ret = (syms).fn_ret;
  _st6.fn_needs = (syms).fn_needs;
  _st6.fn_export = (syms).fn_export;
  _st6.struct_fields = (gt).struct_fields;
  _st6.enum_set = (syms).enum_set;
  _st6.c_types = (syms).c_types;
  _st6.c_effs = (syms).c_effs;
  _st6.c_fwd = (syms).c_fwd;
  _st6.wasm_fwd = (syms).wasm_fwd;
  _st6.smt_sorts = (syms).smt_sorts;
  _st6.smt_ctors = (syms).smt_ctors;
  _st6.main_ret = (syms).main_ret;
  _st6.err = "";
  __auto_type syms2 = _st6;
  __auto_type fr = fn_u__emit_fns_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), ts, 0ULL, syms2, "", "", "", fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_strs());
  CompileRes _if12 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if12 = fr;
  } else {
  __auto_type ht_csv = dirt_map_get_str((syms2).struct_fields, "$host_tests");
  const char* _if10 = {0};
  if (dirt_str_eq((syms2).main_ret, "String")) {
    _if10 = "int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; printf(\"%s\\n\", fn_u__main()); return 0; }\n";
  } else {
  const char* _if9 = {0};
  if (dirt_str_eq((syms2).main_ret, "U64")) {
    _if9 = "int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; return (int)fn_u__main(); }\n";
  } else {
  const char* _if8 = {0};
  if ((!dirt_str_eq((syms2).main_ret, ""))) {
    _if8 = "int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; (void)fn_u__main(); return 0; }\n";
  } else {
  const char* _if7 = {0};
  if ((!dirt_str_eq(ht_csv, ""))) {
    _if7 = dirt_str_concat(dirt_str_concat("int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; uint64_t _fails = 0;\n", fn_u__emit_host_test_calls(((uint64_t)((uint64_t)(dirt_str_len(ht_csv)) + (uint64_t)(1ULL))), ht_csv, 0ULL, "")), "  return _fails == 0 ? 0 : 1;\n}\n");
  } else {
    _if7 = "";
  }
    _if8 = _if7;
  }
    _if9 = _if8;
  }
    _if10 = _if9;
  }
  __auto_type main_c = _if10;
  __auto_type full = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(fn_u__emit_c_runtime(), (gt).pre), (syms2).c_types), (gt).post), (syms2).c_effs), "\n"), (syms2).c_fwd), "\n"), (fr).c_code), main_c);
  __auto_type wasm_hdr = "#include <stdint.h>\n#include <stdbool.h>\n#define DIRT_EXPORT __attribute__((visibility(\"default\")))\n\n";
  __auto_type wasm_full = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(wasm_hdr, (gt).pre), (syms2).c_types), (gt).post), (syms2).wasm_fwd), "\n"), (fr).wasm_code);
  CompileRes _st11 = {0};
  _st11.c_code = full;
  _st11.wasm_code = wasm_full;
  _st11.law_names = (fr).law_names;
  _st11.law_smts = (fr).law_smts;
  _st11.law_labels = (fr).law_labels;
  _st11.err = "";
    _if12 = _st11;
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

static uint64_t fn_u__verify_laws_loop(uint64_t rem, uint64_t idx, DirtArray* law_names, DirtArray* law_smts, DirtArray* law_labels, const char* db_path, const char* branch) {
_tco:;
  uint64_t _if36 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(law_names)))) {
    _if36 = 0ULL;
  } else {
  __auto_type lname = dirt_array_get_str(law_names, idx);
  __auto_type smt = dirt_array_get_str(law_smts, idx);
  __auto_type lbl = dirt_array_get_str(law_labels, idx);
  __auto_type sh = fn_u__content_hash(dirt_str_concat("dirt-v2\n", smt));
  const char* _if1 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Sqlite__exec(db_path, "SELECT status FROM verdicts WHERE law_name = ?1 AND hash = ?2 AND status = 'pass' LIMIT 1", lname, sh, "");
  } else {
    _if1 = "";
  }
  __auto_type cached = _if1;
  uint64_t _if35 = {0};
  if (dirt_str_eq(cached, "pass")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _c = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("law_cached: ", lname), ",z3,"), lbl));
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta6 = law_names;
  __auto_type _ta7 = law_smts;
  __auto_type _ta8 = law_labels;
  __auto_type _ta9 = db_path;
  __auto_type _ta10 = branch;
  rem = _ta4;
  idx = _ta5;
  law_names = _ta6;
  law_smts = _ta7;
  law_labels = _ta8;
  db_path = _ta9;
  branch = _ta10;
  goto _tco;
    _if35 = (uint64_t){0};
  } else {
  uint64_t _if34 = {0};
  if (dirt_str_starts_with(smt, "REFL:")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("law_pass: ", lname), ",refl,"), lbl));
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
  __auto_type _ta18 = law_labels;
  __auto_type _ta19 = db_path;
  __auto_type _ta20 = branch;
  rem = _ta14;
  idx = _ta15;
  law_names = _ta16;
  law_smts = _ta17;
  law_labels = _ta18;
  db_path = _ta19;
  branch = _ta20;
  goto _tco;
    _if34 = (uint64_t){0};
  } else {
  if (!eff__Process__run_z3) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_z3(smt);
  uint64_t _if33 = {0};
  if (dirt_str_eq(res, "unsat")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("law_pass: ", lname), ",z3,"), lbl));
  const char* _if21 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if21 = eff__Sqlite__exec(db_path, "INSERT OR REPLACE INTO verdicts(branch, law_name, hash, status) VALUES (?1, ?2, ?3, 'pass')", branch, lname, sh);
  } else {
    _if21 = "OK";
  }
  __auto_type _u = _if21;
  uint64_t _sa22 = (uint64_t)(rem);
  uint64_t _sb23 = (uint64_t)(1ULL);
  __auto_type _ta24 = ((_sa22 < _sb23) ? (uint64_t)0 : (uint64_t)(_sa22 - _sb23));
  __auto_type _ta25 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta26 = law_names;
  __auto_type _ta27 = law_smts;
  __auto_type _ta28 = law_labels;
  __auto_type _ta29 = db_path;
  __auto_type _ta30 = branch;
  rem = _ta24;
  idx = _ta25;
  law_names = _ta26;
  law_smts = _ta27;
  law_labels = _ta28;
  db_path = _ta29;
  branch = _ta30;
  goto _tco;
    _if33 = (uint64_t){0};
  } else {
  const char* _if31 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if31 = eff__Sqlite__exec(db_path, "INSERT OR REPLACE INTO verdicts(branch, law_name, hash, status) VALUES (?1, ?2, ?3, 'fail')", branch, lname, sh);
  } else {
    _if31 = "OK";
  }
  __auto_type _u = _if31;
  const char* _if32 = {0};
  if (dirt_str_starts_with(res, "sat:")) {
    _if32 = dirt_str_concat(" | counterexample: ", res);
  } else {
    _if32 = "";
  }
  __auto_type ce = _if32;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("error: LawFalsified (", lname), ")"), ce));
    _if33 = 6ULL;
  }
    _if34 = _if33;
  }
    _if35 = _if34;
  }
    _if36 = _if35;
  }
  return _if36;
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
  __auto_type vrc = fn_u__verify_laws_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, (cr).law_labels, "", "");
  uint64_t _if3 = {0};
  if ((vrc != 0ULL)) {
    _if3 = vrc;
  } else {
  __auto_type c_path = dirt_str_concat(out_path, ".c");
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if2 = {0};
  if (eff__Fs__write_file(c_path, (cr).c_code)) {
  if (!eff__Process__compile_c_fast) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rc = eff__Process__compile_c_fast(c_path, out_path);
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

static uint64_t fn_u__run_test_src(const char* src) {
  __auto_type out_bin = dirt_str_concat("/tmp/dirt_test_", fn_u__content_hash(src));
  __auto_type crc = fn_u__compile_file(src, out_bin);
  uint64_t _if3 = {0};
  if ((crc != 0ULL)) {
    _if3 = crc;
  } else {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_bin_out(out_bin, "", "", "", "", "");
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(res)) + (uint64_t)(1ULL))), res, "\n", 0ULL);
  __auto_type code = fn_u__str_to_u64(dirt_str_slice(res, 0ULL, nl));
  const char* _if1 = {0};
  if ((nl < dirt_str_len(res))) {
    _if1 = dirt_str_slice(res, ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL))), dirt_str_len(res));
  } else {
    _if1 = "";
  }
  __auto_type body = _if1;
  bool _if2 = {0};
  if ((!dirt_str_eq(body, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = eff__Io__println(body);
  } else {
    _if2 = true;
  }
  __auto_type _p = _if2;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _x = eff__Io__println(dirt_str_concat("test_exit: ", dirt_u64_to_str((uint64_t)(code))));
    _if3 = code;
  }
  return _if3;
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
  SplitRes _if56 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  SplitRes _st1 = {0};
  _st1.names = names;
  _st1.kinds = kinds;
  _st1.srcs = srcs;
  _st1.tstarts = tstarts;
  _st1.tends = tends;
  _st1.name_set = name_set;
  _st1.err = "";
    _if56 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SplitRes _if55 = {0};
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
    _if55 = (SplitRes){0};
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
  uint64_t _if36 = {0};
  if (dirt_str_eq(kw, "effect")) {
    _if36 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL);
  } else {
  uint64_t _if35 = {0};
  if ((dirt_str_eq(kw, "enum") || dirt_str_eq(kw, "struct"))) {
  uint64_t _if20 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
    _if20 = ((uint64_t)((uint64_t)((fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<")).pos) + (uint64_t)(1ULL)));
  } else {
    _if20 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  }
  __auto_type pb = _if20;
    _if35 = fn_u__skip_braced(rem, ts, pb, 1ULL);
  } else {
  uint64_t _if34 = {0};
  if ((dirt_str_eq(kw, "const") || dirt_str_eq(kw, "type"))) {
  __auto_type ps = fn_u__find_tok_kind(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), dirt_array_len((ts).kinds), 13ULL);
  uint64_t _if21 = {0};
  if ((ps == 0ULL)) {
    _if21 = 0ULL;
  } else {
    _if21 = ((uint64_t)((uint64_t)(ps) + (uint64_t)(1ULL)));
  }
    _if34 = _if21;
  } else {
  uint64_t _if33 = {0};
  if (dirt_str_eq(kw, "error")) {
  uint64_t _if22 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL)) {
    _if22 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if22 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type pb = _if22;
    _if33 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pb) + (uint64_t)(1ULL))), 1ULL);
  } else {
  uint64_t _if32 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if32 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  } else {
  uint64_t _if31 = {0};
  if (dirt_str_eq(kw, "layer")) {
    _if31 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), 1ULL);
  } else {
  uint64_t _if30 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
  uint64_t _if23 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if23 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if23 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type pb = _if23;
    _if30 = fn_u__skip_braced(rem, ts, pb, 1ULL);
  } else {
  uint64_t _if29 = {0};
  if ((dirt_str_eq(kw, "fn") || dirt_str_eq(kw, "host_test"))) {
  uint64_t _if24 = {0};
  if ((dirt_str_eq(kw, "fn") && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL))) {
    _if24 = (fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<")).pos;
  } else {
    _if24 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_p = _if24;
  __auto_type pr = fn_u__parse_params(ts, p_p, fn_u__empty_u64_map());
  TypeRes _if26 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if26 = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  } else {
  TypeRes _st25 = {0};
  _st25.pos = (pr).pos;
  _st25.bty = "U64";
  _st25.cty = "uint64_t";
    _if26 = _st25;
  }
  __auto_type tr = _if26;
  ExprRes _if28 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if28 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st27 = {0};
  _st27.pos = (tr).pos;
  _st27.stmts = "";
  _st27.expr = "";
  _st27.ty = "";
  _st27.counter = 0ULL;
  _st27.err = "";
    _if28 = _st27;
  }
  __auto_type nr = _if28;
    _if29 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), 1ULL);
  } else {
    _if29 = 0ULL;
  }
    _if30 = _if29;
  }
    _if31 = _if30;
  }
    _if32 = _if31;
  }
    _if33 = _if32;
  }
    _if34 = _if33;
  }
    _if35 = _if34;
  }
    _if36 = _if35;
  }
  __auto_type next_pos = _if36;
  SplitRes _if54 = {0};
  if ((next_pos == 0ULL)) {
  SplitRes _st37 = {0};
  _st37.names = names;
  _st37.kinds = kinds;
  _st37.srcs = srcs;
  _st37.tstarts = tstarts;
  _st37.tends = tends;
  _st37.name_set = name_set;
  _st37.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected declaration in split", "");
    _if54 = _st37;
  } else {
  __auto_type b0 = dirt_array_get_u64((ts).offsets, st_tok);
  __auto_type b1_raw = dirt_array_get_u64((ts).offsets, next_pos);
  uint64_t _sa38 = (uint64_t)(b1_raw);
  uint64_t _sb39 = (uint64_t)(b0);
  __auto_type b1 = fn_u__trim_ws_end(((uint64_t)((uint64_t)(((_sa38 < _sb39) ? (uint64_t)0 : (uint64_t)(_sa38 - _sb39))) + (uint64_t)(1ULL))), src, b1_raw);
  __auto_type dsrc = dirt_str_slice(src, b0, b1);
  uint64_t _sa40 = (uint64_t)(rem);
  uint64_t _sb41 = (uint64_t)(1ULL);
  __auto_type _ta42 = ((_sa40 < _sb41) ? (uint64_t)0 : (uint64_t)(_sa40 - _sb41));
  __auto_type _ta43 = src;
  __auto_type _ta44 = ts;
  __auto_type _ta45 = next_pos;
  __auto_type _ta46 = 0ULL;
  __auto_type _ta47 = false;
  __auto_type _ta48 = dirt_array_push(names, (uint64_t)(uintptr_t)(dname));
  __auto_type _ta49 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(kw));
  __auto_type _ta50 = dirt_array_push(srcs, (uint64_t)(uintptr_t)(dsrc));
  __auto_type _ta51 = dirt_array_push(tstarts, (uint64_t)(uintptr_t)(st_tok));
  __auto_type _ta52 = dirt_array_push(tends, (uint64_t)(uintptr_t)(next_pos));
  __auto_type _ta53 = dirt_map_insert(name_set, dname, (uint64_t)(uintptr_t)(1ULL));
  rem = _ta42;
  src = _ta43;
  ts = _ta44;
  pos = _ta45;
  attr_start = _ta46;
  has_attr = _ta47;
  names = _ta48;
  kinds = _ta49;
  srcs = _ta50;
  tstarts = _ta51;
  tends = _ta52;
  name_set = _ta53;
  goto _tco;
    _if54 = (SplitRes){0};
  }
    _if55 = _if54;
  }
    _if56 = _if55;
  }
  return _if56;
}

static uint64_t fn_u__index_def_deps_loop(uint64_t rem, const char* db, const char* branch, const char* dname, TokStream ts, uint64_t pos, uint64_t end_pos, DirtMap* name_set, DirtMap* seen) {
  __auto_type sql_body = fn_u__index_def_deps_sql_loop(rem, dname, ts, pos, end_pos, name_set, seen, dirt_strbuf_new());
  uint64_t _if1 = {0};
  if (dirt_str_eq(sql_body, "")) {
    _if1 = 0ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r = eff__Sqlite__exec(db, dirt_str_concat("TX:", sql_body), branch, dname, "");
    _if1 = 0ULL;
  }
  return _if1;
}

static bool fn_u__str_lt_loop(uint64_t rem, const char* a, const char* b, uint64_t idx) {
_tco:;
  bool _if11 = {0};
  if ((rem == 0ULL)) {
    _if11 = false;
  } else {
  bool _if10 = {0};
  if ((idx >= dirt_str_len(a))) {
    _if10 = (idx < dirt_str_len(b));
  } else {
  bool _if9 = {0};
  if ((idx >= dirt_str_len(b))) {
    _if9 = false;
  } else {
  __auto_type ba = dirt_str_byte_at(a, idx);
  __auto_type bb = dirt_str_byte_at(b, idx);
  bool _if8 = {0};
  if ((ba < bb)) {
    _if8 = true;
  } else {
  bool _if7 = {0};
  if ((ba > bb)) {
    _if7 = false;
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = a;
  __auto_type _ta5 = b;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  rem = _ta3;
  a = _ta4;
  b = _ta5;
  idx = _ta6;
  goto _tco;
    _if7 = (bool){0};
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

static bool fn_u__str_lt(const char* a, const char* b) {
  return fn_u__str_lt_loop(((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_str_len(a)) + (uint64_t)(dirt_str_len(b))))) + (uint64_t)(1ULL))), a, b, 0ULL);
}

static DirtArray* fn_u__insert_sorted_str_loop(uint64_t rem, DirtArray* arr, uint64_t idx, const char* item, bool placed, DirtArray* out) {
_tco:;
  DirtArray* _if19 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(arr)))) {
  DirtArray* _if1 = {0};
  if (placed) {
    _if1 = out;
  } else {
    _if1 = dirt_array_push(out, (uint64_t)(uintptr_t)(item));
  }
    _if19 = _if1;
  } else {
  __auto_type cur = dirt_array_get_str(arr, idx);
  DirtArray* _if18 = {0};
  if (((placed == false) && fn_u__str_lt(item, cur))) {
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = arr;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta7 = item;
  __auto_type _ta8 = true;
  __auto_type _ta9 = dirt_array_push(dirt_array_push(out, (uint64_t)(uintptr_t)(item)), (uint64_t)(uintptr_t)(cur));
  rem = _ta4;
  arr = _ta5;
  idx = _ta6;
  item = _ta7;
  placed = _ta8;
  out = _ta9;
  goto _tco;
    _if18 = (DirtArray*){0};
  } else {
  uint64_t _sa10 = (uint64_t)(rem);
  uint64_t _sb11 = (uint64_t)(1ULL);
  __auto_type _ta12 = ((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11));
  __auto_type _ta13 = arr;
  __auto_type _ta14 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta15 = item;
  __auto_type _ta16 = placed;
  __auto_type _ta17 = dirt_array_push(out, (uint64_t)(uintptr_t)(cur));
  rem = _ta12;
  arr = _ta13;
  idx = _ta14;
  item = _ta15;
  placed = _ta16;
  out = _ta17;
  goto _tco;
    _if18 = (DirtArray*){0};
  }
    _if19 = _if18;
  }
  return _if19;
}

static DirtArray* fn_u__sort_csv_loop(uint64_t rem, const char* csv, uint64_t idx, DirtArray* acc) {
_tco:;
  DirtArray* _if8 = {0};
  if (((rem == 0ULL) || (idx >= dirt_str_len(csv)))) {
    _if8 = acc;
  } else {
  __auto_type end = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len(csv)) + (uint64_t)(1ULL))), csv, idx);
  __auto_type item = dirt_str_slice(csv, idx, end);
  uint64_t _if1 = {0};
  if ((end < dirt_str_len(csv))) {
    _if1 = ((uint64_t)((uint64_t)(end) + (uint64_t)(1ULL)));
  } else {
    _if1 = dirt_str_len(csv);
  }
  __auto_type ni = _if1;
  __auto_type nacc = fn_u__insert_sorted_str_loop(((uint64_t)((uint64_t)(dirt_array_len(acc)) + (uint64_t)(1ULL))), acc, 0ULL, item, false, fn_u__empty_strs());
  dirt_rc_retain(nacc);
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = csv;
  __auto_type _ta6 = ni;
  __auto_type _ta7 = nacc;
  rem = _ta4;
  csv = _ta5;
  idx = _ta6;
  acc = _ta7;
  goto _tco;
    _if8 = (DirtArray*){0};
  }
  return _if8;
}

static const char* fn_u__join_strs_loop(uint64_t rem, DirtArray* arr, uint64_t idx, const char* sep, const char* acc) {
_tco:;
  const char* _if9 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(arr)))) {
    _if9 = acc;
  } else {
  const char* _if1 = {0};
  if ((idx == 0ULL)) {
    _if1 = "";
  } else {
    _if1 = sep;
  }
  __auto_type s = _if1;
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = arr;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta7 = sep;
  __auto_type _ta8 = dirt_str_concat(dirt_str_concat(acc, s), dirt_array_get_str(arr, idx));
  rem = _ta4;
  arr = _ta5;
  idx = _ta6;
  sep = _ta7;
  acc = _ta8;
  goto _tco;
    _if9 = (const char*){0};
  }
  return _if9;
}

static const char* fn_u__canon_sort_csv(const char* csv) {
  const char* _if1 = {0};
  if (dirt_str_eq(csv, "")) {
    _if1 = "";
  } else {
  __auto_type sorted = fn_u__sort_csv_loop(((uint64_t)((uint64_t)(dirt_str_len(csv)) + (uint64_t)(1ULL))), csv, 0ULL, fn_u__empty_strs());
  dirt_rc_retain(sorted);
    _if1 = fn_u__join_strs_loop(((uint64_t)((uint64_t)(dirt_array_len(sorted)) + (uint64_t)(1ULL))), sorted, 0ULL, ",", "");
  }
  return _if1;
}

static PatRes fn_u__canon_params_loop(uint64_t rem, TokStream ts, uint64_t pos, uint64_t depth, DirtMap* bmap, const char* sig_acc) {
  PatRes _if12 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 5ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  PatRes _st1 = {0};
  _st1.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1.stmts = sig_acc;
  _st1.vtypes = dirt_map_insert(fn_u__empty_str_map(), "$depth", (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(depth))));
    _if12 = _st1;
  } else {
  __auto_type is_s0 = ((dirt_array_get_u64((ts).kinds, pos) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))), "secret"));
  uint64_t _if2 = {0};
  if (is_s0) {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if2 = pos;
  }
  __auto_type pa = _if2;
  __auto_type is_r = (dirt_array_get_u64((ts).kinds, pa) == 24ULL);
  uint64_t _if3 = {0};
  if ((is_r || (dirt_array_get_u64((ts).kinds, pa) == 25ULL))) {
    _if3 = ((uint64_t)((uint64_t)(pa) + (uint64_t)(1ULL)));
  } else {
    _if3 = pa;
  }
  __auto_type pb = _if3;
  __auto_type is_s1 = ((dirt_array_get_u64((ts).kinds, pb) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pb) + (uint64_t)(1ULL)))), "secret"));
  uint64_t _if4 = {0};
  if (is_s1) {
    _if4 = ((uint64_t)((uint64_t)(pb) + (uint64_t)(2ULL)));
  } else {
    _if4 = pb;
  }
  __auto_type p0 = _if4;
  __auto_type is_sec = (is_s0 || is_s1);
  __auto_type pname = dirt_array_get_str((ts).texts, p0);
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(2ULL))));
  const char* _if5 = {0};
  if (is_r) {
    _if5 = "+";
  } else {
    _if5 = "1";
  }
  __auto_type qtag = _if5;
  const char* _if6 = {0};
  if (is_sec) {
    _if6 = "@secret ";
  } else {
    _if6 = "";
  }
  __auto_type stag = _if6;
  const char* _if7 = {0};
  if (dirt_str_eq(sig_acc, "")) {
    _if7 = "";
  } else {
    _if7 = ",";
  }
  __auto_type sep = _if7;
  __auto_type nsig = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(sig_acc, sep), stag), qtag), ":"), (tr).bty);
  uint64_t _if8 = {0};
  if ((dirt_array_get_u64((ts).kinds, (tr).pos) == 10ULL)) {
    _if8 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL)));
  } else {
    _if8 = (tr).pos;
  }
  __auto_type pafter = _if8;
  uint64_t _sa9 = (uint64_t)(rem);
  uint64_t _sb10 = (uint64_t)(1ULL);
  __auto_type res = fn_u__canon_params_loop(((_sa9 < _sb10) ? (uint64_t)0 : (uint64_t)(_sa9 - _sb10)), ts, pafter, ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL))), dirt_map_insert(bmap, pname, (uint64_t)(uintptr_t)(depth)), nsig);
  PatRes _st11 = {0};
  _st11.pos = (res).pos;
  _st11.stmts = (res).stmts;
  _st11.vtypes = dirt_map_insert((res).vtypes, pname, (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(depth))));
    _if12 = _st11;
  }
  return _if12;
}

static const char* fn_u__canon_expr_loop(uint64_t fuel, TokStream ts, uint64_t pos, uint64_t end_pos, const char* self_name, uint64_t depth, DirtMap* bmap, const char* acc) {
_tco:;
  const char* _if114 = {0};
  if (((fuel == 0ULL) || (pos >= end_pos))) {
    _if114 = acc;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  const char* _if113 = {0};
  if (dirt_str_eq(txt, "let")) {
  __auto_type is_s0 = ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))), "secret"));
  uint64_t _if1 = {0};
  if (is_s0) {
    _if1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  } else {
    _if1 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_r = _if1;
  __auto_type is_r = (dirt_array_get_u64((ts).kinds, p_r) == 24ULL);
  uint64_t _if2 = {0};
  if (is_r) {
    _if2 = ((uint64_t)((uint64_t)(p_r) + (uint64_t)(1ULL)));
  } else {
    _if2 = p_r;
  }
  __auto_type p_s1 = _if2;
  __auto_type is_s1 = ((dirt_array_get_u64((ts).kinds, p_s1) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(1ULL)))), "secret"));
  uint64_t _if3 = {0};
  if (is_s1) {
    _if3 = ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(2ULL)));
  } else {
    _if3 = p_s1;
  }
  __auto_type p_n = _if3;
  __auto_type is_sec = (is_s0 || is_s1);
  __auto_type bname = dirt_array_get_str((ts).texts, p_n);
  __auto_type rhs_start = ((uint64_t)((uint64_t)(p_n) + (uint64_t)(2ULL)));
  uint64_t _sa4 = (uint64_t)(end_pos);
  uint64_t _sb5 = (uint64_t)(rhs_start);
  __auto_type semi_p = fn_u__skip_to_top_semi(((uint64_t)((uint64_t)(((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5))) + (uint64_t)(1ULL))), ts, rhs_start, end_pos, 0ULL);
  uint64_t _sa6 = (uint64_t)(fuel);
  uint64_t _sb7 = (uint64_t)(1ULL);
  __auto_type rhs_c = fn_u__canon_expr_loop(((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7)), ts, rhs_start, semi_p, self_name, depth, bmap, "");
  uint64_t _if8 = {0};
  if (((semi_p < end_pos) && (dirt_array_get_u64((ts).kinds, semi_p) == 13ULL))) {
    _if8 = ((uint64_t)((uint64_t)(semi_p) + (uint64_t)(1ULL)));
  } else {
    _if8 = semi_p;
  }
  __auto_type next_p = _if8;
  __auto_type nbmap = dirt_map_insert(bmap, bname, (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(depth))));
  dirt_rc_retain(nbmap);
  uint64_t _sa9 = (uint64_t)(fuel);
  uint64_t _sb10 = (uint64_t)(1ULL);
  __auto_type body_c = fn_u__canon_expr_loop(((_sa9 < _sb10) ? (uint64_t)0 : (uint64_t)(_sa9 - _sb10)), ts, next_p, end_pos, self_name, ((uint64_t)((uint64_t)(depth) + (uint64_t)(1ULL))), nbmap, "");
  const char* _if11 = {0};
  if (is_r) {
    _if11 = "+";
  } else {
    _if11 = "1";
  }
  __auto_type qtag = _if11;
  const char* _if12 = {0};
  if (is_sec) {
    _if12 = "S";
  } else {
    _if12 = "";
  }
  __auto_type stag = _if12;
    _if113 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(acc, "(let "), stag), qtag), " "), rhs_c), " "), body_c), ")");
  } else {
  const char* _if112 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa13 = (uint64_t)(end_pos);
  uint64_t _sb14 = (uint64_t)(pos);
  __auto_type tb = fn_u__skip_to_top_brace(((uint64_t)((uint64_t)(((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, 0ULL);
  uint64_t _sa15 = (uint64_t)(fuel);
  uint64_t _sb16 = (uint64_t)(1ULL);
  __auto_type cc = fn_u__canon_expr_loop(((_sa15 < _sb16) ? (uint64_t)0 : (uint64_t)(_sa15 - _sb16)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), tb, self_name, depth, bmap, "");
  uint64_t _sa17 = (uint64_t)(end_pos);
  uint64_t _sb18 = (uint64_t)(tb);
  __auto_type t_end = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa17 < _sb18) ? (uint64_t)0 : (uint64_t)(_sa17 - _sb18))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(tb) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa19 = (uint64_t)(fuel);
  uint64_t _sb20 = (uint64_t)(1ULL);
  uint64_t _sa21 = (uint64_t)(t_end);
  uint64_t _sb22 = (uint64_t)(1ULL);
  __auto_type tc = fn_u__canon_expr_loop(((_sa19 < _sb20) ? (uint64_t)0 : (uint64_t)(_sa19 - _sb20)), ts, ((uint64_t)((uint64_t)(tb) + (uint64_t)(1ULL))), ((_sa21 < _sb22) ? (uint64_t)0 : (uint64_t)(_sa21 - _sb22)), self_name, depth, bmap, "");
  const char* _if64 = {0};
  if (((t_end < end_pos) && dirt_str_eq(dirt_array_get_str((ts).texts, t_end), "else"))) {
  __auto_type p_ae = ((uint64_t)((uint64_t)(t_end) + (uint64_t)(1ULL)));
  const char* _if53 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_ae), "if")) {
  uint64_t _sa23 = (uint64_t)(end_pos);
  uint64_t _sb24 = (uint64_t)(p_ae);
  __auto_type e_end = fn_u__skip_if_chain(((uint64_t)((uint64_t)(((_sa23 < _sb24) ? (uint64_t)0 : (uint64_t)(_sa23 - _sb24))) + (uint64_t)(1ULL))), ts, p_ae, end_pos);
  uint64_t _sa25 = (uint64_t)(fuel);
  uint64_t _sb26 = (uint64_t)(1ULL);
  __auto_type ec = fn_u__canon_expr_loop(((_sa25 < _sb26) ? (uint64_t)0 : (uint64_t)(_sa25 - _sb26)), ts, p_ae, e_end, self_name, depth, bmap, "");
  __auto_type desug = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(Match ", cc), " (true "), tc), ") (false "), ec), "))");
  uint64_t _sa27 = (uint64_t)(fuel);
  uint64_t _sb28 = (uint64_t)(1ULL);
  __auto_type _ta29 = ((_sa27 < _sb28) ? (uint64_t)0 : (uint64_t)(_sa27 - _sb28));
  __auto_type _ta30 = ts;
  __auto_type _ta31 = e_end;
  __auto_type _ta32 = end_pos;
  __auto_type _ta33 = self_name;
  __auto_type _ta34 = depth;
  __auto_type _ta35 = bmap;
  __auto_type _ta36 = dirt_str_concat(acc, desug);
  fuel = _ta29;
  ts = _ta30;
  pos = _ta31;
  end_pos = _ta32;
  self_name = _ta33;
  depth = _ta34;
  bmap = _ta35;
  acc = _ta36;
  goto _tco;
    _if53 = (const char*){0};
  } else {
  uint64_t _sa37 = (uint64_t)(end_pos);
  uint64_t _sb38 = (uint64_t)(p_ae);
  __auto_type e_end = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa37 < _sb38) ? (uint64_t)0 : (uint64_t)(_sa37 - _sb38))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(p_ae) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa39 = (uint64_t)(fuel);
  uint64_t _sb40 = (uint64_t)(1ULL);
  uint64_t _sa41 = (uint64_t)(e_end);
  uint64_t _sb42 = (uint64_t)(1ULL);
  __auto_type ec = fn_u__canon_expr_loop(((_sa39 < _sb40) ? (uint64_t)0 : (uint64_t)(_sa39 - _sb40)), ts, ((uint64_t)((uint64_t)(p_ae) + (uint64_t)(1ULL))), ((_sa41 < _sb42) ? (uint64_t)0 : (uint64_t)(_sa41 - _sb42)), self_name, depth, bmap, "");
  __auto_type desug = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(Match ", cc), " (true "), tc), ") (false "), ec), "))");
  uint64_t _sa43 = (uint64_t)(fuel);
  uint64_t _sb44 = (uint64_t)(1ULL);
  __auto_type _ta45 = ((_sa43 < _sb44) ? (uint64_t)0 : (uint64_t)(_sa43 - _sb44));
  __auto_type _ta46 = ts;
  __auto_type _ta47 = e_end;
  __auto_type _ta48 = end_pos;
  __auto_type _ta49 = self_name;
  __auto_type _ta50 = depth;
  __auto_type _ta51 = bmap;
  __auto_type _ta52 = dirt_str_concat(acc, desug);
  fuel = _ta45;
  ts = _ta46;
  pos = _ta47;
  end_pos = _ta48;
  self_name = _ta49;
  depth = _ta50;
  bmap = _ta51;
  acc = _ta52;
  goto _tco;
    _if53 = (const char*){0};
  }
    _if64 = _if53;
  } else {
  __auto_type desug = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(Match ", cc), " (true "), tc), "))");
  uint64_t _sa54 = (uint64_t)(fuel);
  uint64_t _sb55 = (uint64_t)(1ULL);
  __auto_type _ta56 = ((_sa54 < _sb55) ? (uint64_t)0 : (uint64_t)(_sa54 - _sb55));
  __auto_type _ta57 = ts;
  __auto_type _ta58 = t_end;
  __auto_type _ta59 = end_pos;
  __auto_type _ta60 = self_name;
  __auto_type _ta61 = depth;
  __auto_type _ta62 = bmap;
  __auto_type _ta63 = dirt_str_concat(acc, desug);
  fuel = _ta56;
  ts = _ta57;
  pos = _ta58;
  end_pos = _ta59;
  self_name = _ta60;
  depth = _ta61;
  bmap = _ta62;
  acc = _ta63;
  goto _tco;
    _if64 = (const char*){0};
  }
    _if112 = _if64;
  } else {
  const char* _if111 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa65 = (uint64_t)(end_pos);
  uint64_t _sb66 = (uint64_t)(pos);
  __auto_type b_end = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa65 < _sb66) ? (uint64_t)0 : (uint64_t)(_sa65 - _sb66))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa67 = (uint64_t)(fuel);
  uint64_t _sb68 = (uint64_t)(1ULL);
  uint64_t _sa69 = (uint64_t)(b_end);
  uint64_t _sb70 = (uint64_t)(1ULL);
  __auto_type bc = fn_u__canon_expr_loop(((_sa67 < _sb68) ? (uint64_t)0 : (uint64_t)(_sa67 - _sb68)), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), ((_sa69 < _sb70) ? (uint64_t)0 : (uint64_t)(_sa69 - _sb70)), self_name, depth, bmap, "");
  uint64_t _sa71 = (uint64_t)(fuel);
  uint64_t _sb72 = (uint64_t)(1ULL);
  __auto_type _ta73 = ((_sa71 < _sb72) ? (uint64_t)0 : (uint64_t)(_sa71 - _sb72));
  __auto_type _ta74 = ts;
  __auto_type _ta75 = b_end;
  __auto_type _ta76 = end_pos;
  __auto_type _ta77 = self_name;
  __auto_type _ta78 = depth;
  __auto_type _ta79 = bmap;
  __auto_type _ta80 = dirt_str_concat(dirt_str_concat(dirt_str_concat(acc, "{"), bc), "}");
  fuel = _ta73;
  ts = _ta74;
  pos = _ta75;
  end_pos = _ta76;
  self_name = _ta77;
  depth = _ta78;
  bmap = _ta79;
  acc = _ta80;
  goto _tco;
    _if111 = (const char*){0};
  } else {
  const char* _if110 = {0};
  if ((k == 1ULL)) {
  uint64_t _if83 = {0};
  if ((pos > 0ULL)) {
  uint64_t _sa81 = (uint64_t)(pos);
  uint64_t _sb82 = (uint64_t)(1ULL);
    _if83 = dirt_array_get_u64((ts).kinds, ((_sa81 < _sb82) ? (uint64_t)0 : (uint64_t)(_sa81 - _sb82)));
  } else {
    _if83 = 0ULL;
  }
  __auto_type prev_k = _if83;
  __auto_type next_k = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  const char* _if87 = {0};
  if ((((prev_k != 14ULL) && (next_k != 11ULL)) && dirt_str_eq(txt, self_name))) {
    _if87 = "@self";
  } else {
  const char* _if86 = {0};
  if ((((prev_k != 14ULL) && (next_k != 11ULL)) && dirt_map_contains(bmap, txt))) {
  __auto_type bd = fn_u__str_to_u64(dirt_map_get_str(bmap, txt));
  uint64_t _sa84 = (uint64_t)(depth);
  uint64_t _sb85 = (uint64_t)(((uint64_t)((uint64_t)(bd) + (uint64_t)(1ULL))));
  __auto_type idx = ((_sa84 < _sb85) ? (uint64_t)0 : (uint64_t)(_sa84 - _sb85));
    _if86 = dirt_str_concat(dirt_str_concat("@db(", dirt_u64_to_str((uint64_t)(idx))), ")");
  } else {
    _if86 = txt;
  }
    _if87 = _if86;
  }
  __auto_type tok_c = _if87;
  const char* _if88 = {0};
  if (dirt_str_eq(acc, "")) {
    _if88 = "";
  } else {
    _if88 = " ";
  }
  __auto_type sep = _if88;
  uint64_t _sa89 = (uint64_t)(fuel);
  uint64_t _sb90 = (uint64_t)(1ULL);
  __auto_type _ta91 = ((_sa89 < _sb90) ? (uint64_t)0 : (uint64_t)(_sa89 - _sb90));
  __auto_type _ta92 = ts;
  __auto_type _ta93 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta94 = end_pos;
  __auto_type _ta95 = self_name;
  __auto_type _ta96 = depth;
  __auto_type _ta97 = bmap;
  __auto_type _ta98 = dirt_str_concat(dirt_str_concat(acc, sep), tok_c);
  fuel = _ta91;
  ts = _ta92;
  pos = _ta93;
  end_pos = _ta94;
  self_name = _ta95;
  depth = _ta96;
  bmap = _ta97;
  acc = _ta98;
  goto _tco;
    _if110 = (const char*){0};
  } else {
  const char* _if99 = {0};
  if (dirt_str_eq(acc, "")) {
    _if99 = "";
  } else {
    _if99 = " ";
  }
  __auto_type sep = _if99;
  uint64_t _sa100 = (uint64_t)(fuel);
  uint64_t _sb101 = (uint64_t)(1ULL);
  __auto_type _ta102 = ((_sa100 < _sb101) ? (uint64_t)0 : (uint64_t)(_sa100 - _sb101));
  __auto_type _ta103 = ts;
  __auto_type _ta104 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta105 = end_pos;
  __auto_type _ta106 = self_name;
  __auto_type _ta107 = depth;
  __auto_type _ta108 = bmap;
  __auto_type _ta109 = dirt_str_concat(dirt_str_concat(acc, sep), txt);
  fuel = _ta102;
  ts = _ta103;
  pos = _ta104;
  end_pos = _ta105;
  self_name = _ta106;
  depth = _ta107;
  bmap = _ta108;
  acc = _ta109;
  goto _tco;
    _if110 = (const char*){0};
  }
    _if111 = _if110;
  }
    _if112 = _if111;
  }
    _if113 = _if112;
  }
    _if114 = _if113;
  }
  return _if114;
}

static const char* fn_u__canon_decl_norm(const char* dsrc) {
  __auto_type ts = fn_u__lex_source(dsrc);
  const char* _if14 = {0};
  if (((!dirt_str_eq((ts).err, "")) || (dirt_array_len((ts).kinds) == 0ULL))) {
    _if14 = dirt_str_concat("v1|raw|", dsrc);
  } else {
  __auto_type has_attr = dirt_str_eq(dirt_array_get_str((ts).texts, 0ULL), "@");
  const char* _if2 = {0};
  if (has_attr) {
  const char* _if1 = {0};
  if ((dirt_array_get_u64((ts).kinds, 2ULL) == 4ULL)) {
    _if1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("@", dirt_array_get_str((ts).texts, 1ULL)), "("), dirt_array_get_str((ts).texts, 3ULL)), ")|");
  } else {
    _if1 = dirt_str_concat(dirt_str_concat("@", dirt_array_get_str((ts).texts, 1ULL)), "|");
  }
    _if2 = _if1;
  } else {
    _if2 = "";
  }
  __auto_type attr_tag = _if2;
  uint64_t _if4 = {0};
  if (has_attr) {
  uint64_t _if3 = {0};
  if ((dirt_array_get_u64((ts).kinds, 2ULL) == 4ULL)) {
    _if3 = 5ULL;
  } else {
    _if3 = 2ULL;
  }
    _if4 = _if3;
  } else {
    _if4 = 0ULL;
  }
  __auto_type p0 = _if4;
  __auto_type kw = dirt_array_get_str((ts).texts, p0);
  const char* _if13 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(1ULL))));
  __auto_type cpr = fn_u__canon_params_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(3ULL))), 0ULL, fn_u__empty_u64_map(), "");
  __auto_type depth = fn_u__str_to_u64(dirt_map_get_str((cpr).vtypes, "$depth"));
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((cpr).pos) + (uint64_t)(1ULL))));
  ExprRes _if6 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if6 = fn_u__parse_needs_csv(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st5 = {0};
  _st5.pos = (tr).pos;
  _st5.stmts = "";
  _st5.expr = "";
  _st5.ty = "";
  _st5.counter = 0ULL;
  _st5.err = "";
    _if6 = _st5;
  }
  __auto_type nr = _if6;
  __auto_type b_start = ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL)));
  uint64_t _sa7 = (uint64_t)(fn_u__skip_braced(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, b_start, 1ULL));
  uint64_t _sb8 = (uint64_t)(1ULL);
  __auto_type b_end = ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8));
  __auto_type bc = fn_u__canon_expr_loop(((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(4ULL)))) + (uint64_t)(16ULL))), ts, b_start, b_end, fname, depth, (cpr).vtypes, "");
    _if13 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("v1|fn|", attr_tag), "("), (cpr).stmts), ")->"), (tr).bty), "|needs{"), fn_u__canon_sort_csv((nr).expr)), "}|"), bc);
  } else {
  const char* _if12 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(1ULL))));
  __auto_type cpr = fn_u__canon_params_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(3ULL))), 0ULL, fn_u__empty_u64_map(), "");
  __auto_type depth = fn_u__str_to_u64(dirt_map_get_str((cpr).vtypes, "$depth"));
  uint64_t _if9 = {0};
  if ((dirt_array_get_u64((ts).kinds, (cpr).pos) == 15ULL)) {
    _if9 = ((uint64_t)((uint64_t)((cpr).pos) + (uint64_t)(2ULL)));
  } else {
    _if9 = ((uint64_t)((uint64_t)((cpr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if9;
  uint64_t _sa10 = (uint64_t)(fn_u__skip_braced(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, p_brace, 1ULL));
  uint64_t _sb11 = (uint64_t)(1ULL);
  __auto_type b_end = ((_sa10 < _sb11) ? (uint64_t)0 : (uint64_t)(_sa10 - _sb11));
  __auto_type bc = fn_u__canon_expr_loop(((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(4ULL)))) + (uint64_t)(16ULL))), ts, p_brace, b_end, lname, depth, (cpr).vtypes, "");
    _if12 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("v1|", kw), "|("), (cpr).stmts), ")|"), bc);
  } else {
  __auto_type bc = fn_u__canon_expr_loop(((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(4ULL)))) + (uint64_t)(16ULL))), ts, p0, dirt_array_len((ts).kinds), "", 0ULL, fn_u__empty_str_map(), "");
    _if12 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("v1|", kw), "|"), attr_tag), bc);
  }
    _if13 = _if12;
  }
    _if14 = _if13;
  }
  return _if14;
}

static const char* fn_u__dump_norm_loop(uint64_t rem, uint64_t idx, SplitRes sr, bool mode_ast, const char* acc) {
_tco:;
  const char* _if9 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len((sr).names)))) {
    _if9 = acc;
  } else {
  __auto_type dname = dirt_array_get_str((sr).names, idx);
  __auto_type dkind = dirt_array_get_str((sr).kinds, idx);
  __auto_type dsrc = dirt_array_get_str((sr).srcs, idx);
  __auto_type norm = fn_u__canon_decl_norm(dsrc);
  __auto_type h = fn_u__content_hash(norm);
  const char* _if1 = {0};
  if (mode_ast) {
    _if1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(CoreDecl ", dkind), " "), dname), " "), norm), ")\n");
  } else {
    _if1 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dname, "\t"), h), "\t"), norm), "\n");
  }
  __auto_type line = _if1;
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta6 = sr;
  __auto_type _ta7 = mode_ast;
  __auto_type _ta8 = dirt_str_concat(acc, line);
  rem = _ta4;
  idx = _ta5;
  sr = _ta6;
  mode_ast = _ta7;
  acc = _ta8;
  goto _tco;
    _if9 = (const char*){0};
  }
  return _if9;
}

static const char* fn_u__rewrite_ident_loop(uint64_t rem, const char* src, TokStream ts, uint64_t pos, const char* old_name, const char* new_name, uint64_t last_off, const char* acc) {
_tco:;
  const char* _if25 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if25 = dirt_str_concat(acc, dirt_str_slice(src, last_off, dirt_str_len(src)));
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  uint64_t _if3 = {0};
  if ((pos > 0ULL)) {
  uint64_t _sa1 = (uint64_t)(pos);
  uint64_t _sb2 = (uint64_t)(1ULL);
    _if3 = dirt_array_get_u64((ts).kinds, ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2)));
  } else {
    _if3 = 0ULL;
  }
  __auto_type prev_k = _if3;
  const char* _if24 = {0};
  if ((((k == 1ULL) && dirt_str_eq(txt, old_name)) && (prev_k != 14ULL))) {
  __auto_type o0 = dirt_array_get_u64((ts).offsets, pos);
  __auto_type o1 = ((uint64_t)((uint64_t)(o0) + (uint64_t)(dirt_str_len(txt))));
  __auto_type nacc = dirt_str_concat(dirt_str_concat(acc, dirt_str_slice(src, last_off, o0)), new_name);
  uint64_t _sa4 = (uint64_t)(rem);
  uint64_t _sb5 = (uint64_t)(1ULL);
  __auto_type _ta6 = ((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5));
  __auto_type _ta7 = src;
  __auto_type _ta8 = ts;
  __auto_type _ta9 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta10 = old_name;
  __auto_type _ta11 = new_name;
  __auto_type _ta12 = o1;
  __auto_type _ta13 = nacc;
  rem = _ta6;
  src = _ta7;
  ts = _ta8;
  pos = _ta9;
  old_name = _ta10;
  new_name = _ta11;
  last_off = _ta12;
  acc = _ta13;
  goto _tco;
    _if24 = (const char*){0};
  } else {
  uint64_t _sa14 = (uint64_t)(rem);
  uint64_t _sb15 = (uint64_t)(1ULL);
  __auto_type _ta16 = ((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15));
  __auto_type _ta17 = src;
  __auto_type _ta18 = ts;
  __auto_type _ta19 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta20 = old_name;
  __auto_type _ta21 = new_name;
  __auto_type _ta22 = last_off;
  __auto_type _ta23 = acc;
  rem = _ta16;
  src = _ta17;
  ts = _ta18;
  pos = _ta19;
  old_name = _ta20;
  new_name = _ta21;
  last_off = _ta22;
  acc = _ta23;
  goto _tco;
    _if24 = (const char*){0};
  }
    _if25 = _if24;
  }
  return _if25;
}

static const char* fn_u__rewrite_ident_in_src(const char* src, const char* old_name, const char* new_name) {
  __auto_type ts = fn_u__lex_source(src);
  const char* _if1 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
    _if1 = src;
  } else {
    _if1 = fn_u__rewrite_ident_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), src, ts, 0ULL, old_name, new_name, 0ULL, "");
  }
  return _if1;
}

static uint64_t fn_u__db_mv_callers_loop(uint64_t rem, const char* db, const char* branch, const char* rows, uint64_t idx, const char* old_name, const char* new_name) {
_tco:;
  uint64_t _if16 = {0};
  if (((rem == 0ULL) || (idx >= dirt_str_len(rows)))) {
    _if16 = 0ULL;
  } else {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(rows));
  uint64_t _sb2 = (uint64_t)(idx);
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), rows, "\n", idx);
  const char* _if3 = {0};
  if ((nl <= dirt_str_len(rows))) {
    _if3 = dirt_str_slice(rows, idx, nl);
  } else {
    _if3 = dirt_str_slice(rows, idx, dirt_str_len(rows));
  }
  __auto_type cname = _if3;
  uint64_t _if5 = {0};
  if (((!dirt_str_eq(cname, "")) && (!dirt_str_eq(cname, "OK")))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type csrc = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", branch, cname, "");
  uint64_t _if4 = {0};
  if ((((!dirt_str_eq(csrc, "")) && (!dirt_str_eq(csrc, "OK"))) && (dirt_str_starts_with(csrc, "ERROR") == false))) {
  __auto_type rew = fn_u__rewrite_ident_in_src(csrc, old_name, new_name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _w = eff__Sqlite__exec(db, "UPDATE defs SET src = ?1 WHERE branch = ?2 AND name = ?3", rew, branch, cname);
    _if4 = 0ULL;
  } else {
    _if4 = 0ULL;
  }
    _if5 = _if4;
  } else {
    _if5 = 0ULL;
  }
  __auto_type _u = _if5;
  uint64_t _if6 = {0};
  if ((nl < dirt_str_len(rows))) {
    _if6 = ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL)));
  } else {
    _if6 = dirt_str_len(rows);
  }
  __auto_type next_i = _if6;
  uint64_t _sa7 = (uint64_t)(rem);
  uint64_t _sb8 = (uint64_t)(1ULL);
  __auto_type _ta9 = ((_sa7 < _sb8) ? (uint64_t)0 : (uint64_t)(_sa7 - _sb8));
  __auto_type _ta10 = db;
  __auto_type _ta11 = branch;
  __auto_type _ta12 = rows;
  __auto_type _ta13 = next_i;
  __auto_type _ta14 = old_name;
  __auto_type _ta15 = new_name;
  rem = _ta9;
  db = _ta10;
  branch = _ta11;
  rows = _ta12;
  idx = _ta13;
  old_name = _ta14;
  new_name = _ta15;
  goto _tco;
    _if16 = (uint64_t){0};
  }
  return _if16;
}

static uint64_t fn_u__cmd_promote(const char* db_arg) {
  __auto_type from_db = (!dirt_str_eq(db_arg, ""));
  const char* _if1 = {0};
  if (from_db) {
    _if1 = fn_u__db_load_branch_src(db_arg, "main");
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Fs__read_file("src/dirt.dirt");
  }
  __auto_type src = _if1;
  uint64_t _if13 = {0};
  if ((dirt_str_eq(src, "") || dirt_str_starts_with(src, "ERROR"))) {
  const char* _if2 = {0};
  if (from_db) {
    _if2 = db_arg;
  } else {
    _if2 = "src/dirt.dirt";
  }
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FileNotFound (", _if2), ")"));
    _if13 = 1ULL;
  } else {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _mk = eff__Process__run_bin_out("mkdir", "-p", "/tmp/dirt_dp_s1", "/tmp/dirt_dp_s2", "/tmp/dirt_dp_s3", "");
  const char* _if3 = {0};
  if (from_db) {
    _if3 = "/tmp/dirt_dp_s1/src_main.dirt";
  } else {
    _if3 = "src/dirt.dirt";
  }
  __auto_type src_path = _if3;
  bool _if4 = {0};
  if (from_db) {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if4 = eff__Fs__write_file(src_path, src);
  } else {
    _if4 = true;
  }
  __auto_type _ws = _if4;
  __auto_type c1 = fn_u__compile_file(src, "/tmp/dirt_dp_s1/dirt");
  uint64_t _if12 = {0};
  if ((c1 != 0ULL)) {
    _if12 = c1;
  } else {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2 = eff__Process__run_bin_out("/tmp/dirt_dp_s1/dirt", src_path, "/tmp/dirt_dp_s2/dirt", "", "", "");
  uint64_t _if11 = {0};
  if ((dirt_str_starts_with(r2, "0\n") == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: Stage2Failed => ", r2));
    _if11 = 4ULL;
  } else {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r3 = eff__Process__run_bin_out("/tmp/dirt_dp_s2/dirt", src_path, "/tmp/dirt_dp_s3/dirt", "", "", "");
  uint64_t _if10 = {0};
  if ((dirt_str_starts_with(r3, "0\n") == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: Stage3Failed => ", r3));
    _if10 = 4ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type c2s = eff__Fs__read_file("/tmp/dirt_dp_s2/dirt.c");
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type c3s = eff__Fs__read_file("/tmp/dirt_dp_s3/dirt.c");
  uint64_t _if9 = {0};
  if ((dirt_str_eq(c2s, "") || (!dirt_str_eq(c2s, c3s)))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: FixpointDiverged");
    _if9 = 4ULL;
  } else {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if8 = {0};
  if ((eff__Fs__write_file("bootstrap/dirt.c", c3s) == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if8 = 3ULL;
  } else {
  bool _if5 = {0};
  if (from_db) {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if5 = eff__Fs__write_file("src/dirt.dirt", src);
  } else {
    _if5 = true;
  }
  __auto_type _sync = _if5;
  if (!eff__Process__compile_c) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rc = eff__Process__compile_c("bootstrap/dirt.c", "bin/dirt");
  uint64_t _if7 = {0};
  if ((rc == 0ULL)) {
  const char* _if6 = {0};
  if (from_db) {
    _if6 = "SEED PROMOTED FROM DB AND VERIFIED BIT-IDENTICAL";
  } else {
    _if6 = "SEED PROMOTED AND VERIFIED BIT-IDENTICAL";
  }
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _ok = eff__Io__println(_if6);
    _if7 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if7 = 4ULL;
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

static const char* fn_u__read_stdin_all_loop(uint64_t rem, DirtStrBuf* buf, bool first) {
_tco:;
  const char* _if8 = {0};
  if ((rem == 0ULL)) {
    _if8 = dirt_strbuf_finish(buf);
  } else {
  if (!eff__Io__read_line) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type line = eff__Io__read_line();
  const char* _if7 = {0};
  if (dirt_str_eq(line, "__EOF__")) {
    _if7 = dirt_strbuf_finish(buf);
  } else {
  DirtStrBuf* _if1 = {0};
  if (first) {
    _if1 = buf;
  } else {
    _if1 = dirt_strbuf_push(buf, "\n");
  }
  __auto_type b1 = _if1;
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = dirt_strbuf_push(b1, line);
  __auto_type _ta6 = false;
  rem = _ta4;
  buf = _ta5;
  first = _ta6;
  goto _tco;
    _if7 = (const char*){0};
  }
    _if8 = _if7;
  }
  return _if8;
}

static const char* fn_u__read_stdin_all() {
  return fn_u__read_stdin_all_loop(200000ULL, dirt_strbuf_new(), true);
}

static DirtMap* fn_u__parse_names_set_loop(uint64_t rem, const char* rows, uint64_t idx, DirtMap* acc) {
_tco:;
  DirtMap* _if12 = {0};
  if (((rem == 0ULL) || (idx >= dirt_str_len(rows)))) {
    _if12 = acc;
  } else {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(rows));
  uint64_t _sb2 = (uint64_t)(idx);
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), rows, "\n", idx);
  const char* _if3 = {0};
  if ((nl <= dirt_str_len(rows))) {
    _if3 = dirt_str_slice(rows, idx, nl);
  } else {
    _if3 = dirt_str_slice(rows, idx, dirt_str_len(rows));
  }
  __auto_type nm = _if3;
  uint64_t _if4 = {0};
  if ((nl < dirt_str_len(rows))) {
    _if4 = ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL)));
  } else {
    _if4 = dirt_str_len(rows);
  }
  __auto_type ni = _if4;
  DirtMap* _if5 = {0};
  if (((!dirt_str_eq(nm, "")) && (!dirt_str_eq(nm, "OK")))) {
    _if5 = dirt_map_insert(acc, nm, (uint64_t)(uintptr_t)(1ULL));
  } else {
    _if5 = acc;
  }
  __auto_type nacc = _if5;
  dirt_rc_retain(nacc);
  uint64_t _sa6 = (uint64_t)(rem);
  uint64_t _sb7 = (uint64_t)(1ULL);
  __auto_type _ta8 = ((_sa6 < _sb7) ? (uint64_t)0 : (uint64_t)(_sa6 - _sb7));
  __auto_type _ta9 = rows;
  __auto_type _ta10 = ni;
  __auto_type _ta11 = nacc;
  rem = _ta8;
  rows = _ta9;
  idx = _ta10;
  acc = _ta11;
  goto _tco;
    _if12 = (DirtMap*){0};
  }
  return _if12;
}

static DirtMap* fn_u__db_load_branch_names_map(const char* db, const char* branch) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "SELECT name FROM defs WHERE branch = ?1", branch, "", "");
  DirtMap* _if1 = {0};
  if (((dirt_str_eq(rows, "") || dirt_str_eq(rows, "OK")) || dirt_str_starts_with(rows, "ERROR"))) {
    _if1 = fn_u__empty_u64_map();
  } else {
    _if1 = fn_u__parse_names_set_loop(((uint64_t)((uint64_t)(dirt_str_len(rows)) + (uint64_t)(1ULL))), rows, 0ULL, fn_u__empty_u64_map());
  }
  return _if1;
}

static uint64_t fn_u__count_sub_loop(uint64_t rem, const char* s, const char* pat, uint64_t idx, uint64_t acc) {
_tco:;
  uint64_t _if11 = {0};
  if ((((rem == 0ULL) || dirt_str_eq(pat, "")) || (idx >= dirt_str_len(s)))) {
    _if11 = acc;
  } else {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(s));
  uint64_t _sb2 = (uint64_t)(idx);
  __auto_type hit = fn_u__find_sub_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), s, pat, idx);
  uint64_t _if10 = {0};
  if ((hit >= dirt_str_len(s))) {
    _if10 = acc;
  } else {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = s;
  __auto_type _ta7 = pat;
  __auto_type _ta8 = ((uint64_t)((uint64_t)(hit) + (uint64_t)(dirt_str_len(pat))));
  __auto_type _ta9 = ((uint64_t)((uint64_t)(acc) + (uint64_t)(1ULL)));
  rem = _ta5;
  s = _ta6;
  pat = _ta7;
  idx = _ta8;
  acc = _ta9;
  goto _tco;
    _if10 = (uint64_t){0};
  }
    _if11 = _if10;
  }
  return _if11;
}

static const char* fn_u__db_next_or_keep_ord(const char* db, const char* branch, const char* dname) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type ex = eff__Sqlite__exec(db, "SELECT ord FROM defs WHERE branch = ?1 AND name = ?2", branch, dname, "");
  const char* _if2 = {0};
  if ((((!dirt_str_eq(ex, "")) && (!dirt_str_eq(ex, "OK"))) && (dirt_str_starts_with(ex, "ERROR") == false))) {
    _if2 = ex;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type mx = eff__Sqlite__exec(db, "SELECT COALESCE(MAX(ord), 0) + 1 FROM defs WHERE branch = ?1", branch, "", "");
  const char* _if1 = {0};
  if ((((!dirt_str_eq(mx, "")) && (!dirt_str_eq(mx, "OK"))) && (dirt_str_starts_with(mx, "ERROR") == false))) {
    _if1 = mx;
  } else {
    _if1 = "1";
  }
    _if2 = _if1;
  }
  return _if2;
}

static const char* fn_u__db_tee_src_core(const char* db, const char* branch, const char* name, const char* src, const char* msg) {
  const char* _if7 = {0};
  if (dirt_str_eq(branch, "main")) {
    _if7 = "error: ProtectedBranch";
  } else {
  __auto_type ts = fn_u__lex_source(src);
  const char* _if6 = {0};
  if (dirt_str_starts_with((ts).err, "CommentsForbidden")) {
    _if6 = dirt_str_concat("error: ", (ts).err);
  } else {
  const char* _if5 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
    _if5 = dirt_str_concat("error: ", (ts).err);
  } else {
  __auto_type sr = fn_u__split_decls_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), src, ts, 0ULL, 0ULL, false, fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_u64s(), fn_u__empty_u64s(), fn_u__empty_u64_map());
  const char* _if1 = {0};
  if ((dirt_str_eq((sr).err, "") && (dirt_array_len((sr).kinds) == 1ULL))) {
    _if1 = dirt_array_get_str((sr).kinds, 0ULL);
  } else {
    _if1 = "module";
  }
  __auto_type dkind = _if1;
  __auto_type h = fn_u__content_hash(fn_u__canon_decl_norm(src));
  __auto_type ord_s = fn_u__db_next_or_keep_ord(db, branch, name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _rt = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS rationale (branch TEXT NOT NULL, def_name TEXT NOT NULL, msg TEXT NOT NULL, PRIMARY KEY (branch, def_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _b = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES (?1)", branch, "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "TX:INSERT OR REPLACE INTO defs(branch, name, kind, hash, ord, src) VALUES (?1, ?2, ?3, '', 0, ''); DELETE FROM def_deps WHERE branch = ?1 AND def_name = ?2;", branch, name, dkind);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2 = eff__Sqlite__exec(db, "UPDATE defs SET hash = ?1 WHERE branch = ?2 AND name = ?3", h, branch, name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2b = eff__Sqlite__exec(db, "UPDATE defs SET ord = CAST(?1 AS INTEGER) WHERE branch = ?2 AND name = ?3", ord_s, branch, name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r3 = eff__Sqlite__exec(db, "UPDATE defs SET src = ?1 WHERE branch = ?2 AND name = ?3", src, branch, name);
  __auto_type nset = dirt_map_insert(fn_u__db_load_branch_names_map(db, branch), name, (uint64_t)(uintptr_t)(1ULL));
  dirt_rc_retain(nset);
  __auto_type _ix = fn_u__index_def_deps_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), db, branch, name, ts, 0ULL, dirt_array_len((ts).kinds), nset, fn_u__empty_u64_map());
  __auto_type _rx = fn_u__reindex_mentions_loop(2ULL, db, branch, dirt_array_push(fn_u__empty_strs(), (uint64_t)(uintptr_t)(name)), 0ULL, nset, 0ULL);
  const char* _if2 = {0};
  if ((!dirt_str_eq(msg, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO rationale(branch, def_name, msg) VALUES (?1, ?2, ?3)", branch, name, msg);
  } else {
    _if2 = "OK";
  }
  __auto_type _rm = _if2;
  const char* _if3 = {0};
  if (dirt_str_eq(msg, "")) {
    _if3 = dirt_str_concat(dirt_str_concat(name, "@"), h);
  } else {
    _if3 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(name, "@"), h), " | "), msg);
  }
  __auto_type det = _if3;
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _s = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'tee', ?2)", branch, det, "");
  const char* _if4 = {0};
  if ((((dirt_str_starts_with(r, "ERROR") || dirt_str_starts_with(r2, "ERROR")) || dirt_str_starts_with(r2b, "ERROR")) || dirt_str_starts_with(r3, "ERROR"))) {
    _if4 = "error: DbWriteFailed";
  } else {
    _if4 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("stored: ", branch), "/"), name), " ("), h), ")");
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
  return _if7;
}

static const char* fn_u__db_patch_core(const char* db, const char* branch, const char* name, const char* old_s, const char* new_s, const char* msg, bool allow_multi) {
  const char* _if6 = {0};
  if (dirt_str_eq(branch, "main")) {
    _if6 = "error: ProtectedBranch";
  } else {
  const char* _if5 = {0};
  if (dirt_str_eq(old_s, "")) {
    _if5 = "error: PatchTargetEmpty";
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type cur = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", branch, name, "");
  const char* _if4 = {0};
  if (((dirt_str_eq(cur, "") || dirt_str_eq(cur, "OK")) || dirt_str_starts_with(cur, "ERROR"))) {
    _if4 = dirt_str_concat(dirt_str_concat("error: DefNotFound (", name), ")");
  } else {
  __auto_type cnt = fn_u__count_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(cur)) + (uint64_t)(1ULL))), cur, old_s, 0ULL, 0ULL);
  const char* _if3 = {0};
  if ((cnt == 0ULL)) {
    _if3 = dirt_str_concat(dirt_str_concat("error: PatchTargetNotFound (", name), ")");
  } else {
  const char* _if2 = {0};
  if (((cnt > 1ULL) && (allow_multi == false))) {
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("error: PatchTargetAmbiguous (", dirt_u64_to_str((uint64_t)(cnt))), " matches in "), name), " | pass --all or add context)");
  } else {
  __auto_type next_src = dirt_str_replace(cur, old_s, new_s);
  __auto_type res = fn_u__db_tee_src_core(db, branch, name, next_src, msg);
  const char* _if1 = {0};
  if (dirt_str_starts_with(res, "stored: ")) {
    _if1 = dirt_str_concat("patched: ", dirt_str_slice(res, 8ULL, dirt_str_len(res)));
  } else {
    _if1 = res;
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

static const char* fn_u__grep_lines_loop(uint64_t rem, const char* dname, DirtArray* lines, uint64_t idx, const char* pat, DirtStrBuf* buf) {
_tco:;
  const char* _if10 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(lines)))) {
    _if10 = dirt_strbuf_finish(buf);
  } else {
  __auto_type ln = dirt_array_get_str(lines, idx);
  DirtStrBuf* _if1 = {0};
  if (dirt_str_contains(ln, pat)) {
    _if1 = dirt_strbuf_push(dirt_strbuf_push(dirt_strbuf_push(dirt_strbuf_push(dirt_strbuf_push(dirt_strbuf_push(buf, dname), ":"), dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)))))), ": "), dirt_str_trim(ln)), "\n");
  } else {
    _if1 = buf;
  }
  __auto_type nb = _if1;
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = dname;
  __auto_type _ta6 = lines;
  __auto_type _ta7 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta8 = pat;
  __auto_type _ta9 = nb;
  rem = _ta4;
  dname = _ta5;
  lines = _ta6;
  idx = _ta7;
  pat = _ta8;
  buf = _ta9;
  goto _tco;
    _if10 = (const char*){0};
  }
  return _if10;
}

static const char* fn_u__db_grep_defs_loop(uint64_t rem, const char* db, const char* branch, DirtArray* names, uint64_t idx, const char* pat, DirtStrBuf* buf) {
_tco:;
  const char* _if12 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(names)))) {
    _if12 = dirt_strbuf_finish(buf);
  } else {
  __auto_type dn = dirt_array_get_str(names, idx);
  DirtStrBuf* _if2 = {0};
  if ((dirt_str_eq(dn, "") || dirt_str_eq(dn, "OK"))) {
    _if2 = buf;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", branch, dn, "");
  DirtStrBuf* _if1 = {0};
  if (((dirt_str_eq(src, "") || dirt_str_eq(src, "OK")) || dirt_str_starts_with(src, "ERROR"))) {
    _if1 = buf;
  } else {
  __auto_type ls = dirt_str_split(src, "\n");
  dirt_rc_retain(ls);
  __auto_type hits = fn_u__grep_lines_loop(((uint64_t)((uint64_t)(dirt_array_len(ls)) + (uint64_t)(1ULL))), dn, ls, 0ULL, pat, dirt_strbuf_new());
    _if1 = dirt_strbuf_push(buf, hits);
  }
    _if2 = _if1;
  }
  __auto_type nb = _if2;
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = db;
  __auto_type _ta7 = branch;
  __auto_type _ta8 = names;
  __auto_type _ta9 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta10 = pat;
  __auto_type _ta11 = nb;
  rem = _ta5;
  db = _ta6;
  branch = _ta7;
  names = _ta8;
  idx = _ta9;
  pat = _ta10;
  buf = _ta11;
  goto _tco;
    _if12 = (const char*){0};
  }
  return _if12;
}

static const char* fn_u__db_grep_core(const char* db, const char* branch, const char* pat) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "SELECT name FROM defs WHERE branch = ?1 AND instr(src, ?2) > 0 ORDER BY ord, name", branch, pat, "");
  const char* _if2 = {0};
  if (dirt_str_starts_with(rows, "ERROR")) {
    _if2 = "error: DbReadFailed";
  } else {
  const char* _if1 = {0};
  if ((dirt_str_eq(rows, "OK") || dirt_str_eq(rows, ""))) {
    _if1 = "";
  } else {
  __auto_type names = dirt_str_split(rows, "\n");
  dirt_rc_retain(names);
    _if1 = fn_u__db_grep_defs_loop(((uint64_t)((uint64_t)(dirt_array_len(names)) + (uint64_t)(1ULL))), db, branch, names, 0ULL, pat, dirt_strbuf_new());
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__db_grep(const char* db, const char* branch, const char* pat) {
  __auto_type out = fn_u__db_grep_core(db, branch, pat);
  uint64_t _if2 = {0};
  if (dirt_str_starts_with(out, "error:")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(out);
    _if2 = 3ULL;
  } else {
  uint64_t _if1 = {0};
  if (dirt_str_eq(out, "")) {
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(out);
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__db_patch(const char* db, const char* branch, const char* name, const char* old_arg, const char* new_arg, const char* msg, bool allow_multi) {
  const char* _if6 = {0};
  if (dirt_str_eq(old_arg, "-")) {
  __auto_type raw = fn_u__read_stdin_all();
  __auto_type sep = "\n===NEW\n";
  __auto_type sp = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(raw)) + (uint64_t)(1ULL))), raw, sep, 0ULL);
  const char* _if5 = {0};
  if ((sp >= dirt_str_len(raw))) {
    _if5 = "error: InvalidPatchFormat (expected <<<OLD\\n...\\n===NEW\\n...\\n>>>END)";
  } else {
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(raw, "<<<OLD\n")) {
    _if1 = 7ULL;
  } else {
    _if1 = 0ULL;
  }
  __auto_type p0 = _if1;
  __auto_type old_s = dirt_str_slice(raw, p0, sp);
  __auto_type after = ((uint64_t)((uint64_t)(sp) + (uint64_t)(dirt_str_len(sep))));
  uint64_t _sa2 = (uint64_t)(dirt_str_len(raw));
  uint64_t _sb3 = (uint64_t)(after);
  __auto_type ep = fn_u__find_sub_loop(((uint64_t)((uint64_t)(((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3))) + (uint64_t)(1ULL))), raw, "\n>>>END", after);
  uint64_t _if4 = {0};
  if ((ep < dirt_str_len(raw))) {
    _if4 = ep;
  } else {
    _if4 = dirt_str_len(raw);
  }
  __auto_type end_i = _if4;
  __auto_type new_s = dirt_str_slice(raw, after, end_i);
    _if5 = fn_u__db_patch_core(db, branch, name, old_s, new_s, msg, allow_multi);
  }
    _if6 = _if5;
  } else {
    _if6 = fn_u__db_patch_core(db, branch, name, old_arg, new_arg, msg, allow_multi);
  }
  __auto_type res = _if6;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(res);
  uint64_t _if8 = {0};
  if (dirt_str_starts_with(res, "patched:")) {
    _if8 = 0ULL;
  } else {
  uint64_t _if7 = {0};
  if (dirt_str_contains(res, "ProtectedBranch")) {
    _if7 = 7ULL;
  } else {
    _if7 = 5ULL;
  }
    _if8 = _if7;
  }
  return _if8;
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
  __auto_type dh = fn_u__content_hash(fn_u__canon_decl_norm(dsrc));
  __auto_type ord_s = fn_u__db_next_or_keep_ord(db, branch, dname);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r1 = eff__Sqlite__exec(db, "TX:INSERT OR REPLACE INTO defs(branch, name, kind, hash, ord, src) VALUES (?1, ?2, ?3, '', 0, ''); DELETE FROM def_deps WHERE branch = ?1 AND def_name = ?2;", branch, dname, dkind);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r2a = eff__Sqlite__exec(db, "TX:UPDATE defs SET hash = ?1 WHERE branch = ?2 AND name = ?3;", dh, branch, dname);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r2b = eff__Sqlite__exec(db, "TX:UPDATE defs SET ord = CAST(?1 AS INTEGER) WHERE branch = ?2 AND name = ?3;", ord_s, branch, dname);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r3 = eff__Sqlite__exec(db, "TX:UPDATE defs SET src = ?1 WHERE branch = ?2 AND name = ?3;", dsrc, branch, dname);
  __auto_type t0 = dirt_array_get_u64((sr).tstarts, idx);
  __auto_type t1 = dirt_array_get_u64((sr).tends, idx);
  __auto_type full_set = fn_u__db_load_branch_names_map(db, branch);
  dirt_rc_retain(full_set);
  uint64_t _sa1 = (uint64_t)(t1);
  uint64_t _sb2 = (uint64_t)(t0);
  __auto_type _ix = fn_u__index_def_deps_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), db, branch, dname, ts, t0, t1, full_set, fn_u__empty_u64_map());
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
  __auto_type r4c = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS rationale (branch TEXT NOT NULL, def_name TEXT NOT NULL, msg TEXT NOT NULL, PRIMARY KEY (branch, def_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r4d = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS proposals (id INTEGER PRIMARY KEY AUTOINCREMENT, src_branch TEXT NOT NULL, target_branch TEXT NOT NULL, is_refactor INTEGER NOT NULL DEFAULT 0, status TEXT NOT NULL DEFAULT 'open', msg TEXT NOT NULL DEFAULT '')", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r4e = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r5 = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES ('main')", "", "", "");
  uint64_t _if1 = {0};
  if (((((((((((dirt_str_starts_with(r1, "ERROR") || dirt_str_starts_with(r1b, "ERROR")) || dirt_str_starts_with(r1c, "ERROR")) || dirt_str_starts_with(r2, "ERROR")) || dirt_str_starts_with(r3, "ERROR")) || dirt_str_starts_with(r4, "ERROR")) || dirt_str_starts_with(r4b, "ERROR")) || dirt_str_starts_with(r4c, "ERROR")) || dirt_str_starts_with(r4d, "ERROR")) || dirt_str_starts_with(r4e, "ERROR")) || dirt_str_starts_with(r5, "ERROR"))) {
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

static uint64_t fn_u__store_rationale_loop(uint64_t rem, uint64_t idx, const char* db, const char* branch, DirtArray* names, const char* msg) {
_tco:;
  uint64_t _if9 = {0};
  if ((((rem == 0ULL) || (idx >= dirt_array_len(names))) || dirt_str_eq(msg, ""))) {
    _if9 = 0ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO rationale(branch, def_name, msg) VALUES (?1, ?2, ?3)", branch, dirt_array_get_str(names, idx), msg);
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta5 = db;
  __auto_type _ta6 = branch;
  __auto_type _ta7 = names;
  __auto_type _ta8 = msg;
  rem = _ta3;
  idx = _ta4;
  db = _ta5;
  branch = _ta6;
  names = _ta7;
  msg = _ta8;
  goto _tco;
    _if9 = (uint64_t){0};
  }
  return _if9;
}

static uint64_t fn_u__db_tee_batch(const char* db, const char* branch, const char* file_path, const char* msg) {
  uint64_t _if6 = {0};
  if (dirt_str_eq(branch, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if6 = 7ULL;
  } else {
  const char* _if1 = {0};
  if (dirt_str_eq(file_path, "-")) {
    _if1 = fn_u__read_stdin_all();
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Fs__read_file(file_path);
  }
  __auto_type src = _if1;
  __auto_type ts = fn_u__lex_source(src);
  uint64_t _if5 = {0};
  if (dirt_str_starts_with((ts).err, "CommentsForbidden")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if5 = 2ULL;
  } else {
  uint64_t _if4 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if4 = 5ULL;
  } else {
  __auto_type sr = fn_u__split_decls_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), src, ts, 0ULL, 0ULL, false, fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_u64s(), fn_u__empty_u64s(), fn_u__empty_u64_map());
  uint64_t _if3 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (sr).err));
    _if3 = 5ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _rt = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS rationale (branch TEXT NOT NULL, def_name TEXT NOT NULL, msg TEXT NOT NULL, PRIMARY KEY (branch, def_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _b = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES (?1)", branch, "", "");
  __auto_type _st = fn_u__store_split_defs_loop(((uint64_t)((uint64_t)(dirt_array_len((sr).names)) + (uint64_t)(1ULL))), 0ULL, db, branch, ts, sr);
  __auto_type _rx = fn_u__reindex_mentions_loop(((uint64_t)((uint64_t)(dirt_array_len((sr).names)) + (uint64_t)(1ULL))), db, branch, (sr).names, 0ULL, fn_u__db_load_branch_names_map(db, branch), 0ULL);
  __auto_type _rm = fn_u__store_rationale_loop(((uint64_t)((uint64_t)(dirt_array_len((sr).names)) + (uint64_t)(1ULL))), 0ULL, db, branch, (sr).names, msg);
  const char* _if2 = {0};
  if (dirt_str_eq(msg, "")) {
    _if2 = dirt_str_concat(dirt_u64_to_str((uint64_t)(dirt_array_len((sr).names))), " defs");
  } else {
    _if2 = dirt_str_concat(dirt_str_concat(dirt_u64_to_str((uint64_t)(dirt_array_len((sr).names))), " defs | "), msg);
  }
  __auto_type det = _if2;
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _sn = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'tee-batch', ?2)", branch, det, "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("stored_batch: ", branch), " ("), dirt_u64_to_str((uint64_t)(dirt_array_len((sr).names)))), " defs)"));
    _if3 = 0ULL;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
  return _if6;
}

static uint64_t fn_u__db_tee(const char* db, const char* branch, const char* name, const char* file_path, const char* msg) {
  const char* _if1 = {0};
  if (dirt_str_eq(file_path, "-")) {
    _if1 = fn_u__read_stdin_all();
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Fs__read_file(file_path);
  }
  __auto_type src = _if1;
  __auto_type res = fn_u__db_tee_src_core(db, branch, name, src, msg);
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(res);
  uint64_t _if5 = {0};
  if (dirt_str_starts_with(res, "stored:")) {
    _if5 = 0ULL;
  } else {
  uint64_t _if4 = {0};
  if (dirt_str_contains(res, "ProtectedBranch")) {
    _if4 = 7ULL;
  } else {
  uint64_t _if3 = {0};
  if (dirt_str_contains(res, "CommentsForbidden")) {
    _if3 = 2ULL;
  } else {
  uint64_t _if2 = {0};
  if (dirt_str_contains(res, "DbWriteFailed")) {
    _if2 = 3ULL;
  } else {
    _if2 = 5ULL;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
  return _if5;
}

static uint64_t fn_u__db_mv(const char* db, const char* branch, const char* old_name, const char* new_name) {
  uint64_t _if5 = {0};
  if (dirt_str_eq(branch, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if5 = 7ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type osrc = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", branch, old_name, "");
  const char* _if1 = {0};
  if ((((!dirt_str_eq(osrc, "")) && (!dirt_str_eq(osrc, "OK"))) && (dirt_str_starts_with(osrc, "ERROR") == false))) {
    _if1 = fn_u__rewrite_ident_in_src(osrc, old_name, new_name);
  } else {
    _if1 = osrc;
  }
  __auto_type nsrc = _if1;
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type callers = eff__Sqlite__exec(db, "SELECT def_name FROM def_deps WHERE branch = ?1 AND dep_name = ?2", branch, old_name, "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "UPDATE defs SET name = ?1 WHERE branch = ?2 AND name = ?3", new_name, branch, old_name);
  const char* _if2 = {0};
  if ((((!dirt_str_eq(nsrc, "")) && (!dirt_str_eq(nsrc, "OK"))) && (dirt_str_starts_with(nsrc, "ERROR") == false))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = eff__Sqlite__exec(db, "UPDATE defs SET src = ?1 WHERE branch = ?2 AND name = ?3", nsrc, branch, new_name);
  } else {
    _if2 = "OK";
  }
  __auto_type _rs = _if2;
  uint64_t _if3 = {0};
  if ((((!dirt_str_eq(callers, "")) && (!dirt_str_eq(callers, "OK"))) && (dirt_str_starts_with(callers, "ERROR") == false))) {
    _if3 = fn_u__db_mv_callers_loop(((uint64_t)((uint64_t)(dirt_str_len(callers)) + (uint64_t)(1ULL))), db, branch, callers, 0ULL, old_name, new_name);
  } else {
    _if3 = 0ULL;
  }
  __auto_type _rc = _if3;
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _d1 = eff__Sqlite__exec(db, "UPDATE def_deps SET def_name = ?1 WHERE branch = ?2 AND def_name = ?3", new_name, branch, old_name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _d2 = eff__Sqlite__exec(db, "UPDATE def_deps SET dep_name = ?1 WHERE branch = ?2 AND dep_name = ?3", new_name, branch, old_name);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _s = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'mv', ?2)", branch, dirt_str_concat(dirt_str_concat(old_name, "->"), new_name), "");
  uint64_t _if4 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if4 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("renamed: ", old_name), " -> "), new_name));
    _if4 = 0ULL;
  }
    _if5 = _if4;
  }
  return _if5;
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
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, dirt_str_concat("RO:", query), "", "", "");
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(rows, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ReadOnlySql");
    _if1 = 7ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(rows);
    _if1 = 0ULL;
  }
  return _if1;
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
  __auto_type vrc = fn_u__verify_laws_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, (cr).law_labels, db, branch);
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

static uint64_t fn_u__db_export_why(const char* db, const char* branch, const char* out_path) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type wrows = eff__Sqlite__exec(db, "SELECT def_name || ': ' || msg FROM rationale WHERE branch = ?1 ORDER BY def_name", branch, "", "");
  uint64_t _if1 = {0};
  if ((((!dirt_str_eq(wrows, "")) && (!dirt_str_eq(wrows, "OK"))) && (dirt_str_starts_with(wrows, "ERROR") == false))) {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _w = eff__Fs__write_file(dirt_str_concat(out_path, ".why"), dirt_str_concat(wrows, "\n"));
    _if1 = 0ULL;
  } else {
    _if1 = 0ULL;
  }
  return _if1;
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
  __auto_type _wy = fn_u__db_export_why(db, branch, out_path);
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
  __auto_type _wy = fn_u__db_export_why(db, "main", exp_path);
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

static uint64_t fn_u__db_config(const char* db, const char* key, const char* val) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _tm = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)", "", "", "");
  uint64_t _if2 = {0};
  if (dirt_str_eq(val, "")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT key, value FROM meta WHERE key = ?1", key, "", ""));
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO meta(key, value) VALUES (?1, ?2)", key, val, "");
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if1 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("config: ", key), " = "), val));
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__check_merge_mutants_loop(uint64_t rem, const char* db, const char* st, const char* src, TokStream ts, const char* fn_rows, uint64_t idx) {
_tco:;
  uint64_t _if35 = {0};
  if (((rem == 0ULL) || (idx >= dirt_str_len(fn_rows)))) {
    _if35 = 0ULL;
  } else {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(fn_rows));
  uint64_t _sb2 = (uint64_t)(idx);
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), fn_rows, "\n", idx);
  const char* _if3 = {0};
  if ((nl <= dirt_str_len(fn_rows))) {
    _if3 = dirt_str_slice(fn_rows, idx, nl);
  } else {
    _if3 = dirt_str_slice(fn_rows, idx, dirt_str_len(fn_rows));
  }
  __auto_type fname = _if3;
  uint64_t _if4 = {0};
  if ((nl < dirt_str_len(fn_rows))) {
    _if4 = ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL)));
  } else {
    _if4 = dirt_str_len(fn_rows);
  }
  __auto_type ni = _if4;
  uint64_t _if34 = {0};
  if ((dirt_str_eq(fname, "") || dirt_str_eq(fname, "OK"))) {
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type _ta7 = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  __auto_type _ta8 = db;
  __auto_type _ta9 = st;
  __auto_type _ta10 = src;
  __auto_type _ta11 = ts;
  __auto_type _ta12 = fn_rows;
  __auto_type _ta13 = ni;
  rem = _ta7;
  db = _ta8;
  st = _ta9;
  src = _ta10;
  ts = _ta11;
  fn_rows = _ta12;
  idx = _ta13;
  goto _tco;
    _if34 = (uint64_t){0};
  } else {
  __auto_type muts = fn_u__find_fn_mutations(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), src, ts, 0ULL, fname);
  dirt_rc_retain(muts);
  __auto_type total = dirt_array_len(muts);
  uint64_t _if33 = {0};
  if ((total == 0ULL)) {
  uint64_t _sa14 = (uint64_t)(rem);
  uint64_t _sb15 = (uint64_t)(1ULL);
  __auto_type _ta16 = ((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15));
  __auto_type _ta17 = db;
  __auto_type _ta18 = st;
  __auto_type _ta19 = src;
  __auto_type _ta20 = ts;
  __auto_type _ta21 = fn_rows;
  __auto_type _ta22 = ni;
  rem = _ta16;
  db = _ta17;
  st = _ta18;
  src = _ta19;
  ts = _ta20;
  fn_rows = _ta21;
  idx = _ta22;
  goto _tco;
    _if33 = (uint64_t){0};
  } else {
  __auto_type killed = fn_u__run_mutations_loop(((uint64_t)((uint64_t)(total) + (uint64_t)(1ULL))), 0ULL, muts, 0ULL);
  uint64_t _if32 = {0};
  if ((killed == 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("error: WeakLaw (", fname), "): killed=0/"), dirt_u64_to_str((uint64_t)(total))), " | hint: strengthen laws covering "), fname));
    _if32 = 6ULL;
  } else {
  uint64_t _sa23 = (uint64_t)(rem);
  uint64_t _sb24 = (uint64_t)(1ULL);
  __auto_type _ta25 = ((_sa23 < _sb24) ? (uint64_t)0 : (uint64_t)(_sa23 - _sb24));
  __auto_type _ta26 = db;
  __auto_type _ta27 = st;
  __auto_type _ta28 = src;
  __auto_type _ta29 = ts;
  __auto_type _ta30 = fn_rows;
  __auto_type _ta31 = ni;
  rem = _ta25;
  db = _ta26;
  st = _ta27;
  src = _ta28;
  ts = _ta29;
  fn_rows = _ta30;
  idx = _ta31;
  goto _tco;
    _if32 = (uint64_t){0};
  }
    _if33 = _if32;
  }
    _if34 = _if33;
  }
    _if35 = _if34;
  }
  return _if35;
}

static uint64_t fn_u__db_merge_gates(const char* db, const char* st) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _tm = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type ht_cnt = eff__Sqlite__exec(db, "SELECT COUNT(*) FROM defs WHERE branch = ?1 AND kind = 'host_test'", st, "", "");
  uint64_t _if1 = {0};
  if (((((!dirt_str_eq(ht_cnt, "0")) && (!dirt_str_eq(ht_cnt, ""))) && (!dirt_str_eq(ht_cnt, "OK"))) && (dirt_str_starts_with(ht_cnt, "ERROR") == false))) {
    _if1 = fn_u__db_test_cached(db, st);
  } else {
    _if1 = 0ULL;
  }
  __auto_type ht_rc = _if1;
  uint64_t _if6 = {0};
  if ((ht_rc != 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: HostTestFailed");
    _if6 = ht_rc;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type cov_pol = eff__Sqlite__exec(db, "SELECT value FROM meta WHERE key = 'coverage_policy'", "", "", "");
  const char* _if2 = {0};
  if (dirt_str_eq(cov_pol, "off")) {
    _if2 = "OK";
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = eff__Sqlite__exec(db, "WITH RECURSIVE cov(name) AS (SELECT name FROM defs WHERE branch = ?1 AND kind IN ('law', 'host_test') UNION SELECT d.dep_name FROM def_deps d JOIN cov c ON d.def_name = c.name WHERE d.branch = ?1) SELECT s.name FROM defs s LEFT JOIN defs m ON m.branch = 'main' AND m.name = s.name LEFT JOIN cov c ON c.name = s.name WHERE s.branch = ?1 AND s.kind = 'fn' AND s.name != 'main' AND substr(s.name, 1, 1) != '_' AND s.hash != COALESCE(m.hash, '') AND c.name IS NULL ORDER BY s.name", st, "", "");
  }
  __auto_type uncov = _if2;
  uint64_t _if5 = {0};
  if (((((!dirt_str_eq(cov_pol, "off")) && (!dirt_str_eq(uncov, "OK"))) && (!dirt_str_eq(uncov, ""))) && (dirt_str_starts_with(uncov, "ERROR") == false))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: UncoveredDef (", dirt_str_replace(uncov, "\n", ", ")), ") | hint: cover every changed fn with a law or host_test (or dirt config <db> coverage_policy off)"));
    _if5 = 6ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type mut_pol = eff__Sqlite__exec(db, "SELECT value FROM meta WHERE key = 'mutate_policy'", "", "", "");
  uint64_t _if4 = {0};
  if (dirt_str_eq(mut_pol, "off")) {
    _if4 = 0ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type lcov_fns = eff__Sqlite__exec(db, "WITH RECURSIVE lcov(name) AS (SELECT name FROM defs WHERE branch = ?1 AND kind = 'law' UNION SELECT d.dep_name FROM def_deps d JOIN lcov c ON d.def_name = c.name WHERE d.branch = ?1) SELECT s.name FROM defs s LEFT JOIN defs m ON m.branch = 'main' AND m.name = s.name JOIN lcov c ON c.name = s.name WHERE s.branch = ?1 AND s.kind = 'fn' AND s.hash != COALESCE(m.hash, '') ORDER BY s.name", st, "", "");
  uint64_t _if3 = {0};
  if (((dirt_str_eq(lcov_fns, "OK") || dirt_str_eq(lcov_fns, "")) || dirt_str_starts_with(lcov_fns, "ERROR"))) {
    _if3 = 0ULL;
  } else {
  __auto_type src = fn_u__db_load_branch_src(db, st);
  __auto_type ts = fn_u__lex_source(src);
    _if3 = fn_u__check_merge_mutants_loop(((uint64_t)((uint64_t)(dirt_str_len(lcov_fns)) + (uint64_t)(1ULL))), db, st, src, ts, lcov_fns, 0ULL);
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
  return _if6;
}

static uint64_t fn_u__db_merge(const char* db, const char* src_branch, bool do_push) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _tb = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS base_defs (branch TEXT NOT NULL, name TEXT NOT NULL, hash TEXT NOT NULL, PRIMARY KEY (branch, name))", "", "", "");
  __auto_type conflict_sql = "SELECT name FROM (SELECT s.name FROM defs s JOIN defs m ON m.branch = 'main' AND m.name = s.name LEFT JOIN base_defs b ON b.branch = ?1 AND b.name = s.name WHERE s.branch = ?1 AND s.hash != m.hash AND s.hash != COALESCE(b.hash, '') AND m.hash != COALESCE(b.hash, '') UNION SELECT b.name FROM base_defs b JOIN defs m ON m.branch = 'main' AND m.name = b.name LEFT JOIN defs s ON s.branch = ?1 AND s.name = b.name WHERE b.branch = ?1 AND s.name IS NULL AND m.hash != b.hash UNION SELECT b.name FROM base_defs b JOIN defs s ON s.branch = ?1 AND s.name = b.name LEFT JOIN defs m ON m.branch = 'main' AND m.name = b.name WHERE b.branch = ?1 AND m.name IS NULL AND s.hash != b.hash) ORDER BY name";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type conflicts = eff__Sqlite__exec(db, conflict_sql, src_branch, "", "");
  uint64_t _if7 = {0};
  if (dirt_str_starts_with(conflicts, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if7 = 3ULL;
  } else {
  uint64_t _if6 = {0};
  if (((!dirt_str_eq(conflicts, "OK")) && (!dirt_str_eq(conflicts, "")))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("error: MergeConflict (", conflicts), ") | hint: both main and "), src_branch), " modified the same definition"));
    _if6 = 9ULL;
  } else {
  __auto_type st = dirt_str_concat("_m_", src_branch);
  __auto_type stage_tx = "TX:DELETE FROM defs WHERE branch = ?1; DELETE FROM def_deps WHERE branch = ?1; INSERT INTO defs(branch, name, kind, hash, ord, src) SELECT ?1, name, kind, hash, ord, src FROM defs WHERE branch = 'main'; INSERT INTO def_deps(branch, def_name, dep_name) SELECT ?1, def_name, dep_name FROM def_deps WHERE branch = 'main'; DELETE FROM defs WHERE branch = ?1 AND name IN (SELECT b.name FROM base_defs b LEFT JOIN defs s ON s.branch = ?2 AND s.name = b.name WHERE b.branch = ?2 AND s.name IS NULL); DELETE FROM def_deps WHERE branch = ?1 AND def_name IN (SELECT b.name FROM base_defs b LEFT JOIN defs s ON s.branch = ?2 AND s.name = b.name WHERE b.branch = ?2 AND s.name IS NULL); INSERT OR REPLACE INTO defs(branch, name, kind, hash, ord, src) SELECT ?1, s.name, s.kind, s.hash, s.ord, s.src FROM defs s LEFT JOIN base_defs b ON b.branch = ?2 AND b.name = s.name WHERE s.branch = ?2 AND s.hash != COALESCE(b.hash, ''); DELETE FROM def_deps WHERE branch = ?1 AND def_name IN (SELECT s.name FROM defs s LEFT JOIN base_defs b ON b.branch = ?2 AND b.name = s.name WHERE s.branch = ?2 AND s.hash != COALESCE(b.hash, '')); INSERT OR REPLACE INTO def_deps(branch, def_name, dep_name) SELECT ?1, d.def_name, d.dep_name FROM def_deps d JOIN defs s ON s.branch = ?2 AND s.name = d.def_name LEFT JOIN base_defs b ON b.branch = ?2 AND b.name = s.name WHERE d.branch = ?2 AND s.hash != COALESCE(b.hash, '');";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sr = eff__Sqlite__exec(db, stage_tx, st, src_branch, "");
  uint64_t _if5 = {0};
  if (dirt_str_starts_with(sr, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbMergeFailed");
    _if5 = 3ULL;
  } else {
  __auto_type crc = fn_u__db_check(db, st);
  uint64_t _if1 = {0};
  if ((crc == 0ULL)) {
    _if1 = fn_u__db_merge_gates(db, st);
  } else {
    _if1 = crc;
  }
  __auto_type grc = _if1;
  uint64_t _if4 = {0};
  if ((grc != 0ULL)) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _cl = eff__Sqlite__exec(db, "TX:DELETE FROM defs WHERE branch = ?1; DELETE FROM def_deps WHERE branch = ?1; DELETE FROM verdicts WHERE branch = ?1;", st, "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: UnverifiedMerge");
    _if4 = grc;
  } else {
  __auto_type prom_tx = "TX:DELETE FROM defs WHERE branch = 'main'; DELETE FROM def_deps WHERE branch = 'main'; INSERT INTO defs(branch, name, kind, hash, ord, src) SELECT 'main', name, kind, hash, ord, src FROM defs WHERE branch = ?1; INSERT INTO def_deps(branch, def_name, dep_name) SELECT 'main', def_name, dep_name FROM def_deps WHERE branch = ?1; INSERT OR REPLACE INTO verdicts(branch, law_name, hash, status) SELECT 'main', law_name, hash, status FROM verdicts WHERE branch = ?1; INSERT OR REPLACE INTO rationale(branch, def_name, msg) SELECT 'main', def_name, msg FROM rationale WHERE branch = ?2; INSERT INTO snapshots(branch, action, detail) VALUES ('main', 'merge', ?2); DELETE FROM defs WHERE branch = ?1; DELETE FROM def_deps WHERE branch = ?1; DELETE FROM verdicts WHERE branch = ?1;";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _rt0 = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS rationale (branch TEXT NOT NULL, def_name TEXT NOT NULL, msg TEXT NOT NULL, PRIMARY KEY (branch, def_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type pr = eff__Sqlite__exec(db, prom_tx, st, src_branch, "");
  uint64_t _if3 = {0};
  if (dirt_str_starts_with(pr, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbMergeFailed");
    _if3 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("merged: ", src_branch), " -> main"));
  uint64_t _if2 = {0};
  if (do_push) {
    _if2 = fn_u__db_push_mirror(db, dirt_str_concat(dirt_str_concat("dirt: merge ", src_branch), " -> main"));
  } else {
    _if2 = 0ULL;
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
  return _if7;
}

static uint64_t fn_u__db_cat_why(const char* db, const char* branch, const char* def_name) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", branch, def_name, "");
  uint64_t _if3 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if3 = 3ULL;
  } else {
  bool _if1 = {0};
  if ((!dirt_str_eq(src, "OK"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Io__println(src);
  } else {
    _if1 = true;
  }
  __auto_type _p1 = _if1;
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type why = eff__Sqlite__exec(db, "SELECT msg FROM rationale WHERE branch = ?1 AND def_name = ?2", branch, def_name, "");
  bool _if2 = {0};
  if ((((!dirt_str_eq(why, "")) && (!dirt_str_eq(why, "OK"))) && (dirt_str_starts_with(why, "ERROR") == false))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = eff__Io__println(dirt_str_concat("why: ", why));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = eff__Io__println("why: (none)");
  }
  __auto_type _p2 = _if2;
    _if3 = 0ULL;
  }
  return _if3;
}

static uint64_t fn_u__db_propose(const char* db, const char* src_branch, const char* target, bool is_refactor, const char* msg) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _tp = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS proposals (id INTEGER PRIMARY KEY AUTOINCREMENT, src_branch TEXT NOT NULL, target_branch TEXT NOT NULL, is_refactor INTEGER NOT NULL DEFAULT 0, status TEXT NOT NULL DEFAULT 'open', msg TEXT NOT NULL DEFAULT '')", "", "", "");
  const char* _if1 = {0};
  if (is_refactor) {
    _if1 = "1";
  } else {
    _if1 = "0";
  }
  __auto_type rf = _if1;
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "INSERT INTO proposals(src_branch, target_branch, is_refactor, status, msg) VALUES (?1, ?2, CAST(?3 AS INTEGER), 'open', '')", src_branch, target, rf);
  uint64_t _if3 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if3 = 3ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type pid = eff__Sqlite__exec(db, "SELECT MAX(id) FROM proposals", "", "", "");
  const char* _if2 = {0};
  if ((!dirt_str_eq(msg, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = eff__Sqlite__exec(db, "UPDATE proposals SET msg = ?1 WHERE id = CAST(?2 AS INTEGER)", msg, pid, "");
  } else {
    _if2 = "OK";
  }
  __auto_type _um = _if2;
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _sn = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'propose', ?2)", src_branch, dirt_str_concat(dirt_str_concat(dirt_str_concat("p", pid), " -> "), target), "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("proposal: p", pid), " ("), src_branch), " -> "), target), ")"));
    _if3 = 0ULL;
  }
  return _if3;
}

static uint64_t fn_u__db_merge_entry(const char* db, const char* target_or_prop, bool do_push) {
  __auto_type is_prop = ((dirt_str_starts_with(target_or_prop, "p") && (dirt_str_len(target_or_prop) > 1ULL)) && fn_u__is_digit(dirt_str_byte_at(target_or_prop, 1ULL)));
  uint64_t _if5 = {0};
  if (is_prop) {
  __auto_type id_s = dirt_str_slice(target_or_prop, 1ULL, dirt_str_len(target_or_prop));
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sbr = eff__Sqlite__exec(db, "SELECT src_branch FROM proposals WHERE id = CAST(?1 AS INTEGER)", id_s, "", "");
  uint64_t _if4 = {0};
  if (((dirt_str_eq(sbr, "") || dirt_str_eq(sbr, "OK")) || dirt_str_starts_with(sbr, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: ProposalNotFound (", target_or_prop), ")"));
    _if4 = 7ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type is_ref = eff__Sqlite__exec(db, "SELECT is_refactor FROM proposals WHERE id = CAST(?1 AS INTEGER)", id_s, "", "");
  const char* _if1 = {0};
  if (dirt_str_eq(is_ref, "1")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Sqlite__exec(db, "SELECT m.name FROM defs m LEFT JOIN defs s ON s.branch = ?1 AND s.name = m.name WHERE m.branch = 'main' AND m.kind = 'law' AND COALESCE(s.hash, '') != m.hash", sbr, "", "");
  } else {
    _if1 = "OK";
  }
  __auto_type law_diff = _if1;
  uint64_t _if3 = {0};
  if (((dirt_str_eq(is_ref, "1") && (!dirt_str_eq(law_diff, "OK"))) && (!dirt_str_eq(law_diff, "")))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: RefactorLawChanged (", law_diff), ") | hint: --refactor proposals cannot modify existing laws"));
    _if3 = 9ULL;
  } else {
  __auto_type mrc = fn_u__db_merge(db, sbr, do_push);
  uint64_t _if2 = {0};
  if ((mrc == 0ULL)) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _u = eff__Sqlite__exec(db, "UPDATE proposals SET status = 'merged' WHERE id = CAST(?1 AS INTEGER)", id_s, "", "");
    _if2 = 0ULL;
  } else {
    _if2 = mrc;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  } else {
    _if5 = fn_u__db_merge(db, target_or_prop, do_push);
  }
  return _if5;
}

static uint64_t fn_u__db_diff(const char* db, const char* br1, const char* br2) {
  __auto_type sql = "SELECT a.name, CASE WHEN a.kind = 'law' OR COALESCE(b.kind, '') = 'law' THEN 'law_changed' ELSE a.kind END, a.hash, COALESCE(b.hash, 'MISSING') FROM defs a LEFT JOIN defs b ON a.name = b.name AND b.branch = ?2 WHERE a.branch = ?1 AND a.hash != COALESCE(b.hash, '') ORDER BY a.name";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  return fn_u__print_sql_rows(eff__Sqlite__exec(db, sql, br1, br2, ""));
}

static uint64_t fn_u__db_find(const char* db, const char* branch, const char* flag, const char* val) {
  uint64_t _if5 = {0};
  if (dirt_str_eq(flag, "--kind")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if5 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, hash FROM defs WHERE branch = ?1 AND kind = ?2 ORDER BY name", branch, val, ""));
  } else {
  uint64_t _if4 = {0};
  if (dirt_str_eq(flag, "--needs")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if4 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, kind FROM defs WHERE branch = ?1 AND src LIKE '%needs%' AND src LIKE ('%' || ?2 || '%') ORDER BY name", branch, val, ""));
  } else {
  uint64_t _if3 = {0};
  if (dirt_str_eq(flag, "--dup")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if3 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT hash, GROUP_CONCAT(name, ',') FROM defs WHERE branch = ?1 GROUP BY hash HAVING COUNT(*) > 1 ORDER BY hash", branch, "", ""));
  } else {
  uint64_t _if2 = {0};
  if (dirt_str_eq(flag, "--complex")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, kind, LENGTH(src) FROM defs WHERE branch = ?1 ORDER BY LENGTH(src) DESC LIMIT 20", branch, "", ""));
  } else {
  uint64_t _if1 = {0};
  if (dirt_str_eq(flag, "--unproved")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT d.name, d.hash FROM defs d LEFT JOIN verdicts v ON v.branch = d.branch AND v.law_name = d.name AND v.status = 'pass' WHERE d.branch = ?1 AND d.kind = 'law' AND v.law_name IS NULL ORDER BY d.name", branch, "", ""));
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, kind, hash FROM defs WHERE branch = ?1 ORDER BY name", branch, "", ""));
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

static uint64_t fn_u__db_eval(const char* db, const char* branch, const char* expr_str) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(db, "SELECT src || char(10) FROM defs WHERE branch = ?1 AND name != 'main' ORDER BY CASE kind WHEN 'effect' THEN 1 WHEN 'extern' THEN 2 WHEN 'enum' THEN 3 WHEN 'struct' THEN 4 WHEN 'error' THEN 5 WHEN 'layer' THEN 6 WHEN 'fn' THEN 7 WHEN 'law' THEN 8 ELSE 9 END, ord, name", branch, "", "");
  uint64_t _if8 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if8 = 3ULL;
  } else {
  const char* _if1 = {0};
  if (dirt_str_eq(src, "OK")) {
    _if1 = "";
  } else {
    _if1 = src;
  }
  __auto_type base = _if1;
  __auto_type wrap = dirt_str_concat(dirt_str_concat(dirt_str_concat(base, "\nfn main() -> String { ("), expr_str), ").to_str() }\n");
  __auto_type out_bin = dirt_str_concat("/tmp/dirt_eval_", fn_u__content_hash(wrap));
  __auto_type cr = fn_u__compile_dirt_source(wrap);
  uint64_t _if7 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  __auto_type wrap_s = dirt_str_concat(dirt_str_concat(dirt_str_concat(base, "\nfn main() -> String { "), expr_str), " }\n");
  __auto_type cr2 = fn_u__compile_dirt_source(wrap_s);
  uint64_t _if4 = {0};
  if ((!dirt_str_eq((cr2).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if4 = 5ULL;
  } else {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Process__compile_c_fast) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if3 = {0};
  if ((eff__Fs__write_file(dirt_str_concat(out_bin, ".c"), (cr2).c_code) && (eff__Process__compile_c_fast(dirt_str_concat(out_bin, ".c"), out_bin) == 0ULL))) {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_bin_out(out_bin, "", "", "", "", "");
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(res)) + (uint64_t)(1ULL))), res, "\n", 0ULL);
  const char* _if2 = {0};
  if ((nl < dirt_str_len(res))) {
    _if2 = dirt_str_slice(res, ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL))), dirt_str_len(res));
  } else {
    _if2 = "";
  }
  __auto_type body = _if2;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(body);
    _if3 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if3 = 4ULL;
  }
    _if4 = _if3;
  }
    _if7 = _if4;
  } else {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Process__compile_c_fast) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if6 = {0};
  if ((eff__Fs__write_file(dirt_str_concat(out_bin, ".c"), (cr).c_code) && (eff__Process__compile_c_fast(dirt_str_concat(out_bin, ".c"), out_bin) == 0ULL))) {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_bin_out(out_bin, "", "", "", "", "");
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(res)) + (uint64_t)(1ULL))), res, "\n", 0ULL);
  const char* _if5 = {0};
  if ((nl < dirt_str_len(res))) {
    _if5 = dirt_str_slice(res, ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL))), dirt_str_len(res));
  } else {
    _if5 = "";
  }
  __auto_type body = _if5;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(body);
    _if6 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if6 = 4ULL;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
  return _if8;
}

static const char* fn_u__bundle_emit_loop(uint64_t rem, const char* db, const char* branch, const char* names_rows, uint64_t idx, const char* acc) {
_tco:;
  const char* _if22 = {0};
  if (((rem == 0ULL) || (idx >= dirt_str_len(names_rows)))) {
    _if22 = acc;
  } else {
  uint64_t _sa1 = (uint64_t)(dirt_str_len(names_rows));
  uint64_t _sb2 = (uint64_t)(idx);
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), names_rows, "\n", idx);
  const char* _if3 = {0};
  if ((nl <= dirt_str_len(names_rows))) {
    _if3 = dirt_str_slice(names_rows, idx, nl);
  } else {
    _if3 = dirt_str_slice(names_rows, idx, dirt_str_len(names_rows));
  }
  __auto_type dname = _if3;
  uint64_t _if4 = {0};
  if ((nl < dirt_str_len(names_rows))) {
    _if4 = ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL)));
  } else {
    _if4 = dirt_str_len(names_rows);
  }
  __auto_type ni = _if4;
  const char* _if21 = {0};
  if ((dirt_str_eq(dname, "") || dirt_str_eq(dname, "OK"))) {
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type _ta7 = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  __auto_type _ta8 = db;
  __auto_type _ta9 = branch;
  __auto_type _ta10 = names_rows;
  __auto_type _ta11 = ni;
  __auto_type _ta12 = acc;
  rem = _ta7;
  db = _ta8;
  branch = _ta9;
  names_rows = _ta10;
  idx = _ta11;
  acc = _ta12;
  goto _tco;
    _if21 = (const char*){0};
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type dkind = eff__Sqlite__exec(db, "SELECT kind FROM defs WHERE branch = ?1 AND name = ?2", branch, dname, "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type dsrc = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", branch, dname, "");
  __auto_type dh = fn_u__content_hash(fn_u__canon_decl_norm(dsrc));
  __auto_type entry = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("DEF ", dname), " "), dkind), " "), dh), " "), dirt_u64_to_str((uint64_t)(dirt_str_len(dsrc)))), "\n"), dsrc), "\nEND_DEF\n");
  uint64_t _sa13 = (uint64_t)(rem);
  uint64_t _sb14 = (uint64_t)(1ULL);
  __auto_type _ta15 = ((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14));
  __auto_type _ta16 = db;
  __auto_type _ta17 = branch;
  __auto_type _ta18 = names_rows;
  __auto_type _ta19 = ni;
  __auto_type _ta20 = dirt_str_concat(acc, entry);
  rem = _ta15;
  db = _ta16;
  branch = _ta17;
  names_rows = _ta18;
  idx = _ta19;
  acc = _ta20;
  goto _tco;
    _if21 = (const char*){0};
  }
    _if22 = _if21;
  }
  return _if22;
}

static uint64_t fn_u__db_bundle(const char* db, const char* branch, const char* out_path) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type names = eff__Sqlite__exec(db, "SELECT name FROM defs WHERE branch = ?1 ORDER BY ord, name", branch, "", "");
  uint64_t _if2 = {0};
  if (dirt_str_starts_with(names, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if2 = 3ULL;
  } else {
  __auto_type body = dirt_str_concat("DIRT_BUNDLE_V1\n", fn_u__bundle_emit_loop(((uint64_t)((uint64_t)(dirt_str_len(names)) + (uint64_t)(1ULL))), db, branch, names, 0ULL, ""));
  __auto_type bh = fn_u__content_hash(body);
  __auto_type full = dirt_str_concat(dirt_str_concat(dirt_str_concat(body, "BUNDLE_BLAKE3 "), bh), "\n");
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if1 = {0};
  if (eff__Fs__write_file(out_path, full)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("bundled: ", branch), " -> "), out_path), " ("), bh), ")"));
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

static const char* fn_u__pull_parse_loop(uint64_t rem, const char* text, uint64_t pos, uint64_t end_pos, const char* acc_src) {
_tco:;
  const char* _if16 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if16 = acc_src;
  } else {
  const char* _if15 = {0};
  if ((!dirt_str_eq(dirt_str_slice(text, pos, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)))), "DEF "))) {
    _if15 = "ERR:BadBundleHeader";
  } else {
  uint64_t _sa1 = (uint64_t)(end_pos);
  uint64_t _sb2 = (uint64_t)(pos);
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), text, "\n", pos);
  const char* _if14 = {0};
  if ((nl >= end_pos)) {
    _if14 = "ERR:TruncatedBundle";
  } else {
  __auto_type hdr = dirt_str_slice(text, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), nl);
  __auto_type sp1 = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(hdr)) + (uint64_t)(1ULL))), hdr, " ", 0ULL);
  __auto_type sp2 = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(hdr)) + (uint64_t)(1ULL))), hdr, " ", ((uint64_t)((uint64_t)(sp1) + (uint64_t)(1ULL))));
  __auto_type sp3 = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(hdr)) + (uint64_t)(1ULL))), hdr, " ", ((uint64_t)((uint64_t)(sp2) + (uint64_t)(1ULL))));
  const char* _if13 = {0};
  if ((sp3 >= dirt_str_len(hdr))) {
    _if13 = "ERR:MalformedDefHeader";
  } else {
  __auto_type exp_hash = dirt_str_slice(hdr, ((uint64_t)((uint64_t)(sp2) + (uint64_t)(1ULL))), sp3);
  __auto_type blen = fn_u__str_to_u64(dirt_str_slice(hdr, ((uint64_t)((uint64_t)(sp3) + (uint64_t)(1ULL))), dirt_str_len(hdr)));
  __auto_type s_start = ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL)));
  __auto_type s_end = ((uint64_t)((uint64_t)(s_start) + (uint64_t)(blen)));
  const char* _if12 = {0};
  if ((((uint64_t)((uint64_t)(s_end) + (uint64_t)(9ULL))) > end_pos)) {
    _if12 = "ERR:TruncatedDefBody";
  } else {
  __auto_type dsrc = dirt_str_slice(text, s_start, s_end);
  __auto_type actual_h = fn_u__content_hash(fn_u__canon_decl_norm(dsrc));
  const char* _if11 = {0};
  if ((!dirt_str_eq(actual_h, exp_hash))) {
    _if11 = "ERR:HashMismatch";
  } else {
  const char* _if10 = {0};
  if ((!dirt_str_eq(dirt_str_slice(text, s_end, ((uint64_t)((uint64_t)(s_end) + (uint64_t)(9ULL)))), "\nEND_DEF\n"))) {
    _if10 = "ERR:MissingEndDef";
  } else {
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = text;
  __auto_type _ta7 = ((uint64_t)((uint64_t)(s_end) + (uint64_t)(9ULL)));
  __auto_type _ta8 = end_pos;
  __auto_type _ta9 = dirt_str_concat(dirt_str_concat(acc_src, dsrc), "\n\n");
  rem = _ta5;
  text = _ta6;
  pos = _ta7;
  end_pos = _ta8;
  acc_src = _ta9;
  goto _tco;
    _if10 = (const char*){0};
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
  return _if16;
}

static uint64_t fn_u__db_pull(const char* db, const char* branch, const char* in_path) {
  uint64_t _if8 = {0};
  if (dirt_str_eq(branch, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if8 = 7ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type raw = eff__Fs__read_file(in_path);
  __auto_type mpos = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(raw)) + (uint64_t)(1ULL))), raw, "BUNDLE_BLAKE3 ", 0ULL);
  uint64_t _if7 = {0};
  if (((dirt_str_starts_with(raw, "DIRT_BUNDLE_V1\n") == false) || (mpos >= dirt_str_len(raw)))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: BundleIntegrityError (invalid header or missing signature)");
    _if7 = 8ULL;
  } else {
  __auto_type body = dirt_str_slice(raw, 0ULL, mpos);
  __auto_type sig_start = ((uint64_t)((uint64_t)(mpos) + (uint64_t)(14ULL)));
  uint64_t _sa1 = (uint64_t)(dirt_str_len(raw));
  uint64_t _sb2 = (uint64_t)(sig_start);
  __auto_type sig_end = fn_u__find_sub_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), raw, "\n", sig_start);
  const char* _if3 = {0};
  if ((sig_end <= dirt_str_len(raw))) {
    _if3 = dirt_str_slice(raw, sig_start, sig_end);
  } else {
    _if3 = dirt_str_slice(raw, sig_start, dirt_str_len(raw));
  }
  __auto_type exp_sig = _if3;
  __auto_type act_sig = fn_u__content_hash(body);
  __auto_type has_trailing = ((sig_end < dirt_str_len(raw)) && (((uint64_t)((uint64_t)(sig_end) + (uint64_t)(1ULL))) != dirt_str_len(raw)));
  uint64_t _if6 = {0};
  if (((!dirt_str_eq(act_sig, exp_sig)) || has_trailing)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: BundleIntegrityError (manifest BLAKE3 mismatch or trailing bytes)");
    _if6 = 8ULL;
  } else {
  __auto_type combined = fn_u__pull_parse_loop(((uint64_t)((uint64_t)(dirt_str_len(body)) + (uint64_t)(1ULL))), body, 15ULL, mpos, "");
  uint64_t _if5 = {0};
  if (dirt_str_starts_with(combined, "ERR:")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: BundleIntegrityError (", combined), ")"));
    _if5 = 8ULL;
  } else {
  __auto_type tmp_f = dirt_str_concat(dirt_str_concat("/tmp/dirt_pull_", act_sig), ".dirt");
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _w = eff__Fs__write_file(tmp_f, combined);
  __auto_type rc = fn_u__db_tee_batch(db, branch, tmp_f, dirt_str_concat("pull:", in_path));
  uint64_t _if4 = {0};
  if ((rc == 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("pulled: ", in_path), " -> "), branch), " (verified "), act_sig), ")"));
    _if4 = 0ULL;
  } else {
    _if4 = rc;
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

static uint64_t fn_u__find_first_law_for_falsify(uint64_t rem, TokStream ts, uint64_t pos) {
_tco:;
  uint64_t _if7 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if7 = ((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL)));
  } else {
  uint64_t _if6 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, pos), "law")) {
    _if6 = pos;
  } else {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = ts;
  __auto_type _ta5 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  rem = _ta3;
  ts = _ta4;
  pos = _ta5;
  goto _tco;
    _if6 = (uint64_t){0};
  }
    _if7 = _if6;
  }
  return _if7;
}

static const char* fn_u__strip_laws_loop(uint64_t rem, const char* src, SplitRes sr, uint64_t idx, const char* acc) {
_tco:;
  const char* _if16 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len((sr).names)))) {
    _if16 = acc;
  } else {
  __auto_type dk = dirt_array_get_str((sr).kinds, idx);
  __auto_type dn = dirt_array_get_str((sr).names, idx);
  const char* _if15 = {0};
  if (((dirt_str_eq(dk, "law") || dirt_str_eq(dk, "proof")) || dirt_str_eq(dn, "main"))) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = src;
  __auto_type _ta5 = sr;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta7 = acc;
  rem = _ta3;
  src = _ta4;
  sr = _ta5;
  idx = _ta6;
  acc = _ta7;
  goto _tco;
    _if15 = (const char*){0};
  } else {
  uint64_t _sa8 = (uint64_t)(rem);
  uint64_t _sb9 = (uint64_t)(1ULL);
  __auto_type _ta10 = ((_sa8 < _sb9) ? (uint64_t)0 : (uint64_t)(_sa8 - _sb9));
  __auto_type _ta11 = src;
  __auto_type _ta12 = sr;
  __auto_type _ta13 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta14 = dirt_str_concat(dirt_str_concat(acc, dirt_array_get_str((sr).srcs, idx)), "\n\n");
  rem = _ta10;
  src = _ta11;
  sr = _ta12;
  idx = _ta13;
  acc = _ta14;
  goto _tco;
    _if15 = (const char*){0};
  }
    _if16 = _if15;
  }
  return _if16;
}

static uint64_t fn_u__run_falsifier_src(const char* src, const char* seed_s) {
  __auto_type ts = fn_u__lex_source(src);
  uint64_t _if14 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if14 = 5ULL;
  } else {
  __auto_type sr = fn_u__split_decls_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), src, ts, 0ULL, 0ULL, false, fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_u64s(), fn_u__empty_u64s(), fn_u__empty_u64_map());
  __auto_type lp = fn_u__find_first_law_for_falsify(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, 0ULL);
  uint64_t _if13 = {0};
  if ((lp > dirt_array_len((ts).kinds))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("falsifier: no laws to test");
    _if13 = 0ULL;
  } else {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(lp) + (uint64_t)(1ULL))));
  __auto_type pname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(lp) + (uint64_t)(3ULL))));
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(lp) + (uint64_t)(5ULL))));
  uint64_t _if1 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL)))) == 15ULL)) {
    _if1 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(3ULL)));
  } else {
    _if1 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_brace = _if1;
  uint64_t _sa2 = (uint64_t)(fn_u__skip_braced(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, p_brace, 1ULL));
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type b_end = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type b0 = dirt_array_get_u64((ts).offsets, p_brace);
  __auto_type b1 = dirt_array_get_u64((ts).offsets, b_end);
  __auto_type body_s = dirt_str_slice(src, b0, b1);
  __auto_type base_src = fn_u__strip_laws_loop(((uint64_t)((uint64_t)(dirt_array_len((sr).names)) + (uint64_t)(1ULL))), src, sr, 0ULL, "");
  const char* _if4 = {0};
  if (dirt_str_eq(seed_s, "")) {
    _if4 = "42";
  } else {
    _if4 = seed_s;
  }
  __auto_type seed = _if4;
  const char* _if6 = {0};
  if (dirt_str_eq((tr).bty, "String")) {
    _if6 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn _falsify_pred(+", pname), ": String) -> Bool { "), body_s), " }\n"), "fn _gen_str(rem: U64, +t: Tape, +acc: String) -> String { if rem == 0 { acc } else { let +ch = if t.next_bool() { \"a\" } else { \"b\" }; _gen_str(rem.sat_sub(1), t, acc.concat(ch)) } }\n"), "fn _shrink_str(rem: U64, +s: String) -> String { if rem == 0 || s.len() == 0 { s } else { let +sub = s.slice(0, s.len().sat_sub(1)); if _falsify_pred(sub) == false { _shrink_str(rem.sat_sub(1), sub) } else { s } } }\n"), "fn _run_f(rem: U64, +t: Tape) -> String { if rem == 0 { \"OK\" } else { let +slen = t.next_u8().to_u64().wrap_rem(16); let +cand = _gen_str(slen, t, \"\"); if _falsify_pred(cand) == false { \"FAIL:\".concat(_shrink_str(16, cand)) } else { _run_f(rem.sat_sub(1), t) } } }\n"), "fn main() -> String { let +t = Tape::new("), seed), "); if _falsify_pred(\"\") == false { \"FAIL:\" } else { _run_f(256, t) } }\n");
  } else {
  const char* _if5 = {0};
  if (dirt_str_eq((tr).bty, "U8")) {
    _if5 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn _falsify_pred(", pname), ": U8) -> Bool { "), body_s), " }\n"), "fn _shrink_u8(rem: U64, v: U8) -> U8 { if rem == 0 || v == 0 { v } else { let +h = v.wrap_div(2); if _falsify_pred(h) == false { _shrink_u8(rem.sat_sub(1), h) } else { let +m = v.sat_sub(1); if _falsify_pred(m) == false { _shrink_u8(rem.sat_sub(1), m) } else { v } } } }\n"), "fn _run_f(rem: U64, +t: Tape) -> String { if rem == 0 { \"OK\" } else { let +cand = t.next_u8(); if _falsify_pred(cand) == false { \"FAIL:\".concat(_shrink_u8(16, cand).to_u64().to_str()) } else { _run_f(rem.sat_sub(1), t) } } }\n"), "fn main() -> String { let +t = Tape::new("), seed), "); if _falsify_pred(0) == false { \"FAIL:0\" } else if _falsify_pred(255) == false { \"FAIL:\".concat(_shrink_u8(16, 255).to_u64().to_str()) } else { _run_f(256, t) } }\n");
  } else {
    _if5 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn _falsify_pred(", pname), ": U64) -> Bool { "), body_s), " }\n"), "fn _shrink_u64(rem: U64, v: U64) -> U64 { if rem == 0 || v == 0 { v } else { let +h = v.wrap_div(2); if _falsify_pred(h) == false { _shrink_u64(rem.sat_sub(1), h) } else { let +m = v.sat_sub(1); if _falsify_pred(m) == false { _shrink_u64(rem.sat_sub(1), m) } else { v } } } }\n"), "fn _run_f(rem: U64, +t: Tape) -> String { if rem == 0 { \"OK\" } else { let +cand = t.next_u64(); if _falsify_pred(cand) == false { \"FAIL:\".concat(_shrink_u64(64, cand).to_str()) } else { _run_f(rem.sat_sub(1), t) } } }\n"), "fn main() -> String { let +t = Tape::new("), seed), "); if _falsify_pred(0) == false { \"FAIL:0\" } else { _run_f(256, t) } }\n");
  }
    _if6 = _if5;
  }
  __auto_type harness = _if6;
  __auto_type full_src = dirt_str_concat(dirt_str_concat(base_src, "\n"), harness);
  __auto_type cr = fn_u__compile_dirt_source(full_src);
  uint64_t _if12 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FalsifierCompileError (", (cr).err), ")"));
    _if12 = 5ULL;
  } else {
  __auto_type fbin = dirt_str_concat("/tmp/dirt_falsify_", fn_u__content_hash(full_src));
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Process__compile_c_fast) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if11 = {0};
  if ((eff__Fs__write_file(dirt_str_concat(fbin, ".c"), (cr).c_code) && (eff__Process__compile_c_fast(dirt_str_concat(fbin, ".c"), fbin) == 0ULL))) {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_bin_out(fbin, "", "", "", "", "");
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(res)) + (uint64_t)(1ULL))), res, "\n", 0ULL);
  const char* _if7 = {0};
  if ((nl < dirt_str_len(res))) {
    _if7 = dirt_str_slice(res, ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL))), dirt_str_len(res));
  } else {
    _if7 = "";
  }
  __auto_type body = _if7;
  uint64_t _if10 = {0};
  if (dirt_str_starts_with(body, "FAIL:")) {
  uint64_t _sa8 = (uint64_t)(dirt_str_len(body));
  uint64_t _sb9 = (uint64_t)(1ULL);
  __auto_type ce = dirt_str_slice(body, 5ULL, ((_sa8 < _sb9) ? (uint64_t)0 : (uint64_t)(_sa8 - _sb9)));
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("error: LawFalsified (", lname), ", falsifier, seed="), seed), ", counterexample="), ce), ")"));
    _if10 = 6ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("falsifier: ok (", lname), ", seed="), seed), ", trials=256)"));
    _if10 = 0ULL;
  }
    _if11 = _if10;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if11 = 4ULL;
  }
    _if12 = _if11;
  }
    _if13 = _if12;
  }
    _if14 = _if13;
  }
  return _if14;
}

static uint64_t fn_u__db_record_or_replay(const char* db, const char* branch, const char* trace_path, bool is_record) {
  __auto_type src = fn_u__db_load_branch_src(db, branch);
  uint64_t _if7 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if7 = 3ULL;
  } else {
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if6 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if6 = 5ULL;
  } else {
  __auto_type bin = dirt_str_concat("/tmp/dirt_fl_", fn_u__content_hash(src));
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Process__compile_c_fast) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if5 = {0};
  if ((eff__Fs__write_file(dirt_str_concat(bin, ".c"), (cr).c_code) && (eff__Process__compile_c_fast(dirt_str_concat(bin, ".c"), bin) == 0ULL))) {
  bool _if1 = {0};
  if (is_record) {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Fs__write_file(trace_path, "");
  } else {
    _if1 = true;
  }
  __auto_type _cl = _if1;
  const char* _if2 = {0};
  if (is_record) {
    _if2 = "DIRT_RECORD_PATH";
  } else {
    _if2 = "DIRT_REPLAY_PATH";
  }
  __auto_type ek = _if2;
  if (!eff__Process__run_bin_env) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_bin_env(bin, ek, trace_path, "", "");
  __auto_type nl = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(res)) + (uint64_t)(1ULL))), res, "\n", 0ULL);
  __auto_type code = fn_u__str_to_u64(dirt_str_slice(res, 0ULL, nl));
  const char* _if3 = {0};
  if ((nl < dirt_str_len(res))) {
    _if3 = dirt_str_slice(res, ((uint64_t)((uint64_t)(nl) + (uint64_t)(1ULL))), dirt_str_len(res));
  } else {
    _if3 = "";
  }
  __auto_type body = _if3;
  bool _if4 = {0};
  if ((!dirt_str_eq(body, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if4 = eff__Io__println(body);
  } else {
    _if4 = true;
  }
  __auto_type _p = _if4;
    _if5 = code;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if5 = 4ULL;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
  return _if7;
}

static uint64_t fn_u__db_diff_run(const char* db, const char* br1, const char* br2, const char* trace_path) {
  __auto_type s1 = fn_u__db_load_branch_src(db, br1);
  __auto_type s2 = fn_u__db_load_branch_src(db, br2);
  uint64_t _if5 = {0};
  if ((dirt_str_starts_with(s1, "ERROR") || dirt_str_starts_with(s2, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if5 = 3ULL;
  } else {
  __auto_type c1 = fn_u__compile_dirt_source(s1);
  __auto_type c2 = fn_u__compile_dirt_source(s2);
  uint64_t _if4 = {0};
  if ((!dirt_str_eq((c1).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (c1).err));
    _if4 = 5ULL;
  } else {
  uint64_t _if3 = {0};
  if ((!dirt_str_eq((c2).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (c2).err));
    _if3 = 5ULL;
  } else {
  __auto_type b1 = dirt_str_concat("/tmp/dirt_dr1_", fn_u__content_hash(s1));
  __auto_type b2 = dirt_str_concat("/tmp/dirt_dr2_", fn_u__content_hash(s2));
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Process__compile_c_fast) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Process__compile_c_fast) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if2 = {0};
  if ((((eff__Fs__write_file(dirt_str_concat(b1, ".c"), (c1).c_code) && (eff__Process__compile_c_fast(dirt_str_concat(b1, ".c"), b1) == 0ULL)) && eff__Fs__write_file(dirt_str_concat(b2, ".c"), (c2).c_code)) && (eff__Process__compile_c_fast(dirt_str_concat(b2, ".c"), b2) == 0ULL))) {
  if (!eff__Process__run_bin_env) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r1 = eff__Process__run_bin_env(b1, "DIRT_REPLAY_PATH", trace_path, "", "");
  if (!eff__Process__run_bin_env) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2 = eff__Process__run_bin_env(b2, "DIRT_REPLAY_PATH", trace_path, "", "");
  uint64_t _if1 = {0};
  if (dirt_str_eq(r1, r2)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("diff-run: identical (", br1), " == "), br2), ")"));
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("diff-run: diverged | ", br1), "="), r1), " | "), br2), "="), r2));
    _if1 = 6ULL;
  }
    _if2 = _if1;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if2 = 4ULL;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
  return _if5;
}

static uint64_t fn_u__db_test_cached(const char* db, const char* branch) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type ht_cnt = eff__Sqlite__exec(db, "SELECT COUNT(*) FROM defs WHERE branch = ?1 AND kind = 'host_test'", branch, "", "");
  __auto_type has_ht = ((((!dirt_str_eq(ht_cnt, "0")) && (!dirt_str_eq(ht_cnt, ""))) && (!dirt_str_eq(ht_cnt, "OK"))) && (dirt_str_starts_with(ht_cnt, "ERROR") == false));
  const char* _if1 = {0};
  if (has_ht) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Sqlite__exec(db, "SELECT src || char(10) FROM defs WHERE branch = ?1 AND name != 'main' ORDER BY ord, name", branch, "", "");
  } else {
    _if1 = fn_u__db_load_branch_src(db, branch);
  }
  __auto_type src = _if1;
  uint64_t _if4 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if4 = 3ULL;
  } else {
  __auto_type th = fn_u__content_hash(dirt_str_concat("dirt-test-v1\n", src));
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type cached = eff__Sqlite__exec(db, "SELECT status FROM verdicts WHERE law_name = '$branch_test' AND hash = ?1 AND status = 'pass' LIMIT 1", th, "", "");
  uint64_t _if3 = {0};
  if (dirt_str_eq(cached, "pass")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("test_cached: ", branch), " (pass)"));
    _if3 = 0ULL;
  } else {
  __auto_type rc = fn_u__run_test_src(src);
  uint64_t _if2 = {0};
  if ((rc == 0ULL)) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _u = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO verdicts(branch, law_name, hash, status) VALUES (?1, '$branch_test', ?2, 'pass')", branch, th, "");
    _if2 = 0ULL;
  } else {
    _if2 = rc;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
  return _if4;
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
  __auto_type vrc = fn_u__verify_laws_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, (cr).law_labels, db, branch);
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
  __auto_type vrc = fn_u__verify_laws_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, (cr).law_labels, db, branch);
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

static DirtArray* fn_u__collect_mutations(uint64_t rem, const char* src, TokStream ts, uint64_t pos, uint64_t end_pos, DirtArray* acc) {
_tco:;
  DirtArray* _if80 = {0};
  if ((((rem == 0ULL) || (pos >= end_pos)) || (dirt_array_len(acc) >= 12ULL))) {
    _if80 = acc;
  } else {
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type o0 = dirt_array_get_u64((ts).offsets, pos);
  __auto_type o1 = ((uint64_t)((uint64_t)(o0) + (uint64_t)(dirt_str_len(txt))));
  DirtArray* _if79 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa1 = (uint64_t)(end_pos);
  uint64_t _sb2 = (uint64_t)(pos);
  __auto_type tb = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, 6ULL);
  DirtArray* _if13 = {0};
  if ((tb != 0ULL)) {
  uint64_t _sa3 = (uint64_t)(end_pos);
  uint64_t _sb4 = (uint64_t)(tb);
  __auto_type t_after = fn_u__skip_braced(((uint64_t)((uint64_t)(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(tb) + (uint64_t)(1ULL))), 1ULL);
  DirtArray* _if12 = {0};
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
  DirtArray* _if11 = {0};
  if ((!dirt_str_eq(s1, s2))) {
    _if11 = dirt_array_push(acc, (uint64_t)(uintptr_t)(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_slice(src, 0ULL, tb0), s2), dirt_str_slice(src, tb1, eb0)), s1), dirt_str_slice(src, eb1, dirt_str_len(src)))));
  } else {
    _if11 = acc;
  }
    _if12 = _if11;
  } else {
    _if12 = acc;
  }
    _if13 = _if12;
  } else {
    _if13 = acc;
  }
  __auto_type nacc = _if13;
  dirt_rc_retain(nacc);
  uint64_t _sa14 = (uint64_t)(rem);
  uint64_t _sb15 = (uint64_t)(1ULL);
  __auto_type _ta16 = ((_sa14 < _sb15) ? (uint64_t)0 : (uint64_t)(_sa14 - _sb15));
  __auto_type _ta17 = src;
  __auto_type _ta18 = ts;
  __auto_type _ta19 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta20 = end_pos;
  __auto_type _ta21 = nacc;
  rem = _ta16;
  src = _ta17;
  ts = _ta18;
  pos = _ta19;
  end_pos = _ta20;
  acc = _ta21;
  goto _tco;
    _if79 = (DirtArray*){0};
  } else {
  DirtArray* _if78 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa22 = (uint64_t)(end_pos);
  uint64_t _sb23 = (uint64_t)(pos);
  __auto_type mb = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa22 < _sb23) ? (uint64_t)0 : (uint64_t)(_sa22 - _sb23))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), end_pos, 6ULL);
  DirtArray* _if35 = {0};
  if ((mb != 0ULL)) {
  uint64_t _sa24 = (uint64_t)(end_pos);
  uint64_t _sb25 = (uint64_t)(mb);
  __auto_type a1 = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa24 < _sb25) ? (uint64_t)0 : (uint64_t)(_sa24 - _sb25))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(mb) + (uint64_t)(1ULL))), end_pos, 16ULL);
  DirtArray* _if34 = {0};
  if ((a1 != 0ULL)) {
  uint64_t _sa26 = (uint64_t)(end_pos);
  uint64_t _sb27 = (uint64_t)(a1);
  __auto_type e1 = fn_u__find_arm_end(((uint64_t)((uint64_t)(((_sa26 < _sb27) ? (uint64_t)0 : (uint64_t)(_sa26 - _sb27))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(a1) + (uint64_t)(1ULL))), end_pos, 0ULL);
  uint64_t _sa28 = (uint64_t)(end_pos);
  uint64_t _sb29 = (uint64_t)(e1);
  __auto_type a2 = fn_u__find_tok_kind(((uint64_t)((uint64_t)(((_sa28 < _sb29) ? (uint64_t)0 : (uint64_t)(_sa28 - _sb29))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(e1) + (uint64_t)(1ULL))), end_pos, 16ULL);
  DirtArray* _if33 = {0};
  if ((a2 != 0ULL)) {
  uint64_t _sa30 = (uint64_t)(end_pos);
  uint64_t _sb31 = (uint64_t)(a2);
  __auto_type e2 = fn_u__find_arm_end(((uint64_t)((uint64_t)(((_sa30 < _sb31) ? (uint64_t)0 : (uint64_t)(_sa30 - _sb31))) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(a2) + (uint64_t)(1ULL))), end_pos, 0ULL);
  __auto_type b10 = dirt_array_get_u64((ts).offsets, ((uint64_t)((uint64_t)(a1) + (uint64_t)(1ULL))));
  __auto_type b11 = dirt_array_get_u64((ts).offsets, e1);
  __auto_type b20 = dirt_array_get_u64((ts).offsets, ((uint64_t)((uint64_t)(a2) + (uint64_t)(1ULL))));
  __auto_type b21 = dirt_array_get_u64((ts).offsets, e2);
  __auto_type s1 = dirt_str_slice(src, b10, b11);
  __auto_type s2 = dirt_str_slice(src, b20, b21);
  DirtArray* _if32 = {0};
  if ((!dirt_str_eq(s1, s2))) {
    _if32 = dirt_array_push(acc, (uint64_t)(uintptr_t)(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_slice(src, 0ULL, b10), s2), dirt_str_slice(src, b11, b20)), s1), dirt_str_slice(src, b21, dirt_str_len(src)))));
  } else {
    _if32 = acc;
  }
    _if33 = _if32;
  } else {
    _if33 = acc;
  }
    _if34 = _if33;
  } else {
    _if34 = acc;
  }
    _if35 = _if34;
  } else {
    _if35 = acc;
  }
  __auto_type nacc = _if35;
  dirt_rc_retain(nacc);
  uint64_t _sa36 = (uint64_t)(rem);
  uint64_t _sb37 = (uint64_t)(1ULL);
  __auto_type _ta38 = ((_sa36 < _sb37) ? (uint64_t)0 : (uint64_t)(_sa36 - _sb37));
  __auto_type _ta39 = src;
  __auto_type _ta40 = ts;
  __auto_type _ta41 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta42 = end_pos;
  __auto_type _ta43 = nacc;
  rem = _ta38;
  src = _ta39;
  ts = _ta40;
  pos = _ta41;
  end_pos = _ta42;
  acc = _ta43;
  goto _tco;
    _if78 = (DirtArray*){0};
  } else {
  DirtArray* _if77 = {0};
  if (((((((k == 8ULL) || (k == 9ULL)) || (k == 18ULL)) || (k == 19ULL)) || (k == 20ULL)) || (k == 21ULL))) {
  const char* _if48 = {0};
  if ((k == 8ULL)) {
    _if48 = ">";
  } else {
  const char* _if47 = {0};
  if ((k == 9ULL)) {
    _if47 = "<";
  } else {
  const char* _if46 = {0};
  if ((k == 18ULL)) {
    _if46 = "!=";
  } else {
  const char* _if45 = {0};
  if ((k == 19ULL)) {
    _if45 = "==";
  } else {
  const char* _if44 = {0};
  if ((k == 20ULL)) {
    _if44 = ">";
  } else {
    _if44 = "<";
  }
    _if45 = _if44;
  }
    _if46 = _if45;
  }
    _if47 = _if46;
  }
    _if48 = _if47;
  }
  __auto_type rep = _if48;
  __auto_type ms = dirt_str_concat(dirt_str_concat(dirt_str_slice(src, 0ULL, o0), rep), dirt_str_slice(src, o1, dirt_str_len(src)));
  uint64_t _sa49 = (uint64_t)(rem);
  uint64_t _sb50 = (uint64_t)(1ULL);
  __auto_type _ta51 = ((_sa49 < _sb50) ? (uint64_t)0 : (uint64_t)(_sa49 - _sb50));
  __auto_type _ta52 = src;
  __auto_type _ta53 = ts;
  __auto_type _ta54 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta55 = end_pos;
  __auto_type _ta56 = dirt_array_push(acc, (uint64_t)(uintptr_t)(ms));
  rem = _ta51;
  src = _ta52;
  ts = _ta53;
  pos = _ta54;
  end_pos = _ta55;
  acc = _ta56;
  goto _tco;
    _if77 = (DirtArray*){0};
  } else {
  DirtArray* _if76 = {0};
  if ((((dirt_str_eq(txt, "wrap_add") || dirt_str_eq(txt, "wrap_sub")) || dirt_str_eq(txt, "sat_add")) || dirt_str_eq(txt, "sat_sub"))) {
  const char* _if59 = {0};
  if (dirt_str_eq(txt, "wrap_add")) {
    _if59 = "wrap_sub";
  } else {
  const char* _if58 = {0};
  if (dirt_str_eq(txt, "wrap_sub")) {
    _if58 = "wrap_add";
  } else {
  const char* _if57 = {0};
  if (dirt_str_eq(txt, "sat_add")) {
    _if57 = "sat_sub";
  } else {
    _if57 = "sat_add";
  }
    _if58 = _if57;
  }
    _if59 = _if58;
  }
  __auto_type rep = _if59;
  __auto_type ms = dirt_str_concat(dirt_str_concat(dirt_str_slice(src, 0ULL, o0), rep), dirt_str_slice(src, o1, dirt_str_len(src)));
  uint64_t _sa60 = (uint64_t)(rem);
  uint64_t _sb61 = (uint64_t)(1ULL);
  __auto_type _ta62 = ((_sa60 < _sb61) ? (uint64_t)0 : (uint64_t)(_sa60 - _sb61));
  __auto_type _ta63 = src;
  __auto_type _ta64 = ts;
  __auto_type _ta65 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta66 = end_pos;
  __auto_type _ta67 = dirt_array_push(acc, (uint64_t)(uintptr_t)(ms));
  rem = _ta62;
  src = _ta63;
  ts = _ta64;
  pos = _ta65;
  end_pos = _ta66;
  acc = _ta67;
  goto _tco;
    _if76 = (DirtArray*){0};
  } else {
  uint64_t _sa68 = (uint64_t)(rem);
  uint64_t _sb69 = (uint64_t)(1ULL);
  __auto_type _ta70 = ((_sa68 < _sb69) ? (uint64_t)0 : (uint64_t)(_sa68 - _sb69));
  __auto_type _ta71 = src;
  __auto_type _ta72 = ts;
  __auto_type _ta73 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta74 = end_pos;
  __auto_type _ta75 = acc;
  rem = _ta70;
  src = _ta71;
  ts = _ta72;
  pos = _ta73;
  end_pos = _ta74;
  acc = _ta75;
  goto _tco;
    _if76 = (DirtArray*){0};
  }
    _if77 = _if76;
  }
    _if78 = _if77;
  }
    _if79 = _if78;
  }
    _if80 = _if79;
  }
  return _if80;
}

static DirtArray* fn_u__find_fn_mutations(uint64_t rem, const char* src, TokStream ts, uint64_t pos, const char* target_fn) {
_tco:;
  DirtArray* _if13 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if13 = fn_u__empty_strs();
  } else {
  DirtArray* _if12 = {0};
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
    _if12 = fn_u__collect_mutations(((uint64_t)((uint64_t)(((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4))) + (uint64_t)(1ULL))), src, ts, b_start, b_end, fn_u__empty_strs());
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
    _if12 = (DirtArray*){0};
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
  __auto_type sh = fn_u__content_hash(dirt_str_concat("dirt-v2\n", smt));
  const char* _if1 = {0};
  if ((!dirt_str_eq(db_path, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Sqlite__exec(db_path, "SELECT status FROM verdicts WHERE law_name = ?1 AND hash = ?2 AND status = 'pass' LIMIT 1", lname, sh, "");
  } else {
    _if1 = "";
  }
  __auto_type cached = _if1;
  uint64_t _if23 = {0};
  if ((dirt_str_eq(cached, "pass") || dirt_str_starts_with(smt, "REFL:"))) {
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

static uint64_t fn_u__run_mutations_loop(uint64_t rem, uint64_t idx, DirtArray* muts, uint64_t killed) {
_tco:;
  uint64_t _if10 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(muts)))) {
    _if10 = killed;
  } else {
  __auto_type ms = dirt_array_get_str(muts, idx);
  __auto_type cr = fn_u__compile_dirt_source(ms);
  uint64_t _if3 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if3 = 1ULL;
  } else {
  uint64_t _if2 = {0};
  if ((dirt_array_len((cr).law_names) == 0ULL)) {
    _if2 = 0ULL;
  } else {
  __auto_type vrc = fn_u__verify_laws_quiet_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, "", "", "");
  uint64_t _if1 = {0};
  if ((vrc == 6ULL)) {
    _if1 = 1ULL;
  } else {
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
  __auto_type is_killed = _if3;
  uint64_t _sa4 = (uint64_t)(rem);
  uint64_t _sb5 = (uint64_t)(1ULL);
  __auto_type _ta6 = ((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5));
  __auto_type _ta7 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta8 = muts;
  __auto_type _ta9 = ((uint64_t)((uint64_t)(killed) + (uint64_t)(is_killed)));
  rem = _ta6;
  idx = _ta7;
  muts = _ta8;
  killed = _ta9;
  goto _tco;
    _if10 = (uint64_t){0};
  }
  return _if10;
}

static uint64_t fn_u__db_mutate(const char* db, const char* branch, const char* fn_name) {
  __auto_type src = fn_u__db_load_branch_src(db, branch);
  uint64_t _if4 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if4 = 3ULL;
  } else {
  __auto_type ts = fn_u__lex_source(src);
  __auto_type muts = fn_u__find_fn_mutations(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), src, ts, 0ULL, fn_name);
  dirt_rc_retain(muts);
  __auto_type total = dirt_array_len(muts);
  uint64_t _if2 = {0};
  if ((total == 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("mutation_gate: skipped (no mutatable ops in ", fn_name), ")"));
    _if2 = 0ULL;
  } else {
  __auto_type killed = fn_u__run_mutations_loop(((uint64_t)((uint64_t)(total) + (uint64_t)(1ULL))), 0ULL, muts, 0ULL);
  uint64_t _if1 = {0};
  if ((killed == total)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("mutation_gate: killed=", dirt_u64_to_str((uint64_t)(killed))), "/"), dirt_u64_to_str((uint64_t)(total))), " ("), fn_name), ", z3)"));
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("error: WeakLaw (", fn_name), "): killed="), dirt_u64_to_str((uint64_t)(killed))), "/"), dirt_u64_to_str((uint64_t)(total))), " | hint: strengthen laws covering "), fn_name));
    _if1 = 6ULL;
  }
    _if2 = _if1;
  }
  __auto_type _rv3 = _if2;
  dirt_rc_release(muts);
    _if4 = _rv3;
  }
  return _if4;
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
  const char* _if19 = {0};
  if (dirt_str_eq(tname, "dirt_ls")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if19 = eff__Sqlite__exec(db, "SELECT name, kind, hash FROM defs WHERE branch = ?1 ORDER BY name", br, "", "");
  } else {
  const char* _if18 = {0};
  if (dirt_str_eq(tname, "dirt_cat")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if18 = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", br, dname, "");
  } else {
  const char* _if17 = {0};
  if (dirt_str_eq(tname, "dirt_deps")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if17 = eff__Sqlite__exec(db, "WITH RECURSIVE r(dep) AS (SELECT dep_name FROM def_deps WHERE branch = ?1 AND def_name = ?2 UNION SELECT d.dep_name FROM def_deps d JOIN r ON d.def_name = r.dep WHERE d.branch = ?1) SELECT dep FROM r ORDER BY dep", br, dname, "");
  } else {
  const char* _if16 = {0};
  if (dirt_str_eq(tname, "dirt_callers")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if16 = eff__Sqlite__exec(db, "WITH RECURSIVE r(caller) AS (SELECT def_name FROM def_deps WHERE branch = ?1 AND dep_name = ?2 UNION SELECT d.def_name FROM def_deps d JOIN r ON d.dep_name = r.caller WHERE d.branch = ?1) SELECT caller FROM r ORDER BY caller", br, dname, "");
  } else {
  const char* _if15 = {0};
  if (dirt_str_eq(tname, "dirt_sql")) {
  __auto_type q = fn_u__extract_json_str(line, "query");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, dirt_str_concat("RO:", q), "", "", "");
  const char* _if2 = {0};
  if (dirt_str_starts_with(rows, "ERROR")) {
    _if2 = "error: ReadOnlySql";
  } else {
    _if2 = rows;
  }
    _if15 = _if2;
  } else {
  const char* _if14 = {0};
  if (dirt_str_eq(tname, "dirt_grep")) {
  __auto_type pat = fn_u__extract_json_str(line, "pattern");
    _if14 = fn_u__db_grep_core(db, br, pat);
  } else {
  const char* _if13 = {0};
  if (dirt_str_eq(tname, "dirt_branch_create")) {
  __auto_type bname = fn_u__extract_json_str(line, "branch");
  const char* _if4 = {0};
  if ((dirt_str_eq(bname, "") || dirt_str_eq(bname, "main"))) {
    _if4 = "error: InvalidBranch";
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _tb = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS base_defs (branch TEXT NOT NULL, name TEXT NOT NULL, hash TEXT NOT NULL, PRIMARY KEY (branch, name))", "", "", "");
  __auto_type tx = "TX:INSERT OR IGNORE INTO branches(name) VALUES (?1); DELETE FROM defs WHERE branch = ?1; INSERT INTO defs(branch, name, kind, hash, ord, src) SELECT ?1, name, kind, hash, ord, src FROM defs WHERE branch = 'main'; DELETE FROM def_deps WHERE branch = ?1; INSERT INTO def_deps(branch, def_name, dep_name) SELECT ?1, def_name, dep_name FROM def_deps WHERE branch = 'main'; DELETE FROM base_defs WHERE branch = ?1; INSERT INTO base_defs(branch, name, hash) SELECT ?1, name, hash FROM defs WHERE branch = 'main'; INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'branch', 'from main');";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, tx, bname, "", "");
  const char* _if3 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
    _if3 = "error: DbWriteFailed";
  } else {
    _if3 = dirt_str_concat("branch_created: ", bname);
  }
    _if4 = _if3;
  }
    _if13 = _if4;
  } else {
  const char* _if12 = {0};
  if (dirt_str_eq(tname, "dirt_tee")) {
  __auto_type src = fn_u__extract_json_str(line, "src");
  __auto_type msg = fn_u__extract_json_str(line, "msg");
    _if12 = fn_u__db_tee_src_core(db, br, dname, src, msg);
  } else {
  const char* _if11 = {0};
  if (dirt_str_eq(tname, "dirt_patch")) {
  __auto_type old_s = fn_u__extract_json_str(line, "old_str");
  __auto_type new_s = fn_u__extract_json_str(line, "new_str");
  __auto_type msg = fn_u__extract_json_str(line, "msg");
    _if11 = fn_u__db_patch_core(db, br, dname, old_s, new_s, msg, false);
  } else {
  const char* _if10 = {0};
  if (dirt_str_eq(tname, "dirt_propose")) {
  __auto_type msg = fn_u__extract_json_str(line, "msg");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _tp = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS proposals (id INTEGER PRIMARY KEY AUTOINCREMENT, src_branch TEXT NOT NULL, target_branch TEXT NOT NULL, is_refactor INTEGER NOT NULL DEFAULT 0, status TEXT NOT NULL DEFAULT 'open', msg TEXT NOT NULL DEFAULT '')", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "INSERT INTO proposals(src_branch, target_branch, is_refactor, status, msg) VALUES (?1, 'main', 0, 'open', ?2)", br, msg, "");
  const char* _if5 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
    _if5 = "error: DbWriteFailed";
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type pid = eff__Sqlite__exec(db, "SELECT MAX(id) FROM proposals WHERE src_branch = ?1", br, "", "");
    _if5 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("proposed: p", pid), " ("), br), " -> main)");
  }
    _if10 = _if5;
  } else {
  const char* _if9 = {0};
  if (dirt_str_eq(tname, "dirt_check")) {
  __auto_type src = fn_u__db_load_branch_src(db, br);
  const char* _if8 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
    _if8 = "error: DbReadFailed";
  } else {
  __auto_type cr = fn_u__compile_dirt_source(src);
  const char* _if7 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if7 = dirt_str_concat("error: ", (cr).err);
  } else {
  __auto_type vrc = fn_u__verify_laws_quiet_loop(((uint64_t)((uint64_t)(dirt_array_len((cr).law_names)) + (uint64_t)(1ULL))), 0ULL, (cr).law_names, (cr).law_smts, dirt_str_concat(db, ".mcpchk"), db, br);
  const char* _if6 = {0};
  if ((vrc == 0ULL)) {
    _if6 = "check: ok";
  } else {
    _if6 = "error: LawFalsified";
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
    _if9 = _if8;
  } else {
    _if9 = "error: UnknownTool";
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
  return _if19;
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
  __auto_type t7 = "{\"name\":\"dirt_grep\",\"description\":\"Search defs on a branch by substring\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"},\"pattern\":{\"type\":\"string\"}}}}";
  __auto_type t8 = "{\"name\":\"dirt_branch_create\",\"description\":\"Create a branch from main\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"}}}}";
  __auto_type t9 = "{\"name\":\"dirt_tee\",\"description\":\"Create or replace a def on a branch\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"},\"def_name\":{\"type\":\"string\"},\"src\":{\"type\":\"string\"},\"msg\":{\"type\":\"string\"}}}}";
  __auto_type t10 = "{\"name\":\"dirt_patch\",\"description\":\"Surgically patch a def on a branch\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"},\"def_name\":{\"type\":\"string\"},\"old_str\":{\"type\":\"string\"},\"new_str\":{\"type\":\"string\"},\"msg\":{\"type\":\"string\"}}}}";
  __auto_type t11 = "{\"name\":\"dirt_propose\",\"description\":\"Open a merge proposal for a branch\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"branch\":{\"type\":\"string\"},\"msg\":{\"type\":\"string\"}}}}";
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":{\"tools\":["), t1), ","), t2), ","), t3), ","), t4), ","), t5), ","), t6), ","), t7), ","), t8), ","), t9), ","), t10), ","), t11), "]}}");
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

static ExprRes fn_u__audit_bundle_caps_loop(uint64_t rem, TokStream ts, uint64_t pos, const char* ext_acc, const char* cap_acc, uint64_t laws, uint64_t defs) {
_tco:;
  ExprRes _if56 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  ExprRes _st1 = {0};
  _st1.pos = defs;
  _st1.stmts = ext_acc;
  _st1.expr = cap_acc;
  _st1.ty = dirt_u64_to_str((uint64_t)(laws));
  _st1.counter = 0ULL;
  _st1.err = "";
    _if56 = _st1;
  } else {
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if55 = {0};
  if ((dirt_str_eq(txt, "extern") && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))), "layer"))) {
  __auto_type ln = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  const char* _if2 = {0};
  if (dirt_str_eq(ext_acc, "")) {
    _if2 = "";
  } else {
    _if2 = ",";
  }
  __auto_type sep = _if2;
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = ts;
  __auto_type _ta7 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  __auto_type _ta8 = dirt_str_concat(dirt_str_concat(ext_acc, sep), ln);
  __auto_type _ta9 = cap_acc;
  __auto_type _ta10 = laws;
  __auto_type _ta11 = ((uint64_t)((uint64_t)(defs) + (uint64_t)(1ULL)));
  rem = _ta5;
  ts = _ta6;
  pos = _ta7;
  ext_acc = _ta8;
  cap_acc = _ta9;
  laws = _ta10;
  defs = _ta11;
  goto _tco;
    _if55 = (ExprRes){0};
  } else {
  ExprRes _if54 = {0};
  if ((dirt_str_eq(txt, "needs") && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 6ULL))) {
  __auto_type nr = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), "");
  const char* _if12 = {0};
  if ((dirt_str_eq(cap_acc, "") || dirt_str_eq((nr).expr, ""))) {
    _if12 = "";
  } else {
    _if12 = ",";
  }
  __auto_type sep = _if12;
  uint64_t _sa13 = (uint64_t)(rem);
  uint64_t _sb14 = (uint64_t)(1ULL);
  __auto_type _ta15 = ((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14));
  __auto_type _ta16 = ts;
  __auto_type _ta17 = (nr).pos;
  __auto_type _ta18 = ext_acc;
  __auto_type _ta19 = dirt_str_concat(dirt_str_concat(cap_acc, sep), (nr).expr);
  __auto_type _ta20 = laws;
  __auto_type _ta21 = defs;
  rem = _ta15;
  ts = _ta16;
  pos = _ta17;
  ext_acc = _ta18;
  cap_acc = _ta19;
  laws = _ta20;
  defs = _ta21;
  goto _tco;
    _if54 = (ExprRes){0};
  } else {
  ExprRes _if53 = {0};
  if (dirt_str_eq(txt, "law")) {
  uint64_t _sa22 = (uint64_t)(rem);
  uint64_t _sb23 = (uint64_t)(1ULL);
  __auto_type _ta24 = ((_sa22 < _sb23) ? (uint64_t)0 : (uint64_t)(_sa22 - _sb23));
  __auto_type _ta25 = ts;
  __auto_type _ta26 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta27 = ext_acc;
  __auto_type _ta28 = cap_acc;
  __auto_type _ta29 = ((uint64_t)((uint64_t)(laws) + (uint64_t)(1ULL)));
  __auto_type _ta30 = ((uint64_t)((uint64_t)(defs) + (uint64_t)(1ULL)));
  rem = _ta24;
  ts = _ta25;
  pos = _ta26;
  ext_acc = _ta27;
  cap_acc = _ta28;
  laws = _ta29;
  defs = _ta30;
  goto _tco;
    _if53 = (ExprRes){0};
  } else {
  ExprRes _if52 = {0};
  if (((((((((dirt_str_eq(txt, "fn") || dirt_str_eq(txt, "struct")) || dirt_str_eq(txt, "enum")) || dirt_str_eq(txt, "error")) || dirt_str_eq(txt, "effect")) || dirt_str_eq(txt, "layer")) || dirt_str_eq(txt, "const")) || dirt_str_eq(txt, "proof")) || dirt_str_eq(txt, "host_test"))) {
  uint64_t _sa31 = (uint64_t)(pos);
  uint64_t _sb32 = (uint64_t)(1ULL);
  __auto_type prev_ext = ((pos > 0ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((_sa31 < _sb32) ? (uint64_t)0 : (uint64_t)(_sa31 - _sb32))), "extern"));
  uint64_t _if33 = {0};
  if (prev_ext) {
    _if33 = defs;
  } else {
    _if33 = ((uint64_t)((uint64_t)(defs) + (uint64_t)(1ULL)));
  }
  __auto_type nd = _if33;
  uint64_t _sa34 = (uint64_t)(rem);
  uint64_t _sb35 = (uint64_t)(1ULL);
  __auto_type _ta36 = ((_sa34 < _sb35) ? (uint64_t)0 : (uint64_t)(_sa34 - _sb35));
  __auto_type _ta37 = ts;
  __auto_type _ta38 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta39 = ext_acc;
  __auto_type _ta40 = cap_acc;
  __auto_type _ta41 = laws;
  __auto_type _ta42 = nd;
  rem = _ta36;
  ts = _ta37;
  pos = _ta38;
  ext_acc = _ta39;
  cap_acc = _ta40;
  laws = _ta41;
  defs = _ta42;
  goto _tco;
    _if52 = (ExprRes){0};
  } else {
  uint64_t _sa43 = (uint64_t)(rem);
  uint64_t _sb44 = (uint64_t)(1ULL);
  __auto_type _ta45 = ((_sa43 < _sb44) ? (uint64_t)0 : (uint64_t)(_sa43 - _sb44));
  __auto_type _ta46 = ts;
  __auto_type _ta47 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta48 = ext_acc;
  __auto_type _ta49 = cap_acc;
  __auto_type _ta50 = laws;
  __auto_type _ta51 = defs;
  rem = _ta45;
  ts = _ta46;
  pos = _ta47;
  ext_acc = _ta48;
  cap_acc = _ta49;
  laws = _ta50;
  defs = _ta51;
  goto _tco;
    _if52 = (ExprRes){0};
  }
    _if53 = _if52;
  }
    _if54 = _if53;
  }
    _if55 = _if54;
  }
    _if56 = _if55;
  }
  return _if56;
}

static uint64_t fn_u__cmd_pkg_audit(const char* in_path) {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type raw = eff__Fs__read_file(in_path);
  __auto_type mpos = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(raw)) + (uint64_t)(1ULL))), raw, "BUNDLE_BLAKE3 ", 0ULL);
  uint64_t _if8 = {0};
  if (((dirt_str_starts_with(raw, "DIRT_BUNDLE_V1\n") == false) || (mpos >= dirt_str_len(raw)))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: BundleIntegrityError (invalid header or missing signature)");
    _if8 = 8ULL;
  } else {
  __auto_type body = dirt_str_slice(raw, 0ULL, mpos);
  __auto_type sig_start = ((uint64_t)((uint64_t)(mpos) + (uint64_t)(14ULL)));
  uint64_t _sa1 = (uint64_t)(dirt_str_len(raw));
  uint64_t _sb2 = (uint64_t)(sig_start);
  __auto_type sig_end = fn_u__find_sub_loop(((uint64_t)((uint64_t)(((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2))) + (uint64_t)(1ULL))), raw, "\n", sig_start);
  const char* _if3 = {0};
  if ((sig_end <= dirt_str_len(raw))) {
    _if3 = dirt_str_slice(raw, sig_start, sig_end);
  } else {
    _if3 = dirt_str_slice(raw, sig_start, dirt_str_len(raw));
  }
  __auto_type exp_sig = _if3;
  __auto_type act_sig = fn_u__content_hash(body);
  __auto_type has_trailing = ((sig_end < dirt_str_len(raw)) && (((uint64_t)((uint64_t)(sig_end) + (uint64_t)(1ULL))) != dirt_str_len(raw)));
  uint64_t _if7 = {0};
  if (((!dirt_str_eq(act_sig, exp_sig)) || has_trailing)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: BundleIntegrityError (manifest BLAKE3 mismatch)");
    _if7 = 8ULL;
  } else {
  __auto_type combined = fn_u__pull_parse_loop(((uint64_t)((uint64_t)(dirt_str_len(body)) + (uint64_t)(1ULL))), body, 15ULL, mpos, "");
  uint64_t _if6 = {0};
  if (dirt_str_starts_with(combined, "ERR:")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: BundleIntegrityError (", combined), ")"));
    _if6 = 8ULL;
  } else {
  __auto_type ts = fn_u__lex_source(combined);
  __auto_type ar = fn_u__audit_bundle_caps_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, 0ULL, "", "", 0ULL, 0ULL);
  const char* _if4 = {0};
  if (dirt_str_eq((ar).stmts, "")) {
    _if4 = "none";
  } else {
    _if4 = fn_u__canon_sort_csv((ar).stmts);
  }
  __auto_type exts = _if4;
  const char* _if5 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if5 = "pure";
  } else {
    _if5 = fn_u__canon_sort_csv((ar).expr);
  }
  __auto_type caps = _if5;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println(dirt_str_concat("pkg_blake3: ", act_sig));
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println(dirt_str_concat("defs: ", dirt_u64_to_str((uint64_t)((ar).pos))));
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println(dirt_str_concat("laws: ", (ar).ty));
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println(dirt_str_concat("extern_layers: ", exts));
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println(dirt_str_concat("capabilities: ", caps));
    _if6 = 0ULL;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
  return _if8;
}

static const char* fn_u__fmt_indent(uint64_t n) {
  return fn_u__repeat_char(n, "    ", "");
}

static const char* fn_u__fmt_tokens_loop(uint64_t rem, TokStream ts, uint64_t pos, uint64_t indent, bool at_line_start, uint64_t prev_k, const char* acc) {
_tco:;
  const char* _if58 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if58 = dirt_str_concat(acc, "\n");
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  const char* _if57 = {0};
  if ((k == 6ULL)) {
  const char* _if1 = {0};
  if (at_line_start) {
    _if1 = fn_u__fmt_indent(indent);
  } else {
    _if1 = " ";
  }
  __auto_type sp = _if1;
  __auto_type ni = ((uint64_t)((uint64_t)(indent) + (uint64_t)(1ULL)));
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = ts;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta7 = ni;
  __auto_type _ta8 = true;
  __auto_type _ta9 = k;
  __auto_type _ta10 = dirt_str_concat(dirt_str_concat(acc, sp), "{\n");
  rem = _ta4;
  ts = _ta5;
  pos = _ta6;
  indent = _ta7;
  at_line_start = _ta8;
  prev_k = _ta9;
  acc = _ta10;
  goto _tco;
    _if57 = (const char*){0};
  } else {
  const char* _if56 = {0};
  if ((k == 7ULL)) {
  uint64_t _sa11 = (uint64_t)(indent);
  uint64_t _sb12 = (uint64_t)(1ULL);
  __auto_type ni = ((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12));
  const char* _if13 = {0};
  if (at_line_start) {
    _if13 = fn_u__fmt_indent(ni);
  } else {
    _if13 = dirt_str_concat("\n", fn_u__fmt_indent(ni));
  }
  __auto_type pre = _if13;
  __auto_type nk = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type nt = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  const char* _if14 = {0};
  if ((((nk == 10ULL) || (nk == 13ULL)) || dirt_str_eq(nt, "else"))) {
    _if14 = "";
  } else {
    _if14 = "\n";
  }
  __auto_type post = _if14;
  __auto_type next_ls = dirt_str_eq(post, "\n");
  uint64_t _sa15 = (uint64_t)(rem);
  uint64_t _sb16 = (uint64_t)(1ULL);
  __auto_type _ta17 = ((_sa15 < _sb16) ? (uint64_t)0 : (uint64_t)(_sa15 - _sb16));
  __auto_type _ta18 = ts;
  __auto_type _ta19 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta20 = ni;
  __auto_type _ta21 = next_ls;
  __auto_type _ta22 = k;
  __auto_type _ta23 = dirt_str_concat(dirt_str_concat(dirt_str_concat(acc, pre), "}"), post);
  rem = _ta17;
  ts = _ta18;
  pos = _ta19;
  indent = _ta20;
  at_line_start = _ta21;
  prev_k = _ta22;
  acc = _ta23;
  goto _tco;
    _if56 = (const char*){0};
  } else {
  const char* _if55 = {0};
  if ((k == 13ULL)) {
  uint64_t _sa24 = (uint64_t)(rem);
  uint64_t _sb25 = (uint64_t)(1ULL);
  __auto_type _ta26 = ((_sa24 < _sb25) ? (uint64_t)0 : (uint64_t)(_sa24 - _sb25));
  __auto_type _ta27 = ts;
  __auto_type _ta28 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta29 = indent;
  __auto_type _ta30 = true;
  __auto_type _ta31 = k;
  __auto_type _ta32 = dirt_str_concat(acc, ";\n");
  rem = _ta26;
  ts = _ta27;
  pos = _ta28;
  indent = _ta29;
  at_line_start = _ta30;
  prev_k = _ta31;
  acc = _ta32;
  goto _tco;
    _if55 = (const char*){0};
  } else {
  const char* _if54 = {0};
  if ((k == 10ULL)) {
  __auto_type nk = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  const char* _if33 = {0};
  if ((((indent > 0ULL) && (((nk == 1ULL) || (nk == 7ULL)))) && (prev_k == 7ULL))) {
    _if33 = ",\n";
  } else {
    _if33 = ", ";
  }
  __auto_type nl = _if33;
  uint64_t _sa34 = (uint64_t)(rem);
  uint64_t _sb35 = (uint64_t)(1ULL);
  __auto_type _ta36 = ((_sa34 < _sb35) ? (uint64_t)0 : (uint64_t)(_sa34 - _sb35));
  __auto_type _ta37 = ts;
  __auto_type _ta38 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta39 = indent;
  __auto_type _ta40 = dirt_str_eq(nl, ",\n");
  __auto_type _ta41 = k;
  __auto_type _ta42 = dirt_str_concat(acc, nl);
  rem = _ta36;
  ts = _ta37;
  pos = _ta38;
  indent = _ta39;
  at_line_start = _ta40;
  prev_k = _ta41;
  acc = _ta42;
  goto _tco;
    _if54 = (const char*){0};
  } else {
  __auto_type no_sp = (((((((((((at_line_start || (k == 5ULL)) || (k == 14ULL)) || (k == 12ULL)) || (k == 11ULL)) || (k == 28ULL)) || (prev_k == 4ULL)) || (prev_k == 14ULL)) || (prev_k == 12ULL)) || (prev_k == 26ULL)) || (prev_k == 29ULL)) || (((k == 4ULL) && (prev_k == 1ULL))));
  const char* _if44 = {0};
  if (at_line_start) {
    _if44 = fn_u__fmt_indent(indent);
  } else {
  const char* _if43 = {0};
  if (no_sp) {
    _if43 = "";
  } else {
    _if43 = " ";
  }
    _if44 = _if43;
  }
  __auto_type pre = _if44;
  uint64_t _sa45 = (uint64_t)(rem);
  uint64_t _sb46 = (uint64_t)(1ULL);
  __auto_type _ta47 = ((_sa45 < _sb46) ? (uint64_t)0 : (uint64_t)(_sa45 - _sb46));
  __auto_type _ta48 = ts;
  __auto_type _ta49 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta50 = indent;
  __auto_type _ta51 = false;
  __auto_type _ta52 = k;
  __auto_type _ta53 = dirt_str_concat(dirt_str_concat(acc, pre), txt);
  rem = _ta47;
  ts = _ta48;
  pos = _ta49;
  indent = _ta50;
  at_line_start = _ta51;
  prev_k = _ta52;
  acc = _ta53;
  goto _tco;
    _if54 = (const char*){0};
  }
    _if55 = _if54;
  }
    _if56 = _if55;
  }
    _if57 = _if56;
  }
    _if58 = _if57;
  }
  return _if58;
}

static uint64_t fn_u__cmd_fmt(const char* path, bool check_only) {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(path);
  uint64_t _if6 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FileNotFound (", path), ")"));
    _if6 = 1ULL;
  } else {
  __auto_type ts = fn_u__lex_source(src);
  uint64_t _if5 = {0};
  if (dirt_str_starts_with((ts).err, "CommentsForbidden")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if5 = 2ULL;
  } else {
  uint64_t _if4 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if4 = 5ULL;
  } else {
  __auto_type formatted = fn_u__fmt_tokens_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, 0ULL, 0ULL, true, 0ULL, "");
  uint64_t _if3 = {0};
  if (check_only) {
  uint64_t _if1 = {0};
  if (dirt_str_eq(formatted, src)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _ok = eff__Io__println("fmt: clean");
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: NeedsFormat (", path), ")"));
    _if1 = 1ULL;
  }
    _if3 = _if1;
  } else {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if2 = {0};
  if (eff__Fs__write_file(path, formatted)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _ok = eff__Io__println(dirt_str_concat("formatted: ", path));
    _if2 = 0ULL;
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
    _if6 = _if5;
  }
  return _if6;
}

static uint64_t fn_u__lsp_handle_msg(const char* db, const char* line) {
  __auto_type id = fn_u__extract_json_id(line);
  __auto_type method = fn_u__extract_json_str(line, "method");
  uint64_t _if8 = {0};
  if (dirt_str_eq(method, "exit")) {
    _if8 = 1ULL;
  } else {
  uint64_t _if7 = {0};
  if (dirt_str_eq(id, "")) {
    _if7 = 0ULL;
  } else {
  const char* _if6 = {0};
  if (dirt_str_eq(method, "initialize")) {
    _if6 = dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":{\"capabilities\":{\"hoverProvider\":true,\"definitionProvider\":true,\"documentSymbolProvider\":true},\"serverInfo\":{\"name\":\"dirt-lsp\",\"version\":\"1.0.0\"}}}");
  } else {
  const char* _if5 = {0};
  if (dirt_str_eq(method, "shutdown")) {
    _if5 = dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":null}");
  } else {
  const char* _if4 = {0};
  if (dirt_str_eq(method, "textDocument/documentSymbol")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "RO:SELECT name FROM defs WHERE branch = 'main' ORDER BY name", "", "", "");
    _if4 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":[{\"name\":\""), dirt_str_json_escape(rows)), "\",\"kind\":12}]}");
  } else {
  const char* _if3 = {0};
  if (dirt_str_eq(method, "textDocument/hover")) {
  __auto_type sym = fn_u__extract_json_str(line, "symbol");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(db, "RO:SELECT src FROM defs WHERE branch = 'main' AND name = ?1", sym, "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type st = eff__Sqlite__exec(db, "RO:SELECT status FROM verdicts WHERE branch = 'main' AND law_name = ?1", sym, "", "");
  const char* _if1 = {0};
  if ((((!dirt_str_eq(st, "")) && (!dirt_str_eq(st, "OK"))) && (dirt_str_starts_with(st, "ERROR") == false))) {
    _if1 = dirt_str_concat(dirt_str_concat(src, " | verdict: "), st);
  } else {
    _if1 = src;
  }
  __auto_type info = _if1;
    _if3 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":{\"contents\":{\"kind\":\"plaintext\",\"value\":\""), dirt_str_json_escape(info)), "\"}}}");
  } else {
  const char* _if2 = {0};
  if (dirt_str_eq(method, "textDocument/definition")) {
  __auto_type sym = fn_u__extract_json_str(line, "symbol");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type ord = eff__Sqlite__exec(db, "RO:SELECT ord FROM defs WHERE branch = 'main' AND name = ?1", sym, "", "");
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"result\":{\"uri\":\"dirt://main/"), dirt_str_json_escape(sym)), "\",\"ord\":\""), dirt_str_json_escape(ord)), "\"}}");
  } else {
    _if2 = dirt_str_concat(dirt_str_concat("{\"jsonrpc\":\"2.0\",\"id\":", id), ",\"error\":{\"code\":-32601,\"message\":\"method not found\"}}");
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
    _if6 = _if5;
  }
  __auto_type resp = _if6;
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(resp);
    _if7 = 0ULL;
  }
    _if8 = _if7;
  }
  return _if8;
}

static uint64_t fn_u__lsp_loop(uint64_t rem, const char* db) {
_tco:;
  uint64_t _if12 = {0};
  if ((rem == 0ULL)) {
    _if12 = 0ULL;
  } else {
  if (!eff__Io__read_line) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type line = eff__Io__read_line();
  uint64_t _if11 = {0};
  if (dirt_str_eq(line, "__EOF__")) {
    _if11 = 0ULL;
  } else {
  uint64_t _if10 = {0};
  if ((dirt_str_starts_with(line, "Content-Length:") || dirt_str_eq(line, ""))) {
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = db;
  rem = _ta3;
  db = _ta4;
  goto _tco;
    _if10 = (uint64_t){0};
  } else {
  __auto_type rc = fn_u__lsp_handle_msg(db, line);
  uint64_t _if9 = {0};
  if ((rc != 0ULL)) {
    _if9 = 0ULL;
  } else {
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type _ta7 = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  __auto_type _ta8 = db;
  rem = _ta7;
  db = _ta8;
  goto _tco;
    _if9 = (uint64_t){0};
  }
    _if10 = _if9;
  }
    _if11 = _if10;
  }
    _if12 = _if11;
  }
  return _if12;
}

static const char* fn_u__guide_example_syntax() {
  return "const LIMIT: U64 = 10;\nerror BadInput : InvalidInput { code: U64 }\nfn double_ok(x: U64) -> Result<U64, BadInput> {\n    if x > LIMIT { Result::Err(BadInput { code: 1 }) } else { Result::Ok(x.wrap_mul(2)) }\n}\nfn main() -> U64 {\n    let +sum = for acc = 0; i in 1..5 { acc.wrap_add(i) };\n    match double_ok(sum) {\n        Result::Ok(v) => v,\n        Result::Err(_) => 1,\n    }\n}\n";
}

static const char* fn_u__guide_example_laws() {
  return "fn inc_sat(x: U8) -> U8 { x.sat_add(1) }\nlaw inc_sat_monotone(x: U8) -> { inc_sat(x) >= x }\nfn main() -> U64 { inc_sat(41).to_u64() }\n";
}

static const char* fn_u__guide_example_effects() {
  return "effect Clock { fn now() -> U64; }\nlayer FixedClock : Clock { fn now() -> U64 { 42 } }\nfn read_ts() -> U64 needs { Clock } { Clock.now() }\nlaw fixed_ts_is_42(x: U64) -> { provide { FixedClock } { read_ts() } == 42 }\nfn main() -> U64 { provide { FixedClock } { read_ts() } }\n";
}

static uint64_t fn_u__verify_one_guide_example(const char* label, const char* src, const char* expect_code) {
  __auto_type bin = dirt_str_concat("/tmp/dirt_gex_", fn_u__content_hash(src));
  __auto_type crc = fn_u__compile_file(src, bin);
  uint64_t _if2 = {0};
  if ((crc != 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("guide_verify_fail: ", label), " (compile/z3 failed)"));
    _if2 = 1ULL;
  } else {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type res = eff__Process__run_bin_out(bin, "", "", "", "", "");
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(res, expect_code)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _ok = eff__Io__println(dirt_str_concat("guide_verify_pass: ", label));
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat("guide_verify_fail: ", label), " => "), res));
    _if1 = 1ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static uint64_t fn_u__print_guide_topic(const char* topic) {
  uint64_t _if9 = {0};
  if (dirt_str_eq(topic, "--verify")) {
  __auto_type e1 = fn_u__verify_one_guide_example("syntax", fn_u__guide_example_syntax(), "20\n");
  __auto_type e2 = fn_u__verify_one_guide_example("laws", fn_u__guide_example_laws(), "42\n");
  __auto_type e3 = fn_u__verify_one_guide_example("effects", fn_u__guide_example_effects(), "42\n");
  uint64_t _if1 = {0};
  if ((((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(e1) + (uint64_t)(e2)))) + (uint64_t)(e3))) == 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("guide_verify: 3/3 examples compiled, Z3-proved, and executed ok");
    _if1 = 0ULL;
  } else {
    _if1 = 1ULL;
  }
    _if9 = _if1;
  } else {
  uint64_t _if8 = {0};
  if (dirt_str_eq(topic, "syntax")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("guide/syntax (zero comments: // and /* */ are CommentsForbidden; rationale lives in --msg / cat --why)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("casing: PascalCase (struct/enum/error/effect/layer) | snake_case (fn/law/proof/host_test/var/field) | SCREAMING_SNAKE (const) | _ignored");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("bindings: let x = expr; (affine: use <=1 across control-flow branches) | let +x = expr; (reusable) | let @secret x = ...");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("control: if c { a } else { b } (desugars to Match) | match v { Pat => expr, _ => expr } | for acc = init; i in a..b { ... } | for acc = init; x in arr { ... } | while c { ... } (needs { Diverge })");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println("errors: error E : Root { ... } | Result::Ok(v) | Result::Err(e) | expr? (auto-trace + LIFO provide unwind) | res.ctx(msg) | err.trace()");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _6 = eff__Io__println("attrs: @export (C/WASM ABI) | @budget(N) (max AST tokens) | @secret (redacted in traces) | ?hole (compile-time goal)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _7 = eff__Io__println(dirt_str_concat("example (verified by dirt guide --verify):\n", fn_u__guide_example_syntax()));
    _if8 = 0ULL;
  } else {
  uint64_t _if7 = {0};
  if (dirt_str_eq(topic, "types")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("guide/types (strict integer widths; no implicit narrowing or signed/unsigned mixing)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("copy: Bool | Unit | U8 | U32 | U64 | I64 | Nat (unbounded, bare + allowed) | F64 (use .eq_bits in laws)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("literals: positive int -> IntLit (coerces to any int width, defaults U64 on let) | negative -> I64 | float -> F64");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("heap/affine: String (UTF-8) | Bytes | Array<T> | Map<K, V> | StrBuf | Tape | Box<T>");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println("algebraic: Option<T> (Some/None) | Result<T, E> (Ok/Err; String forbidden as E) | struct Name<A, B> | enum Name { V, V2 { f: T } }");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _6 = eff__Io__println("error roots: NotFound | AlreadyExists | InvalidInput | PermissionDenied | Unauthenticated | Conflict | Exhausted | Timeout | Unavailable | IoFailed | Corrupted | Root");
    _if7 = 0ULL;
  } else {
  uint64_t _if6 = {0};
  if (dirt_str_eq(topic, "methods")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("guide/methods");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("ints: wrap_add|wrap_sub|wrap_mul|wrap_div|wrap_rem | sat_add|sat_sub | checked_add|checked_sub|checked_mul|checked_div|checked_rem (-> Option<T>)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("ints/bits: bit_xor|bit_and|bit_or|shl|shr | to_u8|to_u32|to_u64|to_i64|to_nat|to_str");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("F64: add|sub|mul|div|eq_bits|to_str");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println("String: len|byte_at|concat|slice|trim|replace|split|parse_u64|contains|starts_with|is_valid_utf8|blake3|json_escape");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _6 = eff__Io__println("Array<T>: Array::new() | push|set|len|get_u64|get_str|get_opt_u64 (-> Option<U64>)|get_opt_str (-> Option<String>)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _7 = eff__Io__println("Map<K,V>: Map::new() | insert|contains|len|get_u64|get_str|get_opt_u64|get_opt_str");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _8 = eff__Io__println("other: StrBuf | Tape | Box | Arena::mark/reset | Json::get_str/get_u64/kv_str/kv_u64/obj | Bytes::from_str/from_utf8 | MemStats");
    _if6 = 0ULL;
  } else {
  uint64_t _if5 = {0};
  if (dirt_str_eq(topic, "laws")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("guide/laws (quantified propositions; closed laws rejected with ClosedLaw)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("syntax: law name(x: T, ...) -> { bool_expr } | proof name(x: T, ...) -> { {==} } | host_test name() { 0_for_pass }");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("prover: Z3 deterministic rlimit=500000 (manual proof: rlimit=2000000 or definitional {==}); sat emits concrete (get-model) counterexample");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("labels: proved(z3) (pure) | proved_under(<Layer>) (layer-dependent) | proved(manual+z3) | proved(refl)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println("falsifier: dirt falsify <file|db br> [--replay <seed>] (Tape PRNG + ShortLex shrinking for String/U8/U64 laws)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _6 = eff__Io__println("merge gates: 100% laws + 100% host_tests + changed-fn coverage (UncoveredDef) + anti-vacuity mutation gate (WeakLaw)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _7 = eff__Io__println(dirt_str_concat("example (verified by dirt guide --verify):\n", fn_u__guide_example_laws()));
    _if5 = 0ULL;
  } else {
  uint64_t _if4 = {0};
  if (dirt_str_eq(topic, "effects")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("guide/effects (static capabilities: pure code cannot perform I/O or diverge)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("syntax: effect E { fn op(a: T) -> R; } | layer PureE : E { ... } | extern layer RealE : E { ... } | fn f() -> R needs { E } | provide { PureE } { ... }");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("Diverge: required for while loops and non-decreasing recursion; forbidden in pure fns, laws, and proofs");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("host extern layers: RealFs (read_file, write_file) | RealIo (println, read_line) | RealArgs (arg_count, arg) | RealClock (now) | RealEnv (get)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println("host stdlib: RealCrypto (blake3, sha256, hmac_sha256, random_u64) | RealHttp (get, get_tls, serve_once, listen, accept, req_method, req_path, req_body, respond, close) | RealTasks (chan_new/send/recv, spawn_exec)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5b = eff__Io__println("std prelude: std layers need no declarations; provide { RealHttp } auto-declares effect Http + the layer (declare your own effect to narrow it to a subset)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5c = eff__Io__println("least privilege: RealFsRead (FsRead.read_file) | RealFsWrite (FsWrite.write_file) | RealHttpClient (HttpClient.get, get_tls) | ScopedFs (Fs, relative paths under $DIRT_FS_ROOT only; absolute and .. are CapabilityDenied)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5d = eff__Io__println("hermetic test layers (no disk/network): MemFs (Fs) | MemKv (Kv.get, put) | MemHttp (HttpClient) | MemTestCtl (TestCtl.stub_http, fail_next(n) makes the next n Mem* ops fail)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5e = eff__Io__println("ffi: @ffi(\"libm.so.6\") extern layer LibM : Math { fn cos(x: F64) -> F64; } binds C symbols by name via dlopen/dlsym; missing lib/symbol exits with FfiLibNotFound/FfiSymbolNotFound");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _6 = eff__Io__println("host db/proc: RealSqlite (exec) | RealPg (exec via libpq.so.5) | RealProcess (compile_c, compile_c_fast, compile_wasm, run_z3, run_bin_out, run_bin_env, run_bin_stdin, git_mirror)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _7 = eff__Io__println(dirt_str_concat("example (verified by dirt guide --verify):\n", fn_u__guide_example_effects()));
    _if4 = 0ULL;
  } else {
  uint64_t _if3 = {0};
  if (dirt_str_eq(topic, "errors")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("guide/errors (diagnostic code -> fix)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("CommentsForbidden -> remove // or /* */; store rationale via --msg");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("TypeMismatch | ArityMismatch -> match exact int width (.to_u8/.to_u32/.to_u64/.to_i64) or use wrap_*/sat_*/checked_* instead of bare +");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("AffineMoveError -> mark non-copy binding reusable with let +x or +param");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4b = eff__Io__println("UnknownLayer | UnknownExternOp -> fix the layer name, declare the layer, or bind custom C symbols with @ffi");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println("NonTerminatingRecursion | MutualRecursionForbidden -> guard p0 with p0 == 0 / p0 > 0 and shrink via p0.sat_sub(1), ADT subterm, or needs { Diverge }");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _6 = eff__Io__println("MissingCapability -> add needs { Eff } or wrap call in provide { Layer } { ... }");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _7 = eff__Io__println("NonExhaustiveMatch | DroppedResult | StringErrorForbidden | UnknownErrorRoot | NamingViolation | BudgetExceeded | FloatEqInLaw");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _8 = eff__Io__println("ClosedLaw | LawFalsified | ProofUnverified | CircularProof | HoleGoal | HoleInLaw");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _9 = eff__Io__println("ProtectedBranch | ReadOnlySql | MergeConflict | UncoveredDef | WeakLaw | HostTestFailed | RefactorLawChanged | BundleIntegrityError");
    _if3 = 0ULL;
  } else {
  uint64_t _if2 = {0};
  if (dirt_str_eq(topic, "cli")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("guide/cli");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("vcs: init <db|postgres://> | config <db> <key> [val] | branch list|create | ls | cat [--why] | log | propose [--refactor] | merge <br|pN> [--no-push] | diff");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("edit: tee|tee-batch|import [--msg <why>] | mv <old> <new> | rm | fmt <file> [--check]");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("verify: check | mutate <fn> | falsify [--replay <seed>] | test <file|db br> | record|replay|diff-run <trace>");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println("query: find [--kind|--needs|--dup|--complex|--unproved] | tree <def> [--reverse] | deps|callers | eval | sql <SELECT...>");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _6 = eff__Io__println("ship: dump [--ast|--norm|--c] | bundle|pull | pkg audit|install | build|build-wasm | export | mirror | push | promote | mcp | lsp");
    _if2 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _1 = eff__Io__println("dirt: self-hosted verified DB-native language (zero comments, Z3 laws, BLAKE3 De Bruijn AST, static capabilities)");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _2 = eff__Io__println("topics: dirt guide [syntax | types | methods | laws | effects | errors | cli | --verify]");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _3 = eff__Io__println("vcs: init <db|postgres://> | config | branch list|create | ls | cat [--why] | log | propose [--refactor] | merge <br|pN> | diff");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _4 = eff__Io__println("edit: tee|tee-batch|import [--msg <why>] | mv <old> <new> | rm | fmt <file> [--check]");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _5 = eff__Io__println("verify: check | mutate <fn> | falsify [--replay <seed>] | test <file|db br> | record|replay|diff-run <trace>");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _6 = eff__Io__println("query: find [--kind|--needs|--dup|--complex|--unproved] | tree <def> [--reverse] | deps|callers | eval | sql <SELECT...>");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _7 = eff__Io__println("ship: dump [--ast|--norm|--c] | bundle|pull | pkg audit|install | build|build-wasm | export | mirror | push | promote | mcp | lsp");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _8 = eff__Io__println("rules: no // or /* comments | +x for reusable non-copy | explicit wrap_*/sat_*/checked_* | sat_sub(k>=1) with nonzero guard | @budget(N) | main protected");
    _if2 = 0ULL;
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
  return _if9;
}

static uint64_t fn_u__run_compiler() {
  if (!eff__Args__arg_count) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type argc = eff__Args__arg_count();
  uint64_t _if154 = {0};
  if ((argc < 2ULL)) {
    _if154 = fn_u__print_guide_topic("");
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type cmd = eff__Args__arg(1ULL);
  uint64_t _if153 = {0};
  if ((((dirt_str_eq(cmd, "guide") || dirt_str_eq(cmd, "--help")) || dirt_str_eq(cmd, "-h")) || dirt_str_eq(cmd, "help"))) {
  const char* _if1 = {0};
  if ((argc >= 3ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Args__arg(2ULL);
  } else {
    _if1 = "";
  }
  __auto_type topic = _if1;
    _if153 = fn_u__print_guide_topic(topic);
  } else {
  uint64_t _if152 = {0};
  if (dirt_str_eq(cmd, "init")) {
  uint64_t _if2 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt init <db>");
    _if2 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if2 = fn_u__db_init(eff__Args__arg(2ULL));
  }
    _if152 = _if2;
  } else {
  uint64_t _if151 = {0};
  if (dirt_str_eq(cmd, "config")) {
  uint64_t _if4 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt config <db> <key> [value]");
    _if4 = 1ULL;
  } else {
  const char* _if3 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if3 = eff__Args__arg(4ULL);
  } else {
    _if3 = "";
  }
  __auto_type v = _if3;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if4 = fn_u__db_config(eff__Args__arg(2ULL), eff__Args__arg(3ULL), v);
  }
    _if151 = _if4;
  } else {
  uint64_t _if150 = {0};
  if (dirt_str_eq(cmd, "branch")) {
  uint64_t _if8 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt branch list <db> | dirt branch create <db> <branch>");
    _if8 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sub = eff__Args__arg(2ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(3ULL);
  uint64_t _if7 = {0};
  if (dirt_str_eq(sub, "list")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if7 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name FROM branches ORDER BY name", "", "", ""));
  } else {
  uint64_t _if6 = {0};
  if ((dirt_str_eq(sub, "create") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if6 = fn_u__db_branch_create(db, eff__Args__arg(4ULL));
  } else {
  uint64_t _if5 = {0};
  if ((dirt_str_eq(sub, "rm") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if5 = fn_u__db_branch_rm(db, eff__Args__arg(4ULL));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt branch list <db> | dirt branch create <db> <branch> | dirt branch rm <db> <branch>");
    _if5 = 1ULL;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
    _if8 = _if7;
  }
    _if150 = _if8;
  } else {
  uint64_t _if149 = {0};
  if (dirt_str_eq(cmd, "mirror")) {
  uint64_t _if12 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mirror <db> [<export_path> <git_remote> <git_branch> | --rm]");
    _if12 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(2ULL);
  uint64_t _if11 = {0};
  if ((argc == 3ULL)) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if11 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, export_path, git_remote, git_branch FROM remotes ORDER BY name", "", "", ""));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if10 = {0};
  if (((argc == 4ULL) && dirt_str_eq(eff__Args__arg(3ULL), "--rm"))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r = eff__Sqlite__exec(db, "DELETE FROM remotes WHERE name = 'main'", "", "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("remote_removed: main");
    _if10 = 0ULL;
  } else {
  uint64_t _if9 = {0};
  if ((argc >= 6ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if9 = fn_u__db_remote_set(db, eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mirror <db> [<export_path> <git_remote> <git_branch> | --rm]");
    _if9 = 1ULL;
  }
    _if10 = _if9;
  }
    _if11 = _if10;
  }
    _if12 = _if11;
  }
    _if149 = _if12;
  } else {
  uint64_t _if148 = {0};
  if (dirt_str_eq(cmd, "remote")) {
  uint64_t _if16 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt remote list <db> | dirt remote set <db> <export_path> <git_remote> <git_branch> | dirt remote rm <db>");
    _if16 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sub = eff__Args__arg(2ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(3ULL);
  uint64_t _if15 = {0};
  if (dirt_str_eq(sub, "list")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if15 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, export_path, git_remote, git_branch FROM remotes ORDER BY name", "", "", ""));
  } else {
  uint64_t _if14 = {0};
  if (dirt_str_eq(sub, "rm")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r = eff__Sqlite__exec(db, "DELETE FROM remotes WHERE name = 'main'", "", "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("remote_removed: main");
    _if14 = 0ULL;
  } else {
  uint64_t _if13 = {0};
  if ((dirt_str_eq(sub, "set") && (argc >= 7ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if13 = fn_u__db_remote_set(db, eff__Args__arg(4ULL), eff__Args__arg(5ULL), eff__Args__arg(6ULL));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt remote list <db> | dirt remote set <db> <export_path> <git_remote> <git_branch> | dirt remote rm <db>");
    _if13 = 1ULL;
  }
    _if14 = _if13;
  }
    _if15 = _if14;
  }
    _if16 = _if15;
  }
    _if148 = _if16;
  } else {
  uint64_t _if147 = {0};
  if (dirt_str_eq(cmd, "export")) {
  uint64_t _if17 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt export <db> <branch> <out.dirt>");
    _if17 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if17 = fn_u__db_export(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if147 = _if17;
  } else {
  uint64_t _if146 = {0};
  if (dirt_str_eq(cmd, "push")) {
  uint64_t _if19 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt push <db>");
    _if19 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type exp = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT export_path FROM remotes WHERE name = 'main'", "", "", "");
  uint64_t _if18 = {0};
  if (((dirt_str_eq(exp, "") || dirt_str_eq(exp, "OK")) || dirt_str_starts_with(exp, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: NoRemoteConfigured");
    _if18 = 7ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if18 = fn_u__db_push_mirror(eff__Args__arg(2ULL), "dirt: push main");
  }
    _if19 = _if18;
  }
    _if146 = _if19;
  } else {
  uint64_t _if145 = {0};
  if (dirt_str_eq(cmd, "tee")) {
  uint64_t _if21 = {0};
  if ((argc < 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt tee <db> <branch> <name> <file.dirt|-> [--msg <why>]");
    _if21 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  const char* _if20 = {0};
  if (((argc >= 8ULL) && dirt_str_eq(eff__Args__arg(6ULL), "--msg"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if20 = eff__Args__arg(7ULL);
  } else {
    _if20 = "";
  }
  __auto_type msg = _if20;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if21 = fn_u__db_tee(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL), msg);
  }
    _if145 = _if21;
  } else {
  uint64_t _if144 = {0};
  if (dirt_str_eq(cmd, "reindex")) {
  uint64_t _if22 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt reindex <db> <branch>");
    _if22 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if22 = fn_u__db_reindex(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  }
    _if144 = _if22;
  } else {
  uint64_t _if143 = {0};
  if (dirt_str_eq(cmd, "quote")) {
  __auto_type qs = fn_u__read_stdin_all();
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(fn_u__dirt_quote(qs));
    _if143 = 0ULL;
  } else {
  uint64_t _if142 = {0};
  if (dirt_str_eq(cmd, "patch")) {
  uint64_t _if35 = {0};
  if ((argc < 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt patch <db> <branch> <def> (<old> <new> | -) [--msg <why>] [--all]");
    _if35 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if34 = {0};
  if (dirt_str_eq(eff__Args__arg(5ULL), "-")) {
  const char* _if23 = {0};
  if ((argc >= 7ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if23 = eff__Args__arg(6ULL);
  } else {
    _if23 = "";
  }
  __auto_type a6 = _if23;
  const char* _if24 = {0};
  if ((argc >= 8ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if24 = eff__Args__arg(7ULL);
  } else {
    _if24 = "";
  }
  __auto_type a7 = _if24;
  const char* _if25 = {0};
  if ((argc >= 9ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if25 = eff__Args__arg(8ULL);
  } else {
    _if25 = "";
  }
  __auto_type a8 = _if25;
  const char* _if27 = {0};
  if (dirt_str_eq(a6, "--msg")) {
    _if27 = a7;
  } else {
  const char* _if26 = {0};
  if (dirt_str_eq(a7, "--msg")) {
    _if26 = a8;
  } else {
    _if26 = "";
  }
    _if27 = _if26;
  }
  __auto_type msg = _if27;
  __auto_type am = ((dirt_str_eq(a6, "--all") || dirt_str_eq(a7, "--all")) || dirt_str_eq(a8, "--all"));
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if34 = fn_u__db_patch(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), "-", "", msg, am);
  } else {
  uint64_t _if33 = {0};
  if ((argc < 7ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt patch <db> <branch> <def> (<old> <new> | -) [--msg <why>] [--all]");
    _if33 = 1ULL;
  } else {
  const char* _if28 = {0};
  if ((argc >= 8ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if28 = eff__Args__arg(7ULL);
  } else {
    _if28 = "";
  }
  __auto_type a7 = _if28;
  const char* _if29 = {0};
  if ((argc >= 9ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if29 = eff__Args__arg(8ULL);
  } else {
    _if29 = "";
  }
  __auto_type a8 = _if29;
  const char* _if30 = {0};
  if ((argc >= 10ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if30 = eff__Args__arg(9ULL);
  } else {
    _if30 = "";
  }
  __auto_type a9 = _if30;
  const char* _if32 = {0};
  if (dirt_str_eq(a7, "--msg")) {
    _if32 = a8;
  } else {
  const char* _if31 = {0};
  if (dirt_str_eq(a8, "--msg")) {
    _if31 = a9;
  } else {
    _if31 = "";
  }
    _if32 = _if31;
  }
  __auto_type msg = _if32;
  __auto_type am = ((dirt_str_eq(a7, "--all") || dirt_str_eq(a8, "--all")) || dirt_str_eq(a9, "--all"));
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if33 = fn_u__db_patch(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL), eff__Args__arg(6ULL), msg, am);
  }
    _if34 = _if33;
  }
    _if35 = _if34;
  }
    _if142 = _if35;
  } else {
  uint64_t _if141 = {0};
  if (dirt_str_eq(cmd, "grep")) {
  uint64_t _if36 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt grep <db> <branch> <pattern>");
    _if36 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if36 = fn_u__db_grep(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if141 = _if36;
  } else {
  uint64_t _if140 = {0};
  if ((dirt_str_eq(cmd, "tee-batch") || dirt_str_eq(cmd, "import"))) {
  uint64_t _if38 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt tee-batch <db> <branch> <file.dirt|-> [--msg <why>]");
    _if38 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  const char* _if37 = {0};
  if (((argc >= 7ULL) && dirt_str_eq(eff__Args__arg(5ULL), "--msg"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if37 = eff__Args__arg(6ULL);
  } else {
    _if37 = "";
  }
  __auto_type msg = _if37;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if38 = fn_u__db_tee_batch(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), msg);
  }
    _if140 = _if38;
  } else {
  uint64_t _if139 = {0};
  if (dirt_str_eq(cmd, "ls")) {
  uint64_t _if39 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt ls <db> <branch>");
    _if39 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if39 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT name FROM defs WHERE branch = ?1 ORDER BY name", eff__Args__arg(3ULL), "", ""));
  }
    _if139 = _if39;
  } else {
  uint64_t _if138 = {0};
  if (dirt_str_eq(cmd, "cat")) {
  uint64_t _if43 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt cat <db> <branch> <def> [--why|--lines [start..end]]");
    _if43 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if42 = {0};
  if (((argc >= 6ULL) && dirt_str_eq(eff__Args__arg(5ULL), "--why"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if42 = fn_u__db_cat_why(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if41 = {0};
  if (((argc >= 6ULL) && dirt_str_eq(eff__Args__arg(5ULL), "--lines"))) {
  const char* _if40 = {0};
  if ((argc >= 7ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if40 = eff__Args__arg(6ULL);
  } else {
    _if40 = "";
  }
  __auto_type rng = _if40;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if41 = fn_u__db_cat_lines(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), rng);
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if41 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", eff__Args__arg(3ULL), eff__Args__arg(4ULL), ""));
  }
    _if42 = _if41;
  }
    _if43 = _if42;
  }
    _if138 = _if43;
  } else {
  uint64_t _if137 = {0};
  if (dirt_str_eq(cmd, "deps")) {
  uint64_t _if44 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt deps <db> <branch> <def>");
    _if44 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if44 = fn_u__db_deps(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if137 = _if44;
  } else {
  uint64_t _if136 = {0};
  if (dirt_str_eq(cmd, "callers")) {
  uint64_t _if45 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt callers <db> <branch> <def>");
    _if45 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if45 = fn_u__db_callers(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if136 = _if45;
  } else {
  uint64_t _if135 = {0};
  if (dirt_str_eq(cmd, "tree")) {
  uint64_t _if47 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt tree <db> <branch> <def> [--reverse]");
    _if47 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if46 = {0};
  if (((argc >= 6ULL) && dirt_str_eq(eff__Args__arg(5ULL), "--reverse"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if46 = fn_u__db_callers(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if46 = fn_u__db_deps(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if47 = _if46;
  }
    _if135 = _if47;
  } else {
  uint64_t _if134 = {0};
  if (dirt_str_eq(cmd, "find")) {
  uint64_t _if50 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt find <db> <branch> [--kind K|--needs E|--dup|--complex|--unproved]");
    _if50 = 1ULL;
  } else {
  const char* _if48 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if48 = eff__Args__arg(4ULL);
  } else {
    _if48 = "";
  }
  __auto_type fl = _if48;
  const char* _if49 = {0};
  if ((argc >= 6ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if49 = eff__Args__arg(5ULL);
  } else {
    _if49 = "";
  }
  __auto_type vl = _if49;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if50 = fn_u__db_find(eff__Args__arg(2ULL), eff__Args__arg(3ULL), fl, vl);
  }
    _if134 = _if50;
  } else {
  uint64_t _if133 = {0};
  if (dirt_str_eq(cmd, "eval")) {
  uint64_t _if51 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt eval <db> <branch> <expr>");
    _if51 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if51 = fn_u__db_eval(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if133 = _if51;
  } else {
  uint64_t _if132 = {0};
  if (dirt_str_eq(cmd, "bundle")) {
  uint64_t _if52 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt bundle <db> <branch> <out.dirt.bundle>");
    _if52 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if52 = fn_u__db_bundle(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if132 = _if52;
  } else {
  uint64_t _if131 = {0};
  if (dirt_str_eq(cmd, "pull")) {
  uint64_t _if53 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt pull <db> <branch> <in.dirt.bundle>");
    _if53 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if53 = fn_u__db_pull(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if131 = _if53;
  } else {
  uint64_t _if130 = {0};
  if (dirt_str_eq(cmd, "propose")) {
  uint64_t _if60 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt propose <db> <branch> [--refactor] [--msg <why>]");
    _if60 = 1ULL;
  } else {
  const char* _if54 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if54 = eff__Args__arg(4ULL);
  } else {
    _if54 = "";
  }
  __auto_type a4 = _if54;
  const char* _if55 = {0};
  if ((argc >= 6ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if55 = eff__Args__arg(5ULL);
  } else {
    _if55 = "";
  }
  __auto_type a5 = _if55;
  const char* _if56 = {0};
  if ((argc >= 7ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if56 = eff__Args__arg(6ULL);
  } else {
    _if56 = "";
  }
  __auto_type a6 = _if56;
  __auto_type is_ref = ((dirt_str_eq(a4, "--refactor") || dirt_str_eq(a5, "--refactor")) || dirt_str_eq(a6, "--refactor"));
  const char* _if59 = {0};
  if (dirt_str_eq(a4, "--msg")) {
    _if59 = a5;
  } else {
  const char* _if58 = {0};
  if (dirt_str_eq(a5, "--msg")) {
    _if58 = a6;
  } else {
  const char* _if57 = {0};
  if (((argc >= 8ULL) && dirt_str_eq(a6, "--msg"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if57 = eff__Args__arg(7ULL);
  } else {
    _if57 = "";
  }
    _if58 = _if57;
  }
    _if59 = _if58;
  }
  __auto_type msg = _if59;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if60 = fn_u__db_propose(eff__Args__arg(2ULL), eff__Args__arg(3ULL), "main", is_ref, msg);
  }
    _if130 = _if60;
  } else {
  uint64_t _if129 = {0};
  if (dirt_str_eq(cmd, "mv")) {
  uint64_t _if61 = {0};
  if ((argc < 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mv <db> <branch> <old> <new>");
    _if61 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if61 = fn_u__db_mv(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  }
    _if129 = _if61;
  } else {
  uint64_t _if128 = {0};
  if (dirt_str_eq(cmd, "rm")) {
  uint64_t _if62 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt rm <db> <branch> <def>");
    _if62 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if62 = fn_u__db_rm(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if128 = _if62;
  } else {
  uint64_t _if127 = {0};
  if (dirt_str_eq(cmd, "diff")) {
  uint64_t _if64 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt diff <db> <branch1> [branch2=main]");
    _if64 = 1ULL;
  } else {
  const char* _if63 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if63 = eff__Args__arg(4ULL);
  } else {
    _if63 = "main";
  }
  __auto_type b2 = _if63;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if64 = fn_u__db_diff(eff__Args__arg(2ULL), eff__Args__arg(3ULL), b2);
  }
    _if127 = _if64;
  } else {
  uint64_t _if126 = {0};
  if (dirt_str_eq(cmd, "log")) {
  uint64_t _if66 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt log <db> [branch]");
    _if66 = 1ULL;
  } else {
  uint64_t _if65 = {0};
  if ((argc >= 4ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if65 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT 's' || id, branch, action, detail FROM snapshots WHERE branch = ?1 ORDER BY id DESC LIMIT 20", eff__Args__arg(3ULL), "", ""));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if65 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT 's' || id, branch, action, detail FROM snapshots ORDER BY id DESC LIMIT 20", "", "", ""));
  }
    _if66 = _if65;
  }
    _if126 = _if66;
  } else {
  uint64_t _if125 = {0};
  if (dirt_str_eq(cmd, "sql")) {
  uint64_t _if67 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt sql <db> <SELECT ...>");
    _if67 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if67 = fn_u__db_sql(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  }
    _if125 = _if67;
  } else {
  uint64_t _if124 = {0};
  if (dirt_str_eq(cmd, "dump")) {
  uint64_t _if74 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt dump <db> <branch> [--ast|--norm|--c]");
    _if74 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = fn_u__db_load_branch_src(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  const char* _if68 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if68 = eff__Args__arg(4ULL);
  } else {
    _if68 = "--c";
  }
  __auto_type flag = _if68;
  uint64_t _if73 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if73 = 3ULL;
  } else {
  uint64_t _if72 = {0};
  if ((dirt_str_eq(flag, "--ast") || dirt_str_eq(flag, "--norm"))) {
  __auto_type ts = fn_u__lex_source(src);
  uint64_t _if70 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if70 = 5ULL;
  } else {
  __auto_type sr = fn_u__split_decls_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), src, ts, 0ULL, 0ULL, false, fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_u64s(), fn_u__empty_u64s(), fn_u__empty_u64_map());
  uint64_t _if69 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (sr).err));
    _if69 = 5ULL;
  } else {
  __auto_type out = fn_u__dump_norm_loop(((uint64_t)((uint64_t)(dirt_array_len((sr).names)) + (uint64_t)(1ULL))), 0ULL, sr, dirt_str_eq(flag, "--ast"), "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(out);
    _if69 = 0ULL;
  }
    _if70 = _if69;
  }
    _if72 = _if70;
  } else {
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if71 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if71 = 5ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println((cr).c_code);
    _if71 = 0ULL;
  }
    _if72 = _if71;
  }
    _if73 = _if72;
  }
    _if74 = _if73;
  }
    _if124 = _if74;
  } else {
  uint64_t _if123 = {0};
  if (dirt_str_eq(cmd, "promote")) {
  const char* _if75 = {0};
  if ((argc >= 3ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if75 = eff__Args__arg(2ULL);
  } else {
    _if75 = "";
  }
  __auto_type db_arg = _if75;
    _if123 = fn_u__cmd_promote(db_arg);
  } else {
  uint64_t _if122 = {0};
  if (dirt_str_eq(cmd, "check")) {
  uint64_t _if76 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt check <db> <branch>");
    _if76 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if76 = fn_u__db_check(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  }
    _if122 = _if76;
  } else {
  uint64_t _if121 = {0};
  if (dirt_str_eq(cmd, "falsify")) {
  uint64_t _if82 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt falsify <file.dirt> [--replay <seed>] | dirt falsify <db> <branch> [--replay <seed>]");
    _if82 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if81 = {0};
  if (((argc >= 4ULL) && (!dirt_str_eq(eff__Args__arg(3ULL), "--replay")))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = fn_u__db_load_branch_src(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  const char* _if77 = {0};
  if (((argc >= 6ULL) && dirt_str_eq(eff__Args__arg(4ULL), "--replay"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if77 = eff__Args__arg(5ULL);
  } else {
    _if77 = "42";
  }
  __auto_type seed = _if77;
  uint64_t _if78 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if78 = 3ULL;
  } else {
    _if78 = fn_u__run_falsifier_src(src, seed);
  }
    _if81 = _if78;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(eff__Args__arg(2ULL));
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  const char* _if79 = {0};
  if (((argc >= 5ULL) && dirt_str_eq(eff__Args__arg(3ULL), "--replay"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if79 = eff__Args__arg(4ULL);
  } else {
    _if79 = "42";
  }
  __auto_type seed = _if79;
  uint64_t _if80 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FileNotFound (", eff__Args__arg(2ULL)), ")"));
    _if80 = 1ULL;
  } else {
    _if80 = fn_u__run_falsifier_src(src, seed);
  }
    _if81 = _if80;
  }
    _if82 = _if81;
  }
    _if121 = _if82;
  } else {
  uint64_t _if120 = {0};
  if (dirt_str_eq(cmd, "record")) {
  uint64_t _if83 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt record <db> <branch> <trace.log>");
    _if83 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if83 = fn_u__db_record_or_replay(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), true);
  }
    _if120 = _if83;
  } else {
  uint64_t _if119 = {0};
  if (dirt_str_eq(cmd, "replay")) {
  uint64_t _if84 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt replay <db> <branch> <trace.log>");
    _if84 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if84 = fn_u__db_record_or_replay(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), false);
  }
    _if119 = _if84;
  } else {
  uint64_t _if118 = {0};
  if (dirt_str_eq(cmd, "diff-run")) {
  uint64_t _if85 = {0};
  if ((argc < 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt diff-run <db> <br1> <br2> <trace.log>");
    _if85 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if85 = fn_u__db_diff_run(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  }
    _if118 = _if85;
  } else {
  uint64_t _if117 = {0};
  if (dirt_str_eq(cmd, "test")) {
  uint64_t _if93 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt test <file.dirt> [--replay <seed>] | dirt test <db> <branch> [--replay <seed>]");
    _if93 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if92 = {0};
  if (((argc >= 4ULL) && dirt_str_eq(eff__Args__arg(3ULL), "--replay"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(eff__Args__arg(2ULL));
  const char* _if86 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if86 = eff__Args__arg(4ULL);
  } else {
    _if86 = "42";
  }
  __auto_type seed = _if86;
  uint64_t _if87 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: FileNotFound");
    _if87 = 1ULL;
  } else {
    _if87 = fn_u__run_falsifier_src(src, seed);
  }
    _if92 = _if87;
  } else {
  uint64_t _if91 = {0};
  if ((argc >= 4ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if89 = {0};
  if (((argc >= 6ULL) && dirt_str_eq(eff__Args__arg(4ULL), "--replay"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = fn_u__db_load_branch_src(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  uint64_t _if88 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if88 = 3ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if88 = fn_u__run_falsifier_src(src, eff__Args__arg(5ULL));
  }
    _if89 = _if88;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if89 = fn_u__db_test_cached(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  }
    _if91 = _if89;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(eff__Args__arg(2ULL));
  uint64_t _if90 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FileNotFound (", eff__Args__arg(2ULL)), ")"));
    _if90 = 1ULL;
  } else {
    _if90 = fn_u__run_test_src(src);
  }
    _if91 = _if90;
  }
    _if92 = _if91;
  }
    _if93 = _if92;
  }
    _if117 = _if93;
  } else {
  uint64_t _if116 = {0};
  if (dirt_str_eq(cmd, "mutate")) {
  uint64_t _if94 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mutate <db> <branch> <fn_name>");
    _if94 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if94 = fn_u__db_mutate(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if116 = _if94;
  } else {
  uint64_t _if115 = {0};
  if (dirt_str_eq(cmd, "merge")) {
  uint64_t _if96 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt merge <db> <branch|pN> [--no-push]");
    _if96 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  bool _if95 = {0};
  if (((argc >= 5ULL) && dirt_str_eq(eff__Args__arg(4ULL), "--no-push"))) {
    _if95 = false;
  } else {
    _if95 = true;
  }
  __auto_type do_push = _if95;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if96 = fn_u__db_merge_entry(eff__Args__arg(2ULL), eff__Args__arg(3ULL), do_push);
  }
    _if115 = _if96;
  } else {
  uint64_t _if114 = {0};
  if (dirt_str_eq(cmd, "build")) {
  uint64_t _if97 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt build <db> <branch> <out.bin>");
    _if97 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if97 = fn_u__db_build(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if114 = _if97;
  } else {
  uint64_t _if113 = {0};
  if (dirt_str_eq(cmd, "build-wasm")) {
  uint64_t _if98 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt build-wasm <db> <branch> <out.wasm>");
    _if98 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if98 = fn_u__db_build_wasm(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if113 = _if98;
  } else {
  uint64_t _if112 = {0};
  if (dirt_str_eq(cmd, "pkg")) {
  uint64_t _if102 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt pkg audit <bundle> | dirt pkg install <db> <branch> <bundle>");
    _if102 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if101 = {0};
  if (dirt_str_eq(eff__Args__arg(2ULL), "audit")) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if101 = fn_u__cmd_pkg_audit(eff__Args__arg(3ULL));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if100 = {0};
  if ((dirt_str_eq(eff__Args__arg(2ULL), "install") && (argc >= 6ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type arc = fn_u__cmd_pkg_audit(eff__Args__arg(5ULL));
  uint64_t _if99 = {0};
  if ((arc != 0ULL)) {
    _if99 = arc;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if99 = fn_u__db_pull(eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  }
    _if100 = _if99;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt pkg audit <bundle> | dirt pkg install <db> <branch> <bundle>");
    _if100 = 1ULL;
  }
    _if101 = _if100;
  }
    _if102 = _if101;
  }
    _if112 = _if102;
  } else {
  uint64_t _if111 = {0};
  if (dirt_str_eq(cmd, "fmt")) {
  uint64_t _if103 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt fmt <file.dirt> [--check]");
    _if103 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if103 = fn_u__cmd_fmt(eff__Args__arg(2ULL), ((argc >= 4ULL) && dirt_str_eq(eff__Args__arg(3ULL), "--check")));
  }
    _if111 = _if103;
  } else {
  uint64_t _if110 = {0};
  if (dirt_str_eq(cmd, "lsp")) {
  uint64_t _if104 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt lsp <db>");
    _if104 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if104 = fn_u__lsp_loop(1000000ULL, eff__Args__arg(2ULL));
  }
    _if110 = _if104;
  } else {
  uint64_t _if109 = {0};
  if (dirt_str_eq(cmd, "mcp")) {
  uint64_t _if105 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mcp <db>");
    _if105 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if105 = fn_u__mcp_loop(1000000ULL, eff__Args__arg(2ULL));
  }
    _if109 = _if105;
  } else {
  uint64_t _if108 = {0};
  if ((argc >= 3ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type in_path = eff__Args__arg(1ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type out_path = eff__Args__arg(2ULL);
  uint64_t _if107 = {0};
  if (dirt_str_contains(out_path, ".db")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: RefusingToOverwriteDb (", out_path), ")"));
    _if107 = 1ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(in_path);
  uint64_t _if106 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FileNotFound (", in_path), ") | hint: run 'dirt guide' for CLI syntax"));
    _if106 = 1ULL;
  } else {
    _if106 = fn_u__compile_file(src, out_path);
  }
    _if107 = _if106;
  }
    _if108 = _if107;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: UnknownCommand (", cmd), ") | hint: run 'dirt guide' for CLI syntax"));
    _if108 = 1ULL;
  }
    _if109 = _if108;
  }
    _if110 = _if109;
  }
    _if111 = _if110;
  }
    _if112 = _if111;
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
    _if136 = _if135;
  }
    _if137 = _if136;
  }
    _if138 = _if137;
  }
    _if139 = _if138;
  }
    _if140 = _if139;
  }
    _if141 = _if140;
  }
    _if142 = _if141;
  }
    _if143 = _if142;
  }
    _if144 = _if143;
  }
    _if145 = _if144;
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
  return _if154;
}

static uint64_t fn_u__main() {
  __auto_type _sav1 = eff__Fs__read_file;
  eff__Fs__read_file = dirt_host_fs_read;
  __auto_type _sav2 = eff__Fs__write_file;
  eff__Fs__write_file = dirt_host_fs_write;
  __auto_type _sav3 = eff__Process__compile_c;
  eff__Process__compile_c = dirt_host_compile_c;
  __auto_type _sav4 = eff__Process__compile_c_fast;
  eff__Process__compile_c_fast = dirt_host_compile_c_fast;
  __auto_type _sav5 = eff__Process__compile_wasm;
  eff__Process__compile_wasm = dirt_host_compile_wasm;
  __auto_type _sav6 = eff__Process__run_z3;
  eff__Process__run_z3 = dirt_host_run_z3;
  __auto_type _sav7 = eff__Process__run_bin_out;
  eff__Process__run_bin_out = dirt_host_run_bin_out;
  __auto_type _sav8 = eff__Process__run_bin_env;
  eff__Process__run_bin_env = dirt_host_run_bin_env;
  __auto_type _sav9 = eff__Process__git_mirror;
  eff__Process__git_mirror = dirt_host_git_mirror;
  __auto_type _sav10 = eff__Sqlite__exec;
  eff__Sqlite__exec = dirt_host_sqlite_exec;
  __auto_type _sav11 = eff__Args__arg_count;
  eff__Args__arg_count = dirt_host_arg_count;
  __auto_type _sav12 = eff__Args__arg;
  eff__Args__arg = dirt_host_arg;
  __auto_type _sav13 = eff__Io__println;
  eff__Io__println = dirt_host_println;
  __auto_type _sav14 = eff__Io__read_line;
  eff__Io__read_line = dirt_host_read_line;
  __auto_type _prov15 = fn_u__run_compiler();
  eff__Io__println = _sav13;
  eff__Io__read_line = _sav14;
  __auto_type _prov16 = _prov15;
  eff__Args__arg_count = _sav11;
  eff__Args__arg = _sav12;
  __auto_type _prov17 = _prov16;
  eff__Sqlite__exec = _sav10;
  __auto_type _prov18 = _prov17;
  eff__Process__compile_c = _sav3;
  eff__Process__compile_c_fast = _sav4;
  eff__Process__compile_wasm = _sav5;
  eff__Process__run_z3 = _sav6;
  eff__Process__run_bin_out = _sav7;
  eff__Process__run_bin_env = _sav8;
  eff__Process__git_mirror = _sav9;
  __auto_type _prov19 = _prov18;
  eff__Fs__read_file = _sav1;
  eff__Fs__write_file = _sav2;
  return _prov19;
}

static const char* fn_u__index_def_deps_sql_loop(uint64_t rem, const char* dname, TokStream ts, uint64_t pos, uint64_t end_pos, DirtMap* name_set, DirtMap* seen, DirtStrBuf* buf) {
_tco:;
  const char* _if22 = {0};
  if (((rem == 0ULL) || (pos >= end_pos))) {
    _if22 = dirt_strbuf_finish(buf);
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  const char* _if21 = {0};
  if (((((k == 1ULL) && (!dirt_str_eq(txt, dname))) && dirt_map_contains(name_set, txt)) && (dirt_map_contains(seen, txt) == false))) {
  __auto_type nb = dirt_strbuf_push(dirt_strbuf_push(dirt_strbuf_push(buf, "INSERT OR IGNORE INTO def_deps(branch, def_name, dep_name) VALUES (?1, ?2, '"), txt), "');");
  uint64_t _sa1 = (uint64_t)(rem);
  uint64_t _sb2 = (uint64_t)(1ULL);
  __auto_type _ta3 = ((_sa1 < _sb2) ? (uint64_t)0 : (uint64_t)(_sa1 - _sb2));
  __auto_type _ta4 = dname;
  __auto_type _ta5 = ts;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta7 = end_pos;
  __auto_type _ta8 = name_set;
  __auto_type _ta9 = dirt_map_insert(seen, txt, (uint64_t)(uintptr_t)(1ULL));
  __auto_type _ta10 = nb;
  rem = _ta3;
  dname = _ta4;
  ts = _ta5;
  pos = _ta6;
  end_pos = _ta7;
  name_set = _ta8;
  seen = _ta9;
  buf = _ta10;
  goto _tco;
    _if21 = (const char*){0};
  } else {
  uint64_t _sa11 = (uint64_t)(rem);
  uint64_t _sb12 = (uint64_t)(1ULL);
  __auto_type _ta13 = ((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12));
  __auto_type _ta14 = dname;
  __auto_type _ta15 = ts;
  __auto_type _ta16 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta17 = end_pos;
  __auto_type _ta18 = name_set;
  __auto_type _ta19 = seen;
  __auto_type _ta20 = buf;
  rem = _ta13;
  dname = _ta14;
  ts = _ta15;
  pos = _ta16;
  end_pos = _ta17;
  name_set = _ta18;
  seen = _ta19;
  buf = _ta20;
  goto _tco;
    _if21 = (const char*){0};
  }
    _if22 = _if21;
  }
  return _if22;
}

static const char* fn_u__cat_lines_loop(uint64_t rem, DirtArray* lines, uint64_t idx, uint64_t start_l, uint64_t end_l, DirtStrBuf* buf) {
_tco:;
  const char* _if10 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(lines)))) {
    _if10 = dirt_strbuf_finish(buf);
  } else {
  __auto_type lnum = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  DirtStrBuf* _if1 = {0};
  if (((lnum >= start_l) && (lnum <= end_l))) {
    _if1 = dirt_strbuf_push(dirt_strbuf_push(dirt_strbuf_push(dirt_strbuf_push(buf, dirt_u64_to_str((uint64_t)(lnum))), ": "), dirt_array_get_str(lines, idx)), "\n");
  } else {
    _if1 = buf;
  }
  __auto_type nb = _if1;
  uint64_t _sa2 = (uint64_t)(rem);
  uint64_t _sb3 = (uint64_t)(1ULL);
  __auto_type _ta4 = ((_sa2 < _sb3) ? (uint64_t)0 : (uint64_t)(_sa2 - _sb3));
  __auto_type _ta5 = lines;
  __auto_type _ta6 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta7 = start_l;
  __auto_type _ta8 = end_l;
  __auto_type _ta9 = nb;
  rem = _ta4;
  lines = _ta5;
  idx = _ta6;
  start_l = _ta7;
  end_l = _ta8;
  buf = _ta9;
  goto _tco;
    _if10 = (const char*){0};
  }
  return _if10;
}

static uint64_t fn_u__db_cat_lines(const char* db, const char* branch, const char* def_name, const char* range_s) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", branch, def_name, "");
  uint64_t _if8 = {0};
  if (((dirt_str_eq(src, "") || dirt_str_eq(src, "OK")) || dirt_str_starts_with(src, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: DefNotFound (", def_name), ")"));
    _if8 = 3ULL;
  } else {
  __auto_type lines = dirt_str_split(src, "\n");
  dirt_rc_retain(lines);
  __auto_type dd = fn_u__find_sub_loop(((uint64_t)((uint64_t)(dirt_str_len(range_s)) + (uint64_t)(1ULL))), range_s, "..", 0ULL);
  uint64_t _if2 = {0};
  if (dirt_str_eq(range_s, "")) {
    _if2 = 1ULL;
  } else {
  uint64_t _if1 = {0};
  if ((dd < dirt_str_len(range_s))) {
    _if1 = fn_u__str_to_u64(dirt_str_slice(range_s, 0ULL, dd));
  } else {
    _if1 = fn_u__str_to_u64(range_s);
  }
    _if2 = _if1;
  }
  __auto_type s0 = _if2;
  uint64_t _if3 = {0};
  if ((s0 == 0ULL)) {
    _if3 = 1ULL;
  } else {
    _if3 = s0;
  }
  __auto_type s1 = _if3;
  uint64_t _if6 = {0};
  if (dirt_str_eq(range_s, "")) {
    _if6 = dirt_array_len(lines);
  } else {
  uint64_t _if5 = {0};
  if ((dd < dirt_str_len(range_s))) {
  __auto_type tail = dirt_str_slice(range_s, ((uint64_t)((uint64_t)(dd) + (uint64_t)(2ULL))), dirt_str_len(range_s));
  uint64_t _if4 = {0};
  if (dirt_str_eq(tail, "")) {
    _if4 = dirt_array_len(lines);
  } else {
    _if4 = fn_u__str_to_u64(tail);
  }
    _if5 = _if4;
  } else {
    _if5 = s1;
  }
    _if6 = _if5;
  }
  __auto_type e0 = _if6;
  __auto_type out = fn_u__cat_lines_loop(((uint64_t)((uint64_t)(dirt_array_len(lines)) + (uint64_t)(1ULL))), lines, 0ULL, s1, e0, dirt_strbuf_new());
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(out);
  __auto_type _rv7 = 0ULL;
  dirt_rc_release(lines);
    _if8 = _rv7;
  }
  return _if8;
}

static uint64_t fn_u__db_branch_rm(const char* db, const char* b) {
  uint64_t _if2 = {0};
  if (dirt_str_eq(b, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if2 = 7ULL;
  } else {
  __auto_type tx = "TX:DELETE FROM defs WHERE branch = ?1; DELETE FROM def_deps WHERE branch = ?1; DELETE FROM base_defs WHERE branch = ?1; DELETE FROM verdicts WHERE branch = ?1; DELETE FROM rationale WHERE branch = ?1; DELETE FROM branches WHERE name = ?1;";
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, tx, b, "", "");
  uint64_t _if1 = {0};
  if (dirt_str_starts_with(r, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if1 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat("branch_removed: ", b));
    _if1 = 0ULL;
  }
    _if2 = _if1;
  }
  return _if2;
}

static const char* fn_u__dirt_quote(const char* s) {
  return dirt_str_concat(dirt_str_concat("\"", dirt_str_replace(dirt_str_replace(dirt_str_replace(dirt_str_replace(s, "\\", "\\\\"), "\"", "\\\""), "\n", "\\n"), "\t", "\\t")), "\"");
}

static const char* fn_u__collect_ffi_wrappers(uint64_t rem, TokStream ts, uint64_t pos, const char* lname, const char* lib, const char* acc) {
_tco:;
  const char* _if12 = {0};
  if ((((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 7ULL)) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if12 = acc;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  const char* _if1 = {0};
  if (dirt_str_eq((pr).c_types, "")) {
    _if1 = "void";
  } else {
    _if1 = (pr).c_types;
  }
  __auto_type ctys = _if1;
  const char* _if2 = {0};
  if (dirt_str_eq((pr).c_params, "")) {
    _if2 = "void";
  } else {
    _if2 = (pr).c_params;
  }
  __auto_type cps = _if2;
  __auto_type args = dirt_str_replace((pr).param_names_csv, ",", ", ");
  __auto_type fname = dirt_str_concat(dirt_str_concat(dirt_str_concat("ffi__", lname), "__"), mname);
  __auto_type w = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("static ", (tr).cty), " "), fname), "("), cps), ") { static "), (tr).cty), " (*_f)("), ctys), ") = NULL; if (!_f) { void* _h = dlopen("), lib), ", RTLD_LAZY); if (!_h) { fprintf(stderr, \"error: FfiLibNotFound (%s)\\n\", "), lib), "); exit(1); } _f = ("), (tr).cty), " (*)("), ctys), "))dlsym(_h, \""), mname), "\"); if (!_f) { fprintf(stderr, \"error: FfiSymbolNotFound ("), mname), ")\\n\"); exit(1); } } return _f("), args), "); }\n");
  uint64_t _if3 = {0};
  if ((dirt_array_get_u64((ts).kinds, (tr).pos) == 13ULL)) {
    _if3 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL)));
  } else {
    _if3 = (tr).pos;
  }
  __auto_type np = _if3;
  uint64_t _sa4 = (uint64_t)(rem);
  uint64_t _sb5 = (uint64_t)(1ULL);
  __auto_type _ta6 = ((_sa4 < _sb5) ? (uint64_t)0 : (uint64_t)(_sa4 - _sb5));
  __auto_type _ta7 = ts;
  __auto_type _ta8 = np;
  __auto_type _ta9 = lname;
  __auto_type _ta10 = lib;
  __auto_type _ta11 = dirt_str_concat(acc, w);
  rem = _ta6;
  ts = _ta7;
  pos = _ta8;
  lname = _ta9;
  lib = _ta10;
  acc = _ta11;
  goto _tco;
    _if12 = (const char*){0};
  }
  return _if12;
}

static const char* fn_u__prelude_entry(const char* src, const char* acc, const char* lname, const char* ename, const char* edecl) {
  __auto_type used = dirt_str_contains(src, dirt_str_concat(dirt_str_concat("{ ", lname), " }"));
  const char* _if2 = {0};
  if (((used == false) || dirt_str_contains(src, dirt_str_concat(dirt_str_concat("layer ", lname), " ")))) {
    _if2 = acc;
  } else {
  __auto_type need_eff = ((dirt_str_contains(src, dirt_str_concat(dirt_str_concat("effect ", ename), " ")) == false) && (dirt_str_contains(acc, dirt_str_concat(dirt_str_concat("effect ", ename), " ")) == false));
  const char* _if1 = {0};
  if (need_eff) {
    _if1 = dirt_str_concat(dirt_str_concat(acc, "\n"), edecl);
  } else {
    _if1 = acc;
  }
  __auto_type a1 = _if1;
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(a1, "\nextern layer "), lname), " : "), ename), " { }");
  }
  return _if2;
}

static const char* fn_u__std_prelude_for(const char* src) {
  __auto_type e_clock = "effect Clock { fn now() -> U64; }";
  __auto_type e_env = "effect Env { fn get(key: String) -> String; }";
  __auto_type e_crypto = "effect Crypto { fn blake3(data: String) -> String; fn sha256(data: String) -> String; fn hmac_sha256(key: String, data: String) -> String; fn random_u64() -> U64; }";
  __auto_type e_http = "effect Http { fn get(url: String) -> String; fn get_tls(url: String) -> String; fn serve_once(port: U64, body: String) -> String; fn listen(port: U64) -> U64; fn accept(sh: U64) -> U64; fn req_method(ch: U64) -> String; fn req_path(ch: U64) -> String; fn req_body(ch: U64) -> String; fn respond(ch: U64, status: U64, body: String) -> Bool; fn close(sh: U64) -> Bool; }";
  __auto_type e_hcli = "effect HttpClient { fn get(url: String) -> String; fn get_tls(url: String) -> String; }";
  __auto_type e_fs = "effect Fs { fn read_file(path: String) -> String; fn write_file(path: String, content: String) -> Bool; }";
  __auto_type e_fsr = "effect FsRead { fn read_file(path: String) -> String; }";
  __auto_type e_fsw = "effect FsWrite { fn write_file(path: String, content: String) -> Bool; }";
  __auto_type e_kv = "effect Kv { fn get(key: String) -> String; fn put(key: String, val: String) -> Bool; }";
  __auto_type e_ctl = "effect TestCtl { fn stub_http(url: String, body: String) -> Bool; fn fail_next(n: U64) -> Bool; }";
  __auto_type e_pg = "effect Pg { fn exec(conn: String, sql: String, p1: String, p2: String, p3: String) -> String; }";
  __auto_type e_tasks = "effect Tasks { fn chan_new() -> U64; fn chan_send(cid: U64, msg: String) -> Bool; fn chan_recv(cid: U64) -> String; fn spawn_exec(cid: U64, bin: String, a1: String, a2: String) -> Bool; }";
  __auto_type a1 = fn_u__prelude_entry(src, "", "RealClock", "Clock", e_clock);
  __auto_type a2 = fn_u__prelude_entry(src, a1, "RealEnv", "Env", e_env);
  __auto_type a3 = fn_u__prelude_entry(src, a2, "RealCrypto", "Crypto", e_crypto);
  __auto_type a4 = fn_u__prelude_entry(src, a3, "RealHttp", "Http", e_http);
  __auto_type a5 = fn_u__prelude_entry(src, a4, "RealHttpClient", "HttpClient", e_hcli);
  __auto_type a6 = fn_u__prelude_entry(src, a5, "MemHttp", "HttpClient", e_hcli);
  __auto_type a7 = fn_u__prelude_entry(src, a6, "RealFs", "Fs", e_fs);
  __auto_type a8 = fn_u__prelude_entry(src, a7, "ScopedFs", "Fs", e_fs);
  __auto_type a9 = fn_u__prelude_entry(src, a8, "MemFs", "Fs", e_fs);
  __auto_type a10 = fn_u__prelude_entry(src, a9, "RealFsRead", "FsRead", e_fsr);
  __auto_type a11 = fn_u__prelude_entry(src, a10, "RealFsWrite", "FsWrite", e_fsw);
  __auto_type a12 = fn_u__prelude_entry(src, a11, "MemKv", "Kv", e_kv);
  __auto_type a13 = fn_u__prelude_entry(src, a12, "MemTestCtl", "TestCtl", e_ctl);
  __auto_type a14 = fn_u__prelude_entry(src, a13, "RealPg", "Pg", e_pg);
  return fn_u__prelude_entry(src, a14, "RealTasks", "Tasks", e_tasks);
}

static uint64_t fn_u__reindex_def(const char* db, const char* branch, const char* dname, DirtMap* nset) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Sqlite__exec(db, "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", branch, dname, "");
  uint64_t _if1 = {0};
  if (((dirt_str_eq(src, "") || dirt_str_eq(src, "OK")) || dirt_str_starts_with(src, "ERROR"))) {
    _if1 = 0ULL;
  } else {
  __auto_type ts = fn_u__lex_source(src);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _d = eff__Sqlite__exec(db, "DELETE FROM def_deps WHERE branch = ?1 AND def_name = ?2", branch, dname, "");
    _if1 = fn_u__index_def_deps_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), db, branch, dname, ts, 0ULL, dirt_array_len((ts).kinds), nset, fn_u__empty_u64_map());
  }
  return _if1;
}

static uint64_t fn_u__reindex_rows_loop(uint64_t rem, const char* db, const char* branch, DirtArray* rows, uint64_t idx, DirtMap* nset, uint64_t acc) {
_tco:;
  uint64_t _if12 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(rows)))) {
    _if12 = acc;
  } else {
  __auto_type dn = dirt_array_get_str(rows, idx);
  uint64_t _if1 = {0};
  if (((!dirt_str_eq(dn, "")) && (!dirt_str_eq(dn, "OK")))) {
    _if1 = fn_u__reindex_def(db, branch, dn, nset);
  } else {
    _if1 = 0ULL;
  }
  __auto_type _r = _if1;
  uint64_t _if2 = {0};
  if (((!dirt_str_eq(dn, "")) && (!dirt_str_eq(dn, "OK")))) {
    _if2 = ((uint64_t)((uint64_t)(acc) + (uint64_t)(1ULL)));
  } else {
    _if2 = acc;
  }
  __auto_type nacc = _if2;
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = db;
  __auto_type _ta7 = branch;
  __auto_type _ta8 = rows;
  __auto_type _ta9 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta10 = nset;
  __auto_type _ta11 = nacc;
  rem = _ta5;
  db = _ta6;
  branch = _ta7;
  rows = _ta8;
  idx = _ta9;
  nset = _ta10;
  acc = _ta11;
  goto _tco;
    _if12 = (uint64_t){0};
  }
  return _if12;
}

static uint64_t fn_u__reindex_mentions_loop(uint64_t rem, const char* db, const char* branch, DirtArray* names, uint64_t idx, DirtMap* nset, uint64_t acc) {
_tco:;
  uint64_t _if12 = {0};
  if (((rem == 0ULL) || (idx >= dirt_array_len(names)))) {
    _if12 = acc;
  } else {
  __auto_type nm = dirt_array_get_str(names, idx);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "SELECT d.name FROM defs d WHERE d.branch = ?1 AND d.name != ?2 AND instr(d.src, ?2) > 0 AND NOT EXISTS (SELECT 1 FROM def_deps x WHERE x.branch = ?1 AND x.def_name = d.name AND x.dep_name = ?2)", branch, nm, "");
  uint64_t _if2 = {0};
  if (((dirt_str_eq(rows, "") || dirt_str_eq(rows, "OK")) || dirt_str_starts_with(rows, "ERROR"))) {
    _if2 = 0ULL;
  } else {
  __auto_type rs = dirt_str_split(rows, "\n");
  dirt_rc_retain(rs);
  __auto_type _rv1 = fn_u__reindex_rows_loop(((uint64_t)((uint64_t)(dirt_array_len(rs)) + (uint64_t)(1ULL))), db, branch, rs, 0ULL, nset, 0ULL);
  dirt_rc_release(rs);
    _if2 = _rv1;
  }
  __auto_type n = _if2;
  uint64_t _sa3 = (uint64_t)(rem);
  uint64_t _sb4 = (uint64_t)(1ULL);
  __auto_type _ta5 = ((_sa3 < _sb4) ? (uint64_t)0 : (uint64_t)(_sa3 - _sb4));
  __auto_type _ta6 = db;
  __auto_type _ta7 = branch;
  __auto_type _ta8 = names;
  __auto_type _ta9 = ((uint64_t)((uint64_t)(idx) + (uint64_t)(1ULL)));
  __auto_type _ta10 = nset;
  __auto_type _ta11 = ((uint64_t)((uint64_t)(acc) + (uint64_t)(n)));
  rem = _ta5;
  db = _ta6;
  branch = _ta7;
  names = _ta8;
  idx = _ta9;
  nset = _ta10;
  acc = _ta11;
  goto _tco;
    _if12 = (uint64_t){0};
  }
  return _if12;
}

static uint64_t fn_u__db_reindex(const char* db, const char* branch) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, "SELECT name FROM defs WHERE branch = ?1 ORDER BY ord, name", branch, "", "");
  uint64_t _if3 = {0};
  if (((dirt_str_eq(rows, "") || dirt_str_eq(rows, "OK")) || dirt_str_starts_with(rows, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: BranchEmpty (", branch), ")"));
    _if3 = 3ULL;
  } else {
  __auto_type rs = dirt_str_split(rows, "\n");
  dirt_rc_retain(rs);
  __auto_type nset = fn_u__db_load_branch_names_map(db, branch);
  dirt_rc_retain(nset);
  __auto_type n = fn_u__reindex_rows_loop(((uint64_t)((uint64_t)(dirt_array_len(rs)) + (uint64_t)(1ULL))), db, branch, rs, 0ULL, nset, 0ULL);
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("reindexed: ", branch), " ("), dirt_u64_to_str((uint64_t)(n))), " defs)"));
  __auto_type _rv1 = 0ULL;
  dirt_rc_release(nset);
  __auto_type _rv2 = _rv1;
  dirt_rc_release(rs);
    _if3 = _rv2;
  }
  return _if3;
}

static uint64_t fn_u__selftest_quote() {
  uint64_t _if1 = {0};
  if (dirt_str_eq(fn_u__dirt_quote("a\"b\\c\nd"), "\"a\\\"b\\\\c\\nd\"")) {
    _if1 = 0ULL;
  } else {
    _if1 = 1ULL;
  }
  return _if1;
}

static uint64_t fn_u__selftest_compile_tier1b() {
  __auto_type r = fn_u__compile_dirt_source("fn main() -> U64 { let +t = (1, 2); t.0 }\n");
  uint64_t _if1 = {0};
  if ((dirt_str_eq((r).err, "") && dirt_str_contains((r).c_code, "Tuple__U64__U64"))) {
    _if1 = 0ULL;
  } else {
    _if1 = 1ULL;
  }
  return _if1;
}

static uint64_t fn_u__selftest_cli_guide() {
  __auto_type _sav1 = eff__Fs__read_file;
  eff__Fs__read_file = dirt_host_fs_read;
  __auto_type _sav2 = eff__Fs__write_file;
  eff__Fs__write_file = dirt_host_fs_write;
  __auto_type _sav3 = eff__Process__compile_c;
  eff__Process__compile_c = dirt_host_compile_c;
  __auto_type _sav4 = eff__Process__compile_c_fast;
  eff__Process__compile_c_fast = dirt_host_compile_c_fast;
  __auto_type _sav5 = eff__Process__compile_wasm;
  eff__Process__compile_wasm = dirt_host_compile_wasm;
  __auto_type _sav6 = eff__Process__run_z3;
  eff__Process__run_z3 = dirt_host_run_z3;
  __auto_type _sav7 = eff__Process__run_bin_out;
  eff__Process__run_bin_out = dirt_host_run_bin_out;
  __auto_type _sav8 = eff__Process__run_bin_env;
  eff__Process__run_bin_env = dirt_host_run_bin_env;
  __auto_type _sav9 = eff__Process__git_mirror;
  eff__Process__git_mirror = dirt_host_git_mirror;
  __auto_type _sav10 = eff__Sqlite__exec;
  eff__Sqlite__exec = dirt_host_sqlite_exec;
  __auto_type _sav11 = eff__Args__arg_count;
  eff__Args__arg_count = layer__SelftestArgs__arg_count;
  __auto_type _sav12 = eff__Args__arg;
  eff__Args__arg = layer__SelftestArgs__arg;
  __auto_type _sav13 = eff__Io__println;
  eff__Io__println = dirt_host_println;
  __auto_type _sav14 = eff__Io__read_line;
  eff__Io__read_line = dirt_host_read_line;
  __auto_type _prov15 = fn_u__run_compiler();
  eff__Io__println = _sav13;
  eff__Io__read_line = _sav14;
  __auto_type _prov16 = _prov15;
  eff__Args__arg_count = _sav11;
  eff__Args__arg = _sav12;
  __auto_type _prov17 = _prov16;
  eff__Sqlite__exec = _sav10;
  __auto_type _prov18 = _prov17;
  eff__Process__compile_c = _sav3;
  eff__Process__compile_c_fast = _sav4;
  eff__Process__compile_wasm = _sav5;
  eff__Process__run_z3 = _sav6;
  eff__Process__run_bin_out = _sav7;
  eff__Process__run_bin_env = _sav8;
  eff__Process__git_mirror = _sav9;
  __auto_type _prov19 = _prov18;
  eff__Fs__read_file = _sav1;
  eff__Fs__write_file = _sav2;
  return _prov19;
}

static uint64_t fn_u__selftest_ffi_thunk_codegen() {
  __auto_type r = fn_u__compile_dirt_source("effect Math { fn cos(x: F64) -> F64; }\n@ffi(\"libm.so.6\") extern layer LibM : Math { fn cos(x: F64) -> F64; }\nfn main() -> U64 { provide { LibM } { if Math.cos(0.0).eq_bits(1.0) { 42 } else { 1 } } }\n");
  uint64_t _if1 = {0};
  if (((dirt_str_eq((r).err, "") && dirt_str_contains((r).c_code, "ffi__LibM__cos")) && dirt_str_contains((r).c_code, "dlsym(_h, \"cos\")"))) {
    _if1 = 0ULL;
  } else {
    _if1 = 1ULL;
  }
  return _if1;
}

static uint64_t fn_u__selftest_std_prelude_and_unknown_layer() {
  __auto_type ok = fn_u__compile_dirt_source("fn main() -> U64 { provide { MemFs } { if Fs.write_file(\"a\", \"b\") { 42 } else { 1 } } }\n");
  __auto_type bad = fn_u__compile_dirt_source("fn main() -> U64 { provide { MemFss } { 1 } }\n");
  uint64_t _if1 = {0};
  if (((dirt_str_eq((ok).err, "") && dirt_str_contains((ok).c_code, "dirt_memfs_write")) && dirt_str_contains((bad).err, "UnknownLayer"))) {
    _if1 = 0ULL;
  } else {
    _if1 = 1ULL;
  }
  return _if1;
}

static uint64_t fn_u__selftest_effect_call_checks() {
  __auto_type unk = fn_u__compile_dirt_source("effect E { fn a(x: U64) -> U64; }\nlayer L : E { fn a(x: U64) -> U64 { x } }\nfn main() -> U64 { provide { L } { E.b(1) } }\n");
  __auto_type ari = fn_u__compile_dirt_source("effect E { fn a(x: U64) -> U64; }\nlayer L : E { fn a(x: U64) -> U64 { x } }\nfn main() -> U64 { provide { L } { E.a(1, 2) } }\n");
  __auto_type typ = fn_u__compile_dirt_source("effect E { fn a(x: U64) -> U64; }\nlayer L : E { fn a(x: U64) -> U64 { x } }\nfn main() -> U64 { provide { L } { E.a(\"s\") } }\n");
  __auto_type ok = fn_u__compile_dirt_source("effect E { fn a(x: U64) -> U64; }\nlayer L : E { fn a(x: U64) -> U64 { x } }\nfn main() -> U64 { provide { L } { E.a(41).wrap_add(1) } }\n");
  uint64_t _if1 = {0};
  if ((((dirt_str_contains((unk).err, "UnknownEffectOp") && dirt_str_contains((ari).err, "ArityMismatch")) && dirt_str_contains((typ).err, "TypeMismatch")) && dirt_str_eq((ok).err, ""))) {
    _if1 = 0ULL;
  } else {
    _if1 = 1ULL;
  }
  return _if1;
}

int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; return (int)fn_u__main(); }
