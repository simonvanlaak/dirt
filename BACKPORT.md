# Dirt 0.248.2 Worker backport

Dirt 0.248.2 (`9b4dc15`) plus two cf-worker fixes. Do not merge this branch into main. The same fixes go to main as the dirt.db branches `wasmjson` and `wasmnull`.

- Derived JSON codecs handle nested fields and match native. Unsupported field types are compile errors. Native number decoding is corrected as well.
- A missing Vec or Map string equals `""`.

Compiler sha256: `fab680e8e68cc0ee9fe0a7131ea2308e9a6a049984b270741fbd293f43471713`. It reports version 0.248.2, so identify it by digest.

## Rebuild

Use the original 0.248.2 compiler, sha256 `a3349e4348db95bcfcbf3397b12b80db6211ecec4aeb4aa5651294e5be4f592c` (release `dirt-toolchain-v0.248.2` in tryapparent/plow-dirt).

    mkdir /tmp/dirt-backport && git archive backport/0.248.2-worker | tar -x -C /tmp/dirt-backport
    cd /tmp/dirt-backport
    DIRT_DB=$PWD/dirt.db DIRT_MAX_MEM_MB=6000 /path/to/dirt-linux-x86_64 build "$PWD/dirt-out" --no-laws
    sha256sum dirt-out

## Layout

- Definition order affects the binary. `src/_worker_backport.dirt` holds the added definitions and must stay last in `src/_manifest.txt`.
- `src/_obligations.dirt` is still in the tree but is not listed in the manifest, so it is not imported. It holds merge bookkeeping, and a fresh workspace rejects it for exceeding a namespace budget.
- `dirt check` exits with LawRequired for 14 functions. The unpatched source does the same in a fresh workspace.
