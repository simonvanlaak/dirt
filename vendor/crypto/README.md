# Static crypto image

`image.bin` holds [AWS-LC](https://github.com/aws/aws-lc) v5.19.0 (libcrypto and libssl) and the reference [Argon2](https://github.com/P-H-C/phc-winner-argon2) 20190702. Dirt adds it to every program that uses `RealCrypto` or `RealTls`, so those programs load no `libcrypto.so.3` or `libssl.so.3`. Other programs do not contain it.

- **Pinned:** `PINS` names each source and the Zig compiler by SHA-256. `Ir.CryptoImage.SHA256` in the compiler pins the result, and the compiler links no other bytes.
- **Reproducible:** `build.sh OUT_FILE` makes the same bytes on any Linux x86_64 host. CI checks this.
- **Isolated:** the image is one block of code at a fixed address with no ELF symbols, so it cannot clash with an OpenSSL that `libpq` or `libcurl` loads. Its functions are found only through its own table, where names start with `awslc_` or `argon2`.
- **No libc state:** `shim.c` replaces the heap, clock and `errno` of the linked musl. The build fails if any code reads thread-local storage or needs a constructor.
- **Single-threaded:** Dirt runs fibers and processes, never threads. AWS-LC is built without locks.

## Update

1. Change `PINS`. If AWS-LC added or removed files, change `awslc-sources.txt` too.
2. Run `vendor/crypto/build.sh vendor/crypto/image.bin`.
3. Copy the checksum, file size and the three addresses behind the first 24 bytes of the image to `Ir.CryptoImage.*`. `Rt.TestCryptoImage.selftest_layout` checks them.
4. Update `LICENSES` if a licence changed.

A compiler carries the image at the end of its own file and copies it from there. Only the first build with a new checksum reads `vendor/crypto/image.bin`, so run that build from the repository root.
