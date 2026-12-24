# Standalone WASM32 Token Bucket Example

Pure, zero-effect rate-limiter math verified by Z3 and compilable to standalone WASM32 or native x86_64:

- **Z3-Proved Laws:**
  - `Bucket.refill_capped`: refilling never exceeds `cap`.
  - `Bucket.consume_never_underflows`: consuming never increases tokens or underflows.
  - `Bucket.zero_cost_noop`: consuming `0` tokens is an identity operation.

## Build & Run

```bash
# Native binary (exits with 42)
dirt example/wasm/wasm.dirt /tmp/wasm_bucket.bin && /tmp/wasm_bucket.bin; echo "exit=$?"

# Standalone WASM32 module via DB
dirt init /tmp/wasm_ex.db
dirt branch create /tmp/wasm_ex.db dev
dirt tee /tmp/wasm_ex.db dev bucket example/wasm/wasm.dirt
dirt build-wasm /tmp/wasm_ex.db dev /tmp/wasm_bucket.wasm
```
