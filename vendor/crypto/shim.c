// The only C code Dirt owns in the crypto image. It packs calls that take more
// than six arguments and replaces the parts of musl that need a started libc.
// The image runs inside processes whose libc it must not touch, so nothing here
// or in the linked code may read thread-local storage. build.sh checks that.
#include <argon2.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/mem.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

static long sys(long n, long a, long b, long c, long d, long e, long f) {
  long r;
  register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f;
  __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                   : "rcx", "r11", "memory");
  return r;
}

// --- libc state -----------------------------------------------------------

static int the_errno;
int *__errno_location(void) { return &the_errno; }
int *___errno_location(void) { return &the_errno; }

_Noreturn void abort(void) {
  sys(SYS_kill, sys(SYS_getpid, 0, 0, 0, 0, 0, 0), 6, 0, 0, 0, 0);
  for (;;) sys(SYS_exit_group, 134, 0, 0, 0, 0, 0);
}
void __cxa_pure_virtual(void) { abort(); }

// musl keeps the locale and the lock owner in the thread block. The image has no
// thread block of its own, so these replace the musl functions that read it.
char *strerror(int e) { (void)e; return (char *)"system error"; }
size_t wcrtomb(char *restrict s, wchar_t c, mbstate_t *restrict st) {
  (void)s, (void)c, (void)st;
  errno = EILSEQ;
  return (size_t)-1;
}
size_t mbrtowc(wchar_t *restrict c, const char *restrict s, size_t n, mbstate_t *restrict st) {
  (void)c, (void)s, (void)n, (void)st;
  errno = EILSEQ;
  return (size_t)-1;
}
int __lockfile(FILE *f) { (void)f; return 0; }
void __unlockfile(FILE *f) { (void)f; }
int fputc(int c, FILE *f) {
  unsigned char b = (unsigned char)c;
  return fwrite(&b, 1, 1, f) == 1 ? b : EOF;
}

int clock_gettime(clockid_t id, struct timespec *ts) {
  long r = sys(SYS_clock_gettime, id, (long)ts, 0, 0, 0, 0);
  if (r < 0) { errno = (int)-r; return -1; }
  return 0;
}
time_t time(time_t *out) {
  struct timespec ts = {0, 0};
  if (clock_gettime(CLOCK_REALTIME, &ts) != 0) abort();  // certificate dates need a real clock
  if (out) *out = ts.tv_sec;
  return ts.tv_sec;
}

unsigned long getauxval(unsigned long type) {
  (void)type;
  errno = ENOENT;
  return 0;
}

// --- heap -----------------------------------------------------------------
// Size classes are powers of two with a 16-byte header that holds the class.
// Classes 5..16 (32 B..64 KiB) keep free lists. Larger blocks are mapped and
// unmapped one by one. There are no threads, and a fork copies the heap.

#define MIN_CLASS 5
#define MAX_CLASS 16
#define CHUNK (256 * 1024)
struct head { uint64_t cls; uint64_t map_len; };
static void *free_list[MAX_CLASS + 1];
static uint8_t *chunk_at, *chunk_end;

