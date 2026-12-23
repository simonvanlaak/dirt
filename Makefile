.PHONY: all bootstrap verify-fixpoint test asan db-init promote-seed clean

CC := clang
GCC := gcc

all: bootstrap verify-fixpoint test asan

# Stage 1 (Zero Rust!): compile the committed bootstrap C99 seed -> bin/dirt_seed,
# then compile src/dirt.dirt (proving all Dirt laws via Z3!) -> bin/dirt.
bootstrap:
	@mkdir -p bin /tmp/dirt_boot_s2
	$(CC) -O3 -Wno-parentheses-equality -Wl,--build-id=none bootstrap/dirt.c -o bin/dirt_seed
	./bin/dirt_seed src/dirt.dirt /tmp/dirt_boot_s2/dirt
	cp /tmp/dirt_boot_s2/dirt bin/dirt
	@rm -rf /tmp/dirt_boot_s2

# Stage 2 -> Stage 3: bin/dirt compiles src/dirt.dirt twice and asserts BIT-FOR-BIT
# identical C99 (matching bootstrap/dirt.c!) and BIT-FOR-BIT identical native ELF binaries!
verify-fixpoint: bootstrap
	@mkdir -p /tmp/dirt_fp_s2 /tmp/dirt_fp_s3
	./bin/dirt src/dirt.dirt /tmp/dirt_fp_s2/dirt
	/tmp/dirt_fp_s2/dirt src/dirt.dirt /tmp/dirt_fp_s3/dirt
	cmp bootstrap/dirt.c /tmp/dirt_fp_s2/dirt.c
	cmp /tmp/dirt_fp_s2/dirt.c /tmp/dirt_fp_s3/dirt.c
	cmp /tmp/dirt_fp_s2/dirt /tmp/dirt_fp_s3/dirt
	@echo "FIXPOINT VERIFIED: bootstrap/dirt.c == stage2.c == stage3.c and sha256(stage2) == sha256(stage3)"
	@sha256sum bootstrap/dirt.c /tmp/dirt_fp_s2/dirt /tmp/dirt_fp_s3/dirt
	@rm -rf /tmp/dirt_fp_s2 /tmp/dirt_fp_s3

# Compile and run the test suite written in Dirt itself using bin/dirt (ZERO Rust!)
test: bootstrap
	@rm -rf /tmp/dirt_suite_bin /tmp/dirt_suite_bin.c /tmp/dt_*
	./bin/dirt tests/suite.dirt /tmp/dirt_suite_bin
	/tmp/dirt_suite_bin
	@rm -rf /tmp/dirt_suite_bin /tmp/dirt_suite_bin.c /tmp/dt_*

# Initialize local Dirt VCS database (dirt.db) from src/dirt.dirt and wire automatic
# GitHub backup mirror on `dirt merge dirt.db <branch>` -> exports src/dirt.dirt & pushes origin/main!
db-init: bootstrap
	@rm -f dirt.db dirt.db-wal dirt.db-shm
	./bin/dirt init dirt.db
	./bin/dirt tee-batch dirt.db bootstrap src/dirt.dirt
	./bin/dirt merge dirt.db bootstrap --no-push
	./bin/dirt mirror dirt.db src/dirt.dirt origin main
	@echo "DIRT VCS READY: edit on branches, then run ./bin/dirt merge dirt.db <branch> to Z3-verify & auto-push origin/main"

# Compile bootstrap/dirt.c under GCC AddressSanitizer + LeakSanitizer + UndefinedBehaviorSanitizer
# and run a real self-hosted compilation + Z3 check with zero errors and zero leaks!
asan:
	$(GCC) -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer bootstrap/dirt.c -o /tmp/dirt_asan
	@printf 'law u8_ok(x: U8) -> { x.wrap_add(0) == x }\nfn main() -> U64 { 0 }\n' > /tmp/dirt_asan_in.dirt
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 /tmp/dirt_asan /tmp/dirt_asan_in.dirt /tmp/dirt_asan_out
	@echo "ASAN + LSAN + UBSAN VERIFIED: 0 errors, 0 leaks"
	@rm -f /tmp/dirt_asan /tmp/dirt_asan_in.dirt /tmp/dirt_asan_out /tmp/dirt_asan_out.c /tmp/dirt_asan_out_*.smt2

# Regenerate bootstrap/dirt.c after editing src/dirt.dirt (2-stage self-promotion, zero Rust!)
promote-seed:
	@mkdir -p /tmp/dirt_prom_s1 /tmp/dirt_prom_s2 /tmp/dirt_prom_s3
	./bin/dirt src/dirt.dirt /tmp/dirt_prom_s1/dirt
	/tmp/dirt_prom_s1/dirt src/dirt.dirt /tmp/dirt_prom_s2/dirt
	/tmp/dirt_prom_s2/dirt src/dirt.dirt /tmp/dirt_prom_s3/dirt
	cmp /tmp/dirt_prom_s2/dirt.c /tmp/dirt_prom_s3/dirt.c
	cmp /tmp/dirt_prom_s2/dirt /tmp/dirt_prom_s3/dirt
	cp /tmp/dirt_prom_s3/dirt.c bootstrap/dirt.c
	cp /tmp/dirt_prom_s3/dirt bin/dirt
	@rm -rf /tmp/dirt_prom_s1 /tmp/dirt_prom_s2 /tmp/dirt_prom_s3
	@echo "SEED PROMOTED AND VERIFIED BIT-IDENTICAL"

clean:
	rm -rf bin /tmp/dirt_* /tmp/dt_*
