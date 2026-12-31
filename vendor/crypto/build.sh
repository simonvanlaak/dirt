#!/usr/bin/env bash
# Build the static crypto image (AWS-LC and Argon2) from pinned sources with a
# pinned compiler. Output depends only on this directory.
#
# build.sh OUT_FILE       build the image. Needs about 1 GB in TMPDIR
# DIRT_CRYPTO_DL=DIR      reuse downloads. Each one is still checked
# DIRT_CRYPTO_ELF=FILE    also keep the ELF file with symbols, for debugging
set -euo pipefail
export LC_ALL=C
here="$(cd "$(dirname "$0")" && pwd)"
out="$(realpath -m "${1:?usage: build.sh OUT_FILE}")"
work="$(mktemp -d "${TMPDIR:-/tmp}/apparent-dev-crypto-image-XXXXXX")"
trap 'rm -rf "$work"' EXIT
dl="${DIRT_CRYPTO_DL:-$work/dl}"
mkdir -p "$dl" "$work/obj"

grep -v '^#' "$here/PINS" | while read -r url sum dir; do
  file="$dl/$sum"
  [ -f "$file" ] || { curl -fsSL --retry 3 "$url" -o "$file.new" && mv "$file.new" "$file"; }
  printf '%s  %s\n' "$sum" "$file" | sha256sum --check --quiet
  mkdir "$work/$dir"
  tar xf "$file" -C "$work/$dir" --strip-components=1
done

export ZIG_GLOBAL_CACHE_DIR="$work/zc" ZIG_LOCAL_CACHE_DIR="$work/zc"
zig="$work/zig/zig"
cpu=(-target x86_64-linux-musl -mcpu=x86_64)
# The AVX-512 AES-GCM code is left out: it adds 0.7 MB and the AVX2 code stays.
# Large frames are probed page by page: a Dirt fiber has 128 KB of stack and a guard page.
# No unwinding, stack protector or sanitizer: each needs a libc that has started.
base=(-Os -DNDEBUG -fno-pic -fno-pie -mcmodel=small -ffunction-sections -fdata-sections
  -fvisibility=hidden -fno-stack-protector -fstack-clash-protection -fno-sanitize=all -fno-asynchronous-unwind-tables
  -fno-unwind-tables -fno-ident -g0 -Wno-everything)
export ZIG="$zig" CPU="${cpu[*]}" BASE="${base[*]}" OBJ="$work/obj"
export LC="-DBORINGSSL_IMPLEMENTATION -DBORINGSSL_RELEASE_BUILD -DBORINGSSL_NO_STATIC_INITIALIZER
  -DOPENSSL_NO_THREADS_CORRUPT_MEMORY_AND_LEAK_SECRETS_IF_THREADED -DDISABLE_CPU_JITTER_ENTROPY
  -DMY_ASSEMBLER_IS_TOO_OLD_FOR_512AVX -DS2N_BN_HIDE_SYMBOLS -DHAVE_LINUX_RANDOM_H -DAWS_LC_STDALIGN_AVAILABLE -DAWS_LC_BUILTIN_SWAP_SUPPORTED
  -Iinclude -Ithird_party/s2n-bignum/s2n-bignum-imported/include"

compile() {
  local obj; obj="$OBJ/$(printf '%s' "$1" | tr '/' '_').o"
  case "$1" in
    *.cc) $ZIG c++ $CPU $BASE $LC -std=gnu++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -c "$1" -o "$obj" ;;
    *.S) $ZIG cc $CPU $LC -c "$1" -o "$obj" ;;
    *) $ZIG cc $CPU $BASE $LC -D_XOPEN_SOURCE=700 -std=gnu11 -c "$1" -o "$obj" ;;
  esac
}
export -f compile
jobs="${DIRT_CRYPTO_JOBS:-$(nproc)}"
# Relative paths keep the build directory out of the __FILE__ strings.
(cd "$work/awslc" && xargs -P "$jobs" -I{} bash -ec 'compile {}' < "$here/awslc-sources.txt")
cd "$work/argon2"
for f in src/argon2.c src/core.c src/encoding.c src/ref.c src/thread.c src/blake2/blake2b.c; do
  "$zig" cc "${cpu[@]}" "${base[@]}" -DARGON2_NO_THREADS -Iinclude -Isrc -c "$f" -o "$work/obj/argon2_$(basename "$f").o"
done
cp "$here/shim.c" "$work/shim.c"
cd "$work"
"$zig" cc "${cpu[@]}" "${base[@]}" -std=gnu11 -D_GNU_SOURCE -Iawslc/include -Iargon2/include -c shim.c -o obj/shim.o

# The image has no crt1, so it is linked directly. This first link only makes
# zig build its bundled musl.
echo 'int main(void) { return 0; }' > main.c
"$zig" cc "${cpu[@]}" -O2 -static main.c -o main
libc="$(find zc -name libc.a)" zigc="$(find zc -name libzigc.a)" rt="$(find zc -name libcompiler_rt.a)"
for lib in "$libc" "$zigc" "$rt"; do [ -f "$lib" ] || { echo "error: zig did not build one musl" >&2; exit 1; }; done
"$zig" ld.lld -static --gc-sections --build-id=none -z noexecstack -T "$here/image.ld" \
  obj/*.o --start-group "$libc" "$zigc" "$rt" --end-group -Map image.map -o image.elf
# The segments are contiguous in memory, so a flat file is the image without its zeroed tail.
"$zig" objcopy -O binary image.elf image.bin

# fs-relative access would read or write the thread block of the host process.
objdump -d --no-show-raw-insn image.elf > image.dis
[ "$(grep -c '%rsp' image.dis)" -gt 1000 ] || { echo "error: the disassembly is incomplete" >&2; exit 1; }
if grep -q '%fs:' image.dis; then
  echo "error: the image uses thread-local storage" >&2
  awk '/^[0-9a-f]+ </{f=$2} /%fs:/{print f}' image.dis | sort | uniq -c >&2
  exit 1
fi
[ "$(head -c 8 image.bin)" = DIRTCRY1 ] || { echo "error: the image table is not first" >&2; exit 1; }
if [ -n "${DIRT_CRYPTO_ELF:-}" ]; then cp image.elf "$DIRT_CRYPTO_ELF"; fi
cp image.bin "$out"
sha256sum "$out"
