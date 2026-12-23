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

typedef struct { bool is_some; uint8_t val; } Opt__U8;
typedef struct { bool is_some; uint32_t val; } Opt__U32;
typedef struct { bool is_some; uint64_t val; } Opt__U64;
typedef struct { bool is_some; int64_t val; } Opt__I64;
typedef struct { bool is_some; const char* val; } Opt__String;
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
static CompileRes fn_u__emit_fns_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, const char* acc, const char* wasm_acc, const char* smt_fns, DirtArray* law_names, DirtArray* law_smts, DirtArray* law_labels);
static const char* fn_u__emit_c_runtime();
static const char* fn_u__emit_host_test_calls(uint64_t rem, const char* csv, uint64_t idx, const char* acc);
static CompileRes fn_u__compile_dirt_source(const char* src);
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
static uint64_t fn_u__cmd_promote();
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
  const char* _if17 = {0};
  if (dirt_str_eq(bty, "Bool")) {
    _if17 = "bool";
  } else {
  const char* _if16 = {0};
  if (dirt_str_eq(bty, "Unit")) {
    _if16 = "uint8_t";
  } else {
  const char* _if15 = {0};
  if (dirt_str_eq(bty, "U8")) {
    _if15 = "uint8_t";
  } else {
  const char* _if14 = {0};
  if (dirt_str_eq(bty, "U32")) {
    _if14 = "uint32_t";
  } else {
  const char* _if13 = {0};
  if (((dirt_str_eq(bty, "U64") || dirt_str_eq(bty, "Nat")) || dirt_str_eq(bty, "IntLit"))) {
    _if13 = "uint64_t";
  } else {
  const char* _if12 = {0};
  if (dirt_str_eq(bty, "I64")) {
    _if12 = "int64_t";
  } else {
  const char* _if11 = {0};
  if (dirt_str_eq(bty, "F64")) {
    _if11 = "double";
  } else {
  const char* _if10 = {0};
  if (dirt_str_eq(bty, "String")) {
    _if10 = "const char*";
  } else {
  const char* _if9 = {0};
  if ((dirt_str_eq(bty, "Array") || dirt_str_starts_with(bty, "Array<"))) {
    _if9 = "DirtArray*";
  } else {
  const char* _if8 = {0};
  if ((dirt_str_eq(bty, "Map") || dirt_str_starts_with(bty, "Map<"))) {
    _if8 = "DirtMap*";
  } else {
  const char* _if7 = {0};
  if (dirt_str_eq(bty, "Bytes")) {
    _if7 = "DirtBytes*";
  } else {
  const char* _if6 = {0};
  if (dirt_str_eq(bty, "Tape")) {
    _if6 = "DirtTape*";
  } else {
  const char* _if5 = {0};
  if (dirt_str_eq(bty, "StrBuf")) {
    _if5 = "DirtStrBuf*";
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
    _if16 = _if15;
  }
    _if17 = _if16;
  }
  return _if17;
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
  SymTables _if136 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if136 = syms;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SymTables _if135 = {0};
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
  DirtMap* _if3 = {0};
  if ((dirt_str_eq(aname, "budget") && (dirt_array_get_u64((ts).kinds, p1) == 4ULL))) {
    _if3 = dirt_map_insert((syms).struct_fields, "$pending_budget", (uint64_t)(uintptr_t)(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL))))));
  } else {
    _if3 = (syms).struct_fields;
  }
  __auto_type nsf = _if3;
  dirt_rc_retain(nsf);
  SymTables _st4 = {0};
  _st4.eff_ret = (syms).eff_ret;
  _st4.eff_methods = (syms).eff_methods;
  _st4.layer_eff = (syms).layer_eff;
  _st4.layer_extern = (syms).layer_extern;
  _st4.fn_ret = (syms).fn_ret;
  _st4.fn_needs = (syms).fn_needs;
  _st4.fn_export = (syms).fn_export;
  _st4.struct_fields = nsf;
  _st4.enum_set = (syms).enum_set;
  _st4.c_types = (syms).c_types;
  _st4.c_effs = (syms).c_effs;
  _st4.c_fwd = (syms).c_fwd;
  _st4.wasm_fwd = (syms).wasm_fwd;
  _st4.smt_sorts = (syms).smt_sorts;
  _st4.smt_ctors = (syms).smt_ctors;
  _st4.main_ret = (syms).main_ret;
  _st4.err = "";
  __auto_type nsyms = _st4;
  uint64_t _sa5 = (uint64_t)(rem);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type _ta7 = ((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6));
  __auto_type _ta8 = ts;
  __auto_type _ta9 = p2;
  __auto_type _ta10 = nsyms;
  __auto_type _ta11 = nexp;
  rem = _ta7;
  ts = _ta8;
  pos = _ta9;
  syms = _ta10;
  pending_exp = _ta11;
  goto _tco;
    _if135 = (SymTables){0};
  } else {
  SymTables _if134 = {0};
  if (dirt_str_eq(kw, "enum")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type er = fn_u__collect_enum_variants(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, 0ULL, "", "", "", false, (syms).struct_fields);
  const char* _if12 = {0};
  if ((er).has_payload) {
    _if12 = dirt_str_concat(dirt_str_concat(" union { uint8_t _empty;\n", (er).union_c), "  } data; ");
  } else {
    _if12 = " ";
  }
  __auto_type body_u = _if12;
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef enum {\n", (er).tags_c), "} "), ename), "__Tag;\ntypedef struct { "), ename), "__Tag tag;"), body_u), "} "), ename), ";\n\n");
  const char* _if13 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if13 = "";
  } else {
    _if13 = " ";
  }
  __auto_type ssep = _if13;
  const char* _if14 = {0};
  if ((er).has_payload) {
    _if14 = (syms).smt_sorts;
  } else {
    _if14 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_sorts, ssep), "("), ename), " 0)");
  }
  __auto_type nsorts = _if14;
  const char* _if15 = {0};
  if ((er).has_payload) {
    _if15 = (syms).smt_ctors;
  } else {
    _if15 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((syms).smt_ctors, ssep), "("), (er).smt_ctors), ")");
  }
  __auto_type nctors = _if15;
  DirtMap* _if16 = {0};
  if ((er).has_payload) {
    _if16 = (syms).enum_set;
  } else {
    _if16 = dirt_map_insert((syms).enum_set, ename, (uint64_t)(uintptr_t)(1ULL));
  }
  __auto_type neset = _if16;
  dirt_rc_retain(neset);
  SymTables _st17 = {0};
  _st17.eff_ret = (syms).eff_ret;
  _st17.eff_methods = (syms).eff_methods;
  _st17.layer_eff = (syms).layer_eff;
  _st17.layer_extern = (syms).layer_extern;
  _st17.fn_ret = (syms).fn_ret;
  _st17.fn_needs = (syms).fn_needs;
  _st17.fn_export = (syms).fn_export;
  _st17.struct_fields = (er).struct_fields;
  _st17.enum_set = neset;
  _st17.c_types = dirt_str_concat((syms).c_types, td);
  _st17.c_effs = (syms).c_effs;
  _st17.c_fwd = (syms).c_fwd;
  _st17.wasm_fwd = (syms).wasm_fwd;
  _st17.smt_sorts = nsorts;
  _st17.smt_ctors = nctors;
  _st17.main_ret = (syms).main_ret;
  _st17.err = "";
  __auto_type nsyms = _st17;
  uint64_t _sa18 = (uint64_t)(rem);
  uint64_t _sb19 = (uint64_t)(1ULL);
  __auto_type _ta20 = ((_sa18 < _sb19) ? (uint64_t)0 : (uint64_t)(_sa18 - _sb19));
  __auto_type _ta21 = ts;
  __auto_type _ta22 = (er).pos;
  __auto_type _ta23 = nsyms;
  __auto_type _ta24 = 0ULL;
  rem = _ta20;
  ts = _ta21;
  pos = _ta22;
  syms = _ta23;
  pending_exp = _ta24;
  goto _tco;
    _if134 = (SymTables){0};
  } else {
  SymTables _if133 = {0};
  if (dirt_str_eq(kw, "const")) {
  __auto_type cname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  SymTables _if35 = {0};
  if ((fn_u__is_screaming_snake(cname) == false)) {
  SymTables _st25 = {0};
  _st25.eff_ret = (syms).eff_ret;
  _st25.eff_methods = (syms).eff_methods;
  _st25.layer_eff = (syms).layer_eff;
  _st25.layer_extern = (syms).layer_extern;
  _st25.fn_ret = (syms).fn_ret;
  _st25.fn_needs = (syms).fn_needs;
  _st25.fn_export = (syms).fn_export;
  _st25.struct_fields = (syms).struct_fields;
  _st25.enum_set = (syms).enum_set;
  _st25.c_types = (syms).c_types;
  _st25.c_effs = (syms).c_effs;
  _st25.c_fwd = (syms).c_fwd;
  _st25.wasm_fwd = (syms).wasm_fwd;
  _st25.smt_sorts = (syms).smt_sorts;
  _st25.smt_ctors = (syms).smt_ctors;
  _st25.main_ret = (syms).main_ret;
  _st25.err = fn_u__fmt_diag("NamingViolation", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat("const '", cname), "' must be SCREAMING_SNAKE_CASE"), "");
    _if35 = _st25;
  } else {
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  __auto_type p_semi = fn_u__find_tok_kind(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, (tr).pos, dirt_array_len((ts).kinds), 13ULL);
  uint64_t _if26 = {0};
  if ((p_semi == 0ULL)) {
    _if26 = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  } else {
    _if26 = ((uint64_t)((uint64_t)(p_semi) + (uint64_t)(1ULL)));
  }
  __auto_type next_pos = _if26;
  SymTables _st27 = {0};
  _st27.eff_ret = (syms).eff_ret;
  _st27.eff_methods = (syms).eff_methods;
  _st27.layer_eff = (syms).layer_eff;
  _st27.layer_extern = (syms).layer_extern;
  _st27.fn_ret = (syms).fn_ret;
  _st27.fn_needs = (syms).fn_needs;
  _st27.fn_export = (syms).fn_export;
  _st27.struct_fields = dirt_map_insert((syms).struct_fields, dirt_str_concat("$const:", cname), (uint64_t)(uintptr_t)((tr).bty));
  _st27.enum_set = (syms).enum_set;
  _st27.c_types = (syms).c_types;
  _st27.c_effs = (syms).c_effs;
  _st27.c_fwd = (syms).c_fwd;
  _st27.wasm_fwd = (syms).wasm_fwd;
  _st27.smt_sorts = (syms).smt_sorts;
  _st27.smt_ctors = (syms).smt_ctors;
  _st27.main_ret = (syms).main_ret;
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
    _if35 = (SymTables){0};
  }
    _if133 = _if35;
  } else {
  SymTables _if132 = {0};
  if (dirt_str_eq(kw, "error")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type has_root = (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL);
  const char* _if36 = {0};
  if (has_root) {
    _if36 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  } else {
    _if36 = "Root";
  }
  __auto_type root_name = _if36;
  SymTables _if49 = {0};
  if ((fn_u__is_upper(dirt_str_byte_at(ename, 0ULL)) == false)) {
  SymTables _st37 = {0};
  _st37.eff_ret = (syms).eff_ret;
  _st37.eff_methods = (syms).eff_methods;
  _st37.layer_eff = (syms).layer_eff;
  _st37.layer_extern = (syms).layer_extern;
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
  _st37.err = fn_u__fmt_diag("NamingViolation", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat("error '", ename), "' must be PascalCase"), "");
    _if49 = _st37;
  } else {
  SymTables _if48 = {0};
  if ((fn_u__is_valid_error_root(root_name) == false)) {
  SymTables _st38 = {0};
  _st38.eff_ret = (syms).eff_ret;
  _st38.eff_methods = (syms).eff_methods;
  _st38.layer_eff = (syms).layer_eff;
  _st38.layer_extern = (syms).layer_extern;
  _st38.fn_ret = (syms).fn_ret;
  _st38.fn_needs = (syms).fn_needs;
  _st38.fn_export = (syms).fn_export;
  _st38.struct_fields = (syms).struct_fields;
  _st38.enum_set = (syms).enum_set;
  _st38.c_types = (syms).c_types;
  _st38.c_effs = (syms).c_effs;
  _st38.c_fwd = (syms).c_fwd;
  _st38.wasm_fwd = (syms).wasm_fwd;
  _st38.smt_sorts = (syms).smt_sorts;
  _st38.smt_ctors = (syms).smt_ctors;
  _st38.main_ret = (syms).main_ret;
  _st38.err = fn_u__fmt_diag("UnknownErrorRoot", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), dirt_str_concat(dirt_str_concat("unknown error root '", root_name), "'"), "use NotFound|Conflict|InvalidInput|IoFailed|Timeout|...");
    _if48 = _st38;
  } else {
  uint64_t _if39 = {0};
  if (has_root) {
    _if39 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if39 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_brace = _if39;
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(p_brace) + (uint64_t)(1ULL))), ename, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n  uint32_t _trace_node;\n", (sr).c_types), "} "), ename), ";\n\n");
  SymTables _st40 = {0};
  _st40.eff_ret = (syms).eff_ret;
  _st40.eff_methods = (syms).eff_methods;
  _st40.layer_eff = (syms).layer_eff;
  _st40.layer_extern = (syms).layer_extern;
  _st40.fn_ret = (syms).fn_ret;
  _st40.fn_needs = (syms).fn_needs;
  _st40.fn_export = (syms).fn_export;
  _st40.struct_fields = dirt_map_insert((sr).struct_fields, dirt_str_concat("$err_root:", ename), (uint64_t)(uintptr_t)(root_name));
  _st40.enum_set = (syms).enum_set;
  _st40.c_types = dirt_str_concat((syms).c_types, td);
  _st40.c_effs = (syms).c_effs;
  _st40.c_fwd = (syms).c_fwd;
  _st40.wasm_fwd = (syms).wasm_fwd;
  _st40.smt_sorts = (syms).smt_sorts;
  _st40.smt_ctors = (syms).smt_ctors;
  _st40.main_ret = (syms).main_ret;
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
    _if48 = (SymTables){0};
  }
    _if49 = _if48;
  }
    _if132 = _if49;
  } else {
  SymTables _if131 = {0};
  if (dirt_str_eq(kw, "struct")) {
  __auto_type sname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  SymTables _if70 = {0};
  if ((fn_u__is_upper(dirt_str_byte_at(sname, 0ULL)) == false)) {
  SymTables _st50 = {0};
  _st50.eff_ret = (syms).eff_ret;
  _st50.eff_methods = (syms).eff_methods;
  _st50.layer_eff = (syms).layer_eff;
  _st50.layer_extern = (syms).layer_extern;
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
  _st50.err = fn_u__fmt_diag("NamingViolation", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat("struct '", sname), "' must be PascalCase"), "");
    _if70 = _st50;
  } else {
  SymTables _if69 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
  __auto_type ar = fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<");
  uint64_t _sa51 = (uint64_t)(dirt_str_len((ar).expr));
  uint64_t _sb52 = (uint64_t)(1ULL);
  __auto_type tparams = dirt_str_slice((ar).expr, 1ULL, ((_sa51 < _sb52) ? (uint64_t)0 : (uint64_t)(_sa51 - _sb52)));
  __auto_type b_start = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, b_start, 1ULL);
  __auto_type nsf = dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$gstruct_pos:", sname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(b_start)))), dirt_str_concat("$gstruct_tparams:", sname), (uint64_t)(uintptr_t)(tparams));
  dirt_rc_retain(nsf);
  SymTables _st53 = {0};
  _st53.eff_ret = (syms).eff_ret;
  _st53.eff_methods = (syms).eff_methods;
  _st53.layer_eff = (syms).layer_eff;
  _st53.layer_extern = (syms).layer_extern;
  _st53.fn_ret = (syms).fn_ret;
  _st53.fn_needs = (syms).fn_needs;
  _st53.fn_export = (syms).fn_export;
  _st53.struct_fields = nsf;
  _st53.enum_set = (syms).enum_set;
  _st53.c_types = (syms).c_types;
  _st53.c_effs = (syms).c_effs;
  _st53.c_fwd = (syms).c_fwd;
  _st53.wasm_fwd = (syms).wasm_fwd;
  _st53.smt_sorts = (syms).smt_sorts;
  _st53.smt_ctors = (syms).smt_ctors;
  _st53.main_ret = (syms).main_ret;
  _st53.err = "";
  __auto_type nsyms = _st53;
  uint64_t _sa54 = (uint64_t)(rem);
  uint64_t _sb55 = (uint64_t)(1ULL);
  __auto_type _ta56 = ((_sa54 < _sb55) ? (uint64_t)0 : (uint64_t)(_sa54 - _sb55));
  __auto_type _ta57 = ts;
  __auto_type _ta58 = next_pos;
  __auto_type _ta59 = nsyms;
  __auto_type _ta60 = 0ULL;
  rem = _ta56;
  ts = _ta57;
  pos = _ta58;
  syms = _ta59;
  pending_exp = _ta60;
  goto _tco;
    _if69 = (SymTables){0};
  } else {
  __auto_type sr = fn_u__collect_struct_fields(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), sname, "", (syms).struct_fields);
  __auto_type next_pos = fn_u__str_to_u64((sr).c_fwd);
  __auto_type td = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typedef struct {\n", (sr).c_types), "} "), sname), ";\n\n");
  SymTables _st61 = {0};
  _st61.eff_ret = (syms).eff_ret;
  _st61.eff_methods = (syms).eff_methods;
  _st61.layer_eff = (syms).layer_eff;
  _st61.layer_extern = (syms).layer_extern;
  _st61.fn_ret = (syms).fn_ret;
  _st61.fn_needs = (syms).fn_needs;
  _st61.fn_export = (syms).fn_export;
  _st61.struct_fields = (sr).struct_fields;
  _st61.enum_set = (syms).enum_set;
  _st61.c_types = dirt_str_concat((syms).c_types, td);
  _st61.c_effs = (syms).c_effs;
  _st61.c_fwd = (syms).c_fwd;
  _st61.wasm_fwd = (syms).wasm_fwd;
  _st61.smt_sorts = (syms).smt_sorts;
  _st61.smt_ctors = (syms).smt_ctors;
  _st61.main_ret = (syms).main_ret;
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
    _if69 = (SymTables){0};
  }
    _if70 = _if69;
  }
    _if131 = _if70;
  } else {
  SymTables _if130 = {0};
  if (dirt_str_eq(kw, "effect")) {
  __auto_type ename = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type res = fn_u__collect_effect_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), ename, syms, "");
  __auto_type next_pos = fn_u__str_to_u64((res).c_fwd);
  SymTables _st71 = {0};
  _st71.eff_ret = (res).eff_ret;
  _st71.eff_methods = (res).eff_methods;
  _st71.layer_eff = (res).layer_eff;
  _st71.layer_extern = (res).layer_extern;
  _st71.fn_ret = (res).fn_ret;
  _st71.fn_needs = (res).fn_needs;
  _st71.fn_export = (res).fn_export;
  _st71.struct_fields = (res).struct_fields;
  _st71.enum_set = (res).enum_set;
  _st71.c_types = (res).c_types;
  _st71.c_effs = (res).c_effs;
  _st71.c_fwd = (syms).c_fwd;
  _st71.wasm_fwd = (syms).wasm_fwd;
  _st71.smt_sorts = (res).smt_sorts;
  _st71.smt_ctors = (res).smt_ctors;
  _st71.main_ret = (res).main_ret;
  _st71.err = "";
  __auto_type nsyms = _st71;
  uint64_t _sa72 = (uint64_t)(rem);
  uint64_t _sb73 = (uint64_t)(1ULL);
  __auto_type _ta74 = ((_sa72 < _sb73) ? (uint64_t)0 : (uint64_t)(_sa72 - _sb73));
  __auto_type _ta75 = ts;
  __auto_type _ta76 = next_pos;
  __auto_type _ta77 = nsyms;
  __auto_type _ta78 = 0ULL;
  rem = _ta74;
  ts = _ta75;
  pos = _ta76;
  syms = _ta77;
  pending_exp = _ta78;
  goto _tco;
    _if130 = (SymTables){0};
  } else {
  SymTables _if129 = {0};
  if ((dirt_str_eq(kw, "extern") || dirt_str_eq(kw, "layer"))) {
  uint64_t _if79 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if79 = 1ULL;
  } else {
    _if79 = 0ULL;
  }
  __auto_type is_ext = _if79;
  uint64_t _if80 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if80 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  } else {
    _if80 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p0 = _if80;
  __auto_type lname = dirt_array_get_str((ts).texts, p0);
  __auto_type eff = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(2ULL))));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p0) + (uint64_t)(4ULL))), 1ULL);
  SymTables _st81 = {0};
  _st81.eff_ret = (syms).eff_ret;
  _st81.eff_methods = (syms).eff_methods;
  _st81.layer_eff = dirt_map_insert((syms).layer_eff, lname, (uint64_t)(uintptr_t)(eff));
  _st81.layer_extern = dirt_map_insert((syms).layer_extern, lname, (uint64_t)(uintptr_t)(is_ext));
  _st81.fn_ret = (syms).fn_ret;
  _st81.fn_needs = (syms).fn_needs;
  _st81.fn_export = (syms).fn_export;
  _st81.struct_fields = (syms).struct_fields;
  _st81.enum_set = (syms).enum_set;
  _st81.c_types = (syms).c_types;
  _st81.c_effs = (syms).c_effs;
  _st81.c_fwd = (syms).c_fwd;
  _st81.wasm_fwd = (syms).wasm_fwd;
  _st81.smt_sorts = (syms).smt_sorts;
  _st81.smt_ctors = (syms).smt_ctors;
  _st81.main_ret = (syms).main_ret;
  _st81.err = "";
  __auto_type nsyms = _st81;
  uint64_t _sa82 = (uint64_t)(rem);
  uint64_t _sb83 = (uint64_t)(1ULL);
  __auto_type _ta84 = ((_sa82 < _sb83) ? (uint64_t)0 : (uint64_t)(_sa82 - _sb83));
  __auto_type _ta85 = ts;
  __auto_type _ta86 = next_pos;
  __auto_type _ta87 = nsyms;
  __auto_type _ta88 = 0ULL;
  rem = _ta84;
  ts = _ta85;
  pos = _ta86;
  syms = _ta87;
  pending_exp = _ta88;
  goto _tco;
    _if129 = (SymTables){0};
  } else {
  SymTables _if128 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type dname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  SymTables _if100 = {0};
  if ((dirt_str_eq(kw, "law") && dirt_str_eq((pr).c_params, ""))) {
  SymTables _st89 = {0};
  _st89.eff_ret = (syms).eff_ret;
  _st89.eff_methods = (syms).eff_methods;
  _st89.layer_eff = (syms).layer_eff;
  _st89.layer_extern = (syms).layer_extern;
  _st89.fn_ret = (syms).fn_ret;
  _st89.fn_needs = (syms).fn_needs;
  _st89.fn_export = (syms).fn_export;
  _st89.struct_fields = (syms).struct_fields;
  _st89.enum_set = (syms).enum_set;
  _st89.c_types = (syms).c_types;
  _st89.c_effs = (syms).c_effs;
  _st89.c_fwd = (syms).c_fwd;
  _st89.wasm_fwd = (syms).wasm_fwd;
  _st89.smt_sorts = (syms).smt_sorts;
  _st89.smt_ctors = (syms).smt_ctors;
  _st89.main_ret = (syms).main_ret;
  _st89.err = fn_u__fmt_diag("ClosedLaw", ts, pos, "law must quantify at least one parameter", "add (x: T)");
    _if100 = _st89;
  } else {
  uint64_t _if90 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if90 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if90 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if90;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  DirtMap* _if91 = {0};
  if (dirt_str_eq(kw, "proof")) {
    _if91 = dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$proof_pos:", dname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(p_brace)))), dirt_str_concat("$proof_end:", dname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(next_pos))));
  } else {
    _if91 = (syms).struct_fields;
  }
  __auto_type nsf = _if91;
  dirt_rc_retain(nsf);
  SymTables _st92 = {0};
  _st92.eff_ret = (syms).eff_ret;
  _st92.eff_methods = (syms).eff_methods;
  _st92.layer_eff = (syms).layer_eff;
  _st92.layer_extern = (syms).layer_extern;
  _st92.fn_ret = (syms).fn_ret;
  _st92.fn_needs = (syms).fn_needs;
  _st92.fn_export = (syms).fn_export;
  _st92.struct_fields = nsf;
  _st92.enum_set = (syms).enum_set;
  _st92.c_types = (syms).c_types;
  _st92.c_effs = (syms).c_effs;
  _st92.c_fwd = (syms).c_fwd;
  _st92.wasm_fwd = (syms).wasm_fwd;
  _st92.smt_sorts = (syms).smt_sorts;
  _st92.smt_ctors = (syms).smt_ctors;
  _st92.main_ret = (syms).main_ret;
  _st92.err = "";
  __auto_type nsyms = _st92;
  uint64_t _sa93 = (uint64_t)(rem);
  uint64_t _sb94 = (uint64_t)(1ULL);
  __auto_type _ta95 = ((_sa93 < _sb94) ? (uint64_t)0 : (uint64_t)(_sa93 - _sb94));
  __auto_type _ta96 = ts;
  __auto_type _ta97 = next_pos;
  __auto_type _ta98 = nsyms;
  __auto_type _ta99 = 0ULL;
  rem = _ta95;
  ts = _ta96;
  pos = _ta97;
  syms = _ta98;
  pending_exp = _ta99;
  goto _tco;
    _if100 = (SymTables){0};
  }
    _if128 = _if100;
  } else {
  SymTables _if127 = {0};
  if ((dirt_str_eq(kw, "fn") || dirt_str_eq(kw, "host_test"))) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type has_ret = (dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL);
  TypeRes _if102 = {0};
  if (has_ret) {
    _if102 = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  } else {
  TypeRes _st101 = {0};
  _st101.pos = (pr).pos;
  _st101.bty = "U64";
  _st101.cty = "uint64_t";
    _if102 = _st101;
  }
  __auto_type tr = _if102;
  ExprRes _if104 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if104 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st103 = {0};
  _st103.pos = (tr).pos;
  _st103.stmts = "";
  _st103.expr = "";
  _st103.ty = "";
  _st103.counter = 0ULL;
  _st103.err = "";
    _if104 = _st103;
  }
  __auto_type nr = _if104;
  __auto_type b_start = ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL)));
  __auto_type next_pos = fn_u__skip_braced(rem, ts, b_start, 1ULL);
  __auto_type pbud_s = dirt_map_get_str((syms).struct_fields, "$pending_budget");
  uint64_t _if105 = {0};
  if (dirt_str_eq(pbud_s, "")) {
    _if105 = 0ULL;
  } else {
    _if105 = fn_u__str_to_u64(pbud_s);
  }
  __auto_type pbud = _if105;
  uint64_t _sa106 = (uint64_t)(next_pos);
  uint64_t _sb107 = (uint64_t)(b_start);
  uint64_t _sa108 = (uint64_t)(((_sa106 < _sb107) ? (uint64_t)0 : (uint64_t)(_sa106 - _sb107)));
  uint64_t _sb109 = (uint64_t)(1ULL);
  __auto_type btoks = ((_sa108 < _sb109) ? (uint64_t)0 : (uint64_t)(_sa108 - _sb109));
  SymTables _if125 = {0};
  if (((pbud > 0ULL) && (btoks > pbud))) {
  SymTables _st110 = {0};
  _st110.eff_ret = (syms).eff_ret;
  _st110.eff_methods = (syms).eff_methods;
  _st110.layer_eff = (syms).layer_eff;
  _st110.layer_extern = (syms).layer_extern;
  _st110.fn_ret = (syms).fn_ret;
  _st110.fn_needs = (syms).fn_needs;
  _st110.fn_export = (syms).fn_export;
  _st110.struct_fields = (syms).struct_fields;
  _st110.enum_set = (syms).enum_set;
  _st110.c_types = (syms).c_types;
  _st110.c_effs = (syms).c_effs;
  _st110.c_fwd = (syms).c_fwd;
  _st110.wasm_fwd = (syms).wasm_fwd;
  _st110.smt_sorts = (syms).smt_sorts;
  _st110.smt_ctors = (syms).smt_ctors;
  _st110.main_ret = (syms).main_ret;
  _st110.err = fn_u__fmt_diag("BudgetExceeded", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn '", fname), "' uses "), dirt_u64_to_str((uint64_t)(btoks))), " AST tokens, exceeding @budget("), pbud_s), ")"), "simplify or split into smaller helpers");
    _if125 = _st110;
  } else {
  const char* _if111 = {0};
  if ((pending_exp == 1ULL)) {
    _if111 = "DIRT_EXPORT ";
  } else {
    _if111 = "static ";
  }
  __auto_type vis = _if111;
  const char* _if112 = {0};
  if ((pending_exp == 1ULL)) {
    _if112 = fname;
  } else {
    _if112 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if112;
  __auto_type fwd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ");\n");
  const char* _if113 = {0};
  if (((dirt_str_eq(kw, "fn") && dirt_str_eq((nr).expr, "")) && fn_u__is_copy_type((tr).bty))) {
    _if113 = dirt_str_concat((syms).wasm_fwd, fwd);
  } else {
    _if113 = (syms).wasm_fwd;
  }
  __auto_type wfwd = _if113;
  const char* _if114 = {0};
  if (dirt_str_eq(fname, "main")) {
    _if114 = (tr).bty;
  } else {
    _if114 = (syms).main_ret;
  }
  __auto_type mret = _if114;
  __auto_type prev_ht = dirt_map_get_str((syms).struct_fields, "$host_tests");
  const char* _if116 = {0};
  if (dirt_str_eq(kw, "host_test")) {
  const char* _if115 = {0};
  if (dirt_str_eq(prev_ht, "")) {
    _if115 = fname;
  } else {
    _if115 = dirt_str_concat(dirt_str_concat(prev_ht, ","), fname);
  }
    _if116 = _if115;
  } else {
    _if116 = prev_ht;
  }
  __auto_type next_ht = _if116;
  SymTables _st117 = {0};
  _st117.eff_ret = (syms).eff_ret;
  _st117.eff_methods = (syms).eff_methods;
  _st117.layer_eff = (syms).layer_eff;
  _st117.layer_extern = (syms).layer_extern;
  _st117.fn_ret = dirt_map_insert((syms).fn_ret, fname, (uint64_t)(uintptr_t)((tr).bty));
  _st117.fn_needs = dirt_map_insert((syms).fn_needs, fname, (uint64_t)(uintptr_t)((nr).expr));
  _st117.fn_export = dirt_map_insert((syms).fn_export, fname, (uint64_t)(uintptr_t)(pending_exp));
  _st117.struct_fields = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert((syms).struct_fields, dirt_str_concat("$fn_ptys:", fname), (uint64_t)(uintptr_t)(dirt_map_get_str((pr).vtypes, "$ptys"))), dirt_str_concat("$fn_bpos:", fname), (uint64_t)(uintptr_t)(dirt_u64_to_str((uint64_t)(b_start)))), "$host_tests", (uint64_t)(uintptr_t)(next_ht)), "$pending_budget", (uint64_t)(uintptr_t)(""));
  _st117.enum_set = (syms).enum_set;
  _st117.c_types = (syms).c_types;
  _st117.c_effs = (syms).c_effs;
  _st117.c_fwd = dirt_str_concat((syms).c_fwd, fwd);
  _st117.wasm_fwd = wfwd;
  _st117.smt_sorts = (syms).smt_sorts;
  _st117.smt_ctors = (syms).smt_ctors;
  _st117.main_ret = mret;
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
    _if127 = _if125;
  } else {
  SymTables _st126 = {0};
  _st126.eff_ret = (syms).eff_ret;
  _st126.eff_methods = (syms).eff_methods;
  _st126.layer_eff = (syms).layer_eff;
  _st126.layer_extern = (syms).layer_extern;
  _st126.fn_ret = (syms).fn_ret;
  _st126.fn_needs = (syms).fn_needs;
  _st126.fn_export = (syms).fn_export;
  _st126.struct_fields = (syms).struct_fields;
  _st126.enum_set = (syms).enum_set;
  _st126.c_types = (syms).c_types;
  _st126.c_effs = (syms).c_effs;
  _st126.c_fwd = (syms).c_fwd;
  _st126.wasm_fwd = (syms).wasm_fwd;
  _st126.smt_sorts = (syms).smt_sorts;
  _st126.smt_ctors = (syms).smt_ctors;
  _st126.main_ret = (syms).main_ret;
  _st126.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected top-level declaration", "expected fn, struct, enum, effect, layer, law, or proof");
    _if127 = _st126;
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
  return _if136;
}

static const char* fn_u__host_fn_for(const char* lname, const char* mname) {
  const char* _if28 = {0};
  if ((dirt_str_eq(lname, "RealFs") && dirt_str_eq(mname, "read_file"))) {
    _if28 = "dirt_host_fs_read";
  } else {
  const char* _if27 = {0};
  if ((dirt_str_eq(lname, "RealFs") && dirt_str_eq(mname, "write_file"))) {
    _if27 = "dirt_host_fs_write";
  } else {
  const char* _if26 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_c"))) {
    _if26 = "dirt_host_compile_c";
  } else {
  const char* _if25 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_c_fast"))) {
    _if25 = "dirt_host_compile_c_fast";
  } else {
  const char* _if24 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "compile_wasm"))) {
    _if24 = "dirt_host_compile_wasm";
  } else {
  const char* _if23 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_z3"))) {
    _if23 = "dirt_host_run_z3";
  } else {
  const char* _if22 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_bin_out"))) {
    _if22 = "dirt_host_run_bin_out";
  } else {
  const char* _if21 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_bin_env"))) {
    _if21 = "dirt_host_run_bin_env";
  } else {
  const char* _if20 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "run_bin_stdin"))) {
    _if20 = "dirt_host_run_bin_stdin";
  } else {
  const char* _if19 = {0};
  if ((dirt_str_eq(lname, "RealProcess") && dirt_str_eq(mname, "git_mirror"))) {
    _if19 = "dirt_host_git_mirror";
  } else {
  const char* _if18 = {0};
  if ((dirt_str_eq(lname, "RealSqlite") && dirt_str_eq(mname, "exec"))) {
    _if18 = "dirt_host_sqlite_exec";
  } else {
  const char* _if17 = {0};
  if ((dirt_str_eq(lname, "RealArgs") && dirt_str_eq(mname, "arg"))) {
    _if17 = "dirt_host_arg";
  } else {
  const char* _if16 = {0};
  if ((dirt_str_eq(lname, "RealArgs") && dirt_str_eq(mname, "arg_count"))) {
    _if16 = "dirt_host_arg_count";
  } else {
  const char* _if15 = {0};
  if ((dirt_str_eq(lname, "RealIo") && dirt_str_eq(mname, "println"))) {
    _if15 = "dirt_host_println";
  } else {
  const char* _if14 = {0};
  if ((dirt_str_eq(lname, "RealIo") && dirt_str_eq(mname, "read_line"))) {
    _if14 = "dirt_host_read_line";
  } else {
  const char* _if13 = {0};
  if ((dirt_str_eq(lname, "RealClock") && dirt_str_eq(mname, "now"))) {
    _if13 = "dirt_host_clock_now";
  } else {
  const char* _if12 = {0};
  if ((dirt_str_eq(lname, "RealEnv") && dirt_str_eq(mname, "get"))) {
    _if12 = "dirt_host_env_get";
  } else {
  const char* _if11 = {0};
  if ((dirt_str_eq(lname, "RealCrypto") && dirt_str_eq(mname, "blake3"))) {
    _if11 = "dirt_blake3_hex";
  } else {
  const char* _if10 = {0};
  if ((dirt_str_eq(lname, "RealCrypto") && dirt_str_eq(mname, "sha256"))) {
    _if10 = "dirt_sha256_hex";
  } else {
  const char* _if9 = {0};
  if ((dirt_str_eq(lname, "RealCrypto") && dirt_str_eq(mname, "hmac_sha256"))) {
    _if9 = "dirt_hmac_sha256_hex";
  } else {
  const char* _if8 = {0};
  if ((dirt_str_eq(lname, "RealCrypto") && dirt_str_eq(mname, "random_u64"))) {
    _if8 = "dirt_host_random_u64";
  } else {
  const char* _if7 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "get"))) {
    _if7 = "dirt_host_http_get";
  } else {
  const char* _if6 = {0};
  if ((dirt_str_eq(lname, "RealHttp") && dirt_str_eq(mname, "serve_once"))) {
    _if6 = "dirt_host_http_serve_once";
  } else {
  const char* _if5 = {0};
  if ((dirt_str_eq(lname, "RealPg") && dirt_str_eq(mname, "exec"))) {
    _if5 = "dirt_host_pg_exec";
  } else {
  const char* _if4 = {0};
  if ((dirt_str_eq(lname, "RealTasks") && dirt_str_eq(mname, "chan_new"))) {
    _if4 = "dirt_host_chan_new";
  } else {
  const char* _if3 = {0};
  if ((dirt_str_eq(lname, "RealTasks") && dirt_str_eq(mname, "chan_send"))) {
    _if3 = "dirt_host_chan_send";
  } else {
  const char* _if2 = {0};
  if ((dirt_str_eq(lname, "RealTasks") && dirt_str_eq(mname, "chan_recv"))) {
    _if2 = "dirt_host_chan_recv";
  } else {
  const char* _if1 = {0};
  if ((dirt_str_eq(lname, "RealTasks") && dirt_str_eq(mname, "spawn_exec"))) {
    _if1 = "dirt_host_tasks_spawn_exec";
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
  return _if28;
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
  DirtMap* _if29 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
    _if29 = cg;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  DirtMap* _if28 = {0};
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
    _if28 = (DirtMap*){0};
  } else {
  DirtMap* _if27 = {0};
  if (dirt_str_eq(kw, "fn")) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  ExprRes _if10 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if10 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st9 = {0};
  _st9.pos = (tr).pos;
  _st9.stmts = "";
  _st9.expr = "";
  _st9.ty = "";
  _st9.counter = 0ULL;
  _st9.err = "";
    _if10 = _st9;
  }
  __auto_type nr = _if10;
  __auto_type b_start = ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL)));
  __auto_type b_end = fn_u__skip_braced(rem, ts, b_start, 1ULL);
  uint64_t _sa11 = (uint64_t)(b_end);
  uint64_t _sb12 = (uint64_t)(b_start);
  __auto_type callees = fn_u__collect_fn_callees(((uint64_t)((uint64_t)(((_sa11 < _sb12) ? (uint64_t)0 : (uint64_t)(_sa11 - _sb12))) + (uint64_t)(1ULL))), ts, b_start, b_end, fname, fn_ret, fn_u__empty_u64_map(), "");
  uint64_t _sa13 = (uint64_t)(rem);
  uint64_t _sb14 = (uint64_t)(1ULL);
  __auto_type _ta15 = ((_sa13 < _sb14) ? (uint64_t)0 : (uint64_t)(_sa13 - _sb14));
  __auto_type _ta16 = ts;
  __auto_type _ta17 = b_end;
  __auto_type _ta18 = fn_ret;
  __auto_type _ta19 = dirt_map_insert(cg, fname, (uint64_t)(uintptr_t)(callees));
  rem = _ta15;
  ts = _ta16;
  pos = _ta17;
  fn_ret = _ta18;
  cg = _ta19;
  goto _tco;
    _if27 = (DirtMap*){0};
  } else {
  uint64_t _sa20 = (uint64_t)(rem);
  uint64_t _sb21 = (uint64_t)(1ULL);
  __auto_type _ta22 = ((_sa20 < _sb21) ? (uint64_t)0 : (uint64_t)(_sa20 - _sb21));
  __auto_type _ta23 = ts;
  __auto_type _ta24 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta25 = fn_ret;
  __auto_type _ta26 = cg;
  rem = _ta22;
  ts = _ta23;
  pos = _ta24;
  fn_ret = _ta25;
  cg = _ta26;
  goto _tco;
    _if27 = (DirtMap*){0};
  }
    _if28 = _if27;
  }
    _if29 = _if28;
  }
  return _if29;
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
  ExprRes _if390 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "";
  _st1.ty = "";
  _st1.counter = counter;
  _st1.err = "SkipSmt";
    _if390 = _st1;
  } else {
  ExprRes _if389 = {0};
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
    _if389 = _if23;
  } else {
  ExprRes _if388 = {0};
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
    _if388 = _if38;
  } else {
  ExprRes _if387 = {0};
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
    _if387 = _if64;
  } else {
  ExprRes _if386 = {0};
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
    _if386 = _if79;
  } else {
  ExprRes _if385 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if238 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if236 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  ExprRes _if234 = {0};
  if ((((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL)))) == 5ULL) && fn_u__is_int_type(lhs_ty)) && (((((dirt_str_eq(mname, "to_u8") || dirt_str_eq(mname, "to_u32")) || dirt_str_eq(mname, "to_u64")) || dirt_str_eq(mname, "to_i64")) || dirt_str_eq(mname, "to_nat"))))) {
  __auto_type p_next = ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(2ULL)));
  ExprRes _if143 = {0};
  if (dirt_str_eq(mname, "to_u8")) {
  uint64_t _sa80 = (uint64_t)(fuel);
  uint64_t _sb81 = (uint64_t)(1ULL);
  __auto_type _ta82 = ((_sa80 < _sb81) ? (uint64_t)0 : (uint64_t)(_sa80 - _sb81));
  __auto_type _ta83 = 11ULL;
  __auto_type _ta84 = ts;
  __auto_type _ta85 = p_next;
  __auto_type _ta86 = syms;
  __auto_type _ta87 = vtypes;
  __auto_type _ta88 = counter;
  __auto_type _ta89 = dirt_str_concat(dirt_str_concat("(mod ", lhs_expr), " 256)");
  __auto_type _ta90 = "U8";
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
    _if143 = (ExprRes){0};
  } else {
  ExprRes _if142 = {0};
  if (dirt_str_eq(mname, "to_u32")) {
  uint64_t _sa92 = (uint64_t)(fuel);
  uint64_t _sb93 = (uint64_t)(1ULL);
  __auto_type _ta94 = ((_sa92 < _sb93) ? (uint64_t)0 : (uint64_t)(_sa92 - _sb93));
  __auto_type _ta95 = 11ULL;
  __auto_type _ta96 = ts;
  __auto_type _ta97 = p_next;
  __auto_type _ta98 = syms;
  __auto_type _ta99 = vtypes;
  __auto_type _ta100 = counter;
  __auto_type _ta101 = dirt_str_concat(dirt_str_concat("(mod ", lhs_expr), " 4294967296)");
  __auto_type _ta102 = "U32";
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
    _if142 = (ExprRes){0};
  } else {
  ExprRes _if141 = {0};
  if (dirt_str_eq(mname, "to_u64")) {
  uint64_t _sa104 = (uint64_t)(fuel);
  uint64_t _sb105 = (uint64_t)(1ULL);
  __auto_type _ta106 = ((_sa104 < _sb105) ? (uint64_t)0 : (uint64_t)(_sa104 - _sb105));
  __auto_type _ta107 = 11ULL;
  __auto_type _ta108 = ts;
  __auto_type _ta109 = p_next;
  __auto_type _ta110 = syms;
  __auto_type _ta111 = vtypes;
  __auto_type _ta112 = counter;
  __auto_type _ta113 = dirt_str_concat(dirt_str_concat("(mod ", lhs_expr), " 18446744073709551616)");
  __auto_type _ta114 = "U64";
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
    _if141 = (ExprRes){0};
  } else {
  ExprRes _if140 = {0};
  if (dirt_str_eq(mname, "to_i64")) {
  __auto_type e = dirt_str_concat(dirt_str_concat("(let ((_sm (mod ", lhs_expr), " 18446744073709551616))) (ite (>= _sm 9223372036854775808) (- _sm 18446744073709551616) _sm))");
  uint64_t _sa116 = (uint64_t)(fuel);
  uint64_t _sb117 = (uint64_t)(1ULL);
  __auto_type _ta118 = ((_sa116 < _sb117) ? (uint64_t)0 : (uint64_t)(_sa116 - _sb117));
  __auto_type _ta119 = 11ULL;
  __auto_type _ta120 = ts;
  __auto_type _ta121 = p_next;
  __auto_type _ta122 = syms;
  __auto_type _ta123 = vtypes;
  __auto_type _ta124 = counter;
  __auto_type _ta125 = e;
  __auto_type _ta126 = "I64";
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
    _if140 = (ExprRes){0};
  } else {
  uint64_t _sa128 = (uint64_t)(fuel);
  uint64_t _sb129 = (uint64_t)(1ULL);
  __auto_type _ta130 = ((_sa128 < _sb129) ? (uint64_t)0 : (uint64_t)(_sa128 - _sb129));
  __auto_type _ta131 = 11ULL;
  __auto_type _ta132 = ts;
  __auto_type _ta133 = p_next;
  __auto_type _ta134 = syms;
  __auto_type _ta135 = vtypes;
  __auto_type _ta136 = counter;
  __auto_type _ta137 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (< ", lhs_expr), " 0) 0 "), lhs_expr), ")");
  __auto_type _ta138 = "Nat";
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
    _if140 = (ExprRes){0};
  }
    _if141 = _if140;
  }
    _if142 = _if141;
  }
    _if143 = _if142;
  }
    _if234 = _if143;
  } else {
  uint64_t _sa144 = (uint64_t)(fuel);
  uint64_t _sb145 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa144 < _sb145) ? (uint64_t)0 : (uint64_t)(_sa144 - _sb145)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if233 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if233 = ar;
  } else {
  ExprRes _if232 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) != 5ULL)) {
  ExprRes _st146 = {0};
  _st146.pos = (ar).pos;
  _st146.stmts = "";
  _st146.expr = "";
  _st146.ty = "";
  _st146.counter = (ar).counter;
  _st146.err = "SkipSmt";
    _if232 = _st146;
  } else {
  ExprRes _if231 = {0};
  if ((fn_u__types_compat(lhs_ty, (ar).ty) == false)) {
  ExprRes _st147 = {0};
  _st147.pos = pos;
  _st147.stmts = "";
  _st147.expr = "";
  _st147.ty = "";
  _st147.counter = (ar).counter;
  _st147.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("method '", mname), "' operand type '"), (ar).ty), "' does not match receiver '"), lhs_ty), "'"), "");
    _if231 = _st147;
  } else {
  __auto_type r_ty = fn_u__resolve_concrete_ty(lhs_ty);
  const char* _if149 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if149 = "256";
  } else {
  const char* _if148 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if148 = "4294967296";
  } else {
    _if148 = "18446744073709551616";
  }
    _if149 = _if148;
  }
  __auto_type modulus = _if149;
  const char* _if151 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if151 = "255";
  } else {
  const char* _if150 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if150 = "4294967295";
  } else {
    _if150 = "18446744073709551615";
  }
    _if151 = _if150;
  }
  __auto_type maxv = _if151;
  ExprRes _if230 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ ", lhs_expr), " "), (ar).expr), ") "), modulus), ")");
  uint64_t _sa152 = (uint64_t)(fuel);
  uint64_t _sb153 = (uint64_t)(1ULL);
  __auto_type _ta154 = ((_sa152 < _sb153) ? (uint64_t)0 : (uint64_t)(_sa152 - _sb153));
  __auto_type _ta155 = 11ULL;
  __auto_type _ta156 = ts;
  __auto_type _ta157 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  __auto_type _ta158 = syms;
  __auto_type _ta159 = vtypes;
  __auto_type _ta160 = (ar).counter;
  __auto_type _ta161 = e;
  __auto_type _ta162 = r_ty;
  __auto_type _ta163 = "";
  fuel = _ta154;
  mode = _ta155;
  ts = _ta156;
  pos = _ta157;
  syms = _ta158;
  vtypes = _ta159;
  counter = _ta160;
  lhs_expr = _ta161;
  lhs_ty = _ta162;
  aux_s = _ta163;
  goto _tco;
    _if230 = (ExprRes){0};
  } else {
  ExprRes _if229 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(mod (+ (- ", lhs_expr), " "), (ar).expr), ") "), modulus), ") "), modulus), ")");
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
    _if229 = (ExprRes){0};
  } else {
  ExprRes _if228 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (> (+ ", lhs_expr), " "), (ar).expr), ") "), maxv), ") "), maxv), " (+ "), lhs_expr), " "), (ar).expr), "))");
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
    _if228 = (ExprRes){0};
  } else {
  ExprRes _if227 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (< (- ", lhs_expr), " "), (ar).expr), ") 0) 0 (- "), lhs_expr), " "), (ar).expr), "))");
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
    _if227 = (ExprRes){0};
  } else {
  ExprRes _if226 = {0};
  if (dirt_str_eq(mname, "wrap_div")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (= ", (ar).expr), " 0) 0 (div "), lhs_expr), " "), (ar).expr), "))");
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
    _if226 = (ExprRes){0};
  } else {
  ExprRes _if225 = {0};
  if (dirt_str_eq(mname, "wrap_rem")) {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite (= ", (ar).expr), " 0) 0 (mod "), lhs_expr), " "), (ar).expr), "))");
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
    _if225 = (ExprRes){0};
  } else {
  ExprRes _st224 = {0};
  _st224.pos = (ar).pos;
  _st224.stmts = "";
  _st224.expr = "";
  _st224.ty = "";
  _st224.counter = (ar).counter;
  _st224.err = "SkipSmt";
    _if225 = _st224;
  }
    _if226 = _if225;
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
    _if236 = _if234;
  } else {
  ExprRes _st235 = {0};
  _st235.pos = pos;
  _st235.stmts = "";
  _st235.expr = "";
  _st235.ty = "";
  _st235.counter = counter;
  _st235.err = "SkipSmt";
    _if236 = _st235;
  }
    _if238 = _if236;
  } else {
  ExprRes _st237 = {0};
  _st237.pos = pos;
  _st237.stmts = "";
  _st237.expr = lhs_expr;
  _st237.ty = lhs_ty;
  _st237.counter = counter;
  _st237.err = "";
    _if238 = _st237;
  }
    _if385 = _if238;
  } else {
  ExprRes _if384 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if257 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st239 = {0};
  _st239.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st239.stmts = "";
  _st239.expr = lhs_expr;
  _st239.ty = "";
  _st239.counter = counter;
  _st239.err = "";
    _if257 = _st239;
  } else {
  uint64_t _sa240 = (uint64_t)(fuel);
  uint64_t _sb241 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa240 < _sb241) ? (uint64_t)0 : (uint64_t)(_sa240 - _sb241)), 1ULL, ts, pos, syms, vtypes, counter, "", "", "");
  ExprRes _if256 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if256 = ar;
  } else {
  const char* _if242 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if242 = "";
  } else {
    _if242 = " ";
  }
  __auto_type sep = _if242;
  uint64_t _if243 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if243 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if243 = (ar).pos;
  }
  __auto_type p1 = _if243;
  uint64_t _sa244 = (uint64_t)(fuel);
  uint64_t _sb245 = (uint64_t)(1ULL);
  __auto_type _ta246 = ((_sa244 < _sb245) ? (uint64_t)0 : (uint64_t)(_sa244 - _sb245));
  __auto_type _ta247 = 13ULL;
  __auto_type _ta248 = ts;
  __auto_type _ta249 = p1;
  __auto_type _ta250 = syms;
  __auto_type _ta251 = vtypes;
  __auto_type _ta252 = (ar).counter;
  __auto_type _ta253 = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  __auto_type _ta254 = "";
  __auto_type _ta255 = "";
  fuel = _ta246;
  mode = _ta247;
  ts = _ta248;
  pos = _ta249;
  syms = _ta250;
  vtypes = _ta251;
  counter = _ta252;
  lhs_expr = _ta253;
  lhs_ty = _ta254;
  aux_s = _ta255;
  goto _tco;
    _if256 = (ExprRes){0};
  }
    _if257 = _if256;
  }
    _if384 = _if257;
  } else {
  ExprRes _if383 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if285 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st258 = {0};
  _st258.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st258.stmts = "";
  _st258.expr = lhs_expr;
  _st258.ty = lhs_ty;
  _st258.counter = counter;
  _st258.err = "";
    _if285 = _st258;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  ExprRes _if284 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  uint64_t _sa259 = (uint64_t)(fuel);
  uint64_t _sb260 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa259 < _sb260) ? (uint64_t)0 : (uint64_t)(_sa259 - _sb260)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if264 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if264 = br;
  } else {
  uint64_t _if261 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if261 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if261 = (br).pos;
  }
  __auto_type p1 = _if261;
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  const char* _if262 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if262 = (br).ty;
  } else {
    _if262 = lhs_ty;
  }
  __auto_type rty = _if262;
  ExprRes _st263 = {0};
  _st263.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st263.stmts = "";
  _st263.expr = closed;
  _st263.ty = rty;
  _st263.counter = 0ULL;
  _st263.err = "";
    _if264 = _st263;
  }
    _if284 = _if264;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa265 = (uint64_t)(fuel);
  uint64_t _sb266 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa265 < _sb266) ? (uint64_t)0 : (uint64_t)(_sa265 - _sb266)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if283 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if283 = br;
  } else {
  uint64_t _if267 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if267 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if267 = (br).pos;
  }
  __auto_type p1 = _if267;
  const char* _if268 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if268 = (br).ty;
  } else {
    _if268 = lhs_ty;
  }
  __auto_type rty = _if268;
  ExprRes _if282 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 7ULL)) {
  __auto_type closed = dirt_str_concat(dirt_str_concat(lhs_expr, (br).expr), fn_u__repeat_char(counter, ")", ""));
  ExprRes _st269 = {0};
  _st269.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st269.stmts = "";
  _st269.expr = closed;
  _st269.ty = rty;
  _st269.counter = 0ULL;
  _st269.err = "";
    _if282 = _st269;
  } else {
  __auto_type cond = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(= ", aux_s), " dt__"), p_tok), "__"), vname), ")");
  __auto_type piece = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", cond), " "), (br).expr), " ");
  uint64_t _sa270 = (uint64_t)(fuel);
  uint64_t _sb271 = (uint64_t)(1ULL);
  __auto_type _ta272 = ((_sa270 < _sb271) ? (uint64_t)0 : (uint64_t)(_sa270 - _sb271));
  __auto_type _ta273 = 15ULL;
  __auto_type _ta274 = ts;
  __auto_type _ta275 = p1;
  __auto_type _ta276 = syms;
  __auto_type _ta277 = vtypes;
  __auto_type _ta278 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta279 = dirt_str_concat(lhs_expr, piece);
  __auto_type _ta280 = rty;
  __auto_type _ta281 = aux_s;
  fuel = _ta272;
  mode = _ta273;
  ts = _ta274;
  pos = _ta275;
  syms = _ta276;
  vtypes = _ta277;
  counter = _ta278;
  lhs_expr = _ta279;
  lhs_ty = _ta280;
  aux_s = _ta281;
  goto _tco;
    _if282 = (ExprRes){0};
  }
    _if283 = _if282;
  }
    _if284 = _if283;
  }
    _if285 = _if284;
  }
    _if383 = _if285;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if382 = {0};
  if ((k == 2ULL)) {
  ExprRes _st286 = {0};
  _st286.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st286.stmts = "";
  _st286.expr = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  _st286.ty = "IntLit";
  _st286.counter = counter;
  _st286.err = "";
    _if382 = _st286;
  } else {
  ExprRes _if381 = {0};
  if ((k == 34ULL)) {
  ExprRes _st287 = {0};
  _st287.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st287.stmts = "";
  _st287.expr = txt;
  _st287.ty = "F64";
  _st287.counter = counter;
  _st287.err = "";
    _if381 = _st287;
  } else {
  ExprRes _if380 = {0};
  if ((k == 29ULL)) {
  uint64_t _sa288 = (uint64_t)(fuel);
  uint64_t _sb289 = (uint64_t)(1ULL);
  __auto_type ur = fn_u__emit_smt_expr(((_sa288 < _sb289) ? (uint64_t)0 : (uint64_t)(_sa288 - _sb289)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if291 = {0};
  if ((!dirt_str_eq((ur).err, ""))) {
    _if291 = ur;
  } else {
  ExprRes _st290 = {0};
  _st290.pos = (ur).pos;
  _st290.stmts = "";
  _st290.expr = dirt_str_concat(dirt_str_concat("(not ", (ur).expr), ")");
  _st290.ty = "Bool";
  _st290.counter = (ur).counter;
  _st290.err = "";
    _if291 = _st290;
  }
    _if380 = _if291;
  } else {
  ExprRes _if379 = {0};
  if ((k == 28ULL)) {
  ExprRes _st292 = {0};
  _st292.pos = pos;
  _st292.stmts = "";
  _st292.expr = "";
  _st292.ty = "";
  _st292.counter = counter;
  _st292.err = fn_u__fmt_diag("HoleInLaw", ts, pos, "typed hole ?name cannot inhabit a law", "replace hole with a concrete term");
    _if379 = _st292;
  } else {
  ExprRes _if378 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st293 = {0};
  _st293.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st293.stmts = "";
  _st293.expr = dirt_str_concat(dirt_str_concat("(- ", num), ")");
  _st293.ty = "I64";
  _st293.counter = counter;
  _st293.err = "";
    _if378 = _st293;
  } else {
  ExprRes _if377 = {0};
  if ((k == 4ULL)) {
  uint64_t _sa294 = (uint64_t)(fuel);
  uint64_t _sb295 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_smt_expr(((_sa294 < _sb295) ? (uint64_t)0 : (uint64_t)(_sa294 - _sb295)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if299 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if299 = ir;
  } else {
  ExprRes _if298 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st296 = {0};
  _st296.pos = (ir).pos;
  _st296.stmts = "";
  _st296.expr = "";
  _st296.ty = "";
  _st296.counter = (ir).counter;
  _st296.err = "SkipSmt";
    _if298 = _st296;
  } else {
  ExprRes _st297 = {0};
  _st297.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st297.stmts = "";
  _st297.expr = (ir).expr;
  _st297.ty = (ir).ty;
  _st297.counter = (ir).counter;
  _st297.err = "";
    _if298 = _st297;
  }
    _if299 = _if298;
  }
    _if377 = _if299;
  } else {
  ExprRes _if376 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa300 = (uint64_t)(fuel);
  uint64_t _sb301 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa300 < _sb301) ? (uint64_t)0 : (uint64_t)(_sa300 - _sb301)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if305 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if305 = br;
  } else {
  ExprRes _if304 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st302 = {0};
  _st302.pos = (br).pos;
  _st302.stmts = "";
  _st302.expr = "";
  _st302.ty = "";
  _st302.counter = (br).counter;
  _st302.err = "SkipSmt";
    _if304 = _st302;
  } else {
  ExprRes _st303 = {0};
  _st303.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st303.stmts = "";
  _st303.expr = (br).expr;
  _st303.ty = (br).ty;
  _st303.counter = (br).counter;
  _st303.err = "";
    _if304 = _st303;
  }
    _if305 = _if304;
  }
    _if376 = _if305;
  } else {
  ExprRes _if375 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st306 = {0};
  _st306.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st306.stmts = "";
  _st306.expr = txt;
  _st306.ty = "Bool";
  _st306.counter = counter;
  _st306.err = "";
    _if375 = _st306;
  } else {
  ExprRes _if374 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa307 = (uint64_t)(fuel);
  uint64_t _sb308 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_smt_expr(((_sa307 < _sb308) ? (uint64_t)0 : (uint64_t)(_sa307 - _sb308)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if320 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if320 = cr;
  } else {
  uint64_t _sa309 = (uint64_t)(fuel);
  uint64_t _sb310 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_smt_expr(((_sa309 < _sb310) ? (uint64_t)0 : (uint64_t)(_sa309 - _sb310)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vtypes, (cr).counter, "", "", "");
  ExprRes _if319 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if319 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if316 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa311 = (uint64_t)(fuel);
  uint64_t _sb312 = (uint64_t)(1ULL);
    _if316 = fn_u__emit_smt_expr(((_sa311 < _sb312) ? (uint64_t)0 : (uint64_t)(_sa311 - _sb312)), 3ULL, ts, p_else, syms, vtypes, (tr).counter, "", "", "");
  } else {
  uint64_t _sa313 = (uint64_t)(fuel);
  uint64_t _sb314 = (uint64_t)(1ULL);
  __auto_type ei = fn_u__emit_smt_expr(((_sa313 < _sb314) ? (uint64_t)0 : (uint64_t)(_sa313 - _sb314)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vtypes, (tr).counter, "", "", "");
  ExprRes _st315 = {0};
  _st315.pos = ((uint64_t)((uint64_t)((ei).pos) + (uint64_t)(1ULL)));
  _st315.stmts = "";
  _st315.expr = (ei).expr;
  _st315.ty = (ei).ty;
  _st315.counter = (ei).counter;
  _st315.err = (ei).err;
    _if316 = _st315;
  }
  __auto_type er = _if316;
  ExprRes _if318 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if318 = er;
  } else {
  __auto_type e = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(ite ", (cr).expr), " "), (tr).expr), " "), (er).expr), ")");
  ExprRes _st317 = {0};
  _st317.pos = (er).pos;
  _st317.stmts = "";
  _st317.expr = e;
  _st317.ty = (tr).ty;
  _st317.counter = (er).counter;
  _st317.err = "";
    _if318 = _st317;
  }
    _if319 = _if318;
  }
    _if320 = _if319;
  }
    _if374 = _if320;
  } else {
  ExprRes _if373 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa321 = (uint64_t)(fuel);
  uint64_t _sb322 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_smt_expr(((_sa321 < _sb322) ? (uint64_t)0 : (uint64_t)(_sa321 - _sb322)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if335 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if335 = sr;
  } else {
  uint64_t _sa323 = (uint64_t)(fuel);
  uint64_t _sb324 = (uint64_t)(1ULL);
  __auto_type _ta325 = ((_sa323 < _sb324) ? (uint64_t)0 : (uint64_t)(_sa323 - _sb324));
  __auto_type _ta326 = 15ULL;
  __auto_type _ta327 = ts;
  __auto_type _ta328 = ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL)));
  __auto_type _ta329 = syms;
  __auto_type _ta330 = vtypes;
  __auto_type _ta331 = 0ULL;
  __auto_type _ta332 = "";
  __auto_type _ta333 = "";
  __auto_type _ta334 = (sr).expr;
  fuel = _ta325;
  mode = _ta326;
  ts = _ta327;
  pos = _ta328;
  syms = _ta329;
  vtypes = _ta330;
  counter = _ta331;
  lhs_expr = _ta332;
  lhs_ty = _ta333;
  aux_s = _ta334;
  goto _tco;
    _if335 = (ExprRes){0};
  }
    _if373 = _if335;
  } else {
  ExprRes _if372 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  ExprRes _if341 = {0};
  if ((is_ext == 1ULL)) {
  ExprRes _st336 = {0};
  _st336.pos = pos;
  _st336.stmts = "";
  _st336.expr = "";
  _st336.ty = "";
  _st336.counter = counter;
  _st336.err = "ExternLayerInPure";
    _if341 = _st336;
  } else {
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type nvt = dirt_map_insert(vtypes, dirt_str_concat("$layer:", ename), (uint64_t)(uintptr_t)(lname));
  dirt_rc_retain(nvt);
  uint64_t _sa337 = (uint64_t)(fuel);
  uint64_t _sb338 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_smt_expr(((_sa337 < _sb338) ? (uint64_t)0 : (uint64_t)(_sa337 - _sb338)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, counter, "", "", "");
  ExprRes _if340 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if340 = br;
  } else {
  ExprRes _st339 = {0};
  _st339.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st339.stmts = "";
  _st339.expr = (br).expr;
  _st339.ty = (br).ty;
  _st339.counter = (br).counter;
  _st339.err = "";
    _if340 = _st339;
  }
    _if341 = _if340;
  }
    _if372 = _if341;
  } else {
  ExprRes _if371 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if369 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if344 = {0};
  if (dirt_map_contains((syms).enum_set, txt)) {
  ExprRes _st342 = {0};
  _st342.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st342.stmts = "";
  _st342.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat("dt__", txt), "__"), vname);
  _st342.ty = txt;
  _st342.counter = counter;
  _st342.err = "";
    _if344 = _st342;
  } else {
  ExprRes _st343 = {0};
  _st343.pos = pos;
  _st343.stmts = "";
  _st343.expr = "";
  _st343.ty = "";
  _st343.counter = counter;
  _st343.err = "SkipSmt";
    _if344 = _st343;
  }
    _if369 = _if344;
  } else {
  ExprRes _if368 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  __auto_type lname = dirt_map_get_str(vtypes, dirt_str_concat("$layer:", txt));
  ExprRes _if351 = {0};
  if (dirt_str_eq(lname, "")) {
  ExprRes _st345 = {0};
  _st345.pos = pos;
  _st345.stmts = "";
  _st345.expr = "";
  _st345.ty = "";
  _st345.counter = counter;
  _st345.err = "SkipSmt";
    _if351 = _st345;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa346 = (uint64_t)(fuel);
  uint64_t _sb347 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa346 < _sb347) ? (uint64_t)0 : (uint64_t)(_sa346 - _sb347)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if350 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if350 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  __auto_type sym = dirt_str_concat(dirt_str_concat(dirt_str_concat("lm__", lname), "__"), mname);
  const char* _if348 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if348 = sym;
  } else {
    _if348 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(", sym), " "), (ar).expr), ")");
  }
  __auto_type e = _if348;
  ExprRes _st349 = {0};
  _st349.pos = (ar).pos;
  _st349.stmts = "";
  _st349.expr = e;
  _st349.ty = rty;
  _st349.counter = (ar).counter;
  _st349.err = "";
    _if350 = _st349;
  }
    _if351 = _if350;
  }
    _if368 = _if351;
  } else {
  ExprRes _if367 = {0};
  if (((k1 == 4ULL) && dirt_map_contains((syms).fn_ret, txt))) {
  uint64_t _sa352 = (uint64_t)(fuel);
  uint64_t _sb353 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_smt_expr(((_sa352 < _sb353) ? (uint64_t)0 : (uint64_t)(_sa352 - _sb353)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "");
  ExprRes _if361 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if361 = ar;
  } else {
  ExprRes _if360 = {0};
  if ((((!dirt_str_eq(dirt_map_get_str((syms).fn_needs, txt), "")) && dirt_str_eq((ar).expr, "")) && dirt_map_contains((syms).struct_fields, dirt_str_concat("$fn_bpos:", txt)))) {
  __auto_type bpos = fn_u__str_to_u64(dirt_map_get_str((syms).struct_fields, dirt_str_concat("$fn_bpos:", txt)));
  uint64_t _sa354 = (uint64_t)(fuel);
  uint64_t _sb355 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_smt_expr(((_sa354 < _sb355) ? (uint64_t)0 : (uint64_t)(_sa354 - _sb355)), 0ULL, ts, bpos, syms, vtypes, (ar).counter, "", "", "");
  ExprRes _if357 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if357 = ir;
  } else {
  ExprRes _st356 = {0};
  _st356.pos = (ar).pos;
  _st356.stmts = "";
  _st356.expr = (ir).expr;
  _st356.ty = dirt_map_get_str((syms).fn_ret, txt);
  _st356.counter = (ir).counter;
  _st356.err = "";
    _if357 = _st356;
  }
    _if360 = _if357;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if358 = {0};
  if (dirt_str_eq((ar).expr, "")) {
    _if358 = dirt_str_concat("fn__", txt);
  } else {
    _if358 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(fn__", txt), " "), (ar).expr), ")");
  }
  __auto_type e = _if358;
  ExprRes _st359 = {0};
  _st359.pos = (ar).pos;
  _st359.stmts = "";
  _st359.expr = e;
  _st359.ty = rty;
  _st359.counter = (ar).counter;
  _st359.err = "";
    _if360 = _st359;
  }
    _if361 = _if360;
  }
    _if367 = _if361;
  } else {
  ExprRes _if366 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  ExprRes _st362 = {0};
  _st362.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st362.stmts = "";
  _st362.expr = dirt_str_concat("v__", txt);
  _st362.ty = dirt_map_get_str(vtypes, txt);
  _st362.counter = counter;
  _st362.err = "";
    _if366 = _st362;
  } else {
  ExprRes _if365 = {0};
  if (dirt_map_contains((syms).struct_fields, dirt_str_concat("$const:", txt))) {
  ExprRes _st363 = {0};
  _st363.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st363.stmts = "";
  _st363.expr = dirt_str_concat("const__", txt);
  _st363.ty = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$const:", txt));
  _st363.counter = counter;
  _st363.err = "";
    _if365 = _st363;
  } else {
  ExprRes _st364 = {0};
  _st364.pos = pos;
  _st364.stmts = "";
  _st364.expr = "";
  _st364.ty = "";
  _st364.counter = counter;
  _st364.err = "SkipSmt";
    _if365 = _st364;
  }
    _if366 = _if365;
  }
    _if367 = _if366;
  }
    _if368 = _if367;
  }
    _if369 = _if368;
  }
    _if371 = _if369;
  } else {
  ExprRes _st370 = {0};
  _st370.pos = pos;
  _st370.stmts = "";
  _st370.expr = "";
  _st370.ty = "";
  _st370.counter = counter;
  _st370.err = "SkipSmt";
    _if371 = _st370;
  }
    _if372 = _if371;
  }
    _if373 = _if372;
  }
    _if374 = _if373;
  }
    _if375 = _if374;
  }
    _if376 = _if375;
  }
    _if377 = _if376;
  }
    _if378 = _if377;
  }
    _if379 = _if378;
  }
    _if380 = _if379;
  }
    _if381 = _if380;
  }
    _if382 = _if381;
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
  return _if390;
}

static ExprRes fn_u__emit_expr(uint64_t fuel, uint64_t mode, TokStream ts, uint64_t pos, SymTables syms, DirtMap* vtypes, uint64_t counter, const char* lhs_expr, const char* lhs_ty, const char* lhs_stmts, const char* aux_s) {
_tco:;
  ExprRes _if1365 = {0};
  if ((fuel == 0ULL)) {
  ExprRes _st1 = {0};
  _st1.pos = pos;
  _st1.stmts = "";
  _st1.expr = "0";
  _st1.ty = "U64";
  _st1.counter = counter;
  _st1.err = "FuelExhausted";
    _if1365 = _st1;
  } else {
  ExprRes _if1364 = {0};
  if ((mode == 0ULL)) {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  ExprRes _if44 = {0};
  if (dirt_str_eq(kw, "let")) {
  __auto_type is_s0 = ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 26ULL) && ((dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))), "secret") || dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))), "public"))));
  __auto_type is_pub0 = ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))), "public"));
  uint64_t _if2 = {0};
  if (is_s0) {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  } else {
    _if2 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_r = _if2;
  __auto_type is_reuse = (dirt_array_get_u64((ts).kinds, p_r) == 24ULL);
  uint64_t _if3 = {0};
  if (is_reuse) {
    _if3 = ((uint64_t)((uint64_t)(p_r) + (uint64_t)(1ULL)));
  } else {
    _if3 = p_r;
  }
  __auto_type p_s1 = _if3;
  __auto_type is_s1 = ((dirt_array_get_u64((ts).kinds, p_s1) == 26ULL) && ((dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(1ULL)))), "secret") || dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(1ULL)))), "public"))));
  __auto_type is_pub1 = ((dirt_array_get_u64((ts).kinds, p_s1) == 26ULL) && dirt_str_eq(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(1ULL)))), "public"));
  uint64_t _if4 = {0};
  if (is_s1) {
    _if4 = ((uint64_t)((uint64_t)(p_s1) + (uint64_t)(2ULL)));
  } else {
    _if4 = p_s1;
  }
  __auto_type p_name = _if4;
  __auto_type is_pub = (is_pub0 || is_pub1);
  __auto_type is_sec = (((is_s0 || is_s1)) && (is_pub == false));
  __auto_type vname = dirt_array_get_str((ts).texts, p_name);
  __auto_type rhs_tok = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(p_name) + (uint64_t)(2ULL))));
  __auto_type rhs_sec = (is_sec || dirt_map_contains(vtypes, dirt_str_concat("$secret:", rhs_tok)));
  __auto_type rhs_pub = (is_pub && (rhs_sec == false));
  uint64_t _sa5 = (uint64_t)(fuel);
  uint64_t _sb6 = (uint64_t)(1ULL);
  __auto_type vr = fn_u__emit_expr(((_sa5 < _sb6) ? (uint64_t)0 : (uint64_t)(_sa5 - _sb6)), 1ULL, ts, ((uint64_t)((uint64_t)(p_name) + (uint64_t)(2ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if30 = {0};
  if ((!dirt_str_eq((vr).err, ""))) {
    _if30 = vr;
  } else {
  __auto_type vty = fn_u__resolve_concrete_ty((vr).ty);
  uint64_t _if7 = {0};
  if ((dirt_array_get_u64((ts).kinds, (vr).pos) == 13ULL)) {
    _if7 = ((uint64_t)((uint64_t)((vr).pos) + (uint64_t)(1ULL)));
  } else {
    _if7 = (vr).pos;
  }
  __auto_type p_body = _if7;
  ExprRes _if29 = {0};
  if ((dirt_str_starts_with(vname, "_") && dirt_str_starts_with(vty, "Result<"))) {
  ExprRes _st8 = {0};
  _st8.pos = p_name;
  _st8.stmts = "";
  _st8.expr = "0";
  _st8.ty = "U64";
  _st8.counter = (vr).counter;
  _st8.err = fn_u__fmt_diag("DroppedResult", ts, p_name, dirt_str_concat(dirt_str_concat("cannot discard Result '", vty), "' with '_' binding"), "handle with match or propagate with '?'");
    _if29 = _st8;
  } else {
  uint64_t _if11 = {0};
  if ((is_reuse || fn_u__is_copy_type(vty))) {
    _if11 = 0ULL;
  } else {
  __auto_type end_blk = fn_u__skip_braced(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, p_body, 1ULL);
  uint64_t _sa9 = (uint64_t)(end_blk);
  uint64_t _sb10 = (uint64_t)(p_body);
    _if11 = fn_u__count_var_uses(((uint64_t)((uint64_t)(((_sa9 < _sb10) ? (uint64_t)0 : (uint64_t)(_sa9 - _sb10))) + (uint64_t)(1ULL))), ts, p_body, end_blk, vname, 0ULL, 0ULL);
  }
  __auto_type uses = _if11;
  ExprRes _if28 = {0};
  if ((uses > 1ULL)) {
  ExprRes _st12 = {0};
  _st12.pos = p_name;
  _st12.stmts = "";
  _st12.expr = "0";
  _st12.ty = "U64";
  _st12.counter = (vr).counter;
  _st12.err = fn_u__fmt_diag("AffineMoveError", ts, p_name, dirt_str_concat(dirt_str_concat("non-copy binding '", vname), "' used more than once"), dirt_str_concat(dirt_str_concat("mark binding reusable with 'let +", vname), "'"));
    _if28 = _st12;
  } else {
  __auto_type is_shadow = dirt_map_contains(vtypes, vname);
  const char* _if13 = {0};
  if (is_shadow) {
    _if13 = dirt_str_concat("_sh", dirt_u64_to_str((uint64_t)((vr).counter)));
  } else {
    _if13 = vname;
  }
  __auto_type cname = _if13;
  uint64_t _if14 = {0};
  if (is_shadow) {
    _if14 = ((uint64_t)((uint64_t)((vr).counter) + (uint64_t)(1ULL)));
  } else {
    _if14 = (vr).counter;
  }
  __auto_type c_next = _if14;
  __auto_type is_rc_ty = ((((dirt_str_eq(vty, "Array") || dirt_str_starts_with(vty, "Array<")) || dirt_str_eq(vty, "Map")) || dirt_str_starts_with(vty, "Map<")) || dirt_str_eq(vty, "Bytes"));
  __auto_type vdecl = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((vr).stmts, "  __auto_type "), cname), " = "), (vr).expr), ";\n");
  const char* _if15 = {0};
  if ((is_reuse && is_rc_ty)) {
    _if15 = dirt_str_concat(dirt_str_concat("  dirt_rc_retain(", cname), ");\n");
  } else {
    _if15 = "";
  }
  __auto_type ret_stmt = _if15;
  __auto_type nvt0 = dirt_map_insert(vtypes, vname, (uint64_t)(uintptr_t)(vty));
  dirt_rc_retain(nvt0);
  DirtMap* _if16 = {0};
  if (dirt_str_eq(vname, dirt_map_get_str(vtypes, "$p0"))) {
    _if16 = dirt_map_insert(dirt_map_insert(nvt0, "$p0", (uint64_t)(uintptr_t)("")), dirt_str_concat("$nonzero:", vname), (uint64_t)(uintptr_t)(""));
  } else {
    _if16 = nvt0;
  }
  __auto_type nvt0b = _if16;
  dirt_rc_retain(nvt0b);
  DirtMap* _if18 = {0};
  if (rhs_sec) {
    _if18 = dirt_map_insert(nvt0b, dirt_str_concat("$secret:", vname), (uint64_t)(uintptr_t)("1"));
  } else {
  DirtMap* _if17 = {0};
  if (rhs_pub) {
    _if17 = dirt_map_insert(nvt0b, dirt_str_concat("$public:", vname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if17 = nvt0b;
  }
    _if18 = _if17;
  }
  __auto_type nvt_s = _if18;
  dirt_rc_retain(nvt_s);
  DirtMap* _if19 = {0};
  if (is_shadow) {
    _if19 = dirt_map_insert(nvt_s, dirt_str_concat("$cvar:", vname), (uint64_t)(uintptr_t)(cname));
  } else {
    _if19 = nvt_s;
  }
  __auto_type nvt1 = _if19;
  dirt_rc_retain(nvt1);
  DirtMap* _if20 = {0};
  if ((is_reuse || fn_u__is_copy_type(vty))) {
    _if20 = dirt_map_insert(nvt1, dirt_str_concat("$reuse:", vname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if20 = nvt1;
  }
  __auto_type nvt = _if20;
  dirt_rc_retain(nvt);
  uint64_t _sa21 = (uint64_t)(fuel);
  uint64_t _sb22 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa21 < _sb22) ? (uint64_t)0 : (uint64_t)(_sa21 - _sb22)), 0ULL, ts, p_body, syms, nvt, c_next, "", "", "", "");
  ExprRes _if27 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if27 = br;
  } else {
  ExprRes _if26 = {0};
  if ((((is_reuse && is_rc_ty) && fn_u__is_copy_type((br).ty)) && (dirt_str_contains((br).stmts, "goto _tco;") == false))) {
  __auto_type rv = dirt_str_concat("_rv", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type is_fresh = ((dirt_str_eq((vr).expr, "dirt_array_new()") || dirt_str_eq((vr).expr, "dirt_map_new()")) || dirt_str_starts_with((vr).expr, "dirt_bytes_from_str("));
  const char* _if23 = {0};
  if (is_fresh) {
    _if23 = dirt_str_concat(dirt_str_concat("  dirt_rc_release(", cname), ");\n");
  } else {
    _if23 = "";
  }
  __auto_type rel2 = _if23;
  __auto_type full_st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vdecl, ret_stmt), (br).stmts), "  __auto_type "), rv), " = "), (br).expr), ";\n"), "  dirt_rc_release("), cname), ");\n"), rel2);
  ExprRes _st24 = {0};
  _st24.pos = (br).pos;
  _st24.stmts = full_st;
  _st24.expr = rv;
  _st24.ty = (br).ty;
  _st24.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  _st24.err = "";
    _if26 = _st24;
  } else {
  ExprRes _st25 = {0};
  _st25.pos = (br).pos;
  _st25.stmts = dirt_str_concat(dirt_str_concat(vdecl, ret_stmt), (br).stmts);
  _st25.expr = (br).expr;
  _st25.ty = (br).ty;
  _st25.counter = (br).counter;
  _st25.err = (br).err;
    _if26 = _st25;
  }
    _if27 = _if26;
  }
    _if28 = _if27;
  }
    _if29 = _if28;
  }
    _if30 = _if29;
  }
    _if44 = _if30;
  } else {
  uint64_t _sa31 = (uint64_t)(fuel);
  uint64_t _sb32 = (uint64_t)(1ULL);
  __auto_type _ta33 = ((_sa31 < _sb32) ? (uint64_t)0 : (uint64_t)(_sa31 - _sb32));
  __auto_type _ta34 = 1ULL;
  __auto_type _ta35 = ts;
  __auto_type _ta36 = pos;
  __auto_type _ta37 = syms;
  __auto_type _ta38 = vtypes;
  __auto_type _ta39 = counter;
  __auto_type _ta40 = "";
  __auto_type _ta41 = "";
  __auto_type _ta42 = "";
  __auto_type _ta43 = "";
  fuel = _ta33;
  mode = _ta34;
  ts = _ta35;
  pos = _ta36;
  syms = _ta37;
  vtypes = _ta38;
  counter = _ta39;
  lhs_expr = _ta40;
  lhs_ty = _ta41;
  lhs_stmts = _ta42;
  aux_s = _ta43;
  goto _tco;
    _if44 = (ExprRes){0};
  }
    _if1364 = _if44;
  } else {
  ExprRes _if1363 = {0};
  if ((mode == 1ULL)) {
  uint64_t _sa45 = (uint64_t)(fuel);
  uint64_t _sb46 = (uint64_t)(1ULL);
  __auto_type lr = fn_u__emit_expr(((_sa45 < _sb46) ? (uint64_t)0 : (uint64_t)(_sa45 - _sb46)), 2ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if60 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
    _if60 = lr;
  } else {
  uint64_t _sa47 = (uint64_t)(fuel);
  uint64_t _sb48 = (uint64_t)(1ULL);
  __auto_type _ta49 = ((_sa47 < _sb48) ? (uint64_t)0 : (uint64_t)(_sa47 - _sb48));
  __auto_type _ta50 = 10ULL;
  __auto_type _ta51 = ts;
  __auto_type _ta52 = (lr).pos;
  __auto_type _ta53 = syms;
  __auto_type _ta54 = vtypes;
  __auto_type _ta55 = (lr).counter;
  __auto_type _ta56 = (lr).expr;
  __auto_type _ta57 = (lr).ty;
  __auto_type _ta58 = (lr).stmts;
  __auto_type _ta59 = "1";
  fuel = _ta49;
  mode = _ta50;
  ts = _ta51;
  pos = _ta52;
  syms = _ta53;
  vtypes = _ta54;
  counter = _ta55;
  lhs_expr = _ta56;
  lhs_ty = _ta57;
  lhs_stmts = _ta58;
  aux_s = _ta59;
  goto _tco;
    _if60 = (ExprRes){0};
  }
    _if1363 = _if60;
  } else {
  ExprRes _if1362 = {0};
  if ((mode == 10ULL)) {
  __auto_type min_p = fn_u__str_to_u64(aux_s);
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type prec = fn_u__binop_prec(k);
  ExprRes _if85 = {0};
  if (((prec >= min_p) && (prec > 0ULL))) {
  uint64_t _sa61 = (uint64_t)(fuel);
  uint64_t _sb62 = (uint64_t)(1ULL);
  __auto_type rr = fn_u__emit_expr(((_sa61 < _sb62) ? (uint64_t)0 : (uint64_t)(_sa61 - _sb62)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if83 = {0};
  if ((!dirt_str_eq((rr).err, ""))) {
    _if83 = rr;
  } else {
  __auto_type next_min = ((uint64_t)((uint64_t)(prec) + (uint64_t)(1ULL)));
  uint64_t _sa63 = (uint64_t)(fuel);
  uint64_t _sb64 = (uint64_t)(1ULL);
  __auto_type rr2 = fn_u__emit_expr(((_sa63 < _sb64) ? (uint64_t)0 : (uint64_t)(_sa63 - _sb64)), 10ULL, ts, (rr).pos, syms, vtypes, (rr).counter, (rr).expr, (rr).ty, (rr).stmts, dirt_u64_to_str((uint64_t)(next_min)));
  ExprRes _if82 = {0};
  if ((!dirt_str_eq((rr2).err, ""))) {
    _if82 = rr2;
  } else {
  ExprRes _if81 = {0};
  if (fn_u__check_binop_ok(k, lhs_ty, (rr2).ty)) {
  __auto_type is_en = (dirt_map_contains((syms).enum_set, lhs_ty) || dirt_map_contains((syms).enum_set, (rr2).ty));
  __auto_type comb = fn_u__emit_binop_c(k, lhs_expr, lhs_ty, (rr2).expr, (rr2).ty, is_en);
  const char* _if65 = {0};
  if ((k == 24ULL)) {
    _if65 = "Nat";
  } else {
    _if65 = "Bool";
  }
  __auto_type rty = _if65;
  uint64_t _sa66 = (uint64_t)(fuel);
  uint64_t _sb67 = (uint64_t)(1ULL);
  __auto_type _ta68 = ((_sa66 < _sb67) ? (uint64_t)0 : (uint64_t)(_sa66 - _sb67));
  __auto_type _ta69 = 10ULL;
  __auto_type _ta70 = ts;
  __auto_type _ta71 = (rr2).pos;
  __auto_type _ta72 = syms;
  __auto_type _ta73 = vtypes;
  __auto_type _ta74 = (rr2).counter;
  __auto_type _ta75 = comb;
  __auto_type _ta76 = rty;
  __auto_type _ta77 = dirt_str_concat(lhs_stmts, (rr2).stmts);
  __auto_type _ta78 = aux_s;
  fuel = _ta68;
  mode = _ta69;
  ts = _ta70;
  pos = _ta71;
  syms = _ta72;
  vtypes = _ta73;
  counter = _ta74;
  lhs_expr = _ta75;
  lhs_ty = _ta76;
  lhs_stmts = _ta77;
  aux_s = _ta78;
  goto _tco;
    _if81 = (ExprRes){0};
  } else {
  const char* _if79 = {0};
  if ((k == 24ULL)) {
    _if79 = "bare '+' is only for Nat; use .wrap_add(), .sat_add(), or .checked_add()";
  } else {
    _if79 = "use explicit conversion (.to_u8/.to_u32/.to_u64/.to_i64)";
  }
  __auto_type hint = _if79;
  ExprRes _st80 = {0};
  _st80.pos = pos;
  _st80.stmts = "";
  _st80.expr = "0";
  _st80.ty = "U64";
  _st80.counter = (rr2).counter;
  _st80.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("incompatible binary operand types '", lhs_ty), "' and '"), (rr2).ty), "'"), hint);
    _if81 = _st80;
  }
    _if82 = _if81;
  }
    _if83 = _if82;
  }
    _if85 = _if83;
  } else {
  ExprRes _st84 = {0};
  _st84.pos = pos;
  _st84.stmts = lhs_stmts;
  _st84.expr = lhs_expr;
  _st84.ty = lhs_ty;
  _st84.counter = counter;
  _st84.err = "";
    _if85 = _st84;
  }
    _if1362 = _if85;
  } else {
  ExprRes _if1361 = {0};
  if ((mode == 2ULL)) {
  uint64_t _sa86 = (uint64_t)(fuel);
  uint64_t _sb87 = (uint64_t)(1ULL);
  __auto_type pr = fn_u__emit_expr(((_sa86 < _sb87) ? (uint64_t)0 : (uint64_t)(_sa86 - _sb87)), 3ULL, ts, pos, syms, vtypes, counter, "", "", "", "");
  ExprRes _if101 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if101 = pr;
  } else {
  uint64_t _sa88 = (uint64_t)(fuel);
  uint64_t _sb89 = (uint64_t)(1ULL);
  __auto_type _ta90 = ((_sa88 < _sb89) ? (uint64_t)0 : (uint64_t)(_sa88 - _sb89));
  __auto_type _ta91 = 11ULL;
  __auto_type _ta92 = ts;
  __auto_type _ta93 = (pr).pos;
  __auto_type _ta94 = syms;
  __auto_type _ta95 = vtypes;
  __auto_type _ta96 = (pr).counter;
  __auto_type _ta97 = (pr).expr;
  __auto_type _ta98 = (pr).ty;
  __auto_type _ta99 = (pr).stmts;
  __auto_type _ta100 = "";
  fuel = _ta90;
  mode = _ta91;
  ts = _ta92;
  pos = _ta93;
  syms = _ta94;
  vtypes = _ta95;
  counter = _ta96;
  lhs_expr = _ta97;
  lhs_ty = _ta98;
  lhs_stmts = _ta99;
  aux_s = _ta100;
  goto _tco;
    _if101 = (ExprRes){0};
  }
    _if1361 = _if101;
  } else {
  ExprRes _if1360 = {0};
  if ((mode == 11ULL)) {
  ExprRes _if851 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 14ULL)) {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type p_after_m = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  ExprRes _if829 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_m) == 4ULL)) {
  uint64_t _sa102 = (uint64_t)(fuel);
  uint64_t _sb103 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa102 < _sb103) ? (uint64_t)0 : (uint64_t)(_sa102 - _sb103)), 12ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if815 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if815 = ar;
  } else {
  __auto_type st = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type a0 = (ar).expr;
  __auto_type a1 = (ar).ty;
  ExprRes _if814 = {0};
  if (dirt_str_eq(mname, "len")) {
  const char* _if107 = {0};
  if (dirt_str_eq(lhs_ty, "String")) {
    _if107 = dirt_str_concat(dirt_str_concat("dirt_str_len(", lhs_expr), ")");
  } else {
  const char* _if106 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if106 = dirt_str_concat(dirt_str_concat("dirt_map_len(", lhs_expr), ")");
  } else {
  const char* _if105 = {0};
  if (dirt_str_eq(lhs_ty, "Bytes")) {
    _if105 = dirt_str_concat(dirt_str_concat("dirt_bytes_len(", lhs_expr), ")");
  } else {
  const char* _if104 = {0};
  if (dirt_str_eq(lhs_ty, "StrBuf")) {
    _if104 = dirt_str_concat(dirt_str_concat("dirt_strbuf_len(", lhs_expr), ")");
  } else {
    _if104 = dirt_str_concat(dirt_str_concat("dirt_array_len(", lhs_expr), ")");
  }
    _if105 = _if104;
  }
    _if106 = _if105;
  }
    _if107 = _if106;
  }
  __auto_type call = _if107;
  uint64_t _sa108 = (uint64_t)(fuel);
  uint64_t _sb109 = (uint64_t)(1ULL);
  __auto_type _ta110 = ((_sa108 < _sb109) ? (uint64_t)0 : (uint64_t)(_sa108 - _sb109));
  __auto_type _ta111 = 11ULL;
  __auto_type _ta112 = ts;
  __auto_type _ta113 = (ar).pos;
  __auto_type _ta114 = syms;
  __auto_type _ta115 = vtypes;
  __auto_type _ta116 = (ar).counter;
  __auto_type _ta117 = call;
  __auto_type _ta118 = "U64";
  __auto_type _ta119 = st;
  __auto_type _ta120 = "";
  fuel = _ta110;
  mode = _ta111;
  ts = _ta112;
  pos = _ta113;
  syms = _ta114;
  vtypes = _ta115;
  counter = _ta116;
  lhs_expr = _ta117;
  lhs_ty = _ta118;
  lhs_stmts = _ta119;
  aux_s = _ta120;
  goto _tco;
    _if814 = (ExprRes){0};
  } else {
  ExprRes _if813 = {0};
  if ((dirt_str_eq(lhs_ty, "StrBuf") && ((dirt_str_eq(mname, "push") || dirt_str_eq(mname, "finish"))))) {
  ExprRes _if147 = {0};
  if (dirt_str_eq(mname, "push")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_strbuf_push(", lhs_expr), ", "), a0), ")");
  uint64_t _sa121 = (uint64_t)(fuel);
  uint64_t _sb122 = (uint64_t)(1ULL);
  __auto_type _ta123 = ((_sa121 < _sb122) ? (uint64_t)0 : (uint64_t)(_sa121 - _sb122));
  __auto_type _ta124 = 11ULL;
  __auto_type _ta125 = ts;
  __auto_type _ta126 = (ar).pos;
  __auto_type _ta127 = syms;
  __auto_type _ta128 = vtypes;
  __auto_type _ta129 = (ar).counter;
  __auto_type _ta130 = call;
  __auto_type _ta131 = "StrBuf";
  __auto_type _ta132 = st;
  __auto_type _ta133 = "";
  fuel = _ta123;
  mode = _ta124;
  ts = _ta125;
  pos = _ta126;
  syms = _ta127;
  vtypes = _ta128;
  counter = _ta129;
  lhs_expr = _ta130;
  lhs_ty = _ta131;
  lhs_stmts = _ta132;
  aux_s = _ta133;
  goto _tco;
    _if147 = (ExprRes){0};
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_strbuf_finish(", lhs_expr), ")");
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
  __auto_type _ta144 = "String";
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
    _if147 = (ExprRes){0};
  }
    _if813 = _if147;
  } else {
  ExprRes _if812 = {0};
  if ((dirt_str_eq(mname, "is_valid_utf8") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_is_valid_utf8(", lhs_expr), ")");
  uint64_t _sa148 = (uint64_t)(fuel);
  uint64_t _sb149 = (uint64_t)(1ULL);
  __auto_type _ta150 = ((_sa148 < _sb149) ? (uint64_t)0 : (uint64_t)(_sa148 - _sb149));
  __auto_type _ta151 = 11ULL;
  __auto_type _ta152 = ts;
  __auto_type _ta153 = (ar).pos;
  __auto_type _ta154 = syms;
  __auto_type _ta155 = vtypes;
  __auto_type _ta156 = (ar).counter;
  __auto_type _ta157 = call;
  __auto_type _ta158 = "Bool";
  __auto_type _ta159 = st;
  __auto_type _ta160 = "";
  fuel = _ta150;
  mode = _ta151;
  ts = _ta152;
  pos = _ta153;
  syms = _ta154;
  vtypes = _ta155;
  counter = _ta156;
  lhs_expr = _ta157;
  lhs_ty = _ta158;
  lhs_stmts = _ta159;
  aux_s = _ta160;
  goto _tco;
    _if812 = (ExprRes){0};
  } else {
  ExprRes _if811 = {0};
  if ((dirt_str_eq(mname, "blake3") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_blake3_hex(", lhs_expr), ")");
  uint64_t _sa161 = (uint64_t)(fuel);
  uint64_t _sb162 = (uint64_t)(1ULL);
  __auto_type _ta163 = ((_sa161 < _sb162) ? (uint64_t)0 : (uint64_t)(_sa161 - _sb162));
  __auto_type _ta164 = 11ULL;
  __auto_type _ta165 = ts;
  __auto_type _ta166 = (ar).pos;
  __auto_type _ta167 = syms;
  __auto_type _ta168 = vtypes;
  __auto_type _ta169 = (ar).counter;
  __auto_type _ta170 = call;
  __auto_type _ta171 = "String";
  __auto_type _ta172 = st;
  __auto_type _ta173 = "";
  fuel = _ta163;
  mode = _ta164;
  ts = _ta165;
  pos = _ta166;
  syms = _ta167;
  vtypes = _ta168;
  counter = _ta169;
  lhs_expr = _ta170;
  lhs_ty = _ta171;
  lhs_stmts = _ta172;
  aux_s = _ta173;
  goto _tco;
    _if811 = (ExprRes){0};
  } else {
  ExprRes _if810 = {0};
  if ((dirt_str_eq(mname, "trim") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_trim(", lhs_expr), ")");
  uint64_t _sa174 = (uint64_t)(fuel);
  uint64_t _sb175 = (uint64_t)(1ULL);
  __auto_type _ta176 = ((_sa174 < _sb175) ? (uint64_t)0 : (uint64_t)(_sa174 - _sb175));
  __auto_type _ta177 = 11ULL;
  __auto_type _ta178 = ts;
  __auto_type _ta179 = (ar).pos;
  __auto_type _ta180 = syms;
  __auto_type _ta181 = vtypes;
  __auto_type _ta182 = (ar).counter;
  __auto_type _ta183 = call;
  __auto_type _ta184 = "String";
  __auto_type _ta185 = st;
  __auto_type _ta186 = "";
  fuel = _ta176;
  mode = _ta177;
  ts = _ta178;
  pos = _ta179;
  syms = _ta180;
  vtypes = _ta181;
  counter = _ta182;
  lhs_expr = _ta183;
  lhs_ty = _ta184;
  lhs_stmts = _ta185;
  aux_s = _ta186;
  goto _tco;
    _if810 = (ExprRes){0};
  } else {
  ExprRes _if809 = {0};
  if ((dirt_str_eq(mname, "replace") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_replace(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa187 = (uint64_t)(fuel);
  uint64_t _sb188 = (uint64_t)(1ULL);
  __auto_type _ta189 = ((_sa187 < _sb188) ? (uint64_t)0 : (uint64_t)(_sa187 - _sb188));
  __auto_type _ta190 = 11ULL;
  __auto_type _ta191 = ts;
  __auto_type _ta192 = (ar).pos;
  __auto_type _ta193 = syms;
  __auto_type _ta194 = vtypes;
  __auto_type _ta195 = (ar).counter;
  __auto_type _ta196 = call;
  __auto_type _ta197 = "String";
  __auto_type _ta198 = st;
  __auto_type _ta199 = "";
  fuel = _ta189;
  mode = _ta190;
  ts = _ta191;
  pos = _ta192;
  syms = _ta193;
  vtypes = _ta194;
  counter = _ta195;
  lhs_expr = _ta196;
  lhs_ty = _ta197;
  lhs_stmts = _ta198;
  aux_s = _ta199;
  goto _tco;
    _if809 = (ExprRes){0};
  } else {
  ExprRes _if808 = {0};
  if ((dirt_str_eq(mname, "split") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_split(", lhs_expr), ", "), a0), ")");
  uint64_t _sa200 = (uint64_t)(fuel);
  uint64_t _sb201 = (uint64_t)(1ULL);
  __auto_type _ta202 = ((_sa200 < _sb201) ? (uint64_t)0 : (uint64_t)(_sa200 - _sb201));
  __auto_type _ta203 = 11ULL;
  __auto_type _ta204 = ts;
  __auto_type _ta205 = (ar).pos;
  __auto_type _ta206 = syms;
  __auto_type _ta207 = vtypes;
  __auto_type _ta208 = (ar).counter;
  __auto_type _ta209 = call;
  __auto_type _ta210 = "Array<String>";
  __auto_type _ta211 = st;
  __auto_type _ta212 = "";
  fuel = _ta202;
  mode = _ta203;
  ts = _ta204;
  pos = _ta205;
  syms = _ta206;
  vtypes = _ta207;
  counter = _ta208;
  lhs_expr = _ta209;
  lhs_ty = _ta210;
  lhs_stmts = _ta211;
  aux_s = _ta212;
  goto _tco;
    _if808 = (ExprRes){0};
  } else {
  ExprRes _if807 = {0};
  if ((dirt_str_eq(mname, "parse_u64") && dirt_str_eq(lhs_ty, "String"))) {
  __auto_type ov = dirt_str_concat("_pu", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__U64 "), ov), " = {0}; { uint64_t _pv = 0; if (dirt_str_parse_u64("), lhs_expr), ", &_pv)) { "), ov), ".is_some = true; "), ov), ".val = _pv; } }\n");
  uint64_t _sa213 = (uint64_t)(fuel);
  uint64_t _sb214 = (uint64_t)(1ULL);
  __auto_type _ta215 = ((_sa213 < _sb214) ? (uint64_t)0 : (uint64_t)(_sa213 - _sb214));
  __auto_type _ta216 = 11ULL;
  __auto_type _ta217 = ts;
  __auto_type _ta218 = (ar).pos;
  __auto_type _ta219 = syms;
  __auto_type _ta220 = vtypes;
  __auto_type _ta221 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta222 = ov;
  __auto_type _ta223 = "Option<U64>";
  __auto_type _ta224 = st2;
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
    _if807 = (ExprRes){0};
  } else {
  ExprRes _if806 = {0};
  if ((dirt_str_eq(mname, "byte_at") && dirt_str_eq(lhs_ty, "Bytes"))) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_bytes_byte_at(", lhs_expr), ", "), a0), ")");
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
  __auto_type _ta236 = "U8";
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
    _if806 = (ExprRes){0};
  } else {
  ExprRes _if805 = {0};
  if ((fn_u__is_int_type(lhs_ty) && (((((dirt_str_eq(mname, "to_u8") || dirt_str_eq(mname, "to_u32")) || dirt_str_eq(mname, "to_u64")) || dirt_str_eq(mname, "to_i64")) || dirt_str_eq(mname, "to_nat"))))) {
  ExprRes _if307 = {0};
  if (dirt_str_eq(mname, "to_u8")) {
  uint64_t _sa239 = (uint64_t)(fuel);
  uint64_t _sb240 = (uint64_t)(1ULL);
  __auto_type _ta241 = ((_sa239 < _sb240) ? (uint64_t)0 : (uint64_t)(_sa239 - _sb240));
  __auto_type _ta242 = 11ULL;
  __auto_type _ta243 = ts;
  __auto_type _ta244 = (ar).pos;
  __auto_type _ta245 = syms;
  __auto_type _ta246 = vtypes;
  __auto_type _ta247 = (ar).counter;
  __auto_type _ta248 = dirt_str_concat(dirt_str_concat("((uint8_t)(", lhs_expr), "))");
  __auto_type _ta249 = "U8";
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
    _if307 = (ExprRes){0};
  } else {
  ExprRes _if306 = {0};
  if (dirt_str_eq(mname, "to_u32")) {
  uint64_t _sa252 = (uint64_t)(fuel);
  uint64_t _sb253 = (uint64_t)(1ULL);
  __auto_type _ta254 = ((_sa252 < _sb253) ? (uint64_t)0 : (uint64_t)(_sa252 - _sb253));
  __auto_type _ta255 = 11ULL;
  __auto_type _ta256 = ts;
  __auto_type _ta257 = (ar).pos;
  __auto_type _ta258 = syms;
  __auto_type _ta259 = vtypes;
  __auto_type _ta260 = (ar).counter;
  __auto_type _ta261 = dirt_str_concat(dirt_str_concat("((uint32_t)(", lhs_expr), "))");
  __auto_type _ta262 = "U32";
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
    _if306 = (ExprRes){0};
  } else {
  ExprRes _if305 = {0};
  if (dirt_str_eq(mname, "to_u64")) {
  uint64_t _sa265 = (uint64_t)(fuel);
  uint64_t _sb266 = (uint64_t)(1ULL);
  __auto_type _ta267 = ((_sa265 < _sb266) ? (uint64_t)0 : (uint64_t)(_sa265 - _sb266));
  __auto_type _ta268 = 11ULL;
  __auto_type _ta269 = ts;
  __auto_type _ta270 = (ar).pos;
  __auto_type _ta271 = syms;
  __auto_type _ta272 = vtypes;
  __auto_type _ta273 = (ar).counter;
  __auto_type _ta274 = dirt_str_concat(dirt_str_concat("((uint64_t)(", lhs_expr), "))");
  __auto_type _ta275 = "U64";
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
    _if305 = (ExprRes){0};
  } else {
  ExprRes _if304 = {0};
  if (dirt_str_eq(mname, "to_i64")) {
  uint64_t _sa278 = (uint64_t)(fuel);
  uint64_t _sb279 = (uint64_t)(1ULL);
  __auto_type _ta280 = ((_sa278 < _sb279) ? (uint64_t)0 : (uint64_t)(_sa278 - _sb279));
  __auto_type _ta281 = 11ULL;
  __auto_type _ta282 = ts;
  __auto_type _ta283 = (ar).pos;
  __auto_type _ta284 = syms;
  __auto_type _ta285 = vtypes;
  __auto_type _ta286 = (ar).counter;
  __auto_type _ta287 = dirt_str_concat(dirt_str_concat("((int64_t)(", lhs_expr), "))");
  __auto_type _ta288 = "I64";
  __auto_type _ta289 = st;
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
    _if304 = (ExprRes){0};
  } else {
  uint64_t _sa291 = (uint64_t)(fuel);
  uint64_t _sb292 = (uint64_t)(1ULL);
  __auto_type _ta293 = ((_sa291 < _sb292) ? (uint64_t)0 : (uint64_t)(_sa291 - _sb292));
  __auto_type _ta294 = 11ULL;
  __auto_type _ta295 = ts;
  __auto_type _ta296 = (ar).pos;
  __auto_type _ta297 = syms;
  __auto_type _ta298 = vtypes;
  __auto_type _ta299 = (ar).counter;
  __auto_type _ta300 = dirt_str_concat(dirt_str_concat("((uint64_t)(", lhs_expr), "))");
  __auto_type _ta301 = "Nat";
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
    _if304 = (ExprRes){0};
  }
    _if305 = _if304;
  }
    _if306 = _if305;
  }
    _if307 = _if306;
  }
    _if805 = _if307;
  } else {
  ExprRes _if804 = {0};
  if (dirt_str_eq(mname, "concat")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_concat(", lhs_expr), ", "), a0), ")");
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
  __auto_type _ta318 = "String";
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
    _if804 = (ExprRes){0};
  } else {
  ExprRes _if803 = {0};
  if (dirt_str_eq(mname, "slice")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_slice(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa321 = (uint64_t)(fuel);
  uint64_t _sb322 = (uint64_t)(1ULL);
  __auto_type _ta323 = ((_sa321 < _sb322) ? (uint64_t)0 : (uint64_t)(_sa321 - _sb322));
  __auto_type _ta324 = 11ULL;
  __auto_type _ta325 = ts;
  __auto_type _ta326 = (ar).pos;
  __auto_type _ta327 = syms;
  __auto_type _ta328 = vtypes;
  __auto_type _ta329 = (ar).counter;
  __auto_type _ta330 = call;
  __auto_type _ta331 = "String";
  __auto_type _ta332 = st;
  __auto_type _ta333 = "";
  fuel = _ta323;
  mode = _ta324;
  ts = _ta325;
  pos = _ta326;
  syms = _ta327;
  vtypes = _ta328;
  counter = _ta329;
  lhs_expr = _ta330;
  lhs_ty = _ta331;
  lhs_stmts = _ta332;
  aux_s = _ta333;
  goto _tco;
    _if803 = (ExprRes){0};
  } else {
  ExprRes _if802 = {0};
  if (dirt_str_eq(mname, "contains")) {
  const char* _if334 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if334 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_contains(", lhs_expr), ", "), a0), ")");
  } else {
    _if334 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_contains(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if334;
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
  __auto_type _ta345 = "Bool";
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
    _if802 = (ExprRes){0};
  } else {
  ExprRes _if801 = {0};
  if (dirt_str_eq(mname, "starts_with")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_starts_with(", lhs_expr), ", "), a0), ")");
  uint64_t _sa348 = (uint64_t)(fuel);
  uint64_t _sb349 = (uint64_t)(1ULL);
  __auto_type _ta350 = ((_sa348 < _sb349) ? (uint64_t)0 : (uint64_t)(_sa348 - _sb349));
  __auto_type _ta351 = 11ULL;
  __auto_type _ta352 = ts;
  __auto_type _ta353 = (ar).pos;
  __auto_type _ta354 = syms;
  __auto_type _ta355 = vtypes;
  __auto_type _ta356 = (ar).counter;
  __auto_type _ta357 = call;
  __auto_type _ta358 = "Bool";
  __auto_type _ta359 = st;
  __auto_type _ta360 = "";
  fuel = _ta350;
  mode = _ta351;
  ts = _ta352;
  pos = _ta353;
  syms = _ta354;
  vtypes = _ta355;
  counter = _ta356;
  lhs_expr = _ta357;
  lhs_ty = _ta358;
  lhs_stmts = _ta359;
  aux_s = _ta360;
  goto _tco;
    _if801 = (ExprRes){0};
  } else {
  ExprRes _if800 = {0};
  if (dirt_str_eq(mname, "strip_quoted")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_strip_quoted(", lhs_expr), ")");
  uint64_t _sa361 = (uint64_t)(fuel);
  uint64_t _sb362 = (uint64_t)(1ULL);
  __auto_type _ta363 = ((_sa361 < _sb362) ? (uint64_t)0 : (uint64_t)(_sa361 - _sb362));
  __auto_type _ta364 = 11ULL;
  __auto_type _ta365 = ts;
  __auto_type _ta366 = (ar).pos;
  __auto_type _ta367 = syms;
  __auto_type _ta368 = vtypes;
  __auto_type _ta369 = (ar).counter;
  __auto_type _ta370 = call;
  __auto_type _ta371 = "String";
  __auto_type _ta372 = st;
  __auto_type _ta373 = "";
  fuel = _ta363;
  mode = _ta364;
  ts = _ta365;
  pos = _ta366;
  syms = _ta367;
  vtypes = _ta368;
  counter = _ta369;
  lhs_expr = _ta370;
  lhs_ty = _ta371;
  lhs_stmts = _ta372;
  aux_s = _ta373;
  goto _tco;
    _if800 = (ExprRes){0};
  } else {
  ExprRes _if799 = {0};
  if (dirt_str_eq(mname, "is_uint")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_is_uint(", lhs_expr), ")");
  uint64_t _sa374 = (uint64_t)(fuel);
  uint64_t _sb375 = (uint64_t)(1ULL);
  __auto_type _ta376 = ((_sa374 < _sb375) ? (uint64_t)0 : (uint64_t)(_sa374 - _sb375));
  __auto_type _ta377 = 11ULL;
  __auto_type _ta378 = ts;
  __auto_type _ta379 = (ar).pos;
  __auto_type _ta380 = syms;
  __auto_type _ta381 = vtypes;
  __auto_type _ta382 = (ar).counter;
  __auto_type _ta383 = call;
  __auto_type _ta384 = "Bool";
  __auto_type _ta385 = st;
  __auto_type _ta386 = "";
  fuel = _ta376;
  mode = _ta377;
  ts = _ta378;
  pos = _ta379;
  syms = _ta380;
  vtypes = _ta381;
  counter = _ta382;
  lhs_expr = _ta383;
  lhs_ty = _ta384;
  lhs_stmts = _ta385;
  aux_s = _ta386;
  goto _tco;
    _if799 = (ExprRes){0};
  } else {
  ExprRes _if798 = {0};
  if (dirt_str_eq(mname, "extract_between")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_extract_between(", lhs_expr), ", "), a0), ", "), a1), ")");
  uint64_t _sa387 = (uint64_t)(fuel);
  uint64_t _sb388 = (uint64_t)(1ULL);
  __auto_type _ta389 = ((_sa387 < _sb388) ? (uint64_t)0 : (uint64_t)(_sa387 - _sb388));
  __auto_type _ta390 = 11ULL;
  __auto_type _ta391 = ts;
  __auto_type _ta392 = (ar).pos;
  __auto_type _ta393 = syms;
  __auto_type _ta394 = vtypes;
  __auto_type _ta395 = (ar).counter;
  __auto_type _ta396 = call;
  __auto_type _ta397 = "String";
  __auto_type _ta398 = st;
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
    _if798 = (ExprRes){0};
  } else {
  ExprRes _if797 = {0};
  if (dirt_str_eq(mname, "byte_at")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_str_byte_at(", lhs_expr), ", "), a0), ")");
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
  __auto_type _ta410 = "U64";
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
    _if797 = (ExprRes){0};
  } else {
  ExprRes _if796 = {0};
  if (dirt_str_eq(mname, "escape_c")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_escape_c(", lhs_expr), ")");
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
  __auto_type _ta423 = "String";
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
    _if796 = (ExprRes){0};
  } else {
  ExprRes _if795 = {0};
  if (dirt_str_eq(mname, "json_escape")) {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_str_json_escape(", lhs_expr), ")");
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
    _if795 = (ExprRes){0};
  } else {
  ExprRes _if794 = {0};
  if (dirt_str_eq(mname, "to_str")) {
  const char* _if439 = {0};
  if (dirt_str_eq(lhs_ty, "F64")) {
    _if439 = dirt_str_concat(dirt_str_concat("dirt_f64_to_str(", lhs_expr), ")");
  } else {
    _if439 = dirt_str_concat(dirt_str_concat("dirt_u64_to_str((uint64_t)(", lhs_expr), "))");
  }
  __auto_type call = _if439;
  uint64_t _sa440 = (uint64_t)(fuel);
  uint64_t _sb441 = (uint64_t)(1ULL);
  __auto_type _ta442 = ((_sa440 < _sb441) ? (uint64_t)0 : (uint64_t)(_sa440 - _sb441));
  __auto_type _ta443 = 11ULL;
  __auto_type _ta444 = ts;
  __auto_type _ta445 = (ar).pos;
  __auto_type _ta446 = syms;
  __auto_type _ta447 = vtypes;
  __auto_type _ta448 = (ar).counter;
  __auto_type _ta449 = call;
  __auto_type _ta450 = "String";
  __auto_type _ta451 = st;
  __auto_type _ta452 = "";
  fuel = _ta442;
  mode = _ta443;
  ts = _ta444;
  pos = _ta445;
  syms = _ta446;
  vtypes = _ta447;
  counter = _ta448;
  lhs_expr = _ta449;
  lhs_ty = _ta450;
  lhs_stmts = _ta451;
  aux_s = _ta452;
  goto _tco;
    _if794 = (ExprRes){0};
  } else {
  ExprRes _if793 = {0};
  if ((dirt_str_eq(lhs_ty, "Tape") && (((dirt_str_eq(mname, "next_u64") || dirt_str_eq(mname, "next_bool")) || dirt_str_eq(mname, "next_u8"))))) {
  ExprRes _if493 = {0};
  if (dirt_str_eq(mname, "next_u64")) {
  uint64_t _sa453 = (uint64_t)(fuel);
  uint64_t _sb454 = (uint64_t)(1ULL);
  __auto_type _ta455 = ((_sa453 < _sb454) ? (uint64_t)0 : (uint64_t)(_sa453 - _sb454));
  __auto_type _ta456 = 11ULL;
  __auto_type _ta457 = ts;
  __auto_type _ta458 = (ar).pos;
  __auto_type _ta459 = syms;
  __auto_type _ta460 = vtypes;
  __auto_type _ta461 = (ar).counter;
  __auto_type _ta462 = dirt_str_concat(dirt_str_concat("dirt_tape_next_u64(", lhs_expr), ")");
  __auto_type _ta463 = "U64";
  __auto_type _ta464 = st;
  __auto_type _ta465 = "";
  fuel = _ta455;
  mode = _ta456;
  ts = _ta457;
  pos = _ta458;
  syms = _ta459;
  vtypes = _ta460;
  counter = _ta461;
  lhs_expr = _ta462;
  lhs_ty = _ta463;
  lhs_stmts = _ta464;
  aux_s = _ta465;
  goto _tco;
    _if493 = (ExprRes){0};
  } else {
  ExprRes _if492 = {0};
  if (dirt_str_eq(mname, "next_bool")) {
  uint64_t _sa466 = (uint64_t)(fuel);
  uint64_t _sb467 = (uint64_t)(1ULL);
  __auto_type _ta468 = ((_sa466 < _sb467) ? (uint64_t)0 : (uint64_t)(_sa466 - _sb467));
  __auto_type _ta469 = 11ULL;
  __auto_type _ta470 = ts;
  __auto_type _ta471 = (ar).pos;
  __auto_type _ta472 = syms;
  __auto_type _ta473 = vtypes;
  __auto_type _ta474 = (ar).counter;
  __auto_type _ta475 = dirt_str_concat(dirt_str_concat("dirt_tape_next_bool(", lhs_expr), ")");
  __auto_type _ta476 = "Bool";
  __auto_type _ta477 = st;
  __auto_type _ta478 = "";
  fuel = _ta468;
  mode = _ta469;
  ts = _ta470;
  pos = _ta471;
  syms = _ta472;
  vtypes = _ta473;
  counter = _ta474;
  lhs_expr = _ta475;
  lhs_ty = _ta476;
  lhs_stmts = _ta477;
  aux_s = _ta478;
  goto _tco;
    _if492 = (ExprRes){0};
  } else {
  uint64_t _sa479 = (uint64_t)(fuel);
  uint64_t _sb480 = (uint64_t)(1ULL);
  __auto_type _ta481 = ((_sa479 < _sb480) ? (uint64_t)0 : (uint64_t)(_sa479 - _sb480));
  __auto_type _ta482 = 11ULL;
  __auto_type _ta483 = ts;
  __auto_type _ta484 = (ar).pos;
  __auto_type _ta485 = syms;
  __auto_type _ta486 = vtypes;
  __auto_type _ta487 = (ar).counter;
  __auto_type _ta488 = dirt_str_concat(dirt_str_concat("dirt_tape_next_u8(", lhs_expr), ")");
  __auto_type _ta489 = "U8";
  __auto_type _ta490 = st;
  __auto_type _ta491 = "";
  fuel = _ta481;
  mode = _ta482;
  ts = _ta483;
  pos = _ta484;
  syms = _ta485;
  vtypes = _ta486;
  counter = _ta487;
  lhs_expr = _ta488;
  lhs_ty = _ta489;
  lhs_stmts = _ta490;
  aux_s = _ta491;
  goto _tco;
    _if492 = (ExprRes){0};
  }
    _if493 = _if492;
  }
    _if793 = _if493;
  } else {
  ExprRes _if792 = {0};
  if (dirt_str_eq(mname, "unbox")) {
  ExprRes _if508 = {0};
  if ((dirt_str_starts_with(lhs_ty, "Box<") == false)) {
  ExprRes _st494 = {0};
  _st494.pos = (ar).pos;
  _st494.stmts = "";
  _st494.expr = "0";
  _st494.ty = "U64";
  _st494.counter = (ar).counter;
  _st494.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("unbox() requires Box<T>, got '", lhs_ty), "'"), "");
    _if508 = _st494;
  } else {
  __auto_type inner = fn_u__box_inner(lhs_ty);
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(*(", fn_u__c_type_of(inner)), "*)("), lhs_expr), "))");
  uint64_t _sa495 = (uint64_t)(fuel);
  uint64_t _sb496 = (uint64_t)(1ULL);
  __auto_type _ta497 = ((_sa495 < _sb496) ? (uint64_t)0 : (uint64_t)(_sa495 - _sb496));
  __auto_type _ta498 = 11ULL;
  __auto_type _ta499 = ts;
  __auto_type _ta500 = (ar).pos;
  __auto_type _ta501 = syms;
  __auto_type _ta502 = vtypes;
  __auto_type _ta503 = (ar).counter;
  __auto_type _ta504 = call;
  __auto_type _ta505 = inner;
  __auto_type _ta506 = st;
  __auto_type _ta507 = "";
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
    _if792 = _if508;
  } else {
  ExprRes _if791 = {0};
  if (dirt_str_eq(mname, "trace")) {
  ExprRes _if523 = {0};
  if ((dirt_map_contains((syms).struct_fields, dirt_str_concat("$err_root:", lhs_ty)) == false)) {
  ExprRes _st509 = {0};
  _st509.pos = (ar).pos;
  _st509.stmts = "";
  _st509.expr = "0";
  _st509.ty = "U64";
  _st509.counter = (ar).counter;
  _st509.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("trace() requires an error value, got '", lhs_ty), "'"), "");
    _if523 = _st509;
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat("dirt_trace_format((", lhs_expr), ")._trace_node)");
  uint64_t _sa510 = (uint64_t)(fuel);
  uint64_t _sb511 = (uint64_t)(1ULL);
  __auto_type _ta512 = ((_sa510 < _sb511) ? (uint64_t)0 : (uint64_t)(_sa510 - _sb511));
  __auto_type _ta513 = 11ULL;
  __auto_type _ta514 = ts;
  __auto_type _ta515 = (ar).pos;
  __auto_type _ta516 = syms;
  __auto_type _ta517 = vtypes;
  __auto_type _ta518 = (ar).counter;
  __auto_type _ta519 = call;
  __auto_type _ta520 = "String";
  __auto_type _ta521 = st;
  __auto_type _ta522 = "";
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
    _if791 = _if523;
  } else {
  ExprRes _if790 = {0};
  if ((dirt_str_eq(mname, "ctx") && dirt_str_starts_with(lhs_ty, "Result<"))) {
  __auto_type arg_pos = ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL)));
  __auto_type arg_k = dirt_array_get_u64((ts).kinds, arg_pos);
  __auto_type arg_tok = dirt_array_get_str((ts).texts, arg_pos);
  __auto_type is_safe_lit = (arg_k == 3ULL);
  __auto_type is_pub_arg = (dirt_map_contains(vtypes, dirt_str_concat("$public:", arg_tok)) && (dirt_map_contains(vtypes, dirt_str_concat("$secret:", arg_tok)) == false));
  const char* _if524 = {0};
  if ((is_safe_lit || is_pub_arg)) {
    _if524 = a0;
  } else {
    _if524 = "\"<REDACTED>\"";
  }
  __auto_type msg_expr = _if524;
  __auto_type cv = dirt_str_concat("_ctx", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type cfn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type cln = dirt_u64_to_str((uint64_t)(dirt_array_get_u64((ts).lines, pos)));
  __auto_type cst = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  __auto_type "), cv), " = "), lhs_expr), ";\n"), "  if (!"), cv), ".is_ok) { "), cv), ".data.err._trace_node = dirt_trace_push("), cv), ".data.err._trace_node, \""), cfn), "\", "), cln), "U, "), msg_expr), "); }\n");
  uint64_t _sa525 = (uint64_t)(fuel);
  uint64_t _sb526 = (uint64_t)(1ULL);
  __auto_type _ta527 = ((_sa525 < _sb526) ? (uint64_t)0 : (uint64_t)(_sa525 - _sb526));
  __auto_type _ta528 = 11ULL;
  __auto_type _ta529 = ts;
  __auto_type _ta530 = (ar).pos;
  __auto_type _ta531 = syms;
  __auto_type _ta532 = vtypes;
  __auto_type _ta533 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta534 = cv;
  __auto_type _ta535 = lhs_ty;
  __auto_type _ta536 = cst;
  __auto_type _ta537 = "";
  fuel = _ta527;
  mode = _ta528;
  ts = _ta529;
  pos = _ta530;
  syms = _ta531;
  vtypes = _ta532;
  counter = _ta533;
  lhs_expr = _ta534;
  lhs_ty = _ta535;
  lhs_stmts = _ta536;
  aux_s = _ta537;
  goto _tco;
    _if790 = (ExprRes){0};
  } else {
  ExprRes _if789 = {0};
  if ((dirt_str_eq(lhs_ty, "F64") && (((((dirt_str_eq(mname, "add") || dirt_str_eq(mname, "sub")) || dirt_str_eq(mname, "mul")) || dirt_str_eq(mname, "div")) || dirt_str_eq(mname, "eq_bits"))))) {
  ExprRes _if567 = {0};
  if (dirt_str_eq(mname, "eq_bits")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_f64_eq_bits(", lhs_expr), ", "), a0), ")");
  uint64_t _sa538 = (uint64_t)(fuel);
  uint64_t _sb539 = (uint64_t)(1ULL);
  __auto_type _ta540 = ((_sa538 < _sb539) ? (uint64_t)0 : (uint64_t)(_sa538 - _sb539));
  __auto_type _ta541 = 11ULL;
  __auto_type _ta542 = ts;
  __auto_type _ta543 = (ar).pos;
  __auto_type _ta544 = syms;
  __auto_type _ta545 = vtypes;
  __auto_type _ta546 = (ar).counter;
  __auto_type _ta547 = call;
  __auto_type _ta548 = "Bool";
  __auto_type _ta549 = st;
  __auto_type _ta550 = "";
  fuel = _ta540;
  mode = _ta541;
  ts = _ta542;
  pos = _ta543;
  syms = _ta544;
  vtypes = _ta545;
  counter = _ta546;
  lhs_expr = _ta547;
  lhs_ty = _ta548;
  lhs_stmts = _ta549;
  aux_s = _ta550;
  goto _tco;
    _if567 = (ExprRes){0};
  } else {
  const char* _if553 = {0};
  if (dirt_str_eq(mname, "add")) {
    _if553 = "+";
  } else {
  const char* _if552 = {0};
  if (dirt_str_eq(mname, "sub")) {
    _if552 = "-";
  } else {
  const char* _if551 = {0};
  if (dirt_str_eq(mname, "mul")) {
    _if551 = "*";
  } else {
    _if551 = "/";
  }
    _if552 = _if551;
  }
    _if553 = _if552;
  }
  __auto_type op = _if553;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", lhs_expr), ") "), op), " ("), a0), "))");
  uint64_t _sa554 = (uint64_t)(fuel);
  uint64_t _sb555 = (uint64_t)(1ULL);
  __auto_type _ta556 = ((_sa554 < _sb555) ? (uint64_t)0 : (uint64_t)(_sa554 - _sb555));
  __auto_type _ta557 = 11ULL;
  __auto_type _ta558 = ts;
  __auto_type _ta559 = (ar).pos;
  __auto_type _ta560 = syms;
  __auto_type _ta561 = vtypes;
  __auto_type _ta562 = (ar).counter;
  __auto_type _ta563 = call;
  __auto_type _ta564 = "F64";
  __auto_type _ta565 = st;
  __auto_type _ta566 = "";
  fuel = _ta556;
  mode = _ta557;
  ts = _ta558;
  pos = _ta559;
  syms = _ta560;
  vtypes = _ta561;
  counter = _ta562;
  lhs_expr = _ta563;
  lhs_ty = _ta564;
  lhs_stmts = _ta565;
  aux_s = _ta566;
  goto _tco;
    _if567 = (ExprRes){0};
  }
    _if789 = _if567;
  } else {
  ExprRes _if788 = {0};
  if (dirt_str_eq(mname, "push")) {
  uint64_t _sa568 = (uint64_t)(fuel);
  uint64_t _sb569 = (uint64_t)(1ULL);
  __auto_type p_elem = fn_u__emit_expr(((_sa568 < _sb569) ? (uint64_t)0 : (uint64_t)(_sa568 - _sb569)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_m) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  __auto_type pe_ty = fn_u__resolve_concrete_ty((p_elem).ty);
  const char* _if570 = {0};
  if (dirt_str_eq(lhs_ty, "Array")) {
    _if570 = dirt_str_concat(dirt_str_concat("Array<", pe_ty), ">");
  } else {
    _if570 = lhs_ty;
  }
  __auto_type out_arr_ty = _if570;
  ExprRes _if585 = {0};
  if ((((!dirt_str_eq(lhs_ty, "Array")) && (!dirt_str_eq(lhs_ty, dirt_str_concat(dirt_str_concat("Array<", pe_ty), ">")))) && (((dirt_str_eq(lhs_ty, "Array<U64>") && fn_u__types_compat("U64", (p_elem).ty))) == false))) {
  ExprRes _st571 = {0};
  _st571.pos = (ar).pos;
  _st571.stmts = "";
  _st571.expr = "0";
  _st571.ty = "U64";
  _st571.counter = (ar).counter;
  _st571.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("push element type '", (p_elem).ty), "' does not match '"), lhs_ty), "'"), "");
    _if585 = _st571;
  } else {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_push(", lhs_expr), ", (uint64_t)(uintptr_t)("), a0), "))");
  uint64_t _sa572 = (uint64_t)(fuel);
  uint64_t _sb573 = (uint64_t)(1ULL);
  __auto_type _ta574 = ((_sa572 < _sb573) ? (uint64_t)0 : (uint64_t)(_sa572 - _sb573));
  __auto_type _ta575 = 11ULL;
  __auto_type _ta576 = ts;
  __auto_type _ta577 = (ar).pos;
  __auto_type _ta578 = syms;
  __auto_type _ta579 = vtypes;
  __auto_type _ta580 = (ar).counter;
  __auto_type _ta581 = call;
  __auto_type _ta582 = out_arr_ty;
  __auto_type _ta583 = st;
  __auto_type _ta584 = "";
  fuel = _ta574;
  mode = _ta575;
  ts = _ta576;
  pos = _ta577;
  syms = _ta578;
  vtypes = _ta579;
  counter = _ta580;
  lhs_expr = _ta581;
  lhs_ty = _ta582;
  lhs_stmts = _ta583;
  aux_s = _ta584;
  goto _tco;
    _if585 = (ExprRes){0};
  }
    _if788 = _if585;
  } else {
  ExprRes _if787 = {0};
  if (dirt_str_eq(mname, "set")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_set(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa586 = (uint64_t)(fuel);
  uint64_t _sb587 = (uint64_t)(1ULL);
  __auto_type _ta588 = ((_sa586 < _sb587) ? (uint64_t)0 : (uint64_t)(_sa586 - _sb587));
  __auto_type _ta589 = 11ULL;
  __auto_type _ta590 = ts;
  __auto_type _ta591 = (ar).pos;
  __auto_type _ta592 = syms;
  __auto_type _ta593 = vtypes;
  __auto_type _ta594 = (ar).counter;
  __auto_type _ta595 = call;
  __auto_type _ta596 = lhs_ty;
  __auto_type _ta597 = st;
  __auto_type _ta598 = "";
  fuel = _ta588;
  mode = _ta589;
  ts = _ta590;
  pos = _ta591;
  syms = _ta592;
  vtypes = _ta593;
  counter = _ta594;
  lhs_expr = _ta595;
  lhs_ty = _ta596;
  lhs_stmts = _ta597;
  aux_s = _ta598;
  goto _tco;
    _if787 = (ExprRes){0};
  } else {
  ExprRes _if786 = {0};
  if (dirt_str_eq(mname, "insert")) {
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_insert(", lhs_expr), ", "), a0), ", (uint64_t)(uintptr_t)("), a1), "))");
  uint64_t _sa599 = (uint64_t)(fuel);
  uint64_t _sb600 = (uint64_t)(1ULL);
  __auto_type _ta601 = ((_sa599 < _sb600) ? (uint64_t)0 : (uint64_t)(_sa599 - _sb600));
  __auto_type _ta602 = 11ULL;
  __auto_type _ta603 = ts;
  __auto_type _ta604 = (ar).pos;
  __auto_type _ta605 = syms;
  __auto_type _ta606 = vtypes;
  __auto_type _ta607 = (ar).counter;
  __auto_type _ta608 = call;
  __auto_type _ta609 = lhs_ty;
  __auto_type _ta610 = st;
  __auto_type _ta611 = "";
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
    _if786 = (ExprRes){0};
  } else {
  ExprRes _if785 = {0};
  if (dirt_str_eq(mname, "get_opt_u64")) {
  ExprRes _if627 = {0};
  if ((dirt_str_eq(lhs_ty, "Array<String>") || dirt_str_eq(lhs_ty, "Map<String,String>"))) {
  ExprRes _st612 = {0};
  _st612.pos = (ar).pos;
  _st612.stmts = "";
  _st612.expr = "0";
  _st612.ty = "U64";
  _st612.counter = (ar).counter;
  _st612.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_opt_u64 called on String collection '", lhs_ty), "'"), "use get_opt_str");
    _if627 = _st612;
  } else {
  __auto_type ov = dirt_str_concat("_go", dirt_u64_to_str((uint64_t)((ar).counter)));
  const char* _if613 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if613 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__U64 "), ov), " = {0}; if (dirt_map_contains("), lhs_expr), ", "), a0), ")) { "), ov), ".is_some = true; "), ov), ".val = dirt_map_get_u64("), lhs_expr), ", "), a0), "); }\n");
  } else {
    _if613 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__U64 "), ov), " = {0}; if ((uint64_t)("), a0), ") < dirt_array_len("), lhs_expr), ")) { "), ov), ".is_some = true; "), ov), ".val = dirt_array_get_u64("), lhs_expr), ", "), a0), "); }\n");
  }
  __auto_type st2 = _if613;
  uint64_t _sa614 = (uint64_t)(fuel);
  uint64_t _sb615 = (uint64_t)(1ULL);
  __auto_type _ta616 = ((_sa614 < _sb615) ? (uint64_t)0 : (uint64_t)(_sa614 - _sb615));
  __auto_type _ta617 = 11ULL;
  __auto_type _ta618 = ts;
  __auto_type _ta619 = (ar).pos;
  __auto_type _ta620 = syms;
  __auto_type _ta621 = vtypes;
  __auto_type _ta622 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta623 = ov;
  __auto_type _ta624 = "Option<U64>";
  __auto_type _ta625 = st2;
  __auto_type _ta626 = "";
  fuel = _ta616;
  mode = _ta617;
  ts = _ta618;
  pos = _ta619;
  syms = _ta620;
  vtypes = _ta621;
  counter = _ta622;
  lhs_expr = _ta623;
  lhs_ty = _ta624;
  lhs_stmts = _ta625;
  aux_s = _ta626;
  goto _tco;
    _if627 = (ExprRes){0};
  }
    _if785 = _if627;
  } else {
  ExprRes _if784 = {0};
  if (dirt_str_eq(mname, "get_opt_str")) {
  ExprRes _if643 = {0};
  if ((((dirt_str_eq(lhs_ty, "Array<U64>") || dirt_str_eq(lhs_ty, "Array<U32>")) || dirt_str_eq(lhs_ty, "Array<U8>")) || dirt_str_eq(lhs_ty, "Map<String,U64>"))) {
  ExprRes _st628 = {0};
  _st628.pos = (ar).pos;
  _st628.stmts = "";
  _st628.expr = "0";
  _st628.ty = "U64";
  _st628.counter = (ar).counter;
  _st628.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_opt_str called on integer collection '", lhs_ty), "'"), "use get_opt_u64");
    _if643 = _st628;
  } else {
  __auto_type ov = dirt_str_concat("_go", dirt_u64_to_str((uint64_t)((ar).counter)));
  const char* _if629 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if629 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__String "), ov), " = {0}; if (dirt_map_contains("), lhs_expr), ", "), a0), ")) { "), ov), ".is_some = true; "), ov), ".val = dirt_map_get_str("), lhs_expr), ", "), a0), "); }\n");
  } else {
    _if629 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(st, "  Opt__String "), ov), " = {0}; if ((uint64_t)("), a0), ") < dirt_array_len("), lhs_expr), ")) { "), ov), ".is_some = true; "), ov), ".val = dirt_array_get_str("), lhs_expr), ", "), a0), "); }\n");
  }
  __auto_type st2 = _if629;
  uint64_t _sa630 = (uint64_t)(fuel);
  uint64_t _sb631 = (uint64_t)(1ULL);
  __auto_type _ta632 = ((_sa630 < _sb631) ? (uint64_t)0 : (uint64_t)(_sa630 - _sb631));
  __auto_type _ta633 = 11ULL;
  __auto_type _ta634 = ts;
  __auto_type _ta635 = (ar).pos;
  __auto_type _ta636 = syms;
  __auto_type _ta637 = vtypes;
  __auto_type _ta638 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta639 = ov;
  __auto_type _ta640 = "Option<String>";
  __auto_type _ta641 = st2;
  __auto_type _ta642 = "";
  fuel = _ta632;
  mode = _ta633;
  ts = _ta634;
  pos = _ta635;
  syms = _ta636;
  vtypes = _ta637;
  counter = _ta638;
  lhs_expr = _ta639;
  lhs_ty = _ta640;
  lhs_stmts = _ta641;
  aux_s = _ta642;
  goto _tco;
    _if643 = (ExprRes){0};
  }
    _if784 = _if643;
  } else {
  ExprRes _if783 = {0};
  if (dirt_str_eq(mname, "get_u64")) {
  ExprRes _if659 = {0};
  if ((dirt_str_eq(lhs_ty, "Array<String>") || dirt_str_eq(lhs_ty, "Map<String,String>"))) {
  ExprRes _st644 = {0};
  _st644.pos = (ar).pos;
  _st644.stmts = "";
  _st644.expr = "0";
  _st644.ty = "U64";
  _st644.counter = (ar).counter;
  _st644.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_u64 called on String collection '", lhs_ty), "'"), "use get_str");
    _if659 = _st644;
  } else {
  const char* _if645 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if645 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_u64(", lhs_expr), ", "), a0), ")");
  } else {
    _if645 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_u64(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if645;
  uint64_t _sa646 = (uint64_t)(fuel);
  uint64_t _sb647 = (uint64_t)(1ULL);
  __auto_type _ta648 = ((_sa646 < _sb647) ? (uint64_t)0 : (uint64_t)(_sa646 - _sb647));
  __auto_type _ta649 = 11ULL;
  __auto_type _ta650 = ts;
  __auto_type _ta651 = (ar).pos;
  __auto_type _ta652 = syms;
  __auto_type _ta653 = vtypes;
  __auto_type _ta654 = (ar).counter;
  __auto_type _ta655 = call;
  __auto_type _ta656 = "U64";
  __auto_type _ta657 = st;
  __auto_type _ta658 = "";
  fuel = _ta648;
  mode = _ta649;
  ts = _ta650;
  pos = _ta651;
  syms = _ta652;
  vtypes = _ta653;
  counter = _ta654;
  lhs_expr = _ta655;
  lhs_ty = _ta656;
  lhs_stmts = _ta657;
  aux_s = _ta658;
  goto _tco;
    _if659 = (ExprRes){0};
  }
    _if783 = _if659;
  } else {
  ExprRes _if782 = {0};
  if (dirt_str_eq(mname, "get_str")) {
  ExprRes _if675 = {0};
  if ((((dirt_str_eq(lhs_ty, "Array<U64>") || dirt_str_eq(lhs_ty, "Array<U32>")) || dirt_str_eq(lhs_ty, "Array<U8>")) || dirt_str_eq(lhs_ty, "Map<String,U64>"))) {
  ExprRes _st660 = {0};
  _st660.pos = (ar).pos;
  _st660.stmts = "";
  _st660.expr = "0";
  _st660.ty = "U64";
  _st660.counter = (ar).counter;
  _st660.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("get_str called on integer collection '", lhs_ty), "'"), "use get_u64");
    _if675 = _st660;
  } else {
  const char* _if661 = {0};
  if ((dirt_str_eq(lhs_ty, "Map") || dirt_str_starts_with(lhs_ty, "Map<"))) {
    _if661 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_map_get_str(", lhs_expr), ", "), a0), ")");
  } else {
    _if661 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", lhs_expr), ", "), a0), ")");
  }
  __auto_type call = _if661;
  uint64_t _sa662 = (uint64_t)(fuel);
  uint64_t _sb663 = (uint64_t)(1ULL);
  __auto_type _ta664 = ((_sa662 < _sb663) ? (uint64_t)0 : (uint64_t)(_sa662 - _sb663));
  __auto_type _ta665 = 11ULL;
  __auto_type _ta666 = ts;
  __auto_type _ta667 = (ar).pos;
  __auto_type _ta668 = syms;
  __auto_type _ta669 = vtypes;
  __auto_type _ta670 = (ar).counter;
  __auto_type _ta671 = call;
  __auto_type _ta672 = "String";
  __auto_type _ta673 = st;
  __auto_type _ta674 = "";
  fuel = _ta664;
  mode = _ta665;
  ts = _ta666;
  pos = _ta667;
  syms = _ta668;
  vtypes = _ta669;
  counter = _ta670;
  lhs_expr = _ta671;
  lhs_ty = _ta672;
  lhs_stmts = _ta673;
  aux_s = _ta674;
  goto _tco;
    _if675 = (ExprRes){0};
  }
    _if782 = _if675;
  } else {
  ExprRes _if781 = {0};
  if (((((((((((((((((dirt_str_eq(mname, "wrap_add") || dirt_str_eq(mname, "wrap_sub")) || dirt_str_eq(mname, "wrap_mul")) || dirt_str_eq(mname, "wrap_div")) || dirt_str_eq(mname, "wrap_rem")) || dirt_str_eq(mname, "sat_add")) || dirt_str_eq(mname, "sat_sub")) || dirt_str_eq(mname, "checked_add")) || dirt_str_eq(mname, "checked_sub")) || dirt_str_eq(mname, "checked_mul")) || dirt_str_eq(mname, "checked_div")) || dirt_str_eq(mname, "checked_rem")) || dirt_str_eq(mname, "bit_xor")) || dirt_str_eq(mname, "bit_and")) || dirt_str_eq(mname, "bit_or")) || dirt_str_eq(mname, "shl")) || dirt_str_eq(mname, "shr"))) {
  ExprRes _if779 = {0};
  if (fn_u__is_int_type(lhs_ty)) {
  __auto_type r_ty = fn_u__resolve_concrete_ty(lhs_ty);
  const char* _if678 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if678 = "uint8_t";
  } else {
  const char* _if677 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if677 = "uint32_t";
  } else {
  const char* _if676 = {0};
  if (dirt_str_eq(r_ty, "I64")) {
    _if676 = "int64_t";
  } else {
    _if676 = "uint64_t";
  }
    _if677 = _if676;
  }
    _if678 = _if677;
  }
  __auto_type cty = _if678;
  const char* _if680 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if680 = "UINT8_MAX";
  } else {
  const char* _if679 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if679 = "UINT32_MAX";
  } else {
    _if679 = "UINT64_MAX";
  }
    _if680 = _if679;
  }
  __auto_type max_lit = _if680;
  const char* _if682 = {0};
  if (dirt_str_eq(r_ty, "U8")) {
    _if682 = "7U";
  } else {
  const char* _if681 = {0};
  if (dirt_str_eq(r_ty, "U32")) {
    _if681 = "31U";
  } else {
    _if681 = "63U";
  }
    _if682 = _if681;
  }
  __auto_type smask = _if682;
  ExprRes _if777 = {0};
  if (dirt_str_eq(mname, "sat_sub")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " < "), vb), ") ? ("), cty), ")0 : ("), cty), ")("), va), " - "), vb), "))");
  uint64_t _sa683 = (uint64_t)(fuel);
  uint64_t _sb684 = (uint64_t)(1ULL);
  __auto_type _ta685 = ((_sa683 < _sb684) ? (uint64_t)0 : (uint64_t)(_sa683 - _sb684));
  __auto_type _ta686 = 11ULL;
  __auto_type _ta687 = ts;
  __auto_type _ta688 = (ar).pos;
  __auto_type _ta689 = syms;
  __auto_type _ta690 = vtypes;
  __auto_type _ta691 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta692 = call;
  __auto_type _ta693 = r_ty;
  __auto_type _ta694 = dirt_str_concat(st, mat);
  __auto_type _ta695 = "";
  fuel = _ta685;
  mode = _ta686;
  ts = _ta687;
  pos = _ta688;
  syms = _ta689;
  vtypes = _ta690;
  counter = _ta691;
  lhs_expr = _ta692;
  lhs_ty = _ta693;
  lhs_stmts = _ta694;
  aux_s = _ta695;
  goto _tco;
    _if777 = (ExprRes){0};
  } else {
  ExprRes _if776 = {0};
  if (dirt_str_eq(mname, "sat_add")) {
  __auto_type va = dirt_str_concat("_sa", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_sb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", va), " > ("), cty), ")("), max_lit), " - "), vb), ")) ? ("), cty), ")"), max_lit), " : ("), cty), ")("), va), " + "), vb), "))");
  uint64_t _sa696 = (uint64_t)(fuel);
  uint64_t _sb697 = (uint64_t)(1ULL);
  __auto_type _ta698 = ((_sa696 < _sb697) ? (uint64_t)0 : (uint64_t)(_sa696 - _sb697));
  __auto_type _ta699 = 11ULL;
  __auto_type _ta700 = ts;
  __auto_type _ta701 = (ar).pos;
  __auto_type _ta702 = syms;
  __auto_type _ta703 = vtypes;
  __auto_type _ta704 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta705 = call;
  __auto_type _ta706 = r_ty;
  __auto_type _ta707 = dirt_str_concat(st, mat);
  __auto_type _ta708 = "";
  fuel = _ta698;
  mode = _ta699;
  ts = _ta700;
  pos = _ta701;
  syms = _ta702;
  vtypes = _ta703;
  counter = _ta704;
  lhs_expr = _ta705;
  lhs_ty = _ta706;
  lhs_stmts = _ta707;
  aux_s = _ta708;
  goto _tco;
    _if776 = (ExprRes){0};
  } else {
  ExprRes _if775 = {0};
  if ((dirt_str_eq(mname, "wrap_div") || dirt_str_eq(mname, "wrap_rem"))) {
  __auto_type va = dirt_str_concat("_da", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_db", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  const char* _if709 = {0};
  if (dirt_str_eq(mname, "wrap_div")) {
    _if709 = "/";
  } else {
    _if709 = "%";
  }
  __auto_type op = _if709;
  __auto_type mat = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n");
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", vb), " == 0) ? ("), cty), ")0 : ("), cty), ")("), va), " "), op), " "), vb), "))");
  uint64_t _sa710 = (uint64_t)(fuel);
  uint64_t _sb711 = (uint64_t)(1ULL);
  __auto_type _ta712 = ((_sa710 < _sb711) ? (uint64_t)0 : (uint64_t)(_sa710 - _sb711));
  __auto_type _ta713 = 11ULL;
  __auto_type _ta714 = ts;
  __auto_type _ta715 = (ar).pos;
  __auto_type _ta716 = syms;
  __auto_type _ta717 = vtypes;
  __auto_type _ta718 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL)));
  __auto_type _ta719 = call;
  __auto_type _ta720 = r_ty;
  __auto_type _ta721 = dirt_str_concat(st, mat);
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
    _if775 = (ExprRes){0};
  } else {
  ExprRes _if774 = {0};
  if (dirt_str_starts_with(mname, "checked_")) {
  __auto_type va = dirt_str_concat("_ca", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type vb = dirt_str_concat("_cb", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL))))));
  __auto_type co = dirt_str_concat("_co", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(2ULL))))));
  const char* _if723 = {0};
  if (dirt_str_eq(r_ty, "Nat")) {
    _if723 = "U64";
  } else {
    _if723 = r_ty;
  }
  __auto_type norm_ty = _if723;
  __auto_type oty = dirt_str_concat(dirt_str_concat("Option<", norm_ty), ">");
  __auto_type octy = fn_u__c_type_of(oty);
  __auto_type mat0 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", cty), " "), va), " = ("), cty), ")("), lhs_expr), ");\n  "), cty), " "), vb), " = ("), cty), ")("), a0), ");\n  "), octy), " "), co), " = {0};\n");
  const char* _if727 = {0};
  if (dirt_str_eq(mname, "checked_add")) {
    _if727 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (!__builtin_add_overflow(", va), ", "), vb), ", &"), co), ".val)) "), co), ".is_some = true;\n");
  } else {
  const char* _if726 = {0};
  if (dirt_str_eq(mname, "checked_sub")) {
    _if726 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (!__builtin_sub_overflow(", va), ", "), vb), ", &"), co), ".val)) "), co), ".is_some = true;\n");
  } else {
  const char* _if725 = {0};
  if (dirt_str_eq(mname, "checked_mul")) {
    _if725 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (!__builtin_mul_overflow(", va), ", "), vb), ", &"), co), ".val)) "), co), ".is_some = true;\n");
  } else {
  const char* _if724 = {0};
  if (dirt_str_eq(mname, "checked_div")) {
    _if724 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (", vb), " != 0) { "), co), ".is_some = true; "), co), ".val = ("), cty), ")("), va), " / "), vb), "); }\n");
  } else {
    _if724 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  if (", vb), " != 0) { "), co), ".is_some = true; "), co), ".val = ("), cty), ")("), va), " % "), vb), "); }\n");
  }
    _if725 = _if724;
  }
    _if726 = _if725;
  }
    _if727 = _if726;
  }
  __auto_type chk = _if727;
  uint64_t _sa728 = (uint64_t)(fuel);
  uint64_t _sb729 = (uint64_t)(1ULL);
  __auto_type _ta730 = ((_sa728 < _sb729) ? (uint64_t)0 : (uint64_t)(_sa728 - _sb729));
  __auto_type _ta731 = 11ULL;
  __auto_type _ta732 = ts;
  __auto_type _ta733 = (ar).pos;
  __auto_type _ta734 = syms;
  __auto_type _ta735 = vtypes;
  __auto_type _ta736 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(3ULL)));
  __auto_type _ta737 = co;
  __auto_type _ta738 = oty;
  __auto_type _ta739 = dirt_str_concat(dirt_str_concat(st, mat0), chk);
  __auto_type _ta740 = "";
  fuel = _ta730;
  mode = _ta731;
  ts = _ta732;
  pos = _ta733;
  syms = _ta734;
  vtypes = _ta735;
  counter = _ta736;
  lhs_expr = _ta737;
  lhs_ty = _ta738;
  lhs_stmts = _ta739;
  aux_s = _ta740;
  goto _tco;
    _if774 = (ExprRes){0};
  } else {
  ExprRes _if773 = {0};
  if ((dirt_str_eq(mname, "shl") || dirt_str_eq(mname, "shr"))) {
  const char* _if741 = {0};
  if (dirt_str_eq(mname, "shl")) {
    _if741 = "<<";
  } else {
    _if741 = ">>";
  }
  __auto_type op = _if741;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " (("), a0), ") & "), smask), ")))");
  uint64_t _sa742 = (uint64_t)(fuel);
  uint64_t _sb743 = (uint64_t)(1ULL);
  __auto_type _ta744 = ((_sa742 < _sb743) ? (uint64_t)0 : (uint64_t)(_sa742 - _sb743));
  __auto_type _ta745 = 11ULL;
  __auto_type _ta746 = ts;
  __auto_type _ta747 = (ar).pos;
  __auto_type _ta748 = syms;
  __auto_type _ta749 = vtypes;
  __auto_type _ta750 = (ar).counter;
  __auto_type _ta751 = call;
  __auto_type _ta752 = r_ty;
  __auto_type _ta753 = st;
  __auto_type _ta754 = "";
  fuel = _ta744;
  mode = _ta745;
  ts = _ta746;
  pos = _ta747;
  syms = _ta748;
  vtypes = _ta749;
  counter = _ta750;
  lhs_expr = _ta751;
  lhs_ty = _ta752;
  lhs_stmts = _ta753;
  aux_s = _ta754;
  goto _tco;
    _if773 = (ExprRes){0};
  } else {
  const char* _if759 = {0};
  if (dirt_str_eq(mname, "wrap_add")) {
    _if759 = "+";
  } else {
  const char* _if758 = {0};
  if (dirt_str_eq(mname, "wrap_sub")) {
    _if758 = "-";
  } else {
  const char* _if757 = {0};
  if (dirt_str_eq(mname, "wrap_mul")) {
    _if757 = "*";
  } else {
  const char* _if756 = {0};
  if (dirt_str_eq(mname, "bit_xor")) {
    _if756 = "^";
  } else {
  const char* _if755 = {0};
  if (dirt_str_eq(mname, "bit_and")) {
    _if755 = "&";
  } else {
    _if755 = "|";
  }
    _if756 = _if755;
  }
    _if757 = _if756;
  }
    _if758 = _if757;
  }
    _if759 = _if758;
  }
  __auto_type op = _if759;
  __auto_type call = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("((", cty), ")(("), cty), ")("), lhs_expr), ") "), op), " ("), cty), ")("), a0), ")))");
  uint64_t _sa760 = (uint64_t)(fuel);
  uint64_t _sb761 = (uint64_t)(1ULL);
  __auto_type _ta762 = ((_sa760 < _sb761) ? (uint64_t)0 : (uint64_t)(_sa760 - _sb761));
  __auto_type _ta763 = 11ULL;
  __auto_type _ta764 = ts;
  __auto_type _ta765 = (ar).pos;
  __auto_type _ta766 = syms;
  __auto_type _ta767 = vtypes;
  __auto_type _ta768 = (ar).counter;
  __auto_type _ta769 = call;
  __auto_type _ta770 = r_ty;
  __auto_type _ta771 = st;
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
    _if774 = _if773;
  }
    _if775 = _if774;
  }
    _if776 = _if775;
  }
    _if777 = _if776;
  }
    _if779 = _if777;
  } else {
  ExprRes _st778 = {0};
  _st778.pos = (ar).pos;
  _st778.stmts = "";
  _st778.expr = "0";
  _st778.ty = "U64";
  _st778.counter = (ar).counter;
  _st778.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("integer method '", mname), "' requires integer receiver, got '"), lhs_ty), "'"), "");
    _if779 = _st778;
  }
    _if781 = _if779;
  } else {
  ExprRes _st780 = {0};
  _st780.pos = (ar).pos;
  _st780.stmts = "";
  _st780.expr = "0";
  _st780.ty = "U64";
  _st780.counter = (ar).counter;
  _st780.err = fn_u__fmt_diag("UnknownMethod", ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("unknown method '", mname), "' on '"), lhs_ty), "'"), "");
    _if781 = _st780;
  }
    _if782 = _if781;
  }
    _if783 = _if782;
  }
    _if784 = _if783;
  }
    _if785 = _if784;
  }
    _if786 = _if785;
  }
    _if787 = _if786;
  }
    _if788 = _if787;
  }
    _if789 = _if788;
  }
    _if790 = _if789;
  }
    _if791 = _if790;
  }
    _if792 = _if791;
  }
    _if793 = _if792;
  }
    _if794 = _if793;
  }
    _if795 = _if794;
  }
    _if796 = _if795;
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
    _if829 = _if815;
  } else {
  __auto_type key = dirt_str_concat(dirt_str_concat(lhs_ty, "."), mname);
  __auto_type fty = dirt_map_get_str((syms).struct_fields, key);
  __auto_type fexpr = dirt_str_concat(dirt_str_concat(dirt_str_concat("(", lhs_expr), ")."), mname);
  uint64_t _sa816 = (uint64_t)(fuel);
  uint64_t _sb817 = (uint64_t)(1ULL);
  __auto_type _ta818 = ((_sa816 < _sb817) ? (uint64_t)0 : (uint64_t)(_sa816 - _sb817));
  __auto_type _ta819 = 11ULL;
  __auto_type _ta820 = ts;
  __auto_type _ta821 = p_after_m;
  __auto_type _ta822 = syms;
  __auto_type _ta823 = vtypes;
  __auto_type _ta824 = counter;
  __auto_type _ta825 = fexpr;
  __auto_type _ta826 = fty;
  __auto_type _ta827 = lhs_stmts;
  __auto_type _ta828 = "";
  fuel = _ta818;
  mode = _ta819;
  ts = _ta820;
  pos = _ta821;
  syms = _ta822;
  vtypes = _ta823;
  counter = _ta824;
  lhs_expr = _ta825;
  lhs_ty = _ta826;
  lhs_stmts = _ta827;
  aux_s = _ta828;
  goto _tco;
    _if829 = (ExprRes){0};
  }
    _if851 = _if829;
  } else {
  ExprRes _if850 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 28ULL)) {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _if848 = {0};
  if ((dirt_str_starts_with(lhs_ty, "Result<") == false)) {
  ExprRes _st830 = {0};
  _st830.pos = pos;
  _st830.stmts = "";
  _st830.expr = "0";
  _st830.ty = "U64";
  _st830.counter = counter;
  _st830.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("'?' requires Result<T, E>, got '", lhs_ty), "'"), "");
    _if848 = _st830;
  } else {
  ExprRes _if847 = {0};
  if ((dirt_str_starts_with(cur_ret, "Result<") == false)) {
  ExprRes _st831 = {0};
  _st831.pos = pos;
  _st831.stmts = "";
  _st831.expr = "0";
  _st831.ty = "U64";
  _st831.counter = counter;
  _st831.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("'?' requires enclosing fn to return Result<..., E>, got '", cur_ret), "'"), "");
    _if847 = _st831;
  } else {
  ExprRes _if846 = {0};
  if ((!dirt_str_eq(fn_u__res_err_ty(lhs_ty), fn_u__res_err_ty(cur_ret)))) {
  ExprRes _st832 = {0};
  _st832.pos = pos;
  _st832.stmts = "";
  _st832.expr = "0";
  _st832.ty = "U64";
  _st832.counter = counter;
  _st832.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("'?' error type '", fn_u__res_err_ty(lhs_ty)), "' does not match fn error type '"), fn_u__res_err_ty(cur_ret)), "'"), "");
    _if846 = _st832;
  } else {
  __auto_type tv = dirt_str_concat("_try", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type ev = dirt_str_concat("_terr", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type unw = dirt_map_get_str(vtypes, "$prov_unwind");
  __auto_type cfn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type cln = dirt_u64_to_str((uint64_t)(dirt_array_get_u64((ts).lines, pos)));
  __auto_type ok_ty = fn_u__res_ok_ty(lhs_ty);
  __auto_type try_st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, "  __auto_type "), tv), " = "), lhs_expr), ";\n"), "  if (!"), tv), ".is_ok) {\n"), unw), "    "), fn_u__c_type_of(cur_ret)), " "), ev), " = {0};\n"), "    "), ev), ".is_ok = false;\n"), "    "), ev), ".data.err = "), tv), ".data.err;\n"), "    "), ev), ".data.err._trace_node = dirt_trace_push("), tv), ".data.err._trace_node, \""), cfn), "\", "), cln), "U, \"\");\n"), "    return "), ev), ";\n  }\n");
  uint64_t _sa833 = (uint64_t)(fuel);
  uint64_t _sb834 = (uint64_t)(1ULL);
  __auto_type _ta835 = ((_sa833 < _sb834) ? (uint64_t)0 : (uint64_t)(_sa833 - _sb834));
  __auto_type _ta836 = 11ULL;
  __auto_type _ta837 = ts;
  __auto_type _ta838 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  __auto_type _ta839 = syms;
  __auto_type _ta840 = vtypes;
  __auto_type _ta841 = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  __auto_type _ta842 = dirt_str_concat(tv, ".data.ok");
  __auto_type _ta843 = ok_ty;
  __auto_type _ta844 = try_st;
  __auto_type _ta845 = "";
  fuel = _ta835;
  mode = _ta836;
  ts = _ta837;
  pos = _ta838;
  syms = _ta839;
  vtypes = _ta840;
  counter = _ta841;
  lhs_expr = _ta842;
  lhs_ty = _ta843;
  lhs_stmts = _ta844;
  aux_s = _ta845;
  goto _tco;
    _if846 = (ExprRes){0};
  }
    _if847 = _if846;
  }
    _if848 = _if847;
  }
    _if850 = _if848;
  } else {
  ExprRes _st849 = {0};
  _st849.pos = pos;
  _st849.stmts = lhs_stmts;
  _st849.expr = lhs_expr;
  _st849.ty = lhs_ty;
  _st849.counter = counter;
  _st849.err = "";
    _if850 = _st849;
  }
    _if851 = _if850;
  }
    _if1360 = _if851;
  } else {
  ExprRes _if1359 = {0};
  if ((mode == 12ULL)) {
  ExprRes _if864 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st852 = {0};
  _st852.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st852.stmts = lhs_stmts;
  _st852.expr = lhs_expr;
  _st852.ty = lhs_ty;
  _st852.counter = counter;
  _st852.err = "";
    _if864 = _st852;
  } else {
  __auto_type ntv = dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(ntv);
  uint64_t _sa853 = (uint64_t)(fuel);
  uint64_t _sb854 = (uint64_t)(1ULL);
  __auto_type r0 = fn_u__emit_expr(((_sa853 < _sb854) ? (uint64_t)0 : (uint64_t)(_sa853 - _sb854)), 1ULL, ts, pos, syms, ntv, counter, "", "", "", "");
  ExprRes _if863 = {0};
  if ((!dirt_str_eq((r0).err, ""))) {
    _if863 = r0;
  } else {
  uint64_t _if855 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r0).pos) == 10ULL)) {
    _if855 = ((uint64_t)((uint64_t)((r0).pos) + (uint64_t)(1ULL)));
  } else {
    _if855 = (r0).pos;
  }
  __auto_type p1 = _if855;
  ExprRes _if862 = {0};
  if ((dirt_array_get_u64((ts).kinds, p1) == 5ULL)) {
  ExprRes _st856 = {0};
  _st856.pos = ((uint64_t)((uint64_t)(p1) + (uint64_t)(1ULL)));
  _st856.stmts = (r0).stmts;
  _st856.expr = (r0).expr;
  _st856.ty = "";
  _st856.counter = (r0).counter;
  _st856.err = "";
    _if862 = _st856;
  } else {
  uint64_t _sa857 = (uint64_t)(fuel);
  uint64_t _sb858 = (uint64_t)(1ULL);
  __auto_type r1 = fn_u__emit_expr(((_sa857 < _sb858) ? (uint64_t)0 : (uint64_t)(_sa857 - _sb858)), 1ULL, ts, p1, syms, ntv, (r0).counter, "", "", "", "");
  ExprRes _if861 = {0};
  if ((!dirt_str_eq((r1).err, ""))) {
    _if861 = r1;
  } else {
  uint64_t _if859 = {0};
  if ((dirt_array_get_u64((ts).kinds, (r1).pos) == 10ULL)) {
    _if859 = ((uint64_t)((uint64_t)((r1).pos) + (uint64_t)(1ULL)));
  } else {
    _if859 = (r1).pos;
  }
  __auto_type p2 = _if859;
  ExprRes _st860 = {0};
  _st860.pos = ((uint64_t)((uint64_t)(p2) + (uint64_t)(1ULL)));
  _st860.stmts = dirt_str_concat((r0).stmts, (r1).stmts);
  _st860.expr = (r0).expr;
  _st860.ty = (r1).expr;
  _st860.counter = (r1).counter;
  _st860.err = "";
    _if861 = _st860;
  }
    _if862 = _if861;
  }
    _if863 = _if862;
  }
    _if864 = _if863;
  }
    _if1359 = _if864;
  } else {
  ExprRes _if1358 = {0};
  if ((mode == 13ULL)) {
  ExprRes _if893 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _if867 = {0};
  if (((!dirt_str_eq(aux_s, "")) && (!dirt_str_eq(aux_s, "$ANY")))) {
  ExprRes _st865 = {0};
  _st865.pos = pos;
  _st865.stmts = "";
  _st865.expr = "0";
  _st865.ty = "U64";
  _st865.counter = counter;
  _st865.err = fn_u__fmt_diag("ArityMismatch", ts, pos, dirt_str_concat(dirt_str_concat("too few arguments in call (missing '", aux_s), "')"), "");
    _if867 = _st865;
  } else {
  ExprRes _st866 = {0};
  _st866.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st866.stmts = lhs_stmts;
  _st866.expr = lhs_expr;
  _st866.ty = "";
  _st866.counter = counter;
  _st866.err = "";
    _if867 = _st866;
  }
    _if893 = _if867;
  } else {
  uint64_t _sa868 = (uint64_t)(fuel);
  uint64_t _sb869 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa868 < _sb869) ? (uint64_t)0 : (uint64_t)(_sa868 - _sb869)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if892 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if892 = ar;
  } else {
  ExprRes _if891 = {0};
  if (dirt_str_eq(aux_s, "")) {
  ExprRes _st870 = {0};
  _st870.pos = pos;
  _st870.stmts = "";
  _st870.expr = "0";
  _st870.ty = "U64";
  _st870.counter = (ar).counter;
  _st870.err = fn_u__fmt_diag("ArityMismatch", ts, pos, "too many arguments in function call", "");
    _if891 = _st870;
  } else {
  bool _if871 = {0};
  if (dirt_str_eq(aux_s, "$ANY")) {
    _if871 = true;
  } else {
  __auto_type si = fn_u__scan_semi_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  __auto_type exp_ty = dirt_str_slice(aux_s, 0ULL, si);
    _if871 = fn_u__types_compat((ar).ty, exp_ty);
  }
  __auto_type check_ok = _if871;
  ExprRes _if890 = {0};
  if ((check_ok == false)) {
  __auto_type si = fn_u__scan_semi_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  __auto_type exp_ty = dirt_str_slice(aux_s, 0ULL, si);
  ExprRes _st872 = {0};
  _st872.pos = pos;
  _st872.stmts = "";
  _st872.expr = "0";
  _st872.ty = "U64";
  _st872.counter = (ar).counter;
  _st872.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("argument type '", (ar).ty), "' does not match parameter type '"), exp_ty), "'"), "");
    _if890 = _st872;
  } else {
  const char* _if874 = {0};
  if (dirt_str_eq(aux_s, "$ANY")) {
    _if874 = "$ANY";
  } else {
  __auto_type si = fn_u__scan_semi_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  const char* _if873 = {0};
  if ((si < dirt_str_len(aux_s))) {
    _if873 = dirt_str_slice(aux_s, ((uint64_t)((uint64_t)(si) + (uint64_t)(1ULL))), dirt_str_len(aux_s));
  } else {
    _if873 = "";
  }
    _if874 = _if873;
  }
  __auto_type rest_ptys = _if874;
  const char* _if875 = {0};
  if (dirt_str_eq(lhs_expr, "")) {
    _if875 = "";
  } else {
    _if875 = ", ";
  }
  __auto_type sep = _if875;
  __auto_type next_csv = dirt_str_concat(dirt_str_concat(lhs_expr, sep), (ar).expr);
  uint64_t _if876 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if876 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if876 = (ar).pos;
  }
  __auto_type p1 = _if876;
  uint64_t _sa877 = (uint64_t)(fuel);
  uint64_t _sb878 = (uint64_t)(1ULL);
  __auto_type _ta879 = ((_sa877 < _sb878) ? (uint64_t)0 : (uint64_t)(_sa877 - _sb878));
  __auto_type _ta880 = 13ULL;
  __auto_type _ta881 = ts;
  __auto_type _ta882 = p1;
  __auto_type _ta883 = syms;
  __auto_type _ta884 = vtypes;
  __auto_type _ta885 = (ar).counter;
  __auto_type _ta886 = next_csv;
  __auto_type _ta887 = "";
  __auto_type _ta888 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta889 = rest_ptys;
  fuel = _ta879;
  mode = _ta880;
  ts = _ta881;
  pos = _ta882;
  syms = _ta883;
  vtypes = _ta884;
  counter = _ta885;
  lhs_expr = _ta886;
  lhs_ty = _ta887;
  lhs_stmts = _ta888;
  aux_s = _ta889;
  goto _tco;
    _if890 = (ExprRes){0};
  }
    _if891 = _if890;
  }
    _if892 = _if891;
  }
    _if893 = _if892;
  }
    _if1358 = _if893;
  } else {
  ExprRes _if1357 = {0};
  if ((mode == 16ULL)) {
  ExprRes _if913 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 5ULL)) {
  ExprRes _st894 = {0};
  _st894.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st894.stmts = dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_stmts, lhs_expr), lhs_ty), "  goto _tco;\n");
  _st894.expr = "";
  _st894.ty = "";
  _st894.counter = counter;
  _st894.err = "";
    _if913 = _st894;
  } else {
  uint64_t _sa895 = (uint64_t)(fuel);
  uint64_t _sb896 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa895 < _sb896) ? (uint64_t)0 : (uint64_t)(_sa895 - _sb896)), 1ULL, ts, pos, syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if912 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if912 = ar;
  } else {
  __auto_type end_c = fn_u__scan_csv_item(((uint64_t)((uint64_t)(dirt_str_len(aux_s)) + (uint64_t)(1ULL))), aux_s, 0ULL);
  __auto_type pname = dirt_str_slice(aux_s, 0ULL, end_c);
  const char* _if897 = {0};
  if ((end_c < dirt_str_len(aux_s))) {
    _if897 = dirt_str_slice(aux_s, ((uint64_t)((uint64_t)(end_c) + (uint64_t)(1ULL))), dirt_str_len(aux_s));
  } else {
    _if897 = "";
  }
  __auto_type rest_p = _if897;
  __auto_type tv = dirt_str_concat("_ta", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type ntemps = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_expr, "  __auto_type "), tv), " = "), (ar).expr), ";\n");
  __auto_type nasgns = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(lhs_ty, "  "), pname), " = "), tv), ";\n");
  uint64_t _if898 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ar).pos) == 10ULL)) {
    _if898 = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  } else {
    _if898 = (ar).pos;
  }
  __auto_type p1 = _if898;
  uint64_t _sa899 = (uint64_t)(fuel);
  uint64_t _sb900 = (uint64_t)(1ULL);
  __auto_type _ta901 = ((_sa899 < _sb900) ? (uint64_t)0 : (uint64_t)(_sa899 - _sb900));
  __auto_type _ta902 = 16ULL;
  __auto_type _ta903 = ts;
  __auto_type _ta904 = p1;
  __auto_type _ta905 = syms;
  __auto_type _ta906 = vtypes;
  __auto_type _ta907 = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  __auto_type _ta908 = ntemps;
  __auto_type _ta909 = nasgns;
  __auto_type _ta910 = dirt_str_concat(lhs_stmts, (ar).stmts);
  __auto_type _ta911 = rest_p;
  fuel = _ta901;
  mode = _ta902;
  ts = _ta903;
  pos = _ta904;
  syms = _ta905;
  vtypes = _ta906;
  counter = _ta907;
  lhs_expr = _ta908;
  lhs_ty = _ta909;
  lhs_stmts = _ta910;
  aux_s = _ta911;
  goto _tco;
    _if912 = (ExprRes){0};
  }
    _if913 = _if912;
  }
    _if1357 = _if913;
  } else {
  ExprRes _if1356 = {0};
  if ((mode == 14ULL)) {
  ExprRes _if948 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st914 = {0};
  _st914.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st914.stmts = lhs_stmts;
  _st914.expr = lhs_expr;
  _st914.ty = "";
  _st914.counter = counter;
  _st914.err = "";
    _if948 = _st914;
  } else {
  __auto_type fname = dirt_array_get_str((ts).texts, pos);
  __auto_type p_after_f = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  ExprRes _if947 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 11ULL)) {
  uint64_t _sa915 = (uint64_t)(fuel);
  uint64_t _sb916 = (uint64_t)(1ULL);
  __auto_type fv = fn_u__emit_expr(((_sa915 < _sb916) ? (uint64_t)0 : (uint64_t)(_sa915 - _sb916)), 1ULL, ts, ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if931 = {0};
  if ((!dirt_str_eq((fv).err, ""))) {
    _if931 = fv;
  } else {
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), (fv).expr), ";\n");
  uint64_t _if917 = {0};
  if ((dirt_array_get_u64((ts).kinds, (fv).pos) == 10ULL)) {
    _if917 = ((uint64_t)((uint64_t)((fv).pos) + (uint64_t)(1ULL)));
  } else {
    _if917 = (fv).pos;
  }
  __auto_type p1 = _if917;
  uint64_t _sa918 = (uint64_t)(fuel);
  uint64_t _sb919 = (uint64_t)(1ULL);
  __auto_type _ta920 = ((_sa918 < _sb919) ? (uint64_t)0 : (uint64_t)(_sa918 - _sb919));
  __auto_type _ta921 = 14ULL;
  __auto_type _ta922 = ts;
  __auto_type _ta923 = p1;
  __auto_type _ta924 = syms;
  __auto_type _ta925 = vtypes;
  __auto_type _ta926 = (fv).counter;
  __auto_type _ta927 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta928 = "";
  __auto_type _ta929 = dirt_str_concat(lhs_stmts, (fv).stmts);
  __auto_type _ta930 = aux_s;
  fuel = _ta920;
  mode = _ta921;
  ts = _ta922;
  pos = _ta923;
  syms = _ta924;
  vtypes = _ta925;
  counter = _ta926;
  lhs_expr = _ta927;
  lhs_ty = _ta928;
  lhs_stmts = _ta929;
  aux_s = _ta930;
  goto _tco;
    _if931 = (ExprRes){0};
  }
    _if947 = _if931;
  } else {
  const char* _if932 = {0};
  if (dirt_map_contains(vtypes, dirt_str_concat("$cvar:", fname))) {
    _if932 = dirt_map_get_str(vtypes, dirt_str_concat("$cvar:", fname));
  } else {
    _if932 = fname;
  }
  __auto_type cval = _if932;
  __auto_type asgn = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", aux_s), "."), fname), " = "), cval), ";\n");
  uint64_t _if933 = {0};
  if ((dirt_array_get_u64((ts).kinds, p_after_f) == 10ULL)) {
    _if933 = ((uint64_t)((uint64_t)(p_after_f) + (uint64_t)(1ULL)));
  } else {
    _if933 = p_after_f;
  }
  __auto_type p1 = _if933;
  uint64_t _sa934 = (uint64_t)(fuel);
  uint64_t _sb935 = (uint64_t)(1ULL);
  __auto_type _ta936 = ((_sa934 < _sb935) ? (uint64_t)0 : (uint64_t)(_sa934 - _sb935));
  __auto_type _ta937 = 14ULL;
  __auto_type _ta938 = ts;
  __auto_type _ta939 = p1;
  __auto_type _ta940 = syms;
  __auto_type _ta941 = vtypes;
  __auto_type _ta942 = counter;
  __auto_type _ta943 = dirt_str_concat(lhs_expr, asgn);
  __auto_type _ta944 = "";
  __auto_type _ta945 = lhs_stmts;
  __auto_type _ta946 = aux_s;
  fuel = _ta936;
  mode = _ta937;
  ts = _ta938;
  pos = _ta939;
  syms = _ta940;
  vtypes = _ta941;
  counter = _ta942;
  lhs_expr = _ta943;
  lhs_ty = _ta944;
  lhs_stmts = _ta945;
  aux_s = _ta946;
  goto _tco;
    _if947 = (ExprRes){0};
  }
    _if948 = _if947;
  }
    _if1356 = _if948;
  } else {
  ExprRes _if1355 = {0};
  if ((mode == 15ULL)) {
  ExprRes _if1096 = {0};
  if ((dirt_array_get_u64((ts).kinds, pos) == 7ULL)) {
  ExprRes _st949 = {0};
  _st949.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st949.stmts = lhs_stmts;
  _st949.expr = lhs_expr;
  _st949.ty = lhs_ty;
  _st949.counter = counter;
  _st949.err = "";
    _if1096 = _st949;
  } else {
  __auto_type p_tok = dirt_array_get_str((ts).texts, pos);
  __auto_type pk = dirt_array_get_u64((ts).kinds, pos);
  __auto_type is_first = dirt_str_eq(lhs_stmts, "");
  const char* _if950 = {0};
  if (is_first) {
    _if950 = "if";
  } else {
    _if950 = "else if";
  }
  __auto_type pfx = _if950;
  ExprRes _if1095 = {0};
  if (dirt_str_eq(p_tok, "_")) {
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  DirtMap* _if951 = {0};
  if ((((!dirt_str_eq(p0, "")) && dirt_str_eq(dirt_map_get_str(vtypes, "$scr_var"), p0)) && dirt_str_eq(dirt_map_get_str(vtypes, "$scr_has_zero"), "1"))) {
    _if951 = dirt_map_insert(vtypes, dirt_str_concat("$nonzero:", p0), (uint64_t)(uintptr_t)("1"));
  } else {
    _if951 = vtypes;
  }
  __auto_type avt = _if951;
  dirt_rc_retain(avt);
  uint64_t _sa952 = (uint64_t)(fuel);
  uint64_t _sb953 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa952 < _sb953) ? (uint64_t)0 : (uint64_t)(_sa952 - _sb953)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if972 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if972 = br;
  } else {
  ExprRes _if971 = {0};
  if (((!dirt_str_eq(lhs_ty, "")) && (fn_u__types_compat(lhs_ty, (br).ty) == false))) {
  ExprRes _st954 = {0};
  _st954.pos = pos;
  _st954.stmts = "";
  _st954.expr = "0";
  _st954.ty = "U64";
  _st954.counter = (br).counter;
  _st954.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("match arm type '", (br).ty), "' does not match previous arm '"), lhs_ty), "'"), "");
    _if971 = _st954;
  } else {
  const char* _if955 = {0};
  if (is_first) {
    _if955 = "  {\n";
  } else {
    _if955 = "  else {\n";
  }
  __auto_type hdr = _if955;
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(hdr, (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if956 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if956 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if956 = (br).pos;
  }
  __auto_type p1 = _if956;
  const char* _if957 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if957 = (br).ty;
  } else {
    _if957 = fn_u__unify_types(lhs_ty, (br).ty);
  }
  __auto_type rty = _if957;
  uint64_t _sa958 = (uint64_t)(fuel);
  uint64_t _sb959 = (uint64_t)(1ULL);
  __auto_type _ta960 = ((_sa958 < _sb959) ? (uint64_t)0 : (uint64_t)(_sa958 - _sb959));
  __auto_type _ta961 = 15ULL;
  __auto_type _ta962 = ts;
  __auto_type _ta963 = p1;
  __auto_type _ta964 = syms;
  __auto_type _ta965 = vtypes;
  __auto_type _ta966 = (br).counter;
  __auto_type _ta967 = lhs_expr;
  __auto_type _ta968 = rty;
  __auto_type _ta969 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta970 = aux_s;
  fuel = _ta960;
  mode = _ta961;
  ts = _ta962;
  pos = _ta963;
  syms = _ta964;
  vtypes = _ta965;
  counter = _ta966;
  lhs_expr = _ta967;
  lhs_ty = _ta968;
  lhs_stmts = _ta969;
  aux_s = _ta970;
  goto _tco;
    _if971 = (ExprRes){0};
  }
    _if972 = _if971;
  }
    _if1095 = _if972;
  } else {
  ExprRes _if1094 = {0};
  if ((pk == 2ULL)) {
  __auto_type nnum = fn_u__str_to_u64(p_tok);
  __auto_type nval = dirt_u64_to_str((uint64_t)(nnum));
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  DirtMap* _if973 = {0};
  if ((((!dirt_str_eq(p0, "")) && dirt_str_eq(dirt_map_get_str(vtypes, "$scr_var"), p0)) && (nnum >= 1ULL))) {
    _if973 = dirt_map_insert(vtypes, dirt_str_concat("$nonzero:", p0), (uint64_t)(uintptr_t)("1"));
  } else {
    _if973 = vtypes;
  }
  __auto_type avt = _if973;
  dirt_rc_retain(avt);
  DirtMap* _if974 = {0};
  if ((nnum == 0ULL)) {
    _if974 = dirt_map_insert(vtypes, "$scr_has_zero", (uint64_t)(uintptr_t)("1"));
  } else {
    _if974 = vtypes;
  }
  __auto_type next_vt = _if974;
  dirt_rc_retain(next_vt);
  uint64_t _sa975 = (uint64_t)(fuel);
  uint64_t _sb976 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa975 < _sb976) ? (uint64_t)0 : (uint64_t)(_sa975 - _sb976)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if994 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if994 = br;
  } else {
  ExprRes _if993 = {0};
  if (((!dirt_str_eq(lhs_ty, "")) && (fn_u__types_compat(lhs_ty, (br).ty) == false))) {
  ExprRes _st977 = {0};
  _st977.pos = pos;
  _st977.stmts = "";
  _st977.expr = "0";
  _st977.ty = "U64";
  _st977.counter = (br).counter;
  _st977.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("match arm type '", (br).ty), "' does not match previous arm '"), lhs_ty), "'"), "");
    _if993 = _st977;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), " == "), nval), "ULL) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if978 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if978 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if978 = (br).pos;
  }
  __auto_type p1 = _if978;
  const char* _if979 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if979 = (br).ty;
  } else {
    _if979 = fn_u__unify_types(lhs_ty, (br).ty);
  }
  __auto_type rty = _if979;
  uint64_t _sa980 = (uint64_t)(fuel);
  uint64_t _sb981 = (uint64_t)(1ULL);
  __auto_type _ta982 = ((_sa980 < _sb981) ? (uint64_t)0 : (uint64_t)(_sa980 - _sb981));
  __auto_type _ta983 = 15ULL;
  __auto_type _ta984 = ts;
  __auto_type _ta985 = p1;
  __auto_type _ta986 = syms;
  __auto_type _ta987 = next_vt;
  __auto_type _ta988 = (br).counter;
  __auto_type _ta989 = lhs_expr;
  __auto_type _ta990 = rty;
  __auto_type _ta991 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta992 = aux_s;
  fuel = _ta982;
  mode = _ta983;
  ts = _ta984;
  pos = _ta985;
  syms = _ta986;
  vtypes = _ta987;
  counter = _ta988;
  lhs_expr = _ta989;
  lhs_ty = _ta990;
  lhs_stmts = _ta991;
  aux_s = _ta992;
  goto _tco;
    _if993 = (ExprRes){0};
  }
    _if994 = _if993;
  }
    _if1094 = _if994;
  } else {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type scr_ty = dirt_map_get_str(vtypes, "$scr_ty");
  ExprRes _if1093 = {0};
  if (((dirt_str_eq(p_tok, "Option") && dirt_str_eq(vname, "Some")) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 4ULL))) {
  __auto_type bname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))));
  __auto_type ity = fn_u__opt_inner(scr_ty);
  __auto_type avt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(ity));
  dirt_rc_retain(avt0);
  DirtMap* _if995 = {0};
  if (fn_u__is_copy_type(ity)) {
    _if995 = dirt_map_insert(avt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if995 = avt0;
  }
  __auto_type avt = _if995;
  dirt_rc_retain(avt);
  uint64_t _sa996 = (uint64_t)(fuel);
  uint64_t _sb997 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa996 < _sb997) ? (uint64_t)0 : (uint64_t)(_sa996 - _sb997)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(7ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if1013 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1013 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".is_some) {\n    __auto_type "), bname), " = "), lhs_expr), ".val;\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if998 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if998 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if998 = (br).pos;
  }
  __auto_type p1 = _if998;
  const char* _if999 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if999 = (br).ty;
  } else {
    _if999 = lhs_ty;
  }
  __auto_type rty = _if999;
  uint64_t _sa1000 = (uint64_t)(fuel);
  uint64_t _sb1001 = (uint64_t)(1ULL);
  __auto_type _ta1002 = ((_sa1000 < _sb1001) ? (uint64_t)0 : (uint64_t)(_sa1000 - _sb1001));
  __auto_type _ta1003 = 15ULL;
  __auto_type _ta1004 = ts;
  __auto_type _ta1005 = p1;
  __auto_type _ta1006 = syms;
  __auto_type _ta1007 = vtypes;
  __auto_type _ta1008 = (br).counter;
  __auto_type _ta1009 = lhs_expr;
  __auto_type _ta1010 = rty;
  __auto_type _ta1011 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1012 = aux_s;
  fuel = _ta1002;
  mode = _ta1003;
  ts = _ta1004;
  pos = _ta1005;
  syms = _ta1006;
  vtypes = _ta1007;
  counter = _ta1008;
  lhs_expr = _ta1009;
  lhs_ty = _ta1010;
  lhs_stmts = _ta1011;
  aux_s = _ta1012;
  goto _tco;
    _if1013 = (ExprRes){0};
  }
    _if1093 = _if1013;
  } else {
  ExprRes _if1092 = {0};
  if ((dirt_str_eq(p_tok, "Option") && dirt_str_eq(vname, "None"))) {
  uint64_t _sa1014 = (uint64_t)(fuel);
  uint64_t _sb1015 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1014 < _sb1015) ? (uint64_t)0 : (uint64_t)(_sa1014 - _sb1015)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if1031 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1031 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " (!"), lhs_expr), ".is_some) {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1016 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1016 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1016 = (br).pos;
  }
  __auto_type p1 = _if1016;
  const char* _if1017 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1017 = (br).ty;
  } else {
    _if1017 = lhs_ty;
  }
  __auto_type rty = _if1017;
  uint64_t _sa1018 = (uint64_t)(fuel);
  uint64_t _sb1019 = (uint64_t)(1ULL);
  __auto_type _ta1020 = ((_sa1018 < _sb1019) ? (uint64_t)0 : (uint64_t)(_sa1018 - _sb1019));
  __auto_type _ta1021 = 15ULL;
  __auto_type _ta1022 = ts;
  __auto_type _ta1023 = p1;
  __auto_type _ta1024 = syms;
  __auto_type _ta1025 = vtypes;
  __auto_type _ta1026 = (br).counter;
  __auto_type _ta1027 = lhs_expr;
  __auto_type _ta1028 = rty;
  __auto_type _ta1029 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1030 = aux_s;
  fuel = _ta1020;
  mode = _ta1021;
  ts = _ta1022;
  pos = _ta1023;
  syms = _ta1024;
  vtypes = _ta1025;
  counter = _ta1026;
  lhs_expr = _ta1027;
  lhs_ty = _ta1028;
  lhs_stmts = _ta1029;
  aux_s = _ta1030;
  goto _tco;
    _if1031 = (ExprRes){0};
  }
    _if1092 = _if1031;
  } else {
  ExprRes _if1091 = {0};
  if (((dirt_str_eq(p_tok, "Result") && ((dirt_str_eq(vname, "Ok") || dirt_str_eq(vname, "Err")))) && (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 4ULL))) {
  __auto_type bname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))));
  __auto_type is_ok_arm = dirt_str_eq(vname, "Ok");
  const char* _if1032 = {0};
  if (is_ok_arm) {
    _if1032 = fn_u__res_ok_ty(scr_ty);
  } else {
    _if1032 = fn_u__res_err_ty(scr_ty);
  }
  __auto_type ity = _if1032;
  __auto_type avt0 = dirt_map_insert(vtypes, bname, (uint64_t)(uintptr_t)(ity));
  dirt_rc_retain(avt0);
  DirtMap* _if1033 = {0};
  if (fn_u__is_copy_type(ity)) {
    _if1033 = dirt_map_insert(avt0, dirt_str_concat("$reuse:", bname), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1033 = avt0;
  }
  __auto_type avt = _if1033;
  dirt_rc_retain(avt);
  uint64_t _sa1034 = (uint64_t)(fuel);
  uint64_t _sb1035 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1034 < _sb1035) ? (uint64_t)0 : (uint64_t)(_sa1034 - _sb1035)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(7ULL))), syms, avt, counter, "", "", "", "");
  ExprRes _if1053 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1053 = br;
  } else {
  const char* _if1036 = {0};
  if (is_ok_arm) {
    _if1036 = dirt_str_concat(lhs_expr, ".is_ok");
  } else {
    _if1036 = dirt_str_concat(dirt_str_concat("!", lhs_expr), ".is_ok");
  }
  __auto_type cond = _if1036;
  const char* _if1037 = {0};
  if (is_ok_arm) {
    _if1037 = ".data.ok";
  } else {
    _if1037 = ".data.err";
  }
  __auto_type fld = _if1037;
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), cond), ") {\n    __auto_type "), bname), " = "), lhs_expr), fld), ";\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1038 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1038 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1038 = (br).pos;
  }
  __auto_type p1 = _if1038;
  const char* _if1039 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1039 = (br).ty;
  } else {
    _if1039 = lhs_ty;
  }
  __auto_type rty = _if1039;
  uint64_t _sa1040 = (uint64_t)(fuel);
  uint64_t _sb1041 = (uint64_t)(1ULL);
  __auto_type _ta1042 = ((_sa1040 < _sb1041) ? (uint64_t)0 : (uint64_t)(_sa1040 - _sb1041));
  __auto_type _ta1043 = 15ULL;
  __auto_type _ta1044 = ts;
  __auto_type _ta1045 = p1;
  __auto_type _ta1046 = syms;
  __auto_type _ta1047 = vtypes;
  __auto_type _ta1048 = (br).counter;
  __auto_type _ta1049 = lhs_expr;
  __auto_type _ta1050 = rty;
  __auto_type _ta1051 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1052 = aux_s;
  fuel = _ta1042;
  mode = _ta1043;
  ts = _ta1044;
  pos = _ta1045;
  syms = _ta1046;
  vtypes = _ta1047;
  counter = _ta1048;
  lhs_expr = _ta1049;
  lhs_ty = _ta1050;
  lhs_stmts = _ta1051;
  aux_s = _ta1052;
  goto _tco;
    _if1053 = (ExprRes){0};
  }
    _if1091 = _if1053;
  } else {
  ExprRes _if1090 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 6ULL)) {
  __auto_type pr = fn_u__parse_pat_fields(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), dirt_str_concat(dirt_str_concat(p_tok, "::"), vname), lhs_expr, vname, syms, vtypes, "");
  uint64_t _sa1054 = (uint64_t)(fuel);
  uint64_t _sb1055 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1054 < _sb1055) ? (uint64_t)0 : (uint64_t)(_sa1054 - _sb1055)), 1ULL, ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, counter, "", "", "", "");
  ExprRes _if1071 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1071 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (pr).stmts), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1056 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1056 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1056 = (br).pos;
  }
  __auto_type p1 = _if1056;
  const char* _if1057 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1057 = (br).ty;
  } else {
    _if1057 = lhs_ty;
  }
  __auto_type rty = _if1057;
  uint64_t _sa1058 = (uint64_t)(fuel);
  uint64_t _sb1059 = (uint64_t)(1ULL);
  __auto_type _ta1060 = ((_sa1058 < _sb1059) ? (uint64_t)0 : (uint64_t)(_sa1058 - _sb1059));
  __auto_type _ta1061 = 15ULL;
  __auto_type _ta1062 = ts;
  __auto_type _ta1063 = p1;
  __auto_type _ta1064 = syms;
  __auto_type _ta1065 = vtypes;
  __auto_type _ta1066 = (br).counter;
  __auto_type _ta1067 = lhs_expr;
  __auto_type _ta1068 = rty;
  __auto_type _ta1069 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1070 = aux_s;
  fuel = _ta1060;
  mode = _ta1061;
  ts = _ta1062;
  pos = _ta1063;
  syms = _ta1064;
  vtypes = _ta1065;
  counter = _ta1066;
  lhs_expr = _ta1067;
  lhs_ty = _ta1068;
  lhs_stmts = _ta1069;
  aux_s = _ta1070;
  goto _tco;
    _if1071 = (ExprRes){0};
  }
    _if1090 = _if1071;
  } else {
  uint64_t _sa1072 = (uint64_t)(fuel);
  uint64_t _sb1073 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1072 < _sb1073) ? (uint64_t)0 : (uint64_t)(_sa1072 - _sb1073)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if1089 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1089 = br;
  } else {
  __auto_type arm = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", pfx), " ("), lhs_expr), ".tag == "), p_tok), "__"), vname), ") {\n"), (br).stmts), "    "), aux_s), " = "), (br).expr), ";\n  }\n");
  uint64_t _if1074 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) == 10ULL)) {
    _if1074 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  } else {
    _if1074 = (br).pos;
  }
  __auto_type p1 = _if1074;
  const char* _if1075 = {0};
  if (dirt_str_eq(lhs_ty, "")) {
    _if1075 = (br).ty;
  } else {
    _if1075 = lhs_ty;
  }
  __auto_type rty = _if1075;
  uint64_t _sa1076 = (uint64_t)(fuel);
  uint64_t _sb1077 = (uint64_t)(1ULL);
  __auto_type _ta1078 = ((_sa1076 < _sb1077) ? (uint64_t)0 : (uint64_t)(_sa1076 - _sb1077));
  __auto_type _ta1079 = 15ULL;
  __auto_type _ta1080 = ts;
  __auto_type _ta1081 = p1;
  __auto_type _ta1082 = syms;
  __auto_type _ta1083 = vtypes;
  __auto_type _ta1084 = (br).counter;
  __auto_type _ta1085 = lhs_expr;
  __auto_type _ta1086 = rty;
  __auto_type _ta1087 = dirt_str_concat(lhs_stmts, arm);
  __auto_type _ta1088 = aux_s;
  fuel = _ta1078;
  mode = _ta1079;
  ts = _ta1080;
  pos = _ta1081;
  syms = _ta1082;
  vtypes = _ta1083;
  counter = _ta1084;
  lhs_expr = _ta1085;
  lhs_ty = _ta1086;
  lhs_stmts = _ta1087;
  aux_s = _ta1088;
  goto _tco;
    _if1089 = (ExprRes){0};
  }
    _if1090 = _if1089;
  }
    _if1091 = _if1090;
  }
    _if1092 = _if1091;
  }
    _if1093 = _if1092;
  }
    _if1094 = _if1093;
  }
    _if1095 = _if1094;
  }
    _if1096 = _if1095;
  }
    _if1355 = _if1096;
  } else {
  __auto_type k = dirt_array_get_u64((ts).kinds, pos);
  __auto_type txt = dirt_array_get_str((ts).texts, pos);
  ExprRes _if1354 = {0};
  if ((k == 2ULL)) {
  __auto_type canon = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(txt)));
  ExprRes _st1097 = {0};
  _st1097.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1097.stmts = "";
  _st1097.expr = dirt_str_concat(canon, "ULL");
  _st1097.ty = "IntLit";
  _st1097.counter = counter;
  _st1097.err = "";
    _if1354 = _st1097;
  } else {
  ExprRes _if1353 = {0};
  if ((k == 34ULL)) {
  ExprRes _st1098 = {0};
  _st1098.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1098.stmts = "";
  _st1098.expr = txt;
  _st1098.ty = "F64";
  _st1098.counter = counter;
  _st1098.err = "";
    _if1353 = _st1098;
  } else {
  ExprRes _if1352 = {0};
  if ((k == 29ULL)) {
  uint64_t _sa1099 = (uint64_t)(fuel);
  uint64_t _sb1100 = (uint64_t)(1ULL);
  __auto_type ur = fn_u__emit_expr(((_sa1099 < _sb1100) ? (uint64_t)0 : (uint64_t)(_sa1099 - _sb1100)), 2ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1104 = {0};
  if ((!dirt_str_eq((ur).err, ""))) {
    _if1104 = ur;
  } else {
  ExprRes _if1103 = {0};
  if ((!dirt_str_eq((ur).ty, "Bool"))) {
  ExprRes _st1101 = {0};
  _st1101.pos = pos;
  _st1101.stmts = "";
  _st1101.expr = "0";
  _st1101.ty = "U64";
  _st1101.counter = (ur).counter;
  _st1101.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("unary '!' requires Bool, got '", (ur).ty), "'"), "");
    _if1103 = _st1101;
  } else {
  ExprRes _st1102 = {0};
  _st1102.pos = (ur).pos;
  _st1102.stmts = (ur).stmts;
  _st1102.expr = dirt_str_concat(dirt_str_concat("(!(", (ur).expr), "))");
  _st1102.ty = "Bool";
  _st1102.counter = (ur).counter;
  _st1102.err = "";
    _if1103 = _st1102;
  }
    _if1104 = _if1103;
  }
    _if1352 = _if1104;
  } else {
  ExprRes _if1351 = {0};
  if ((k == 28ULL)) {
  __auto_type hname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _st1105 = {0};
  _st1105.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st1105.stmts = "";
  _st1105.expr = "0";
  _st1105.ty = "U64";
  _st1105.counter = counter;
  _st1105.err = fn_u__fmt_diag("HoleGoal", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("typed hole ?", hname), " in fn '"), dirt_map_get_str(vtypes, "$cur_fn")), "' (expected '"), cur_ret), "')"), dirt_str_concat(dirt_str_concat(dirt_str_concat("replace ?", hname), " with a value of type "), cur_ret));
    _if1351 = _st1105;
  } else {
  ExprRes _if1350 = {0};
  if (dirt_str_eq(txt, "while")) {
  ExprRes _if1116 = {0};
  if ((dirt_map_contains(vtypes, "$eff:Diverge") == false)) {
  ExprRes _st1106 = {0};
  _st1106.pos = pos;
  _st1106.stmts = "";
  _st1106.expr = "0";
  _st1106.ty = "U64";
  _st1106.counter = counter;
  _st1106.err = fn_u__fmt_diag("MissingCapability", ts, pos, "'while' loop requires capability 'Diverge'", "add 'needs { Diverge }' (forbidden in pure fns and laws)");
    _if1116 = _st1106;
  } else {
  uint64_t _sa1107 = (uint64_t)(fuel);
  uint64_t _sb1108 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_expr(((_sa1107 < _sb1108) ? (uint64_t)0 : (uint64_t)(_sa1107 - _sb1108)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1115 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if1115 = cr;
  } else {
  ExprRes _if1114 = {0};
  if ((!dirt_str_eq((cr).ty, "Bool"))) {
  ExprRes _st1109 = {0};
  _st1109.pos = pos;
  _st1109.stmts = "";
  _st1109.expr = "0";
  _st1109.ty = "U64";
  _st1109.counter = (cr).counter;
  _st1109.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("while condition must be Bool, got '", (cr).ty), "'"), "");
    _if1114 = _st1109;
  } else {
  uint64_t _sa1110 = (uint64_t)(fuel);
  uint64_t _sb1111 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1110 < _sb1111) ? (uint64_t)0 : (uint64_t)(_sa1110 - _sb1111)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), (cr).counter, "", "", "", "");
  ExprRes _if1113 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1113 = br;
  } else {
  __auto_type wcode = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  while (1) {\n", (cr).stmts), "    if (!("), (cr).expr), ")) break;\n"), (br).stmts), "    (void)("), (br).expr), ");\n  }\n");
  ExprRes _st1112 = {0};
  _st1112.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1112.stmts = wcode;
  _st1112.expr = "0";
  _st1112.ty = "Unit";
  _st1112.counter = (br).counter;
  _st1112.err = "";
    _if1113 = _st1112;
  }
    _if1114 = _if1113;
  }
    _if1115 = _if1114;
  }
    _if1116 = _if1115;
  }
    _if1350 = _if1116;
  } else {
  ExprRes _if1349 = {0};
  if (dirt_str_eq(txt, "for")) {
  __auto_type has_acc = (dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 17ULL);
  const char* _if1117 = {0};
  if (has_acc) {
    _if1117 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  } else {
    _if1117 = "";
  }
  __auto_type acc_name = _if1117;
  ExprRes _if1121 = {0};
  if (has_acc) {
  uint64_t _sa1118 = (uint64_t)(fuel);
  uint64_t _sb1119 = (uint64_t)(1ULL);
    _if1121 = fn_u__emit_expr(((_sa1118 < _sb1119) ? (uint64_t)0 : (uint64_t)(_sa1118 - _sb1119)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  } else {
  ExprRes _st1120 = {0};
  _st1120.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1120.stmts = "";
  _st1120.expr = "0";
  _st1120.ty = "Unit";
  _st1120.counter = counter;
  _st1120.err = "";
    _if1121 = _st1120;
  }
  __auto_type init_r = _if1121;
  ExprRes _if1148 = {0};
  if ((!dirt_str_eq((init_r).err, ""))) {
    _if1148 = init_r;
  } else {
  uint64_t _if1122 = {0};
  if ((has_acc && (dirt_array_get_u64((ts).kinds, (init_r).pos) == 13ULL))) {
    _if1122 = ((uint64_t)((uint64_t)((init_r).pos) + (uint64_t)(1ULL)));
  } else {
    _if1122 = (init_r).pos;
  }
  __auto_type p_iter = _if1122;
  __auto_type ivar = dirt_array_get_str((ts).texts, p_iter);
  uint64_t _sa1123 = (uint64_t)(fuel);
  uint64_t _sb1124 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_expr(((_sa1123 < _sb1124) ? (uint64_t)0 : (uint64_t)(_sa1123 - _sb1124)), 1ULL, ts, ((uint64_t)((uint64_t)(p_iter) + (uint64_t)(2ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), (init_r).counter, "", "", "", "");
  ExprRes _if1147 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if1147 = sr;
  } else {
  ExprRes _if1146 = {0};
  if ((dirt_array_get_u64((ts).kinds, (sr).pos) == 33ULL)) {
  uint64_t _sa1125 = (uint64_t)(fuel);
  uint64_t _sb1126 = (uint64_t)(1ULL);
  __auto_type er = fn_u__emit_expr(((_sa1125 < _sb1126) ? (uint64_t)0 : (uint64_t)(_sa1125 - _sb1126)), 1ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), (sr).counter, "", "", "", "");
  ExprRes _if1135 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if1135 = er;
  } else {
  __auto_type acc_ty = fn_u__resolve_concrete_ty((init_r).ty);
  __auto_type fvt0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, ivar, (uint64_t)(uintptr_t)("U64")), dirt_str_concat("$reuse:", ivar), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(fvt0);
  DirtMap* _if1127 = {0};
  if (has_acc) {
    _if1127 = dirt_map_insert(dirt_map_insert(fvt0, acc_name, (uint64_t)(uintptr_t)(acc_ty)), dirt_str_concat("$reuse:", acc_name), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1127 = fvt0;
  }
  __auto_type fvt = _if1127;
  dirt_rc_retain(fvt);
  uint64_t _sa1128 = (uint64_t)(fuel);
  uint64_t _sb1129 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1128 < _sb1129) ? (uint64_t)0 : (uint64_t)(_sa1128 - _sb1129)), 0ULL, ts, ((uint64_t)((uint64_t)((er).pos) + (uint64_t)(1ULL))), syms, fvt, (er).counter, "", "", "", "");
  ExprRes _if1134 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1134 = br;
  } else {
  __auto_type fs = dirt_str_concat("_fs", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type fe = dirt_str_concat("_fe", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL))))));
  const char* _if1130 = {0};
  if (has_acc) {
    _if1130 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((init_r).stmts, "  "), fn_u__c_type_of(acc_ty)), " "), acc_name), " = "), (init_r).expr), ";\n");
  } else {
    _if1130 = "";
  }
  __auto_type acc_decl = _if1130;
  const char* _if1131 = {0};
  if (has_acc) {
    _if1131 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    ", acc_name), " = "), (br).expr), ";\n");
  } else {
    _if1131 = dirt_str_concat(dirt_str_concat("    (void)(", (br).expr), ");\n");
  }
  __auto_type upd = _if1131;
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(acc_decl, (sr).stmts), (er).stmts), "  uint64_t "), fs), " = (uint64_t)("), (sr).expr), ");\n"), "  uint64_t "), fe), " = (uint64_t)("), (er).expr), ");\n"), "  for (uint64_t "), ivar), " = "), fs), "; "), ivar), " < "), fe), "; "), ivar), "++) {\n"), (br).stmts), upd), "  }\n");
  const char* _if1132 = {0};
  if (has_acc) {
    _if1132 = acc_name;
  } else {
    _if1132 = "0";
  }
  __auto_type out_e = _if1132;
  ExprRes _st1133 = {0};
  _st1133.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1133.stmts = code;
  _st1133.expr = out_e;
  _st1133.ty = acc_ty;
  _st1133.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(2ULL)));
  _st1133.err = "";
    _if1134 = _st1133;
  }
    _if1135 = _if1134;
  }
    _if1146 = _if1135;
  } else {
  __auto_type acc_ty = fn_u__resolve_concrete_ty((init_r).ty);
  const char* _if1136 = {0};
  if (dirt_str_starts_with((sr).ty, "Array<")) {
    _if1136 = fn_u__arr_inner((sr).ty);
  } else {
    _if1136 = "U64";
  }
  __auto_type ety = _if1136;
  __auto_type fvt0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, ivar, (uint64_t)(uintptr_t)(ety)), dirt_str_concat("$reuse:", ivar), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(fvt0);
  DirtMap* _if1137 = {0};
  if (has_acc) {
    _if1137 = dirt_map_insert(dirt_map_insert(fvt0, acc_name, (uint64_t)(uintptr_t)(acc_ty)), dirt_str_concat("$reuse:", acc_name), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1137 = fvt0;
  }
  __auto_type fvt = _if1137;
  dirt_rc_retain(fvt);
  uint64_t _sa1138 = (uint64_t)(fuel);
  uint64_t _sb1139 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1138 < _sb1139) ? (uint64_t)0 : (uint64_t)(_sa1138 - _sb1139)), 0ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, fvt, (sr).counter, "", "", "", "");
  ExprRes _if1145 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1145 = br;
  } else {
  __auto_type fa = dirt_str_concat("_fa", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type fi = dirt_str_concat("_fi", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL))))));
  const char* _if1140 = {0};
  if (has_acc) {
    _if1140 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((init_r).stmts, "  "), fn_u__c_type_of(acc_ty)), " "), acc_name), " = "), (init_r).expr), ";\n");
  } else {
    _if1140 = "";
  }
  __auto_type acc_decl = _if1140;
  const char* _if1141 = {0};
  if (dirt_str_eq(ety, "String")) {
    _if1141 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_str(", fa), ", "), fi), ")");
  } else {
    _if1141 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_array_get_u64(", fa), ", "), fi), ")");
  }
  __auto_type getter = _if1141;
  const char* _if1142 = {0};
  if (has_acc) {
    _if1142 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("    ", acc_name), " = "), (br).expr), ";\n");
  } else {
    _if1142 = dirt_str_concat(dirt_str_concat("    (void)(", (br).expr), ");\n");
  }
  __auto_type upd = _if1142;
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(acc_decl, (sr).stmts), "  DirtArray* "), fa), " = "), (sr).expr), ";\n"), "  for (uint64_t "), fi), " = 0; "), fi), " < dirt_array_len("), fa), "); "), fi), "++) {\n"), "    "), fn_u__c_type_of(ety)), " "), ivar), " = "), getter), ";\n"), (br).stmts), upd), "  }\n");
  const char* _if1143 = {0};
  if (has_acc) {
    _if1143 = acc_name;
  } else {
    _if1143 = "0";
  }
  __auto_type out_e = _if1143;
  ExprRes _st1144 = {0};
  _st1144.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1144.stmts = code;
  _st1144.expr = out_e;
  _st1144.ty = acc_ty;
  _st1144.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(2ULL)));
  _st1144.err = "";
    _if1145 = _st1144;
  }
    _if1146 = _if1145;
  }
    _if1147 = _if1146;
  }
    _if1148 = _if1147;
  }
    _if1349 = _if1148;
  } else {
  ExprRes _if1348 = {0};
  if ((k == 25ULL)) {
  __auto_type num = dirt_u64_to_str((uint64_t)(fn_u__str_to_u64(dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))))));
  ExprRes _st1149 = {0};
  _st1149.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st1149.stmts = "";
  _st1149.expr = dirt_str_concat(dirt_str_concat("(-", num), "LL)");
  _st1149.ty = "I64";
  _st1149.counter = counter;
  _st1149.err = "";
    _if1348 = _st1149;
  } else {
  ExprRes _if1347 = {0};
  if ((k == 3ULL)) {
  ExprRes _st1150 = {0};
  _st1150.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1150.stmts = "";
  _st1150.expr = txt;
  _st1150.ty = "String";
  _st1150.counter = counter;
  _st1150.err = "";
    _if1347 = _st1150;
  } else {
  ExprRes _if1346 = {0};
  if ((k == 4ULL)) {
  ExprRes _if1158 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 5ULL)) {
  ExprRes _st1151 = {0};
  _st1151.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  _st1151.stmts = "";
  _st1151.expr = "0";
  _st1151.ty = "Unit";
  _st1151.counter = counter;
  _st1151.err = "";
    _if1158 = _st1151;
  } else {
  uint64_t _sa1152 = (uint64_t)(fuel);
  uint64_t _sb1153 = (uint64_t)(1ULL);
  __auto_type ir = fn_u__emit_expr(((_sa1152 < _sb1153) ? (uint64_t)0 : (uint64_t)(_sa1152 - _sb1153)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if1157 = {0};
  if ((!dirt_str_eq((ir).err, ""))) {
    _if1157 = ir;
  } else {
  ExprRes _if1156 = {0};
  if ((dirt_array_get_u64((ts).kinds, (ir).pos) != 5ULL)) {
  ExprRes _st1154 = {0};
  _st1154.pos = (ir).pos;
  _st1154.stmts = "";
  _st1154.expr = "0";
  _st1154.ty = "U64";
  _st1154.counter = (ir).counter;
  _st1154.err = "SyntaxError";
    _if1156 = _st1154;
  } else {
  ExprRes _st1155 = {0};
  _st1155.pos = ((uint64_t)((uint64_t)((ir).pos) + (uint64_t)(1ULL)));
  _st1155.stmts = (ir).stmts;
  _st1155.expr = dirt_str_concat(dirt_str_concat("(", (ir).expr), ")");
  _st1155.ty = (ir).ty;
  _st1155.counter = (ir).counter;
  _st1155.err = "";
    _if1156 = _st1155;
  }
    _if1157 = _if1156;
  }
    _if1158 = _if1157;
  }
    _if1346 = _if1158;
  } else {
  ExprRes _if1345 = {0};
  if ((k == 6ULL)) {
  uint64_t _sa1159 = (uint64_t)(fuel);
  uint64_t _sb1160 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1159 < _sb1160) ? (uint64_t)0 : (uint64_t)(_sa1159 - _sb1160)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _if1164 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1164 = br;
  } else {
  ExprRes _if1163 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st1161 = {0};
  _st1161.pos = (br).pos;
  _st1161.stmts = "";
  _st1161.expr = "0";
  _st1161.ty = "U64";
  _st1161.counter = (br).counter;
  _st1161.err = "SyntaxError";
    _if1163 = _st1161;
  } else {
  ExprRes _st1162 = {0};
  _st1162.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1162.stmts = (br).stmts;
  _st1162.expr = (br).expr;
  _st1162.ty = (br).ty;
  _st1162.counter = (br).counter;
  _st1162.err = "";
    _if1163 = _st1162;
  }
    _if1164 = _if1163;
  }
    _if1345 = _if1164;
  } else {
  ExprRes _if1344 = {0};
  if ((dirt_str_eq(txt, "true") || dirt_str_eq(txt, "false"))) {
  ExprRes _st1165 = {0};
  _st1165.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1165.stmts = "";
  _st1165.expr = txt;
  _st1165.ty = "Bool";
  _st1165.counter = counter;
  _st1165.err = "";
    _if1344 = _st1165;
  } else {
  ExprRes _if1343 = {0};
  if (dirt_str_eq(txt, "if")) {
  uint64_t _sa1166 = (uint64_t)(fuel);
  uint64_t _sb1167 = (uint64_t)(1ULL);
  __auto_type cr = fn_u__emit_expr(((_sa1166 < _sb1167) ? (uint64_t)0 : (uint64_t)(_sa1166 - _sb1167)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1185 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
    _if1185 = cr;
  } else {
  ExprRes _if1184 = {0};
  if ((!dirt_str_eq((cr).ty, "Bool"))) {
  ExprRes _st1168 = {0};
  _st1168.pos = (cr).pos;
  _st1168.stmts = "";
  _st1168.expr = "0";
  _st1168.ty = "U64";
  _st1168.counter = (cr).counter;
  _st1168.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("if condition must be Bool, got '", (cr).ty), "'"), "");
    _if1184 = _st1168;
  } else {
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  __auto_type zg = fn_u__cond_proves_zero_guard(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), (cr).pos, p0);
  DirtMap* _if1169 = {0};
  if (((zg == 1ULL) && (!dirt_str_eq(p0, "")))) {
    _if1169 = dirt_map_insert(vtypes, dirt_str_concat("$nonzero:", p0), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1169 = vtypes;
  }
  __auto_type vt_then = _if1169;
  dirt_rc_retain(vt_then);
  DirtMap* _if1170 = {0};
  if (((zg == 2ULL) && (!dirt_str_eq(p0, "")))) {
    _if1170 = dirt_map_insert(vtypes, dirt_str_concat("$nonzero:", p0), (uint64_t)(uintptr_t)("1"));
  } else {
    _if1170 = vtypes;
  }
  __auto_type vt_else = _if1170;
  dirt_rc_retain(vt_else);
  uint64_t _sa1171 = (uint64_t)(fuel);
  uint64_t _sb1172 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa1171 < _sb1172) ? (uint64_t)0 : (uint64_t)(_sa1171 - _sb1172)), 0ULL, ts, ((uint64_t)((uint64_t)((cr).pos) + (uint64_t)(1ULL))), syms, vt_then, (cr).counter, "", "", "", "");
  ExprRes _if1183 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if1183 = tr;
  } else {
  __auto_type p_else = ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL)));
  ExprRes _if1178 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, p_else), "if")) {
  uint64_t _sa1173 = (uint64_t)(fuel);
  uint64_t _sb1174 = (uint64_t)(1ULL);
    _if1178 = fn_u__emit_expr(((_sa1173 < _sb1174) ? (uint64_t)0 : (uint64_t)(_sa1173 - _sb1174)), 3ULL, ts, p_else, syms, vt_else, (tr).counter, "", "", "", "");
  } else {
  uint64_t _sa1175 = (uint64_t)(fuel);
  uint64_t _sb1176 = (uint64_t)(1ULL);
  __auto_type e_inner = fn_u__emit_expr(((_sa1175 < _sb1176) ? (uint64_t)0 : (uint64_t)(_sa1175 - _sb1176)), 0ULL, ts, ((uint64_t)((uint64_t)(p_else) + (uint64_t)(1ULL))), syms, vt_else, (tr).counter, "", "", "", "");
  ExprRes _st1177 = {0};
  _st1177.pos = ((uint64_t)((uint64_t)((e_inner).pos) + (uint64_t)(1ULL)));
  _st1177.stmts = (e_inner).stmts;
  _st1177.expr = (e_inner).expr;
  _st1177.ty = (e_inner).ty;
  _st1177.counter = (e_inner).counter;
  _st1177.err = (e_inner).err;
    _if1178 = _st1177;
  }
  __auto_type er = _if1178;
  ExprRes _if1182 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
    _if1182 = er;
  } else {
  ExprRes _if1181 = {0};
  if ((fn_u__types_compat((tr).ty, (er).ty) == false)) {
  ExprRes _st1179 = {0};
  _st1179.pos = pos;
  _st1179.stmts = "";
  _st1179.expr = "0";
  _st1179.ty = "U64";
  _st1179.counter = (er).counter;
  _st1179.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("if branches have incompatible types '", (tr).ty), "' and '"), (er).ty), "'"), "");
    _if1181 = _st1179;
  } else {
  __auto_type ity = fn_u__unify_types((tr).ty, (er).ty);
  __auto_type mvar = dirt_str_concat("_if", dirt_u64_to_str((uint64_t)((er).counter)));
  __auto_type cty = fn_u__c_type_of(ity);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((cr).stmts, "  "), cty), " "), mvar), " = {0};\n"), "  if ("), (cr).expr), ") {\n"), (tr).stmts), "    "), mvar), " = "), (tr).expr), ";\n  } else {\n"), (er).stmts), "    "), mvar), " = "), (er).expr), ";\n  }\n");
  ExprRes _st1180 = {0};
  _st1180.pos = (er).pos;
  _st1180.stmts = code;
  _st1180.expr = mvar;
  _st1180.ty = ity;
  _st1180.counter = ((uint64_t)((uint64_t)((er).counter) + (uint64_t)(1ULL)));
  _st1180.err = "";
    _if1181 = _st1180;
  }
    _if1182 = _if1181;
  }
    _if1183 = _if1182;
  }
    _if1184 = _if1183;
  }
    _if1185 = _if1184;
  }
    _if1343 = _if1185;
  } else {
  ExprRes _if1342 = {0};
  if (dirt_str_eq(txt, "match")) {
  uint64_t _sa1186 = (uint64_t)(fuel);
  uint64_t _sb1187 = (uint64_t)(1ULL);
  __auto_type sr = fn_u__emit_expr(((_sa1186 < _sb1187) ? (uint64_t)0 : (uint64_t)(_sa1186 - _sb1187)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1199 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
    _if1199 = sr;
  } else {
  __auto_type scr_v = dirt_str_concat("_scr", dirt_u64_to_str((uint64_t)((sr).counter)));
  __auto_type out_v = dirt_str_concat("_m", dirt_u64_to_str((uint64_t)(((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(1ULL))))));
  const char* _if1188 = {0};
  if (((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)))) == 1ULL) && ((sr).pos == ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))))) {
    _if1188 = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  } else {
    _if1188 = "";
  }
  __auto_type svar = _if1188;
  __auto_type mvt = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, "$scr_ty", (uint64_t)(uintptr_t)((sr).ty)), "$scr_var", (uint64_t)(uintptr_t)(svar)), "$scr_has_zero", (uint64_t)(uintptr_t)("0"));
  dirt_rc_retain(mvt);
  uint64_t _sa1189 = (uint64_t)(fuel);
  uint64_t _sb1190 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1189 < _sb1190) ? (uint64_t)0 : (uint64_t)(_sa1189 - _sb1190)), 15ULL, ts, ((uint64_t)((uint64_t)((sr).pos) + (uint64_t)(1ULL))), syms, mvt, ((uint64_t)((uint64_t)((sr).counter) + (uint64_t)(2ULL))), scr_v, "", "", out_v);
  ExprRes _if1198 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1198 = ar;
  } else {
  ExprRes _if1197 = {0};
  if ((((fn_u__is_int_type((sr).ty) || dirt_str_eq((sr).ty, "String"))) && (dirt_str_contains((ar).stmts, "else {") == false))) {
  ExprRes _st1191 = {0};
  _st1191.pos = (ar).pos;
  _st1191.stmts = "";
  _st1191.expr = "0";
  _st1191.ty = "U64";
  _st1191.counter = (ar).counter;
  _st1191.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, dirt_str_concat(dirt_str_concat("match on '", (sr).ty), "' requires wildcard '_' arm"), "add '_ => ...'");
    _if1197 = _st1191;
  } else {
  ExprRes _if1196 = {0};
  if (((dirt_str_starts_with((sr).ty, "Option<") && (dirt_str_contains((ar).stmts, "else {") == false)) && (((dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(", scr_v), ".is_some)")) == false) || (dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(!", scr_v), ".is_some)")) == false))))) {
  ExprRes _st1192 = {0};
  _st1192.pos = (ar).pos;
  _st1192.stmts = "";
  _st1192.expr = "0";
  _st1192.ty = "U64";
  _st1192.counter = (ar).counter;
  _st1192.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, "match on Option must cover Some and None", "add Option::Some(...) and Option::None");
    _if1196 = _st1192;
  } else {
  ExprRes _if1195 = {0};
  if (((dirt_str_starts_with((sr).ty, "Result<") && (dirt_str_contains((ar).stmts, "else {") == false)) && (((dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(", scr_v), ".is_ok)")) == false) || (dirt_str_contains((ar).stmts, dirt_str_concat(dirt_str_concat("(!", scr_v), ".is_ok)")) == false))))) {
  ExprRes _st1193 = {0};
  _st1193.pos = (ar).pos;
  _st1193.stmts = "";
  _st1193.expr = "0";
  _st1193.ty = "U64";
  _st1193.counter = (ar).counter;
  _st1193.err = fn_u__fmt_diag("NonExhaustiveMatch", ts, pos, "match on Result must cover Ok and Err", "add Result::Ok(...) and Result::Err(...)");
    _if1195 = _st1193;
  } else {
  __auto_type cty = fn_u__c_type_of((ar).ty);
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((sr).stmts, "  __auto_type "), scr_v), " = "), (sr).expr), ";\n"), "  "), cty), " "), out_v), " = {0};\n"), (ar).stmts);
  ExprRes _st1194 = {0};
  _st1194.pos = (ar).pos;
  _st1194.stmts = code;
  _st1194.expr = out_v;
  _st1194.ty = (ar).ty;
  _st1194.counter = (ar).counter;
  _st1194.err = "";
    _if1195 = _st1194;
  }
    _if1196 = _if1195;
  }
    _if1197 = _if1196;
  }
    _if1198 = _if1197;
  }
    _if1199 = _if1198;
  }
    _if1342 = _if1199;
  } else {
  ExprRes _if1341 = {0};
  if (dirt_str_eq(txt, "provide")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  __auto_type ename = dirt_map_get_str((syms).layer_eff, lname);
  __auto_type is_ext = dirt_map_get_u64((syms).layer_extern, lname);
  __auto_type mlist = dirt_map_get_str((syms).eff_methods, ename);
  __auto_type pr = fn_u__emit_provide_setup(((uint64_t)((uint64_t)(dirt_str_len(mlist)) + (uint64_t)(2ULL))), mlist, 0ULL, ename, lname, is_ext, counter, "", "");
  ExprRes _if1206 = {0};
  if ((!dirt_str_eq((pr).err, ""))) {
    _if1206 = pr;
  } else {
  __auto_type prev_unw = dirt_map_get_str(vtypes, "$prov_unwind");
  __auto_type nvt = dirt_map_insert(dirt_map_insert(dirt_map_insert(vtypes, dirt_str_concat("$eff:", ename), (uint64_t)(uintptr_t)("1")), "$tail", (uint64_t)(uintptr_t)("0")), "$prov_unwind", (uint64_t)(uintptr_t)(dirt_str_concat((pr).expr, prev_unw)));
  dirt_rc_retain(nvt);
  uint64_t _sa1200 = (uint64_t)(fuel);
  uint64_t _sb1201 = (uint64_t)(1ULL);
  __auto_type br = fn_u__emit_expr(((_sa1200 < _sb1201) ? (uint64_t)0 : (uint64_t)(_sa1200 - _sb1201)), 0ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), syms, nvt, (pr).counter, "", "", "", "");
  ExprRes _if1205 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
    _if1205 = br;
  } else {
  ExprRes _if1204 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  ExprRes _st1202 = {0};
  _st1202.pos = (br).pos;
  _st1202.stmts = "";
  _st1202.expr = "0";
  _st1202.ty = "U64";
  _st1202.counter = (br).counter;
  _st1202.err = "SyntaxError";
    _if1204 = _st1202;
  } else {
  __auto_type pv = dirt_str_concat("_prov", dirt_u64_to_str((uint64_t)((br).counter)));
  __auto_type code = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((pr).stmts, (br).stmts), "  __auto_type "), pv), " = "), (br).expr), ";\n"), (pr).expr);
  ExprRes _st1203 = {0};
  _st1203.pos = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  _st1203.stmts = code;
  _st1203.expr = pv;
  _st1203.ty = (br).ty;
  _st1203.counter = ((uint64_t)((uint64_t)((br).counter) + (uint64_t)(1ULL)));
  _st1203.err = "";
    _if1204 = _st1203;
  }
    _if1205 = _if1204;
  }
    _if1206 = _if1205;
  }
    _if1341 = _if1206;
  } else {
  ExprRes _if1340 = {0};
  if ((k == 1ULL)) {
  __auto_type k1 = dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  ExprRes _if1338 = {0};
  if ((k1 == 12ULL)) {
  __auto_type vname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  ExprRes _if1291 = {0};
  if ((dirt_str_eq(txt, "Array") && dirt_str_eq(vname, "new"))) {
  ExprRes _st1207 = {0};
  _st1207.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1207.stmts = "";
  _st1207.expr = "dirt_array_new()";
  _st1207.ty = "Array";
  _st1207.counter = counter;
  _st1207.err = "";
    _if1291 = _st1207;
  } else {
  ExprRes _if1290 = {0};
  if ((dirt_str_eq(txt, "Map") && dirt_str_eq(vname, "new"))) {
  ExprRes _st1208 = {0};
  _st1208.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1208.stmts = "";
  _st1208.expr = "dirt_map_new()";
  _st1208.ty = "Map";
  _st1208.counter = counter;
  _st1208.err = "";
    _if1290 = _st1208;
  } else {
  ExprRes _if1289 = {0};
  if ((dirt_str_eq(txt, "Bytes") && dirt_str_eq(vname, "from_str"))) {
  uint64_t _sa1209 = (uint64_t)(fuel);
  uint64_t _sb1210 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1209 < _sb1210) ? (uint64_t)0 : (uint64_t)(_sa1209 - _sb1210)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1211 = {0};
  _st1211.pos = (ar).pos;
  _st1211.stmts = (ar).stmts;
  _st1211.expr = dirt_str_concat(dirt_str_concat("dirt_bytes_from_str(", (ar).expr), ")");
  _st1211.ty = "Bytes";
  _st1211.counter = (ar).counter;
  _st1211.err = (ar).err;
    _if1289 = _st1211;
  } else {
  ExprRes _if1288 = {0};
  if ((dirt_str_eq(txt, "Bytes") && dirt_str_eq(vname, "from_utf8"))) {
  uint64_t _sa1212 = (uint64_t)(fuel);
  uint64_t _sb1213 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1212 < _sb1213) ? (uint64_t)0 : (uint64_t)(_sa1212 - _sb1213)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  __auto_type ov = dirt_str_concat("_bu", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  Opt__String "), ov), " = {0}; { const char* _bs = dirt_bytes_to_utf8("), (ar).expr), "); if (_bs) { "), ov), ".is_some = true; "), ov), ".val = _bs; } }\n");
  ExprRes _st1214 = {0};
  _st1214.pos = (ar).pos;
  _st1214.stmts = st;
  _st1214.expr = ov;
  _st1214.ty = "Option<String>";
  _st1214.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1214.err = (ar).err;
    _if1288 = _st1214;
  } else {
  ExprRes _if1287 = {0};
  if ((dirt_str_eq(txt, "Arena") && dirt_str_eq(vname, "mark"))) {
  ExprRes _st1215 = {0};
  _st1215.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1215.stmts = "";
  _st1215.expr = "dirt_arena_mark()";
  _st1215.ty = "U64";
  _st1215.counter = counter;
  _st1215.err = "";
    _if1287 = _st1215;
  } else {
  ExprRes _if1286 = {0};
  if ((dirt_str_eq(txt, "Arena") && dirt_str_eq(vname, "reset"))) {
  uint64_t _sa1216 = (uint64_t)(fuel);
  uint64_t _sb1217 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1216 < _sb1217) ? (uint64_t)0 : (uint64_t)(_sa1216 - _sb1217)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1218 = {0};
  _st1218.pos = (ar).pos;
  _st1218.stmts = dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  dirt_arena_reset("), (ar).expr), ");\n");
  _st1218.expr = "0";
  _st1218.ty = "Unit";
  _st1218.counter = (ar).counter;
  _st1218.err = (ar).err;
    _if1286 = _st1218;
  } else {
  ExprRes _if1285 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "get_str"))) {
  uint64_t _sa1219 = (uint64_t)(fuel);
  uint64_t _sb1220 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1219 < _sb1220) ? (uint64_t)0 : (uint64_t)(_sa1219 - _sb1220)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  __auto_type ov = dirt_str_concat("_js", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  Opt__String "), ov), " = {0}; { const char* _jv = dirt_json_get_str("), (ar).expr), ", "), (ar).ty), "); if (_jv) { "), ov), ".is_some = true; "), ov), ".val = _jv; } }\n");
  ExprRes _st1221 = {0};
  _st1221.pos = (ar).pos;
  _st1221.stmts = st;
  _st1221.expr = ov;
  _st1221.ty = "Option<String>";
  _st1221.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1221.err = (ar).err;
    _if1285 = _st1221;
  } else {
  ExprRes _if1284 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "get_u64"))) {
  uint64_t _sa1222 = (uint64_t)(fuel);
  uint64_t _sb1223 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1222 < _sb1223) ? (uint64_t)0 : (uint64_t)(_sa1222 - _sb1223)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  __auto_type ov = dirt_str_concat("_ju", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  Opt__U64 "), ov), " = {0}; { uint64_t _jv = 0; if (dirt_json_get_u64("), (ar).expr), ", "), (ar).ty), ", &_jv)) { "), ov), ".is_some = true; "), ov), ".val = _jv; } }\n");
  ExprRes _st1224 = {0};
  _st1224.pos = (ar).pos;
  _st1224.stmts = st;
  _st1224.expr = ov;
  _st1224.ty = "Option<U64>";
  _st1224.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1224.err = (ar).err;
    _if1284 = _st1224;
  } else {
  ExprRes _if1283 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "kv_str"))) {
  uint64_t _sa1225 = (uint64_t)(fuel);
  uint64_t _sb1226 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1225 < _sb1226) ? (uint64_t)0 : (uint64_t)(_sa1225 - _sb1226)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1227 = {0};
  _st1227.pos = (ar).pos;
  _st1227.stmts = (ar).stmts;
  _st1227.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_json_kv_str(", (ar).expr), ", "), (ar).ty), ")");
  _st1227.ty = "String";
  _st1227.counter = (ar).counter;
  _st1227.err = (ar).err;
    _if1283 = _st1227;
  } else {
  ExprRes _if1282 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "kv_u64"))) {
  uint64_t _sa1228 = (uint64_t)(fuel);
  uint64_t _sb1229 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1228 < _sb1229) ? (uint64_t)0 : (uint64_t)(_sa1228 - _sb1229)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1230 = {0};
  _st1230.pos = (ar).pos;
  _st1230.stmts = (ar).stmts;
  _st1230.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("dirt_json_kv_u64(", (ar).expr), ", "), (ar).ty), ")");
  _st1230.ty = "String";
  _st1230.counter = (ar).counter;
  _st1230.err = (ar).err;
    _if1282 = _st1230;
  } else {
  ExprRes _if1281 = {0};
  if ((dirt_str_eq(txt, "Json") && dirt_str_eq(vname, "obj"))) {
  uint64_t _sa1231 = (uint64_t)(fuel);
  uint64_t _sb1232 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1231 < _sb1232) ? (uint64_t)0 : (uint64_t)(_sa1231 - _sb1232)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1233 = {0};
  _st1233.pos = (ar).pos;
  _st1233.stmts = (ar).stmts;
  _st1233.expr = dirt_str_concat(dirt_str_concat("dirt_str_concat(\"{\", dirt_str_concat(", (ar).expr), ", \"}\"))");
  _st1233.ty = "String";
  _st1233.counter = (ar).counter;
  _st1233.err = (ar).err;
    _if1281 = _st1233;
  } else {
  ExprRes _if1280 = {0};
  if ((dirt_str_eq(txt, "MemStats") && dirt_str_eq(vname, "str_count"))) {
  ExprRes _st1234 = {0};
  _st1234.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1234.stmts = "";
  _st1234.expr = "g_dirt_str_count";
  _st1234.ty = "U64";
  _st1234.counter = counter;
  _st1234.err = "";
    _if1280 = _st1234;
  } else {
  ExprRes _if1279 = {0};
  if ((dirt_str_eq(txt, "Tape") && dirt_str_eq(vname, "new"))) {
  uint64_t _sa1235 = (uint64_t)(fuel);
  uint64_t _sb1236 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1235 < _sb1236) ? (uint64_t)0 : (uint64_t)(_sa1235 - _sb1236)), 12ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "");
  ExprRes _st1237 = {0};
  _st1237.pos = (ar).pos;
  _st1237.stmts = (ar).stmts;
  _st1237.expr = dirt_str_concat(dirt_str_concat("dirt_tape_new(", (ar).expr), ")");
  _st1237.ty = "Tape";
  _st1237.counter = (ar).counter;
  _st1237.err = (ar).err;
    _if1279 = _st1237;
  } else {
  ExprRes _if1278 = {0};
  if ((dirt_str_eq(txt, "StrBuf") && dirt_str_eq(vname, "new"))) {
  ExprRes _st1238 = {0};
  _st1238.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1238.stmts = "";
  _st1238.expr = "dirt_strbuf_new()";
  _st1238.ty = "StrBuf";
  _st1238.counter = counter;
  _st1238.err = "";
    _if1278 = _st1238;
  } else {
  ExprRes _if1277 = {0};
  if ((dirt_str_eq(txt, "MemStats") && dirt_str_eq(vname, "reuse_count"))) {
  ExprRes _st1239 = {0};
  _st1239.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1239.stmts = "";
  _st1239.expr = "g_dirt_reuse_count";
  _st1239.ty = "U64";
  _st1239.counter = counter;
  _st1239.err = "";
    _if1277 = _st1239;
  } else {
  ExprRes _if1276 = {0};
  if ((dirt_str_eq(txt, "MemStats") && dirt_str_eq(vname, "free_count"))) {
  ExprRes _st1240 = {0};
  _st1240.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1240.stmts = "";
  _st1240.expr = "g_dirt_free_count";
  _st1240.ty = "U64";
  _st1240.counter = counter;
  _st1240.err = "";
    _if1276 = _st1240;
  } else {
  ExprRes _if1275 = {0};
  if ((dirt_str_eq(txt, "MemStats") && dirt_str_eq(vname, "alloc_count"))) {
  ExprRes _st1241 = {0};
  _st1241.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL)));
  _st1241.stmts = "";
  _st1241.expr = "g_dirt_alloc_count";
  _st1241.ty = "U64";
  _st1241.counter = counter;
  _st1241.err = "";
    _if1275 = _st1241;
  } else {
  ExprRes _if1274 = {0};
  if ((dirt_str_eq(txt, "Box") && dirt_str_eq(vname, "new"))) {
  uint64_t _sa1242 = (uint64_t)(fuel);
  uint64_t _sb1243 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1242 < _sb1243) ? (uint64_t)0 : (uint64_t)(_sa1242 - _sb1243)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1245 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1245 = ar;
  } else {
  __auto_type bv = dirt_str_concat("_box", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type cty = fn_u__c_type_of((ar).ty);
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), cty), "* "), bv), " = ("), cty), "*)dirt_rc_alloc_drop(sizeof("), cty), "), NULL);\n"), "  *"), bv), " = "), (ar).expr), ";\n");
  ExprRes _st1244 = {0};
  _st1244.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st1244.stmts = st;
  _st1244.expr = dirt_str_concat("(void*)", bv);
  _st1244.ty = dirt_str_concat(dirt_str_concat("Box<", (ar).ty), ">");
  _st1244.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1244.err = "";
    _if1245 = _st1244;
  }
    _if1274 = _if1245;
  } else {
  ExprRes _if1273 = {0};
  if ((dirt_str_eq(txt, "Option") && dirt_str_eq(vname, "Some"))) {
  uint64_t _sa1246 = (uint64_t)(fuel);
  uint64_t _sb1247 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1246 < _sb1247) ? (uint64_t)0 : (uint64_t)(_sa1246 - _sb1247)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1250 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1250 = ar;
  } else {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  const char* _if1248 = {0};
  if ((dirt_str_starts_with(cur_ret, "Option<") && fn_u__types_compat((ar).ty, fn_u__opt_inner(cur_ret)))) {
    _if1248 = cur_ret;
  } else {
    _if1248 = dirt_str_concat(dirt_str_concat("Option<", fn_u__resolve_concrete_ty((ar).ty)), ">");
  }
  __auto_type oty = _if1248;
  __auto_type ov = dirt_str_concat("_opt", dirt_u64_to_str((uint64_t)((ar).counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), fn_u__c_type_of(oty)), " "), ov), " = {0}; "), ov), ".is_some = true; "), ov), ".val = "), (ar).expr), ";\n");
  ExprRes _st1249 = {0};
  _st1249.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st1249.stmts = st;
  _st1249.expr = ov;
  _st1249.ty = oty;
  _st1249.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1249.err = "";
    _if1250 = _st1249;
  }
    _if1273 = _if1250;
  } else {
  ExprRes _if1272 = {0};
  if ((dirt_str_eq(txt, "Option") && dirt_str_eq(vname, "None"))) {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  ExprRes _if1253 = {0};
  if ((dirt_str_starts_with(cur_ret, "Option<") == false)) {
  ExprRes _st1251 = {0};
  _st1251.pos = pos;
  _st1251.stmts = "";
  _st1251.expr = "0";
  _st1251.ty = "U64";
  _st1251.counter = counter;
  _st1251.err = fn_u__fmt_diag("TypeMismatch", ts, pos, "Option::None requires Option<T> return context", "");
    _if1253 = _st1251;
  } else {
  __auto_type ov = dirt_str_concat("_opt", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", fn_u__c_type_of(cur_ret)), " "), ov), " = {0}; "), ov), ".is_some = false;\n");
  ExprRes _st1252 = {0};
  _st1252.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st1252.stmts = st;
  _st1252.expr = ov;
  _st1252.ty = cur_ret;
  _st1252.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st1252.err = "";
    _if1253 = _st1252;
  }
    _if1272 = _if1253;
  } else {
  ExprRes _if1271 = {0};
  if ((dirt_str_eq(txt, "Result") && ((dirt_str_eq(vname, "Ok") || dirt_str_eq(vname, "Err"))))) {
  uint64_t _sa1254 = (uint64_t)(fuel);
  uint64_t _sb1255 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1254 < _sb1255) ? (uint64_t)0 : (uint64_t)(_sa1254 - _sb1255)), 1ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, dirt_map_insert(vtypes, "$tail", (uint64_t)(uintptr_t)("0")), counter, "", "", "", "");
  ExprRes _if1264 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1264 = ar;
  } else {
  __auto_type cur_ret = dirt_map_get_str(vtypes, "$cur_ret");
  __auto_type is_ok_c = dirt_str_eq(vname, "Ok");
  const char* _if1256 = {0};
  if (is_ok_c) {
    _if1256 = fn_u__res_ok_ty(cur_ret);
  } else {
    _if1256 = fn_u__res_err_ty(cur_ret);
  }
  __auto_type exp_ty = _if1256;
  ExprRes _if1263 = {0};
  if ((dirt_str_starts_with(cur_ret, "Result<") == false)) {
  ExprRes _st1257 = {0};
  _st1257.pos = pos;
  _st1257.stmts = "";
  _st1257.expr = "0";
  _st1257.ty = "U64";
  _st1257.counter = (ar).counter;
  _st1257.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat("Result::", vname), " requires Result<T, E> return context"), "");
    _if1263 = _st1257;
  } else {
  ExprRes _if1262 = {0};
  if ((fn_u__types_compat((ar).ty, exp_ty) == false)) {
  ExprRes _st1258 = {0};
  _st1258.pos = pos;
  _st1258.stmts = "";
  _st1258.expr = "0";
  _st1258.ty = "U64";
  _st1258.counter = (ar).counter;
  _st1258.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("Result::", vname), " got '"), (ar).ty), "', expected '"), exp_ty), "'"), "");
    _if1262 = _st1258;
  } else {
  __auto_type rv = dirt_str_concat("_res", dirt_u64_to_str((uint64_t)((ar).counter)));
  const char* _if1259 = {0};
  if (is_ok_c) {
    _if1259 = "true";
  } else {
    _if1259 = "false";
  }
  __auto_type flg = _if1259;
  const char* _if1260 = {0};
  if (is_ok_c) {
    _if1260 = ".data.ok";
  } else {
    _if1260 = ".data.err";
  }
  __auto_type fld = _if1260;
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((ar).stmts, "  "), fn_u__c_type_of(cur_ret)), " "), rv), " = {0}; "), rv), ".is_ok = "), flg), "; "), rv), fld), " = "), (ar).expr), ";\n");
  ExprRes _st1261 = {0};
  _st1261.pos = ((uint64_t)((uint64_t)((ar).pos) + (uint64_t)(1ULL)));
  _st1261.stmts = st;
  _st1261.expr = rv;
  _st1261.ty = cur_ret;
  _st1261.counter = ((uint64_t)((uint64_t)((ar).counter) + (uint64_t)(1ULL)));
  _st1261.err = "";
    _if1262 = _st1261;
  }
    _if1263 = _if1262;
  }
    _if1264 = _if1263;
  }
    _if1271 = _if1264;
  } else {
  ExprRes _if1270 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)))) == 6ULL)) {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa1265 = (uint64_t)(fuel);
  uint64_t _sb1266 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa1265 < _sb1266) ? (uint64_t)0 : (uint64_t)(_sa1265 - _sb1266)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", dirt_str_concat(dirt_str_concat(ev, ".data."), vname));
  ExprRes _if1268 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if1268 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n"), (fr).expr);
  ExprRes _st1267 = {0};
  _st1267.pos = (fr).pos;
  _st1267.stmts = st;
  _st1267.expr = ev;
  _st1267.ty = txt;
  _st1267.counter = (fr).counter;
  _st1267.err = "";
    _if1268 = _st1267;
  }
    _if1270 = _if1268;
  } else {
  __auto_type ev = dirt_str_concat("_ev", dirt_u64_to_str((uint64_t)(counter)));
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("  ", txt), " "), ev), " = {0}; "), ev), ".tag = "), txt), "__"), vname), ";\n");
  ExprRes _st1269 = {0};
  _st1269.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  _st1269.stmts = st;
  _st1269.expr = ev;
  _st1269.ty = txt;
  _st1269.counter = ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL)));
  _st1269.err = "";
    _if1270 = _st1269;
  }
    _if1271 = _if1270;
  }
    _if1272 = _if1271;
  }
    _if1273 = _if1272;
  }
    _if1274 = _if1273;
  }
    _if1275 = _if1274;
  }
    _if1276 = _if1275;
  }
    _if1277 = _if1276;
  }
    _if1278 = _if1277;
  }
    _if1279 = _if1278;
  }
    _if1280 = _if1279;
  }
    _if1281 = _if1280;
  }
    _if1282 = _if1281;
  }
    _if1283 = _if1282;
  }
    _if1284 = _if1283;
  }
    _if1285 = _if1284;
  }
    _if1286 = _if1285;
  }
    _if1287 = _if1286;
  }
    _if1288 = _if1287;
  }
    _if1289 = _if1288;
  }
    _if1290 = _if1289;
  }
    _if1291 = _if1290;
  }
    _if1338 = _if1291;
  } else {
  ExprRes _if1337 = {0};
  if (((k1 == 14ULL) && dirt_map_contains((syms).eff_methods, txt))) {
  ExprRes _if1297 = {0};
  if ((dirt_map_contains(vtypes, dirt_str_concat("$eff:", txt)) == false)) {
  ExprRes _st1292 = {0};
  _st1292.pos = pos;
  _st1292.stmts = "";
  _st1292.expr = "0";
  _st1292.ty = "U64";
  _st1292.counter = counter;
  _st1292.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat("effect '", txt), "' not in scope"), dirt_str_concat(dirt_str_concat("add 'needs { ", txt), " }' or 'provide { ... }'"));
    _if1297 = _st1292;
  } else {
  __auto_type mname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))));
  uint64_t _sa1293 = (uint64_t)(fuel);
  uint64_t _sb1294 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1293 < _sb1294) ? (uint64_t)0 : (uint64_t)(_sa1293 - _sb1294)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL))), syms, vtypes, counter, "", "", "", "$ANY");
  ExprRes _if1296 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1296 = ar;
  } else {
  __auto_type ptr = dirt_str_concat(dirt_str_concat(dirt_str_concat("eff__", txt), "__"), mname);
  __auto_type guard = dirt_str_concat(dirt_str_concat("  if (!", ptr), ") { fprintf(stderr, \"error: MissingProvider\\n\"); exit(1); }\n");
  __auto_type rty = dirt_map_get_str((syms).eff_ret, dirt_str_concat(dirt_str_concat(txt, "."), mname));
  ExprRes _st1295 = {0};
  _st1295.pos = (ar).pos;
  _st1295.stmts = dirt_str_concat((ar).stmts, guard);
  _st1295.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(ptr, "("), (ar).expr), ")");
  _st1295.ty = rty;
  _st1295.counter = (ar).counter;
  _st1295.err = "";
    _if1296 = _st1295;
  }
    _if1297 = _if1296;
  }
    _if1337 = _if1297;
  } else {
  ExprRes _if1336 = {0};
  if ((k1 == 4ULL)) {
  ExprRes _if1319 = {0};
  if (dirt_map_contains((syms).fn_ret, txt)) {
  __auto_type req_effs = dirt_map_get_str((syms).fn_needs, txt);
  __auto_type cur_fn = dirt_map_get_str(vtypes, "$cur_fn");
  __auto_type p0 = dirt_map_get_str(vtypes, "$p0");
  ExprRes _if1317 = {0};
  if ((fn_u__check_effs_allowed(((uint64_t)((uint64_t)(dirt_str_len(req_effs)) + (uint64_t)(2ULL))), req_effs, 0ULL, vtypes) == false)) {
  ExprRes _st1298 = {0};
  _st1298.pos = pos;
  _st1298.stmts = "";
  _st1298.expr = "0";
  _st1298.ty = "U64";
  _st1298.counter = counter;
  _st1298.err = fn_u__fmt_diag("MissingCapability", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("callee '", txt), "' requires effects {"), req_effs), "}"), "declare them in needs or provide");
    _if1317 = _st1298;
  } else {
  ExprRes _if1316 = {0};
  if (((dirt_str_eq(cur_fn, txt) && (dirt_map_contains(vtypes, "$eff:Diverge") == false)) && (fn_u__check_structural_descent(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), p0, vtypes) == false))) {
  ExprRes _st1299 = {0};
  _st1299.pos = pos;
  _st1299.stmts = "";
  _st1299.expr = "0";
  _st1299.ty = "U64";
  _st1299.counter = counter;
  _st1299.err = fn_u__fmt_diag("NonTerminatingRecursion", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("recursive call to '", txt), "' must shrink '"), p0), "' via sat_sub(k>=1) or ADT subterm"), dirt_str_concat(dirt_str_concat("pass ", p0), ".sat_sub(1) or declare 'needs { Diverge }'"));
    _if1316 = _st1299;
  } else {
  ExprRes _if1315 = {0};
  if ((dirt_str_eq(cur_fn, txt) && dirt_str_eq(dirt_map_get_str(vtypes, "$tail"), "1"))) {
  __auto_type pnames = dirt_map_get_str(vtypes, "$pnames");
  uint64_t _sa1300 = (uint64_t)(fuel);
  uint64_t _sb1301 = (uint64_t)(1ULL);
  __auto_type tr = fn_u__emit_expr(((_sa1300 < _sb1301) ? (uint64_t)0 : (uint64_t)(_sa1300 - _sb1301)), 16ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", pnames);
  ExprRes _if1309 = {0};
  if ((!dirt_str_eq((tr).err, ""))) {
    _if1309 = tr;
  } else {
  __auto_type nk = dirt_array_get_u64((ts).kinds, (tr).pos);
  ExprRes _if1308 = {0};
  if ((((fn_u__binop_prec(nk) == 0ULL) && (nk != 14ULL)) && (nk != 28ULL))) {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  __auto_type zero_e = dirt_str_concat(dirt_str_concat("(", fn_u__c_type_of(rty)), "){0}");
  ExprRes _st1302 = {0};
  _st1302.pos = (tr).pos;
  _st1302.stmts = (tr).stmts;
  _st1302.expr = zero_e;
  _st1302.ty = rty;
  _st1302.counter = (tr).counter;
  _st1302.err = "";
    _if1308 = _st1302;
  } else {
  uint64_t _sa1303 = (uint64_t)(fuel);
  uint64_t _sb1304 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1303 < _sb1304) ? (uint64_t)0 : (uint64_t)(_sa1303 - _sb1304)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", dirt_map_get_str((syms).struct_fields, dirt_str_concat("$fn_ptys:", txt)));
  ExprRes _if1307 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1307 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if1305 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if1305 = txt;
  } else {
    _if1305 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if1305;
  ExprRes _st1306 = {0};
  _st1306.pos = (ar).pos;
  _st1306.stmts = (ar).stmts;
  _st1306.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st1306.ty = rty;
  _st1306.counter = (ar).counter;
  _st1306.err = "";
    _if1307 = _st1306;
  }
    _if1308 = _if1307;
  }
    _if1309 = _if1308;
  }
    _if1315 = _if1309;
  } else {
  uint64_t _sa1310 = (uint64_t)(fuel);
  uint64_t _sb1311 = (uint64_t)(1ULL);
  __auto_type ar = fn_u__emit_expr(((_sa1310 < _sb1311) ? (uint64_t)0 : (uint64_t)(_sa1310 - _sb1311)), 13ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, counter, "", "", "", dirt_map_get_str((syms).struct_fields, dirt_str_concat("$fn_ptys:", txt)));
  ExprRes _if1314 = {0};
  if ((!dirt_str_eq((ar).err, ""))) {
    _if1314 = ar;
  } else {
  __auto_type rty = dirt_map_get_str((syms).fn_ret, txt);
  const char* _if1312 = {0};
  if ((dirt_map_get_u64((syms).fn_export, txt) == 1ULL)) {
    _if1312 = txt;
  } else {
    _if1312 = dirt_str_concat("fn_u__", txt);
  }
  __auto_type cname = _if1312;
  ExprRes _st1313 = {0};
  _st1313.pos = (ar).pos;
  _st1313.stmts = (ar).stmts;
  _st1313.expr = dirt_str_concat(dirt_str_concat(dirt_str_concat(cname, "("), (ar).expr), ")");
  _st1313.ty = rty;
  _st1313.counter = (ar).counter;
  _st1313.err = "";
    _if1314 = _st1313;
  }
    _if1315 = _if1314;
  }
    _if1316 = _if1315;
  }
    _if1317 = _if1316;
  }
    _if1319 = _if1317;
  } else {
  ExprRes _st1318 = {0};
  _st1318.pos = pos;
  _st1318.stmts = "";
  _st1318.expr = "0";
  _st1318.ty = "U64";
  _st1318.counter = counter;
  _st1318.err = fn_u__fmt_diag("UnknownFn", ts, pos, dirt_str_concat(dirt_str_concat("undefined function '", txt), "'"), "");
    _if1319 = _st1318;
  }
    _if1336 = _if1319;
  } else {
  ExprRes _if1335 = {0};
  if (((k1 == 8ULL) && dirt_map_contains((syms).struct_fields, dirt_str_concat("$gstruct_pos:", txt)))) {
  __auto_type tr = fn_u__parse_type_ref(ts, pos);
  __auto_type sv = dirt_str_concat("_st", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa1320 = (uint64_t)(fuel);
  uint64_t _sb1321 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa1320 < _sb1321) ? (uint64_t)0 : (uint64_t)(_sa1320 - _sb1321)), 14ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", sv);
  ExprRes _if1323 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if1323 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), (tr).cty), " "), sv), " = {0};\n"), (fr).expr);
  ExprRes _st1322 = {0};
  _st1322.pos = (fr).pos;
  _st1322.stmts = st;
  _st1322.expr = sv;
  _st1322.ty = (tr).bty;
  _st1322.counter = (fr).counter;
  _st1322.err = "";
    _if1323 = _st1322;
  }
    _if1335 = _if1323;
  } else {
  ExprRes _if1334 = {0};
  if ((((k1 == 6ULL) && fn_u__is_upper(dirt_str_byte_at(txt, 0ULL))) && (dirt_map_contains((syms).struct_fields, dirt_str_concat("$const:", txt)) == false))) {
  __auto_type sv = dirt_str_concat("_st", dirt_u64_to_str((uint64_t)(counter)));
  uint64_t _sa1324 = (uint64_t)(fuel);
  uint64_t _sb1325 = (uint64_t)(1ULL);
  __auto_type fr = fn_u__emit_expr(((_sa1324 < _sb1325) ? (uint64_t)0 : (uint64_t)(_sa1324 - _sb1325)), 14ULL, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), syms, vtypes, ((uint64_t)((uint64_t)(counter) + (uint64_t)(1ULL))), "", "", "", sv);
  ExprRes _if1327 = {0};
  if ((!dirt_str_eq((fr).err, ""))) {
    _if1327 = fr;
  } else {
  __auto_type st = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat((fr).stmts, "  "), txt), " "), sv), " = {0};\n"), (fr).expr);
  ExprRes _st1326 = {0};
  _st1326.pos = (fr).pos;
  _st1326.stmts = st;
  _st1326.expr = sv;
  _st1326.ty = txt;
  _st1326.counter = (fr).counter;
  _st1326.err = "";
    _if1327 = _st1326;
  }
    _if1334 = _if1327;
  } else {
  ExprRes _if1333 = {0};
  if (dirt_map_contains(vtypes, txt)) {
  __auto_type vty = dirt_map_get_str(vtypes, txt);
  const char* _if1328 = {0};
  if (dirt_map_contains(vtypes, dirt_str_concat("$cvar:", txt))) {
    _if1328 = dirt_map_get_str(vtypes, dirt_str_concat("$cvar:", txt));
  } else {
    _if1328 = txt;
  }
  __auto_type ce = _if1328;
  ExprRes _st1329 = {0};
  _st1329.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1329.stmts = "";
  _st1329.expr = ce;
  _st1329.ty = vty;
  _st1329.counter = counter;
  _st1329.err = "";
    _if1333 = _st1329;
  } else {
  ExprRes _if1332 = {0};
  if (dirt_map_contains((syms).struct_fields, dirt_str_concat("$const:", txt))) {
  ExprRes _st1330 = {0};
  _st1330.pos = ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL)));
  _st1330.stmts = "";
  _st1330.expr = dirt_str_concat("const__", txt);
  _st1330.ty = dirt_map_get_str((syms).struct_fields, dirt_str_concat("$const:", txt));
  _st1330.counter = counter;
  _st1330.err = "";
    _if1332 = _st1330;
  } else {
  ExprRes _st1331 = {0};
  _st1331.pos = pos;
  _st1331.stmts = "";
  _st1331.expr = "0";
  _st1331.ty = "U64";
  _st1331.counter = counter;
  _st1331.err = fn_u__fmt_diag("UnknownVar", ts, pos, dirt_str_concat(dirt_str_concat("undefined variable '", txt), "'"), "");
    _if1332 = _st1331;
  }
    _if1333 = _if1332;
  }
    _if1334 = _if1333;
  }
    _if1335 = _if1334;
  }
    _if1336 = _if1335;
  }
    _if1337 = _if1336;
  }
    _if1338 = _if1337;
  }
    _if1340 = _if1338;
  } else {
  ExprRes _st1339 = {0};
  _st1339.pos = pos;
  _st1339.stmts = "";
  _st1339.expr = "0";
  _st1339.ty = "U64";
  _st1339.counter = counter;
  _st1339.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected token in expression", "");
    _if1340 = _st1339;
  }
    _if1341 = _if1340;
  }
    _if1342 = _if1341;
  }
    _if1343 = _if1342;
  }
    _if1344 = _if1343;
  }
    _if1345 = _if1344;
  }
    _if1346 = _if1345;
  }
    _if1347 = _if1346;
  }
    _if1348 = _if1347;
  }
    _if1349 = _if1348;
  }
    _if1350 = _if1349;
  }
    _if1351 = _if1350;
  }
    _if1352 = _if1351;
  }
    _if1353 = _if1352;
  }
    _if1354 = _if1353;
  }
    _if1355 = _if1354;
  }
    _if1356 = _if1355;
  }
    _if1357 = _if1356;
  }
    _if1358 = _if1357;
  }
    _if1359 = _if1358;
  }
    _if1360 = _if1359;
  }
    _if1361 = _if1360;
  }
    _if1362 = _if1361;
  }
    _if1363 = _if1362;
  }
    _if1364 = _if1363;
  }
    _if1365 = _if1364;
  }
  return _if1365;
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

static CompileRes fn_u__emit_fns_loop(uint64_t rem, TokStream ts, uint64_t pos, SymTables syms, const char* acc, const char* wasm_acc, const char* smt_fns, DirtArray* law_names, DirtArray* law_smts, DirtArray* law_labels) {
_tco:;
  CompileRes _if205 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  CompileRes _st1 = {0};
  _st1.c_code = acc;
  _st1.wasm_code = wasm_acc;
  _st1.law_names = law_names;
  _st1.law_smts = law_smts;
  _st1.law_labels = law_labels;
  _st1.err = "";
    _if205 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  CompileRes _if204 = {0};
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
    _if204 = (CompileRes){0};
  } else {
  CompileRes _if203 = {0};
  if ((dirt_str_eq(kw, "enum") || dirt_str_eq(kw, "effect"))) {
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL);
  uint64_t _sa15 = (uint64_t)(rem);
  uint64_t _sb16 = (uint64_t)(1ULL);
  __auto_type _ta17 = ((_sa15 < _sb16) ? (uint64_t)0 : (uint64_t)(_sa15 - _sb16));
  __auto_type _ta18 = ts;
  __auto_type _ta19 = next_pos;
  __auto_type _ta20 = syms;
  __auto_type _ta21 = acc;
  __auto_type _ta22 = wasm_acc;
  __auto_type _ta23 = smt_fns;
  __auto_type _ta24 = law_names;
  __auto_type _ta25 = law_smts;
  __auto_type _ta26 = law_labels;
  rem = _ta17;
  ts = _ta18;
  pos = _ta19;
  syms = _ta20;
  acc = _ta21;
  wasm_acc = _ta22;
  smt_fns = _ta23;
  law_names = _ta24;
  law_smts = _ta25;
  law_labels = _ta26;
  goto _tco;
    _if203 = (CompileRes){0};
  } else {
  CompileRes _if202 = {0};
  if (dirt_str_eq(kw, "struct")) {
  uint64_t _if27 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
    _if27 = ((uint64_t)((uint64_t)((fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<")).pos) + (uint64_t)(1ULL)));
  } else {
    _if27 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  }
  __auto_type p_b = _if27;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_b, 1ULL);
  uint64_t _sa28 = (uint64_t)(rem);
  uint64_t _sb29 = (uint64_t)(1ULL);
  __auto_type _ta30 = ((_sa28 < _sb29) ? (uint64_t)0 : (uint64_t)(_sa28 - _sb29));
  __auto_type _ta31 = ts;
  __auto_type _ta32 = next_pos;
  __auto_type _ta33 = syms;
  __auto_type _ta34 = acc;
  __auto_type _ta35 = wasm_acc;
  __auto_type _ta36 = smt_fns;
  __auto_type _ta37 = law_names;
  __auto_type _ta38 = law_smts;
  __auto_type _ta39 = law_labels;
  rem = _ta30;
  ts = _ta31;
  pos = _ta32;
  syms = _ta33;
  acc = _ta34;
  wasm_acc = _ta35;
  smt_fns = _ta36;
  law_names = _ta37;
  law_smts = _ta38;
  law_labels = _ta39;
  goto _tco;
    _if202 = (CompileRes){0};
  } else {
  CompileRes _if201 = {0};
  if (dirt_str_eq(kw, "const")) {
  __auto_type cname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type tr = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))));
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type er = fn_u__emit_expr(fuel, 1ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, fn_u__empty_str_map(), 1ULL, "", "", "", "");
  CompileRes _if56 = {0};
  if ((!dirt_str_eq((er).err, ""))) {
  CompileRes _st40 = {0};
  _st40.c_code = "";
  _st40.wasm_code = "";
  _st40.law_names = law_names;
  _st40.law_smts = law_smts;
  _st40.law_labels = law_labels;
  _st40.err = (er).err;
    _if56 = _st40;
  } else {
  uint64_t _if41 = {0};
  if ((dirt_array_get_u64((ts).kinds, (er).pos) == 13ULL)) {
    _if41 = ((uint64_t)((uint64_t)((er).pos) + (uint64_t)(1ULL)));
  } else {
    _if41 = (er).pos;
  }
  __auto_type next_pos = _if41;
  __auto_type cd = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("static const ", (tr).cty), " const__"), cname), " = "), (er).expr), ";\n");
  __auto_type rsort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if43 = {0};
  if ((!dirt_str_eq(rsort, ""))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 1ULL, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(1ULL))), syms, fn_u__empty_str_map(), 0ULL, "", "", "");
  const char* _if42 = {0};
  if (dirt_str_eq((sf).err, "")) {
    _if42 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_fns, "(define-fun const__"), cname), " () "), rsort), " "), (sf).expr), ")\n");
  } else {
    _if42 = smt_fns;
  }
    _if43 = _if42;
  } else {
    _if43 = smt_fns;
  }
  __auto_type nsmt = _if43;
  uint64_t _sa44 = (uint64_t)(rem);
  uint64_t _sb45 = (uint64_t)(1ULL);
  __auto_type _ta46 = ((_sa44 < _sb45) ? (uint64_t)0 : (uint64_t)(_sa44 - _sb45));
  __auto_type _ta47 = ts;
  __auto_type _ta48 = next_pos;
  __auto_type _ta49 = syms;
  __auto_type _ta50 = dirt_str_concat(acc, cd);
  __auto_type _ta51 = dirt_str_concat(wasm_acc, cd);
  __auto_type _ta52 = nsmt;
  __auto_type _ta53 = law_names;
  __auto_type _ta54 = law_smts;
  __auto_type _ta55 = law_labels;
  rem = _ta46;
  ts = _ta47;
  pos = _ta48;
  syms = _ta49;
  acc = _ta50;
  wasm_acc = _ta51;
  smt_fns = _ta52;
  law_names = _ta53;
  law_smts = _ta54;
  law_labels = _ta55;
  goto _tco;
    _if56 = (CompileRes){0};
  }
    _if201 = _if56;
  } else {
  CompileRes _if200 = {0};
  if (dirt_str_eq(kw, "error")) {
  uint64_t _if57 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL)) {
    _if57 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if57 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type p_brace = _if57;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(p_brace) + (uint64_t)(1ULL))), 1ULL);
  uint64_t _sa58 = (uint64_t)(rem);
  uint64_t _sb59 = (uint64_t)(1ULL);
  __auto_type _ta60 = ((_sa58 < _sb59) ? (uint64_t)0 : (uint64_t)(_sa58 - _sb59));
  __auto_type _ta61 = ts;
  __auto_type _ta62 = next_pos;
  __auto_type _ta63 = syms;
  __auto_type _ta64 = acc;
  __auto_type _ta65 = wasm_acc;
  __auto_type _ta66 = smt_fns;
  __auto_type _ta67 = law_names;
  __auto_type _ta68 = law_smts;
  __auto_type _ta69 = law_labels;
  rem = _ta60;
  ts = _ta61;
  pos = _ta62;
  syms = _ta63;
  acc = _ta64;
  wasm_acc = _ta65;
  smt_fns = _ta66;
  law_names = _ta67;
  law_smts = _ta68;
  law_labels = _ta69;
  goto _tco;
    _if200 = (CompileRes){0};
  } else {
  CompileRes _if199 = {0};
  if (dirt_str_eq(kw, "extern")) {
  __auto_type next_pos = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  uint64_t _sa70 = (uint64_t)(rem);
  uint64_t _sb71 = (uint64_t)(1ULL);
  __auto_type _ta72 = ((_sa70 < _sb71) ? (uint64_t)0 : (uint64_t)(_sa70 - _sb71));
  __auto_type _ta73 = ts;
  __auto_type _ta74 = next_pos;
  __auto_type _ta75 = syms;
  __auto_type _ta76 = acc;
  __auto_type _ta77 = wasm_acc;
  __auto_type _ta78 = smt_fns;
  __auto_type _ta79 = law_names;
  __auto_type _ta80 = law_smts;
  __auto_type _ta81 = law_labels;
  rem = _ta72;
  ts = _ta73;
  pos = _ta74;
  syms = _ta75;
  acc = _ta76;
  wasm_acc = _ta77;
  smt_fns = _ta78;
  law_names = _ta79;
  law_smts = _ta80;
  law_labels = _ta81;
  goto _tco;
    _if199 = (CompileRes){0};
  } else {
  CompileRes _if198 = {0};
  if (dirt_str_eq(kw, "layer")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type lr = fn_u__emit_layer_methods(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), lname, syms, "", "");
  CompileRes _if95 = {0};
  if ((!dirt_str_eq((lr).err, ""))) {
  CompileRes _st82 = {0};
  _st82.c_code = "";
  _st82.wasm_code = "";
  _st82.law_names = law_names;
  _st82.law_smts = law_smts;
  _st82.law_labels = law_labels;
  _st82.err = (lr).err;
    _if95 = _st82;
  } else {
  uint64_t _sa83 = (uint64_t)(rem);
  uint64_t _sb84 = (uint64_t)(1ULL);
  __auto_type _ta85 = ((_sa83 < _sb84) ? (uint64_t)0 : (uint64_t)(_sa83 - _sb84));
  __auto_type _ta86 = ts;
  __auto_type _ta87 = (lr).pos;
  __auto_type _ta88 = syms;
  __auto_type _ta89 = dirt_str_concat(acc, (lr).expr);
  __auto_type _ta90 = wasm_acc;
  __auto_type _ta91 = dirt_str_concat(smt_fns, (lr).stmts);
  __auto_type _ta92 = law_names;
  __auto_type _ta93 = law_smts;
  __auto_type _ta94 = law_labels;
  rem = _ta85;
  ts = _ta86;
  pos = _ta87;
  syms = _ta88;
  acc = _ta89;
  wasm_acc = _ta90;
  smt_fns = _ta91;
  law_names = _ta92;
  law_smts = _ta93;
  law_labels = _ta94;
  goto _tco;
    _if95 = (CompileRes){0};
  }
    _if198 = _if95;
  } else {
  CompileRes _if197 = {0};
  if (dirt_str_eq(kw, "proof")) {
  __auto_type pname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if96 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if96 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if96 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if96;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  uint64_t _sa97 = (uint64_t)(next_pos);
  uint64_t _sb98 = (uint64_t)(p_brace);
  __auto_type perr = fn_u__validate_manual_proof(((uint64_t)((uint64_t)(((_sa97 < _sb98) ? (uint64_t)0 : (uint64_t)(_sa97 - _sb98))) + (uint64_t)(1ULL))), ts, p_brace, next_pos, pname, syms, false);
  CompileRes _if112 = {0};
  if ((!dirt_str_eq(perr, ""))) {
  CompileRes _st99 = {0};
  _st99.c_code = "";
  _st99.wasm_code = "";
  _st99.law_names = law_names;
  _st99.law_smts = law_smts;
  _st99.law_labels = law_labels;
  _st99.err = perr;
    _if112 = _st99;
  } else {
  uint64_t _sa100 = (uint64_t)(rem);
  uint64_t _sb101 = (uint64_t)(1ULL);
  __auto_type _ta102 = ((_sa100 < _sb101) ? (uint64_t)0 : (uint64_t)(_sa100 - _sb101));
  __auto_type _ta103 = ts;
  __auto_type _ta104 = next_pos;
  __auto_type _ta105 = syms;
  __auto_type _ta106 = acc;
  __auto_type _ta107 = wasm_acc;
  __auto_type _ta108 = smt_fns;
  __auto_type _ta109 = law_names;
  __auto_type _ta110 = law_smts;
  __auto_type _ta111 = law_labels;
  rem = _ta102;
  ts = _ta103;
  pos = _ta104;
  syms = _ta105;
  acc = _ta106;
  wasm_acc = _ta107;
  smt_fns = _ta108;
  law_names = _ta109;
  law_smts = _ta110;
  law_labels = _ta111;
  goto _tco;
    _if112 = (CompileRes){0};
  }
    _if197 = _if112;
  } else {
  CompileRes _if196 = {0};
  if (dirt_str_eq(kw, "law")) {
  __auto_type lname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  uint64_t _if113 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if113 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if113 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type p_brace = _if113;
  __auto_type next_pos = fn_u__skip_braced(rem, ts, p_brace, 1ULL);
  __auto_type has_manual = dirt_map_contains((syms).struct_fields, dirt_str_concat("$proof_pos:", lname));
  CompileRes _if164 = {0};
  if (dirt_str_eq((pr).smt_decls, "SKIP")) {
  CompileRes _if129 = {0};
  if ((has_manual && fn_u__is_reflexive_law_body(ts, p_brace, next_pos))) {
  uint64_t _sa114 = (uint64_t)(rem);
  uint64_t _sb115 = (uint64_t)(1ULL);
  __auto_type _ta116 = ((_sa114 < _sb115) ? (uint64_t)0 : (uint64_t)(_sa114 - _sb115));
  __auto_type _ta117 = ts;
  __auto_type _ta118 = next_pos;
  __auto_type _ta119 = syms;
  __auto_type _ta120 = acc;
  __auto_type _ta121 = wasm_acc;
  __auto_type _ta122 = smt_fns;
  __auto_type _ta123 = dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname));
  __auto_type _ta124 = dirt_array_push(law_smts, (uint64_t)(uintptr_t)(dirt_str_concat("REFL:", lname)));
  __auto_type _ta125 = dirt_array_push(law_labels, (uint64_t)(uintptr_t)("proved(refl)"));
  rem = _ta116;
  ts = _ta117;
  pos = _ta118;
  syms = _ta119;
  acc = _ta120;
  wasm_acc = _ta121;
  smt_fns = _ta122;
  law_names = _ta123;
  law_smts = _ta124;
  law_labels = _ta125;
  goto _tco;
    _if129 = (CompileRes){0};
  } else {
  CompileRes _if128 = {0};
  if (has_manual) {
  CompileRes _st126 = {0};
  _st126.c_code = "";
  _st126.wasm_code = "";
  _st126.law_names = law_names;
  _st126.law_smts = law_smts;
  _st126.law_labels = law_labels;
  _st126.err = fn_u__fmt_diag("ProofUnverified", ts, pos, dirt_str_concat(dirt_str_concat("manual proof for '", lname), "' could not be discharged by definitional equality or SMT"), "simplify law or provide a verifiable proposition");
    _if128 = _st126;
  } else {
  CompileRes _st127 = {0};
  _st127.c_code = "";
  _st127.wasm_code = "";
  _st127.law_names = law_names;
  _st127.law_smts = law_smts;
  _st127.law_labels = law_labels;
  _st127.err = "SmtUnsupported";
    _if128 = _st127;
  }
    _if129 = _if128;
  }
    _if164 = _if129;
  } else {
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type sr = fn_u__emit_smt_expr(fuel, 0ULL, ts, p_brace, syms, (pr).vtypes, 0ULL, "", "", "");
  CompileRes _if163 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  CompileRes _if145 = {0};
  if (((has_manual && dirt_str_eq((sr).err, "SkipSmt")) && fn_u__is_reflexive_law_body(ts, p_brace, next_pos))) {
  uint64_t _sa130 = (uint64_t)(rem);
  uint64_t _sb131 = (uint64_t)(1ULL);
  __auto_type _ta132 = ((_sa130 < _sb131) ? (uint64_t)0 : (uint64_t)(_sa130 - _sb131));
  __auto_type _ta133 = ts;
  __auto_type _ta134 = next_pos;
  __auto_type _ta135 = syms;
  __auto_type _ta136 = acc;
  __auto_type _ta137 = wasm_acc;
  __auto_type _ta138 = smt_fns;
  __auto_type _ta139 = dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname));
  __auto_type _ta140 = dirt_array_push(law_smts, (uint64_t)(uintptr_t)(dirt_str_concat("REFL:", lname)));
  __auto_type _ta141 = dirt_array_push(law_labels, (uint64_t)(uintptr_t)("proved(refl)"));
  rem = _ta132;
  ts = _ta133;
  pos = _ta134;
  syms = _ta135;
  acc = _ta136;
  wasm_acc = _ta137;
  smt_fns = _ta138;
  law_names = _ta139;
  law_smts = _ta140;
  law_labels = _ta141;
  goto _tco;
    _if145 = (CompileRes){0};
  } else {
  CompileRes _if144 = {0};
  if ((has_manual && dirt_str_eq((sr).err, "SkipSmt"))) {
  CompileRes _st142 = {0};
  _st142.c_code = "";
  _st142.wasm_code = "";
  _st142.law_names = law_names;
  _st142.law_smts = law_smts;
  _st142.law_labels = law_labels;
  _st142.err = fn_u__fmt_diag("ProofUnverified", ts, pos, dirt_str_concat(dirt_str_concat("manual proof for '", lname), "' could not be discharged by definitional equality or SMT"), "");
    _if144 = _st142;
  } else {
  CompileRes _st143 = {0};
  _st143.c_code = "";
  _st143.wasm_code = "";
  _st143.law_names = law_names;
  _st143.law_smts = law_smts;
  _st143.law_labels = law_labels;
  _st143.err = (sr).err;
    _if144 = _st143;
  }
    _if145 = _if144;
  }
    _if163 = _if145;
  } else {
  uint64_t _sa146 = (uint64_t)(next_pos);
  uint64_t _sb147 = (uint64_t)(p_brace);
  __auto_type base_lbl = fn_u__find_law_layer(((uint64_t)((uint64_t)(((_sa146 < _sb147) ? (uint64_t)0 : (uint64_t)(_sa146 - _sb147))) + (uint64_t)(1ULL))), ts, p_brace, next_pos);
  const char* _if148 = {0};
  if ((has_manual && dirt_str_eq(base_lbl, "proved(z3)"))) {
    _if148 = "proved(manual+z3)";
  } else {
    _if148 = base_lbl;
  }
  __auto_type lbl = _if148;
  const char* _if149 = {0};
  if (dirt_str_eq((syms).smt_sorts, "")) {
    _if149 = "";
  } else {
    _if149 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(declare-datatypes (", (syms).smt_sorts), ") ("), (syms).smt_ctors), "))\n");
  }
  __auto_type dt_hdr = _if149;
  __auto_type raw_script = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("(set-logic ALL)\n", dt_hdr), smt_fns), (pr).smt_decls), "(assert (not "), (sr).expr), "))\n(check-sat)\n");
  const char* _if150 = {0};
  if (has_manual) {
    _if150 = dirt_str_concat("Z3H:", raw_script);
  } else {
    _if150 = raw_script;
  }
  __auto_type script = _if150;
  uint64_t _sa151 = (uint64_t)(rem);
  uint64_t _sb152 = (uint64_t)(1ULL);
  __auto_type _ta153 = ((_sa151 < _sb152) ? (uint64_t)0 : (uint64_t)(_sa151 - _sb152));
  __auto_type _ta154 = ts;
  __auto_type _ta155 = next_pos;
  __auto_type _ta156 = syms;
  __auto_type _ta157 = acc;
  __auto_type _ta158 = wasm_acc;
  __auto_type _ta159 = smt_fns;
  __auto_type _ta160 = dirt_array_push(law_names, (uint64_t)(uintptr_t)(lname));
  __auto_type _ta161 = dirt_array_push(law_smts, (uint64_t)(uintptr_t)(script));
  __auto_type _ta162 = dirt_array_push(law_labels, (uint64_t)(uintptr_t)(lbl));
  rem = _ta153;
  ts = _ta154;
  pos = _ta155;
  syms = _ta156;
  acc = _ta157;
  wasm_acc = _ta158;
  smt_fns = _ta159;
  law_names = _ta160;
  law_smts = _ta161;
  law_labels = _ta162;
  goto _tco;
    _if163 = (CompileRes){0};
  }
    _if164 = _if163;
  }
    _if196 = _if164;
  } else {
  CompileRes _if195 = {0};
  if ((dirt_str_eq(kw, "fn") || dirt_str_eq(kw, "host_test"))) {
  __auto_type fname = dirt_array_get_str((ts).texts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(1ULL))));
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), (syms).enum_set);
  __auto_type has_ret = (dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL);
  TypeRes _if166 = {0};
  if (has_ret) {
    _if166 = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  } else {
  TypeRes _st165 = {0};
  _st165.pos = (pr).pos;
  _st165.bty = "U64";
  _st165.cty = "uint64_t";
    _if166 = _st165;
  }
  __auto_type tr = _if166;
  ExprRes _if168 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if168 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st167 = {0};
  _st167.pos = (tr).pos;
  _st167.stmts = "";
  _st167.expr = "";
  _st167.ty = "";
  _st167.counter = 0ULL;
  _st167.err = "";
    _if168 = _st167;
  }
  __auto_type nr = _if168;
  __auto_type vt0 = fn_u__insert_effs_csv(((uint64_t)((uint64_t)(dirt_str_len((nr).expr)) + (uint64_t)(2ULL))), (nr).expr, 0ULL, (pr).vtypes);
  dirt_rc_retain(vt0);
  __auto_type vt1 = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(vt0, "$cur_fn", (uint64_t)(uintptr_t)(fname)), "$p0", (uint64_t)(uintptr_t)((pr).first_param)), "$pnames", (uint64_t)(uintptr_t)((pr).param_names_csv)), "$cur_ret", (uint64_t)(uintptr_t)((tr).bty)), "$tail", (uint64_t)(uintptr_t)("1"));
  dirt_rc_retain(vt1);
  __auto_type fuel = ((uint64_t)((uint64_t)(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) * (uint64_t)(8ULL)))) + (uint64_t)(64ULL)));
  __auto_type br = fn_u__emit_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, vt1, 1ULL, "", "", "", "");
  CompileRes _if193 = {0};
  if ((!dirt_str_eq((br).err, ""))) {
  CompileRes _st169 = {0};
  _st169.c_code = "";
  _st169.wasm_code = "";
  _st169.law_names = law_names;
  _st169.law_smts = law_smts;
  _st169.law_labels = law_labels;
  _st169.err = (br).err;
    _if193 = _st169;
  } else {
  CompileRes _if192 = {0};
  if ((dirt_array_get_u64((ts).kinds, (br).pos) != 7ULL)) {
  CompileRes _st170 = {0};
  _st170.c_code = "";
  _st170.wasm_code = "";
  _st170.law_names = law_names;
  _st170.law_smts = law_smts;
  _st170.law_labels = law_labels;
  _st170.err = fn_u__fmt_diag("SyntaxError", ts, (br).pos, dirt_str_concat(dirt_str_concat("expected '}' at end of fn '", fname), "'"), "");
    _if192 = _st170;
  } else {
  CompileRes _if191 = {0};
  if ((fn_u__types_compat((br).ty, (tr).bty) == false)) {
  CompileRes _st171 = {0};
  _st171.c_code = "";
  _st171.wasm_code = "";
  _st171.law_names = law_names;
  _st171.law_smts = law_smts;
  _st171.law_labels = law_labels;
  _st171.err = fn_u__fmt_diag("TypeMismatch", ts, pos, dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("fn '", fname), "' returns '"), (br).ty), "', expected '"), (tr).bty), "'"), "");
    _if191 = _st171;
  } else {
  __auto_type is_exp = dirt_map_get_u64((syms).fn_export, fname);
  const char* _if172 = {0};
  if ((is_exp == 1ULL)) {
    _if172 = "DIRT_EXPORT ";
  } else {
    _if172 = "static ";
  }
  __auto_type vis = _if172;
  const char* _if173 = {0};
  if ((is_exp == 1ULL)) {
    _if173 = fname;
  } else {
    _if173 = dirt_str_concat("fn_u__", fname);
  }
  __auto_type cname = _if173;
  const char* _if174 = {0};
  if (dirt_str_contains((br).stmts, "goto _tco;")) {
    _if174 = "_tco:;\n";
  } else {
    _if174 = "";
  }
  __auto_type tco_lbl = _if174;
  __auto_type fn_c = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(vis, (tr).cty), " "), cname), "("), (pr).c_params), ") {\n"), tco_lbl), (br).stmts), "  return "), (br).expr), ";\n}\n\n");
  const char* _if175 = {0};
  if (((dirt_str_eq(kw, "fn") && dirt_str_eq((nr).expr, "")) && fn_u__is_copy_type((tr).bty))) {
    _if175 = dirt_str_concat(wasm_acc, fn_c);
  } else {
    _if175 = wasm_acc;
  }
  __auto_type nwasm = _if175;
  __auto_type ret_sort = fn_u__smt_sort_of((tr).bty, (syms).enum_set);
  const char* _if178 = {0};
  if ((((dirt_str_eq(kw, "fn") && dirt_str_eq((nr).expr, "")) && (!dirt_str_eq(ret_sort, ""))) && (!dirt_str_eq((pr).smt_params, "SKIP")))) {
  __auto_type sf = fn_u__emit_smt_expr(fuel, 0ULL, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), syms, (pr).vtypes, 0ULL, "", "", "");
  const char* _if177 = {0};
  if (dirt_str_eq((sf).err, "")) {
  const char* _if176 = {0};
  if (dirt_str_contains((sf).expr, dirt_str_concat(dirt_str_concat("(fn__", fname), " "))) {
    _if176 = "(define-fun-rec fn__";
  } else {
    _if176 = "(define-fun fn__";
  }
  __auto_type def_kw = _if176;
    _if177 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(smt_fns, def_kw), fname), " ("), (pr).smt_params), ") "), ret_sort), " "), (sf).expr), ")\n");
  } else {
    _if177 = smt_fns;
  }
    _if178 = _if177;
  } else {
    _if178 = smt_fns;
  }
  __auto_type next_smt_fns = _if178;
  uint64_t _sa179 = (uint64_t)(rem);
  uint64_t _sb180 = (uint64_t)(1ULL);
  __auto_type _ta181 = ((_sa179 < _sb180) ? (uint64_t)0 : (uint64_t)(_sa179 - _sb180));
  __auto_type _ta182 = ts;
  __auto_type _ta183 = ((uint64_t)((uint64_t)((br).pos) + (uint64_t)(1ULL)));
  __auto_type _ta184 = syms;
  __auto_type _ta185 = dirt_str_concat(acc, fn_c);
  __auto_type _ta186 = nwasm;
  __auto_type _ta187 = next_smt_fns;
  __auto_type _ta188 = law_names;
  __auto_type _ta189 = law_smts;
  __auto_type _ta190 = law_labels;
  rem = _ta181;
  ts = _ta182;
  pos = _ta183;
  syms = _ta184;
  acc = _ta185;
  wasm_acc = _ta186;
  smt_fns = _ta187;
  law_names = _ta188;
  law_smts = _ta189;
  law_labels = _ta190;
  goto _tco;
    _if191 = (CompileRes){0};
  }
    _if192 = _if191;
  }
    _if193 = _if192;
  }
    _if195 = _if193;
  } else {
  CompileRes _st194 = {0};
  _st194.c_code = "";
  _st194.wasm_code = "";
  _st194.law_names = law_names;
  _st194.law_smts = law_smts;
  _st194.law_labels = law_labels;
  _st194.err = "SyntaxError";
    _if195 = _st194;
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
    _if202 = _if201;
  }
    _if203 = _if202;
  }
    _if204 = _if203;
  }
    _if205 = _if204;
  }
  return _if205;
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
  return dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(p1, p2), p3), p4), p5), p6), p7), p8), p9), p10), p11), p11b), p12), p11c), p13), p14), p15), p16), p16b), p17), p18), p19);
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

static CompileRes fn_u__compile_dirt_source(const char* src) {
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
  __auto_type std_opt_pre = "typedef struct { bool is_some; uint8_t val; } Opt__U8;\ntypedef struct { bool is_some; uint32_t val; } Opt__U32;\ntypedef struct { bool is_some; uint64_t val; } Opt__U64;\ntypedef struct { bool is_some; int64_t val; } Opt__I64;\ntypedef struct { bool is_some; const char* val; } Opt__String;\n";
  __auto_type seen0 = dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(dirt_map_insert(fn_u__empty_u64_map(), "Opt__U8", (uint64_t)(uintptr_t)(1ULL)), "Opt__U32", (uint64_t)(uintptr_t)(1ULL)), "Opt__U64", (uint64_t)(uintptr_t)(1ULL)), "Opt__I64", (uint64_t)(uintptr_t)(1ULL)), "Opt__String", (uint64_t)(uintptr_t)(1ULL));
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
    _if1 = eff__Sqlite__exec(db_path, "SELECT status FROM verdicts WHERE branch = ?1 AND law_name = ?2 AND hash = ?3", branch, lname, sh);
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
  SplitRes _if55 = {0};
  if (((rem == 0ULL) || (dirt_array_get_u64((ts).kinds, pos) == 0ULL))) {
  SplitRes _st1 = {0};
  _st1.names = names;
  _st1.kinds = kinds;
  _st1.srcs = srcs;
  _st1.tstarts = tstarts;
  _st1.tends = tends;
  _st1.name_set = name_set;
  _st1.err = "";
    _if55 = _st1;
  } else {
  __auto_type kw = dirt_array_get_str((ts).texts, pos);
  SplitRes _if54 = {0};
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
    _if54 = (SplitRes){0};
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
  uint64_t _if35 = {0};
  if ((dirt_str_eq(kw, "enum") || dirt_str_eq(kw, "effect"))) {
    _if35 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL);
  } else {
  uint64_t _if34 = {0};
  if (dirt_str_eq(kw, "struct")) {
  uint64_t _if20 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 8ULL)) {
    _if20 = ((uint64_t)((uint64_t)((fn_u__collect_angles(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), 1ULL, "<")).pos) + (uint64_t)(1ULL)));
  } else {
    _if20 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL)));
  }
  __auto_type pb = _if20;
    _if34 = fn_u__skip_braced(rem, ts, pb, 1ULL);
  } else {
  uint64_t _if33 = {0};
  if (dirt_str_eq(kw, "const")) {
  __auto_type ps = fn_u__find_tok_kind(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(1ULL))), ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(3ULL))), dirt_array_len((ts).kinds), 13ULL);
  uint64_t _if21 = {0};
  if ((ps == 0ULL)) {
    _if21 = 0ULL;
  } else {
    _if21 = ((uint64_t)((uint64_t)(ps) + (uint64_t)(1ULL)));
  }
    _if33 = _if21;
  } else {
  uint64_t _if32 = {0};
  if (dirt_str_eq(kw, "error")) {
  uint64_t _if22 = {0};
  if ((dirt_array_get_u64((ts).kinds, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)))) == 11ULL)) {
    _if22 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(4ULL)));
  } else {
    _if22 = ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL)));
  }
  __auto_type pb = _if22;
    _if32 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pb) + (uint64_t)(1ULL))), 1ULL);
  } else {
  uint64_t _if31 = {0};
  if (dirt_str_eq(kw, "extern")) {
    _if31 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(6ULL))), 1ULL);
  } else {
  uint64_t _if30 = {0};
  if (dirt_str_eq(kw, "layer")) {
    _if30 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(5ULL))), 1ULL);
  } else {
  uint64_t _if29 = {0};
  if ((dirt_str_eq(kw, "law") || dirt_str_eq(kw, "proof"))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
  uint64_t _if23 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if23 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(2ULL)));
  } else {
    _if23 = ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL)));
  }
  __auto_type pb = _if23;
    _if29 = fn_u__skip_braced(rem, ts, pb, 1ULL);
  } else {
  uint64_t _if28 = {0};
  if ((dirt_str_eq(kw, "fn") || dirt_str_eq(kw, "host_test"))) {
  __auto_type pr = fn_u__parse_params(ts, ((uint64_t)((uint64_t)(pos) + (uint64_t)(2ULL))), fn_u__empty_u64_map());
  TypeRes _if25 = {0};
  if ((dirt_array_get_u64((ts).kinds, (pr).pos) == 15ULL)) {
    _if25 = fn_u__parse_type_ref(ts, ((uint64_t)((uint64_t)((pr).pos) + (uint64_t)(1ULL))));
  } else {
  TypeRes _st24 = {0};
  _st24.pos = (pr).pos;
  _st24.bty = "U64";
  _st24.cty = "uint64_t";
    _if25 = _st24;
  }
  __auto_type tr = _if25;
  ExprRes _if27 = {0};
  if (dirt_str_eq(dirt_array_get_str((ts).texts, (tr).pos), "needs")) {
    _if27 = fn_u__parse_needs_csv(rem, ts, ((uint64_t)((uint64_t)((tr).pos) + (uint64_t)(2ULL))), "");
  } else {
  ExprRes _st26 = {0};
  _st26.pos = (tr).pos;
  _st26.stmts = "";
  _st26.expr = "";
  _st26.ty = "";
  _st26.counter = 0ULL;
  _st26.err = "";
    _if27 = _st26;
  }
  __auto_type nr = _if27;
    _if28 = fn_u__skip_braced(rem, ts, ((uint64_t)((uint64_t)((nr).pos) + (uint64_t)(1ULL))), 1ULL);
  } else {
    _if28 = 0ULL;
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
  __auto_type next_pos = _if35;
  SplitRes _if53 = {0};
  if ((next_pos == 0ULL)) {
  SplitRes _st36 = {0};
  _st36.names = names;
  _st36.kinds = kinds;
  _st36.srcs = srcs;
  _st36.tstarts = tstarts;
  _st36.tends = tends;
  _st36.name_set = name_set;
  _st36.err = fn_u__fmt_diag("SyntaxError", ts, pos, "unexpected declaration in split", "");
    _if53 = _st36;
  } else {
  __auto_type b0 = dirt_array_get_u64((ts).offsets, st_tok);
  __auto_type b1_raw = dirt_array_get_u64((ts).offsets, next_pos);
  uint64_t _sa37 = (uint64_t)(b1_raw);
  uint64_t _sb38 = (uint64_t)(b0);
  __auto_type b1 = fn_u__trim_ws_end(((uint64_t)((uint64_t)(((_sa37 < _sb38) ? (uint64_t)0 : (uint64_t)(_sa37 - _sb38))) + (uint64_t)(1ULL))), src, b1_raw);
  __auto_type dsrc = dirt_str_slice(src, b0, b1);
  uint64_t _sa39 = (uint64_t)(rem);
  uint64_t _sb40 = (uint64_t)(1ULL);
  __auto_type _ta41 = ((_sa39 < _sb40) ? (uint64_t)0 : (uint64_t)(_sa39 - _sb40));
  __auto_type _ta42 = src;
  __auto_type _ta43 = ts;
  __auto_type _ta44 = next_pos;
  __auto_type _ta45 = 0ULL;
  __auto_type _ta46 = false;
  __auto_type _ta47 = dirt_array_push(names, (uint64_t)(uintptr_t)(dname));
  __auto_type _ta48 = dirt_array_push(kinds, (uint64_t)(uintptr_t)(kw));
  __auto_type _ta49 = dirt_array_push(srcs, (uint64_t)(uintptr_t)(dsrc));
  __auto_type _ta50 = dirt_array_push(tstarts, (uint64_t)(uintptr_t)(st_tok));
  __auto_type _ta51 = dirt_array_push(tends, (uint64_t)(uintptr_t)(next_pos));
  __auto_type _ta52 = dirt_map_insert(name_set, dname, (uint64_t)(uintptr_t)(1ULL));
  rem = _ta41;
  src = _ta42;
  ts = _ta43;
  pos = _ta44;
  attr_start = _ta45;
  has_attr = _ta46;
  names = _ta47;
  kinds = _ta48;
  srcs = _ta49;
  tstarts = _ta50;
  tends = _ta51;
  name_set = _ta52;
  goto _tco;
    _if53 = (SplitRes){0};
  }
    _if54 = _if53;
  }
    _if55 = _if54;
  }
  return _if55;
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

static uint64_t fn_u__cmd_promote() {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file("src/dirt.dirt");
  uint64_t _if7 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: FileNotFound (src/dirt.dirt)");
    _if7 = 1ULL;
  } else {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _mk = eff__Process__run_bin_out("mkdir", "-p", "/tmp/dirt_dp_s1", "/tmp/dirt_dp_s2", "/tmp/dirt_dp_s3", "");
  __auto_type c1 = fn_u__compile_file(src, "/tmp/dirt_dp_s1/dirt");
  uint64_t _if6 = {0};
  if ((c1 != 0ULL)) {
    _if6 = c1;
  } else {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2 = eff__Process__run_bin_out("/tmp/dirt_dp_s1/dirt", "src/dirt.dirt", "/tmp/dirt_dp_s2/dirt", "", "", "");
  uint64_t _if5 = {0};
  if ((dirt_str_starts_with(r2, "0\n") == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: Stage2Failed => ", r2));
    _if5 = 4ULL;
  } else {
  if (!eff__Process__run_bin_out) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r3 = eff__Process__run_bin_out("/tmp/dirt_dp_s2/dirt", "src/dirt.dirt", "/tmp/dirt_dp_s3/dirt", "", "", "");
  uint64_t _if4 = {0};
  if ((dirt_str_starts_with(r3, "0\n") == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: Stage3Failed => ", r3));
    _if4 = 4ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type c2s = eff__Fs__read_file("/tmp/dirt_dp_s2/dirt.c");
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type c3s = eff__Fs__read_file("/tmp/dirt_dp_s3/dirt.c");
  uint64_t _if3 = {0};
  if ((dirt_str_eq(c2s, "") || (!dirt_str_eq(c2s, c3s)))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: FixpointDiverged");
    _if3 = 4ULL;
  } else {
  if (!eff__Fs__write_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if2 = {0};
  if ((eff__Fs__write_file("bootstrap/dirt.c", c3s) == false)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: IoFailed");
    _if2 = 3ULL;
  } else {
  if (!eff__Process__compile_c) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rc = eff__Process__compile_c("bootstrap/dirt.c", "bin/dirt");
  uint64_t _if1 = {0};
  if ((rc == 0ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _ok = eff__Io__println("SEED PROMOTED AND VERIFIED BIT-IDENTICAL");
    _if1 = 0ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: CompileError");
    _if1 = 4ULL;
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
  return _if7;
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
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r1 = eff__Sqlite__exec(db, "TX:INSERT OR REPLACE INTO defs(branch, name, kind, hash, ord, src) VALUES (?1, ?2, ?3, '', 0, ''); DELETE FROM def_deps WHERE branch = ?1 AND def_name = ?2;", branch, dname, dkind);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r2a = eff__Sqlite__exec(db, "TX:UPDATE defs SET hash = ?1 WHERE branch = ?2 AND name = ?3;", dh, branch, dname);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r2b = eff__Sqlite__exec(db, "TX:UPDATE defs SET ord = CAST(?1 AS INTEGER) WHERE branch = ?2 AND name = ?3;", dirt_u64_to_str((uint64_t)(idx)), branch, dname);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r3 = eff__Sqlite__exec(db, "TX:UPDATE defs SET src = ?1 WHERE branch = ?2 AND name = ?3;", dsrc, branch, dname);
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
  uint64_t _if5 = {0};
  if (dirt_str_eq(branch, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if5 = 7ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(file_path);
  __auto_type ts = fn_u__lex_source(src);
  uint64_t _if4 = {0};
  if (dirt_str_starts_with((ts).err, "CommentsForbidden")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if4 = 2ULL;
  } else {
  uint64_t _if3 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if3 = 5ULL;
  } else {
  __auto_type sr = fn_u__split_decls_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), src, ts, 0ULL, 0ULL, false, fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_u64s(), fn_u__empty_u64s(), fn_u__empty_u64_map());
  uint64_t _if2 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (sr).err));
    _if2 = 5ULL;
  } else {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _rt = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS rationale (branch TEXT NOT NULL, def_name TEXT NOT NULL, msg TEXT NOT NULL, PRIMARY KEY (branch, def_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _b = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES (?1)", branch, "", "");
  __auto_type _st = fn_u__store_split_defs_loop(((uint64_t)((uint64_t)(dirt_array_len((sr).names)) + (uint64_t)(1ULL))), 0ULL, db, branch, ts, sr);
  __auto_type _rm = fn_u__store_rationale_loop(((uint64_t)((uint64_t)(dirt_array_len((sr).names)) + (uint64_t)(1ULL))), 0ULL, db, branch, (sr).names, msg);
  const char* _if1 = {0};
  if (dirt_str_eq(msg, "")) {
    _if1 = dirt_str_concat(dirt_u64_to_str((uint64_t)(dirt_array_len((sr).names))), " defs");
  } else {
    _if1 = dirt_str_concat(dirt_str_concat(dirt_u64_to_str((uint64_t)(dirt_array_len((sr).names))), " defs | "), msg);
  }
  __auto_type det = _if1;
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _sn = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'tee-batch', ?2)", branch, det, "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("stored_batch: ", branch), " ("), dirt_u64_to_str((uint64_t)(dirt_array_len((sr).names)))), " defs)"));
    _if2 = 0ULL;
  }
    _if3 = _if2;
  }
    _if4 = _if3;
  }
    _if5 = _if4;
  }
  return _if5;
}

static uint64_t fn_u__db_tee(const char* db, const char* branch, const char* name, const char* file_path, const char* msg) {
  uint64_t _if6 = {0};
  if (dirt_str_eq(branch, "main")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: ProtectedBranch");
    _if6 = 7ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(file_path);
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
  __auto_type h = fn_u__content_hash(fn_u__canon_decl_norm(src));
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _rt = eff__Sqlite__exec(db, "CREATE TABLE IF NOT EXISTS rationale (branch TEXT NOT NULL, def_name TEXT NOT NULL, msg TEXT NOT NULL, PRIMARY KEY (branch, def_name))", "", "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _b = eff__Sqlite__exec(db, "INSERT OR IGNORE INTO branches(name) VALUES (?1)", branch, "", "");
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO defs(branch, name, kind, hash, ord, src) VALUES (?1, ?2, 'module', ?3, 0, '')", branch, name, h);
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type r2 = eff__Sqlite__exec(db, "UPDATE defs SET src = ?1 WHERE branch = ?2 AND name = ?3", src, branch, name);
  const char* _if1 = {0};
  if ((!dirt_str_eq(msg, ""))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO rationale(branch, def_name, msg) VALUES (?1, ?2, ?3)", branch, name, msg);
  } else {
    _if1 = "OK";
  }
  __auto_type _rm = _if1;
  const char* _if2 = {0};
  if (dirt_str_eq(msg, "")) {
    _if2 = dirt_str_concat(dirt_str_concat(name, "@"), h);
  } else {
    _if2 = dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(name, "@"), h), " | "), msg);
  }
  __auto_type det = _if2;
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _s = eff__Sqlite__exec(db, "INSERT INTO snapshots(branch, action, detail) VALUES (?1, 'tee', ?2)", branch, det, "");
  uint64_t _if3 = {0};
  if ((dirt_str_starts_with(r, "ERROR") || dirt_str_starts_with(r2, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbWriteFailed");
    _if3 = 3ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat(dirt_str_concat("stored: ", branch), "/"), name), " ("), h), ")"));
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
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: UncoveredDef (", uncov), ") | hint: cover every changed fn with a law or host_test (or dirt config <db> coverage_policy off)"));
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
  __auto_type src = fn_u__db_load_branch_src(db, branch);
  uint64_t _if3 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if3 = 3ULL;
  } else {
  __auto_type th = fn_u__content_hash(dirt_str_concat("dirt-test-v1\n", src));
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type cached = eff__Sqlite__exec(db, "SELECT status FROM verdicts WHERE branch = ?1 AND law_name = '$branch_test' AND hash = ?2", branch, th, "");
  uint64_t _if2 = {0};
  if (dirt_str_eq(cached, "pass")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(dirt_str_concat(dirt_str_concat("test_cached: ", branch), " (pass)"));
    _if2 = 0ULL;
  } else {
  __auto_type rc = fn_u__run_test_src(src);
  uint64_t _if1 = {0};
  if ((rc == 0ULL)) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _u = eff__Sqlite__exec(db, "INSERT OR REPLACE INTO verdicts(branch, law_name, hash, status) VALUES (?1, '$branch_test', ?2, 'pass')", branch, th, "");
    _if1 = 0ULL;
  } else {
    _if1 = rc;
  }
    _if2 = _if1;
  }
    _if3 = _if2;
  }
  return _if3;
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
    _if1 = eff__Sqlite__exec(db_path, "SELECT status FROM verdicts WHERE branch = ?1 AND law_name = ?2 AND hash = ?3", branch, lname, sh);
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
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type rows = eff__Sqlite__exec(db, dirt_str_concat("RO:", q), "", "", "");
  const char* _if2 = {0};
  if (dirt_str_starts_with(rows, "ERROR")) {
    _if2 = "error: ReadOnlySql";
  } else {
    _if2 = rows;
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
  __auto_type _5 = eff__Io__println("host stdlib: RealCrypto (blake3, sha256, hmac_sha256, random_u64) | RealHttp (get, serve_once) | RealTasks (chan_new/send/recv, spawn_exec)");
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
  uint64_t _if130 = {0};
  if ((argc < 2ULL)) {
    _if130 = fn_u__print_guide_topic("");
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type cmd = eff__Args__arg(1ULL);
  uint64_t _if129 = {0};
  if ((((dirt_str_eq(cmd, "guide") || dirt_str_eq(cmd, "--help")) || dirt_str_eq(cmd, "-h")) || dirt_str_eq(cmd, "help"))) {
  const char* _if1 = {0};
  if ((argc >= 3ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if1 = eff__Args__arg(2ULL);
  } else {
    _if1 = "";
  }
  __auto_type topic = _if1;
    _if129 = fn_u__print_guide_topic(topic);
  } else {
  uint64_t _if128 = {0};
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
    _if128 = _if2;
  } else {
  uint64_t _if127 = {0};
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
    _if127 = _if4;
  } else {
  uint64_t _if126 = {0};
  if (dirt_str_eq(cmd, "branch")) {
  uint64_t _if7 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt branch list <db> | dirt branch create <db> <branch>");
    _if7 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sub = eff__Args__arg(2ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(3ULL);
  uint64_t _if6 = {0};
  if (dirt_str_eq(sub, "list")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if6 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name FROM branches ORDER BY name", "", "", ""));
  } else {
  uint64_t _if5 = {0};
  if ((dirt_str_eq(sub, "create") && (argc >= 5ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if5 = fn_u__db_branch_create(db, eff__Args__arg(4ULL));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt branch list <db> | dirt branch create <db> <branch>");
    _if5 = 1ULL;
  }
    _if6 = _if5;
  }
    _if7 = _if6;
  }
    _if126 = _if7;
  } else {
  uint64_t _if125 = {0};
  if (dirt_str_eq(cmd, "mirror")) {
  uint64_t _if11 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mirror <db> [<export_path> <git_remote> <git_branch> | --rm]");
    _if11 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(2ULL);
  uint64_t _if10 = {0};
  if ((argc == 3ULL)) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if10 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, export_path, git_remote, git_branch FROM remotes ORDER BY name", "", "", ""));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if9 = {0};
  if (((argc == 4ULL) && dirt_str_eq(eff__Args__arg(3ULL), "--rm"))) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r = eff__Sqlite__exec(db, "DELETE FROM remotes WHERE name = 'main'", "", "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("remote_removed: main");
    _if9 = 0ULL;
  } else {
  uint64_t _if8 = {0};
  if ((argc >= 6ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if8 = fn_u__db_remote_set(db, eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mirror <db> [<export_path> <git_remote> <git_branch> | --rm]");
    _if8 = 1ULL;
  }
    _if9 = _if8;
  }
    _if10 = _if9;
  }
    _if11 = _if10;
  }
    _if125 = _if11;
  } else {
  uint64_t _if124 = {0};
  if (dirt_str_eq(cmd, "remote")) {
  uint64_t _if15 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt remote list <db> | dirt remote set <db> <export_path> <git_remote> <git_branch> | dirt remote rm <db>");
    _if15 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type sub = eff__Args__arg(2ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type db = eff__Args__arg(3ULL);
  uint64_t _if14 = {0};
  if (dirt_str_eq(sub, "list")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if14 = fn_u__print_sql_rows(eff__Sqlite__exec(db, "SELECT name, export_path, git_remote, git_branch FROM remotes ORDER BY name", "", "", ""));
  } else {
  uint64_t _if13 = {0};
  if (dirt_str_eq(sub, "rm")) {
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _r = eff__Sqlite__exec(db, "DELETE FROM remotes WHERE name = 'main'", "", "", "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("remote_removed: main");
    _if13 = 0ULL;
  } else {
  uint64_t _if12 = {0};
  if ((dirt_str_eq(sub, "set") && (argc >= 7ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if12 = fn_u__db_remote_set(db, eff__Args__arg(4ULL), eff__Args__arg(5ULL), eff__Args__arg(6ULL));
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt remote list <db> | dirt remote set <db> <export_path> <git_remote> <git_branch> | dirt remote rm <db>");
    _if12 = 1ULL;
  }
    _if13 = _if12;
  }
    _if14 = _if13;
  }
    _if15 = _if14;
  }
    _if124 = _if15;
  } else {
  uint64_t _if123 = {0};
  if (dirt_str_eq(cmd, "export")) {
  uint64_t _if16 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt export <db> <branch> <out.dirt>");
    _if16 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if16 = fn_u__db_export(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if123 = _if16;
  } else {
  uint64_t _if122 = {0};
  if (dirt_str_eq(cmd, "push")) {
  uint64_t _if18 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt push <db>");
    _if18 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type exp = eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT export_path FROM remotes WHERE name = 'main'", "", "", "");
  uint64_t _if17 = {0};
  if (((dirt_str_eq(exp, "") || dirt_str_eq(exp, "OK")) || dirt_str_starts_with(exp, "ERROR"))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: NoRemoteConfigured");
    _if17 = 7ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if17 = fn_u__db_push_mirror(eff__Args__arg(2ULL), "dirt: push main");
  }
    _if18 = _if17;
  }
    _if122 = _if18;
  } else {
  uint64_t _if121 = {0};
  if (dirt_str_eq(cmd, "tee")) {
  uint64_t _if20 = {0};
  if ((argc < 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt tee <db> <branch> <name> <file.dirt> [--msg <why>]");
    _if20 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  const char* _if19 = {0};
  if (((argc >= 8ULL) && dirt_str_eq(eff__Args__arg(6ULL), "--msg"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if19 = eff__Args__arg(7ULL);
  } else {
    _if19 = "";
  }
  __auto_type msg = _if19;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if20 = fn_u__db_tee(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL), msg);
  }
    _if121 = _if20;
  } else {
  uint64_t _if120 = {0};
  if ((dirt_str_eq(cmd, "tee-batch") || dirt_str_eq(cmd, "import"))) {
  uint64_t _if22 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt tee-batch <db> <branch> <file.dirt> [--msg <why>]");
    _if22 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  const char* _if21 = {0};
  if (((argc >= 7ULL) && dirt_str_eq(eff__Args__arg(5ULL), "--msg"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if21 = eff__Args__arg(6ULL);
  } else {
    _if21 = "";
  }
  __auto_type msg = _if21;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if22 = fn_u__db_tee_batch(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), msg);
  }
    _if120 = _if22;
  } else {
  uint64_t _if119 = {0};
  if (dirt_str_eq(cmd, "ls")) {
  uint64_t _if23 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt ls <db> <branch>");
    _if23 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if23 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT name FROM defs WHERE branch = ?1 ORDER BY name", eff__Args__arg(3ULL), "", ""));
  }
    _if119 = _if23;
  } else {
  uint64_t _if118 = {0};
  if (dirt_str_eq(cmd, "cat")) {
  uint64_t _if25 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt cat <db> <branch> <def> [--why]");
    _if25 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if24 = {0};
  if (((argc >= 6ULL) && dirt_str_eq(eff__Args__arg(5ULL), "--why"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if24 = fn_u__db_cat_why(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if24 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT src FROM defs WHERE branch = ?1 AND name = ?2", eff__Args__arg(3ULL), eff__Args__arg(4ULL), ""));
  }
    _if25 = _if24;
  }
    _if118 = _if25;
  } else {
  uint64_t _if117 = {0};
  if (dirt_str_eq(cmd, "deps")) {
  uint64_t _if26 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt deps <db> <branch> <def>");
    _if26 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if26 = fn_u__db_deps(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if117 = _if26;
  } else {
  uint64_t _if116 = {0};
  if (dirt_str_eq(cmd, "callers")) {
  uint64_t _if27 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt callers <db> <branch> <def>");
    _if27 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if27 = fn_u__db_callers(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if116 = _if27;
  } else {
  uint64_t _if115 = {0};
  if (dirt_str_eq(cmd, "tree")) {
  uint64_t _if29 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt tree <db> <branch> <def> [--reverse]");
    _if29 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if28 = {0};
  if (((argc >= 6ULL) && dirt_str_eq(eff__Args__arg(5ULL), "--reverse"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if28 = fn_u__db_callers(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if28 = fn_u__db_deps(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if29 = _if28;
  }
    _if115 = _if29;
  } else {
  uint64_t _if114 = {0};
  if (dirt_str_eq(cmd, "find")) {
  uint64_t _if32 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt find <db> <branch> [--kind K|--needs E|--dup|--complex|--unproved]");
    _if32 = 1ULL;
  } else {
  const char* _if30 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if30 = eff__Args__arg(4ULL);
  } else {
    _if30 = "";
  }
  __auto_type fl = _if30;
  const char* _if31 = {0};
  if ((argc >= 6ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if31 = eff__Args__arg(5ULL);
  } else {
    _if31 = "";
  }
  __auto_type vl = _if31;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if32 = fn_u__db_find(eff__Args__arg(2ULL), eff__Args__arg(3ULL), fl, vl);
  }
    _if114 = _if32;
  } else {
  uint64_t _if113 = {0};
  if (dirt_str_eq(cmd, "eval")) {
  uint64_t _if33 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt eval <db> <branch> <expr>");
    _if33 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if33 = fn_u__db_eval(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if113 = _if33;
  } else {
  uint64_t _if112 = {0};
  if (dirt_str_eq(cmd, "bundle")) {
  uint64_t _if34 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt bundle <db> <branch> <out.dirt.bundle>");
    _if34 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if34 = fn_u__db_bundle(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if112 = _if34;
  } else {
  uint64_t _if111 = {0};
  if (dirt_str_eq(cmd, "pull")) {
  uint64_t _if35 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt pull <db> <branch> <in.dirt.bundle>");
    _if35 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if35 = fn_u__db_pull(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if111 = _if35;
  } else {
  uint64_t _if110 = {0};
  if (dirt_str_eq(cmd, "propose")) {
  uint64_t _if42 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt propose <db> <branch> [--refactor] [--msg <why>]");
    _if42 = 1ULL;
  } else {
  const char* _if36 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if36 = eff__Args__arg(4ULL);
  } else {
    _if36 = "";
  }
  __auto_type a4 = _if36;
  const char* _if37 = {0};
  if ((argc >= 6ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if37 = eff__Args__arg(5ULL);
  } else {
    _if37 = "";
  }
  __auto_type a5 = _if37;
  const char* _if38 = {0};
  if ((argc >= 7ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if38 = eff__Args__arg(6ULL);
  } else {
    _if38 = "";
  }
  __auto_type a6 = _if38;
  __auto_type is_ref = ((dirt_str_eq(a4, "--refactor") || dirt_str_eq(a5, "--refactor")) || dirt_str_eq(a6, "--refactor"));
  const char* _if41 = {0};
  if (dirt_str_eq(a4, "--msg")) {
    _if41 = a5;
  } else {
  const char* _if40 = {0};
  if (dirt_str_eq(a5, "--msg")) {
    _if40 = a6;
  } else {
  const char* _if39 = {0};
  if (((argc >= 8ULL) && dirt_str_eq(a6, "--msg"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if39 = eff__Args__arg(7ULL);
  } else {
    _if39 = "";
  }
    _if40 = _if39;
  }
    _if41 = _if40;
  }
  __auto_type msg = _if41;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if42 = fn_u__db_propose(eff__Args__arg(2ULL), eff__Args__arg(3ULL), "main", is_ref, msg);
  }
    _if110 = _if42;
  } else {
  uint64_t _if109 = {0};
  if (dirt_str_eq(cmd, "mv")) {
  uint64_t _if43 = {0};
  if ((argc < 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mv <db> <branch> <old> <new>");
    _if43 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if43 = fn_u__db_mv(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  }
    _if109 = _if43;
  } else {
  uint64_t _if108 = {0};
  if (dirt_str_eq(cmd, "rm")) {
  uint64_t _if44 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt rm <db> <branch> <def>");
    _if44 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if44 = fn_u__db_rm(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if108 = _if44;
  } else {
  uint64_t _if107 = {0};
  if (dirt_str_eq(cmd, "diff")) {
  uint64_t _if45 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt diff <db> <branch1> <branch2>");
    _if45 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if45 = fn_u__db_diff(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if107 = _if45;
  } else {
  uint64_t _if106 = {0};
  if (dirt_str_eq(cmd, "log")) {
  uint64_t _if47 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt log <db> [branch]");
    _if47 = 1ULL;
  } else {
  uint64_t _if46 = {0};
  if ((argc >= 4ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if46 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT 's' || id, branch, action, detail FROM snapshots WHERE branch = ?1 ORDER BY id DESC LIMIT 20", eff__Args__arg(3ULL), "", ""));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Sqlite__exec) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if46 = fn_u__print_sql_rows(eff__Sqlite__exec(eff__Args__arg(2ULL), "SELECT 's' || id, branch, action, detail FROM snapshots ORDER BY id DESC LIMIT 20", "", "", ""));
  }
    _if47 = _if46;
  }
    _if106 = _if47;
  } else {
  uint64_t _if105 = {0};
  if (dirt_str_eq(cmd, "sql")) {
  uint64_t _if48 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt sql <db> <SELECT ...>");
    _if48 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if48 = fn_u__db_sql(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  }
    _if105 = _if48;
  } else {
  uint64_t _if104 = {0};
  if (dirt_str_eq(cmd, "dump")) {
  uint64_t _if55 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt dump <db> <branch> [--ast|--norm|--c]");
    _if55 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = fn_u__db_load_branch_src(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  const char* _if49 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if49 = eff__Args__arg(4ULL);
  } else {
    _if49 = "--c";
  }
  __auto_type flag = _if49;
  uint64_t _if54 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if54 = 3ULL;
  } else {
  uint64_t _if53 = {0};
  if ((dirt_str_eq(flag, "--ast") || dirt_str_eq(flag, "--norm"))) {
  __auto_type ts = fn_u__lex_source(src);
  uint64_t _if51 = {0};
  if ((!dirt_str_eq((ts).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (ts).err));
    _if51 = 5ULL;
  } else {
  __auto_type sr = fn_u__split_decls_loop(((uint64_t)((uint64_t)(dirt_array_len((ts).kinds)) + (uint64_t)(2ULL))), src, ts, 0ULL, 0ULL, false, fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_strs(), fn_u__empty_u64s(), fn_u__empty_u64s(), fn_u__empty_u64_map());
  uint64_t _if50 = {0};
  if ((!dirt_str_eq((sr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (sr).err));
    _if50 = 5ULL;
  } else {
  __auto_type out = fn_u__dump_norm_loop(((uint64_t)((uint64_t)(dirt_array_len((sr).names)) + (uint64_t)(1ULL))), 0ULL, sr, dirt_str_eq(flag, "--ast"), "");
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println(out);
    _if50 = 0ULL;
  }
    _if51 = _if50;
  }
    _if53 = _if51;
  } else {
  __auto_type cr = fn_u__compile_dirt_source(src);
  uint64_t _if52 = {0};
  if ((!dirt_str_eq((cr).err, ""))) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat("error: ", (cr).err));
    _if52 = 5ULL;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println((cr).c_code);
    _if52 = 0ULL;
  }
    _if53 = _if52;
  }
    _if54 = _if53;
  }
    _if55 = _if54;
  }
    _if104 = _if55;
  } else {
  uint64_t _if103 = {0};
  if (dirt_str_eq(cmd, "promote")) {
    _if103 = fn_u__cmd_promote();
  } else {
  uint64_t _if102 = {0};
  if (dirt_str_eq(cmd, "check")) {
  uint64_t _if56 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt check <db> <branch>");
    _if56 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if56 = fn_u__db_check(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  }
    _if102 = _if56;
  } else {
  uint64_t _if101 = {0};
  if (dirt_str_eq(cmd, "falsify")) {
  uint64_t _if62 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt falsify <file.dirt> [--replay <seed>] | dirt falsify <db> <branch> [--replay <seed>]");
    _if62 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if61 = {0};
  if (((argc >= 4ULL) && (!dirt_str_eq(eff__Args__arg(3ULL), "--replay")))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = fn_u__db_load_branch_src(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  const char* _if57 = {0};
  if (((argc >= 6ULL) && dirt_str_eq(eff__Args__arg(4ULL), "--replay"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if57 = eff__Args__arg(5ULL);
  } else {
    _if57 = "42";
  }
  __auto_type seed = _if57;
  uint64_t _if58 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if58 = 3ULL;
  } else {
    _if58 = fn_u__run_falsifier_src(src, seed);
  }
    _if61 = _if58;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(eff__Args__arg(2ULL));
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  const char* _if59 = {0};
  if (((argc >= 5ULL) && dirt_str_eq(eff__Args__arg(3ULL), "--replay"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if59 = eff__Args__arg(4ULL);
  } else {
    _if59 = "42";
  }
  __auto_type seed = _if59;
  uint64_t _if60 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FileNotFound (", eff__Args__arg(2ULL)), ")"));
    _if60 = 1ULL;
  } else {
    _if60 = fn_u__run_falsifier_src(src, seed);
  }
    _if61 = _if60;
  }
    _if62 = _if61;
  }
    _if101 = _if62;
  } else {
  uint64_t _if100 = {0};
  if (dirt_str_eq(cmd, "record")) {
  uint64_t _if63 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt record <db> <branch> <trace.log>");
    _if63 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if63 = fn_u__db_record_or_replay(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), true);
  }
    _if100 = _if63;
  } else {
  uint64_t _if99 = {0};
  if (dirt_str_eq(cmd, "replay")) {
  uint64_t _if64 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt replay <db> <branch> <trace.log>");
    _if64 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if64 = fn_u__db_record_or_replay(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), false);
  }
    _if99 = _if64;
  } else {
  uint64_t _if98 = {0};
  if (dirt_str_eq(cmd, "diff-run")) {
  uint64_t _if65 = {0};
  if ((argc < 6ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt diff-run <db> <br1> <br2> <trace.log>");
    _if65 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if65 = fn_u__db_diff_run(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  }
    _if98 = _if65;
  } else {
  uint64_t _if97 = {0};
  if (dirt_str_eq(cmd, "test")) {
  uint64_t _if73 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt test <file.dirt> [--replay <seed>] | dirt test <db> <branch> [--replay <seed>]");
    _if73 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if72 = {0};
  if (((argc >= 4ULL) && dirt_str_eq(eff__Args__arg(3ULL), "--replay"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(eff__Args__arg(2ULL));
  const char* _if66 = {0};
  if ((argc >= 5ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if66 = eff__Args__arg(4ULL);
  } else {
    _if66 = "42";
  }
  __auto_type seed = _if66;
  uint64_t _if67 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: FileNotFound");
    _if67 = 1ULL;
  } else {
    _if67 = fn_u__run_falsifier_src(src, seed);
  }
    _if72 = _if67;
  } else {
  uint64_t _if71 = {0};
  if ((argc >= 4ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if69 = {0};
  if (((argc >= 6ULL) && dirt_str_eq(eff__Args__arg(4ULL), "--replay"))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = fn_u__db_load_branch_src(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  uint64_t _if68 = {0};
  if (dirt_str_starts_with(src, "ERROR")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println("error: DbReadFailed");
    _if68 = 3ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if68 = fn_u__run_falsifier_src(src, eff__Args__arg(5ULL));
  }
    _if69 = _if68;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if69 = fn_u__db_test_cached(eff__Args__arg(2ULL), eff__Args__arg(3ULL));
  }
    _if71 = _if69;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(eff__Args__arg(2ULL));
  uint64_t _if70 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FileNotFound (", eff__Args__arg(2ULL)), ")"));
    _if70 = 1ULL;
  } else {
    _if70 = fn_u__run_test_src(src);
  }
    _if71 = _if70;
  }
    _if72 = _if71;
  }
    _if73 = _if72;
  }
    _if97 = _if73;
  } else {
  uint64_t _if96 = {0};
  if (dirt_str_eq(cmd, "mutate")) {
  uint64_t _if74 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mutate <db> <branch> <fn_name>");
    _if74 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if74 = fn_u__db_mutate(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if96 = _if74;
  } else {
  uint64_t _if95 = {0};
  if (dirt_str_eq(cmd, "merge")) {
  uint64_t _if76 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt merge <db> <branch|pN> [--no-push]");
    _if76 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  bool _if75 = {0};
  if (((argc >= 5ULL) && dirt_str_eq(eff__Args__arg(4ULL), "--no-push"))) {
    _if75 = false;
  } else {
    _if75 = true;
  }
  __auto_type do_push = _if75;
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if76 = fn_u__db_merge_entry(eff__Args__arg(2ULL), eff__Args__arg(3ULL), do_push);
  }
    _if95 = _if76;
  } else {
  uint64_t _if94 = {0};
  if (dirt_str_eq(cmd, "build")) {
  uint64_t _if77 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt build <db> <branch> <out.bin>");
    _if77 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if77 = fn_u__db_build(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if94 = _if77;
  } else {
  uint64_t _if93 = {0};
  if (dirt_str_eq(cmd, "build-wasm")) {
  uint64_t _if78 = {0};
  if ((argc < 5ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt build-wasm <db> <branch> <out.wasm>");
    _if78 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if78 = fn_u__db_build_wasm(eff__Args__arg(2ULL), eff__Args__arg(3ULL), eff__Args__arg(4ULL));
  }
    _if93 = _if78;
  } else {
  uint64_t _if92 = {0};
  if (dirt_str_eq(cmd, "pkg")) {
  uint64_t _if82 = {0};
  if ((argc < 4ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt pkg audit <bundle> | dirt pkg install <db> <branch> <bundle>");
    _if82 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if81 = {0};
  if (dirt_str_eq(eff__Args__arg(2ULL), "audit")) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if81 = fn_u__cmd_pkg_audit(eff__Args__arg(3ULL));
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  uint64_t _if80 = {0};
  if ((dirt_str_eq(eff__Args__arg(2ULL), "install") && (argc >= 6ULL))) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type arc = fn_u__cmd_pkg_audit(eff__Args__arg(5ULL));
  uint64_t _if79 = {0};
  if ((arc != 0ULL)) {
    _if79 = arc;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if79 = fn_u__db_pull(eff__Args__arg(3ULL), eff__Args__arg(4ULL), eff__Args__arg(5ULL));
  }
    _if80 = _if79;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt pkg audit <bundle> | dirt pkg install <db> <branch> <bundle>");
    _if80 = 1ULL;
  }
    _if81 = _if80;
  }
    _if82 = _if81;
  }
    _if92 = _if82;
  } else {
  uint64_t _if91 = {0};
  if (dirt_str_eq(cmd, "fmt")) {
  uint64_t _if83 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt fmt <file.dirt> [--check]");
    _if83 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if83 = fn_u__cmd_fmt(eff__Args__arg(2ULL), ((argc >= 4ULL) && dirt_str_eq(eff__Args__arg(3ULL), "--check")));
  }
    _if91 = _if83;
  } else {
  uint64_t _if90 = {0};
  if (dirt_str_eq(cmd, "lsp")) {
  uint64_t _if84 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt lsp <db>");
    _if84 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if84 = fn_u__lsp_loop(1000000ULL, eff__Args__arg(2ULL));
  }
    _if90 = _if84;
  } else {
  uint64_t _if89 = {0};
  if (dirt_str_eq(cmd, "mcp")) {
  uint64_t _if85 = {0};
  if ((argc < 3ULL)) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _p = eff__Io__println("usage: dirt mcp <db>");
    _if85 = 1ULL;
  } else {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
    _if85 = fn_u__mcp_loop(1000000ULL, eff__Args__arg(2ULL));
  }
    _if89 = _if85;
  } else {
  uint64_t _if88 = {0};
  if ((argc >= 3ULL)) {
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type in_path = eff__Args__arg(1ULL);
  if (!eff__Args__arg) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type out_path = eff__Args__arg(2ULL);
  uint64_t _if87 = {0};
  if (dirt_str_contains(out_path, ".db")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: RefusingToOverwriteDb (", out_path), ")"));
    _if87 = 1ULL;
  } else {
  if (!eff__Fs__read_file) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type src = eff__Fs__read_file(in_path);
  uint64_t _if86 = {0};
  if (dirt_str_eq(src, "")) {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: FileNotFound (", in_path), ") | hint: run 'dirt guide' for CLI syntax"));
    _if86 = 1ULL;
  } else {
    _if86 = fn_u__compile_file(src, out_path);
  }
    _if87 = _if86;
  }
    _if88 = _if87;
  } else {
  if (!eff__Io__println) { fprintf(stderr, "error: MissingProvider\n"); exit(1); }
  __auto_type _e = eff__Io__println(dirt_str_concat(dirt_str_concat("error: UnknownCommand (", cmd), ") | hint: run 'dirt guide' for CLI syntax"));
    _if88 = 1ULL;
  }
    _if89 = _if88;
  }
    _if90 = _if89;
  }
    _if91 = _if90;
  }
    _if92 = _if91;
  }
    _if93 = _if92;
  }
    _if94 = _if93;
  }
    _if95 = _if94;
  }
    _if96 = _if95;
  }
    _if97 = _if96;
  }
    _if98 = _if97;
  }
    _if99 = _if98;
  }
    _if100 = _if99;
  }
    _if101 = _if100;
  }
    _if102 = _if101;
  }
    _if103 = _if102;
  }
    _if104 = _if103;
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
  return _if130;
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

int main(int argc, char** argv) { g_dirt_argc = argc; g_dirt_argv = argv; return (int)fn_u__main(); }