static void *map_pages(size_t n) {
  long p = sys(SYS_mmap, 0, (long)n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p < 0 && p > -4096 ? NULL : (void *)p;
}

void *malloc(size_t n) {
  if (n > ((size_t)1 << 46)) { errno = ENOMEM; return NULL; }
  size_t need = n + sizeof(struct head);
  struct head *h;
  if (need > ((size_t)1 << MAX_CLASS)) {
    size_t len = (need + 4095) & ~(size_t)4095;
    h = map_pages(len);
    if (!h) { errno = ENOMEM; return NULL; }
    h->cls = 0;
    h->map_len = len;
    return h + 1;
  }
  unsigned c = MIN_CLASS;
  while (((size_t)1 << c) < need) c++;
  if (free_list[c]) {
    h = free_list[c];
    free_list[c] = *(void **)(h + 1);
    return h + 1;
  }
  size_t sz = (size_t)1 << c;
  if (!chunk_at || (size_t)(chunk_end - chunk_at) < sz) {
    uint8_t *p = map_pages(CHUNK);
    if (!p) { errno = ENOMEM; return NULL; }
    chunk_at = p;
    chunk_end = p + CHUNK;
  }
  h = (struct head *)chunk_at;
  chunk_at += sz;
  h->cls = c;
  h->map_len = 0;
  return h + 1;
}

void free(void *p) {
  if (!p) return;
  struct head *h = (struct head *)p - 1;
  if (h->cls == 0) {
    sys(SYS_munmap, (long)h, (long)h->map_len, 0, 0, 0, 0);
    return;
  }
  if (h->cls < MIN_CLASS || h->cls > MAX_CLASS) abort();
  *(void **)p = free_list[h->cls];
  free_list[h->cls] = h;
}

static size_t usable(void *p) {
  struct head *h = (struct head *)p - 1;
  return (h->cls ? (size_t)1 << h->cls : h->map_len) - sizeof(struct head);
}

void *calloc(size_t a, size_t b) {
  size_t n;
  if (__builtin_mul_overflow(a, b, &n)) { errno = ENOMEM; return NULL; }
  void *p = malloc(n);
  return p ? memset(p, 0, n) : NULL;
}

void *realloc(void *p, size_t n) {
  if (!p) return malloc(n);
  size_t old = usable(p);
  if (n <= old) return p;
  void *q = malloc(n);
  if (!q) return NULL;
  memcpy(q, p, old);
  free(p);
  return q;
}

int posix_memalign(void **out, size_t align, size_t n) {
  if (align > 16) return EINVAL;
  *out = malloc(n);
  return *out ? 0 : ENOMEM;
}

// --- calls with more than six arguments -----------------------------------

struct kdf {
  uint64_t pw, pw_len, salt, salt_len, a, b, c;  // Argon2id: KiB, passes, lanes. scrypt: N, r, p.
};

// Both fill out only on success and return 1. Any other result is a failure.
static int kdf_argon2id(const struct kdf *k, uint8_t *out, uint64_t out_len) {
  if (k->pw_len > UINT32_MAX || k->salt_len > UINT32_MAX || out_len > UINT32_MAX ||
      k->a > UINT32_MAX || k->b > UINT32_MAX || k->c == 0 || k->c > ARGON2_MAX_LANES) {
    return 0;
  }
  argon2_context ctx = {0};
  ctx.out = out;
  ctx.outlen = (uint32_t)out_len;
  ctx.pwd = (uint8_t *)(uintptr_t)k->pw;
  ctx.pwdlen = (uint32_t)k->pw_len;
  ctx.salt = (uint8_t *)(uintptr_t)k->salt;
  ctx.saltlen = (uint32_t)k->salt_len;
  ctx.m_cost = (uint32_t)k->a;
  ctx.t_cost = (uint32_t)k->b;
  ctx.lanes = (uint32_t)k->c;
  ctx.threads = 1;
  ctx.version = ARGON2_VERSION_13;
  return argon2_ctx(&ctx, Argon2_id) == ARGON2_OK;
}

static int kdf_scrypt(const struct kdf *k, uint8_t *out, uint64_t out_len, uint64_t max_mem) {
  return EVP_PBE_scrypt((const char *)(uintptr_t)k->pw, k->pw_len, (const uint8_t *)(uintptr_t)k->salt,
                        k->salt_len, k->a, k->b, k->c, max_mem, out, out_len);
}

// --- trust roots ----------------------------------------------------------

static int readable(const char *p) { return sys(SYS_access, (long)p, R_OK, 0, 0, 0, 0) == 0; }

// True if the directory has a certificate under its subject hash, such as 002c0b4f.0.
static int hashed_dir(const char *path) {
  char buf[4096] __attribute__((aligned(8)));
  long n, fd = sys(SYS_open, (long)path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, 0, 0, 0);
  int found = 0;
  if (fd < 0) return 0;
  while (!found && (n = sys(SYS_getdents64, fd, (long)buf, sizeof(buf), 0, 0, 0)) > 0) {
    for (long at = 0; at < n && !found; at += *(unsigned short *)(buf + at + 16)) {
      const char *name = buf + at + 19;
      found = strlen(name) == 10 && strcmp(name + 8, ".0") == 0;
    }
  }
  sys(SYS_close, fd, 0, 0, 0, 0, 0);
  return found;
}

// SSL_CERT_FILE and SSL_CERT_DIR win. Otherwise /etc/ssl is used, which AWS-LC
// reads one root at a time, or else the bundle of the distribution. No roots
// means no peer verifies.
static int default_roots(SSL_CTX *ctx) {
  static const char *const other[] = {"/etc/ssl/certs/ca-certificates.crt",
                                      "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/ca-bundle.pem",
                                      "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem"};
  if (!SSL_CTX_set_default_verify_paths(ctx)) return 0;
  if (getenv("SSL_CERT_FILE") || getenv("SSL_CERT_DIR") || readable("/etc/ssl/cert.pem") ||
      hashed_dir("/etc/ssl/certs")) {
    return 1;
  }
  for (size_t i = 0; i < sizeof(other) / sizeof(other[0]); i++) {
    if (readable(other[i])) return SSL_CTX_load_verify_locations(ctx, other[i], NULL);
  }
  return 1;
}

// --- exports --------------------------------------------------------------

struct sym { const char *name; void *fn; };
#define LC(f) {"awslc_" #f, (void *)f}
static const struct sym symbols[] = {
    {"argon2id", (void *)kdf_argon2id},
    {"awslc_scrypt", (void *)kdf_scrypt},
    {"awslc_default_roots", (void *)default_roots},
    LC(BIO_free), LC(BIO_new_mem_buf), LC(CRYPTO_memcmp), LC(ERR_clear_error), LC(EVP_Digest),
    LC(EVP_DigestFinal_ex), LC(EVP_DigestInit_ex), LC(EVP_DigestSign), LC(EVP_DigestSignInit),
    LC(EVP_DigestUpdate), LC(EVP_DigestVerify), LC(EVP_DigestVerifyInit), LC(EVP_MD_CTX_free),
    LC(EVP_MD_CTX_new), LC(EVP_PKEY_CTX_set_rsa_padding), LC(EVP_PKEY_free), LC(EVP_PKEY_get0_RSA),
    LC(EVP_sha256), LC(HMAC_CTX_free), LC(HMAC_CTX_new), LC(HMAC_Final), LC(HMAC_Init_ex),
    LC(HMAC_Update), LC(OPENSSL_cleanse), LC(PEM_read_bio_PUBKEY), LC(PEM_read_bio_PrivateKey),
    LC(RSA_bits), LC(SSL_CTX_free), LC(SSL_CTX_new), LC(SSL_CTX_set_min_proto_version), LC(SSL_CTX_set_verify),
    LC(SSL_CTX_use_PrivateKey_file), LC(SSL_CTX_use_certificate_file), LC(SSL_accept),
    LC(SSL_connect), LC(SSL_free), LC(SSL_get0_param), LC(SSL_get_error), LC(SSL_new), LC(SSL_read),
    LC(SSL_set1_host), LC(SSL_set_fd), LC(SSL_set_tlsext_host_name), LC(SSL_write),
    LC(TLS_client_method), LC(TLS_server_method), LC(X509_VERIFY_PARAM_set1_ip_asc),
};

extern char **__environ;

static uint64_t image_init(char **envp) {
  __environ = envp;
  CRYPTO_library_init();
  return 1;
}

static void *image_sym(const char *name) {
  for (size_t i = 0; i < sizeof(symbols) / sizeof(symbols[0]); i++) {
    if (strcmp(symbols[i].name, name) == 0) return symbols[i].fn;
  }
  return NULL;
}

// The first bytes of the image. Rt.CryptoSys reads them at the fixed address.
// The compiler reads the three layout addresses to write the program headers.
extern char image_rw[], image_data_end[], image_end[];
__attribute__((section(".dirt_table"), used)) const struct {
  char magic[8];
  uint64_t (*init)(char **);
  void *(*sym)(const char *);
  char *rw, *data_end, *end;
} dirt_table = {"DIRTCRY1", image_init, image_sym, image_rw, image_data_end, image_end};
