#!/usr/bin/env python3
"""
High-ROI benchmark harness for Dirt (inspired by anomalyco/blood/bench).

Stdlib-only Python 3. Compiles bench/*.dirt into an isolated temp directory,
runs warmup + N timed iterations, verifies byte-exact stdout parity against
optional native/scripting rivals (C -O2, Blood, Node.js, Python 3), and measures
Dirt toolchain + Z3 cold/cached verification latency in an isolated temp DB.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any


ROOT = Path(__file__).resolve().parent.parent
BENCH_DIR = ROOT / "bench"
MANIFEST_PATH = BENCH_DIR / "manifest.json"


def find_dirt_bin() -> str:
    env_bin = os.environ.get("DIRT_BIN")
    if env_bin:
        return env_bin
    local_bin = ROOT / "bin" / "dirt"
    if local_bin.is_file() and os.access(local_bin, os.X_OK):
        return str(local_bin)
    found = shutil.which("dirt")
    if found:
        return found
    raise RuntimeError("Could not find 'dirt' binary (checked $DIRT_BIN, ./bin/dirt, PATH)")


def find_blood_bin() -> str | None:
    env_bin = os.environ.get("BLOOD_BIN")
    if env_bin and os.access(env_bin, os.X_OK):
        return env_bin
    found = shutil.which("blood")
    if found:
        return found
    home_bin = Path.home() / ".blood" / "bin" / "blood"
    if home_bin.is_file() and os.access(home_bin, os.X_OK):
        return str(home_bin)
    return None


def find_c_compiler() -> str | None:
    for cc in (os.environ.get("CC"), "clang", "gcc", "cc"):
        if cc and shutil.which(cc):
            return shutil.which(cc)
    return None


def percentile(sorted_vals: list[float], p: float) -> float:
    if not sorted_vals:
        return 0.0
    if len(sorted_vals) == 1:
        return sorted_vals[0]
    k = (len(sorted_vals) - 1) * (p / 100.0)
    f = math.floor(k)
    c = math.ceil(k)
    if f == c:
        return sorted_vals[int(k)]
    return sorted_vals[f] * (c - k) + sorted_vals[c] * (k - f)


def summarize_ms(samples_ms: list[float]) -> dict[str, float]:
    s = sorted(samples_ms)
    return {
        "min_ms": round(s[0], 3),
        "p50_ms": round(percentile(s, 50.0), 3),
        "p95_ms": round(percentile(s, 95.0), 3),
        "max_ms": round(s[-1], 3),
        "runs": len(s),
    }


def run_cmd(
    cmd: list[str],
    *,
    env: dict[str, str] | None = None,
    cwd: Path | None = None,
) -> tuple[float, str, str]:
    t0 = time.perf_counter()
    proc = subprocess.run(
        cmd,
        cwd=str(cwd or ROOT),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    elapsed_ms = (time.perf_counter() - t0) * 1000.0
    if proc.returncode != 0:
        raise RuntimeError(
            f"Command failed (exit {proc.returncode}): {' '.join(cmd)}\n"
            f"stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}"
        )
    return elapsed_ms, proc.stdout.strip(), proc.stderr.strip()


def time_executable(
    cmd: list[str],
    *,
    warmup: int,
    runs: int,
    env: dict[str, str] | None = None,
) -> tuple[dict[str, float], str, str]:
    expected_out: str | None = None
    for _ in range(warmup):
        _, out, _ = run_cmd(cmd, env=env)
        if expected_out is None:
            expected_out = out
    samples: list[float] = []
    for _ in range(runs):
        ms, out, _ = run_cmd(cmd, env=env)
        if expected_out is None:
            expected_out = out
        elif out != expected_out:
            raise RuntimeError(
                f"Non-deterministic stdout for {' '.join(cmd)}: {out!r} != {expected_out!r}"
            )
        samples.append(ms)
    assert expected_out is not None
    digest = hashlib.sha256(expected_out.encode("utf-8")).hexdigest()[:12]
    return summarize_ms(samples), expected_out, digest


def run_runtime_benchmarks(
    manifest: dict[str, Any],
    dirt_bin: str,
    selected: set[str] | None,
    warmup: int,
    runs: int,
    include_rivals: bool,
) -> list[dict[str, Any]]:
    cc = find_c_compiler()
    blood_bin = find_blood_bin()
    node_bin = shutil.which("node")
    py_bin = sys.executable
    results: list[dict[str, Any]] = []
    outputs_by_id: dict[str, str] = {}

    with tempfile.TemporaryDirectory(prefix="dirt_bench_") as tmp:
        tmp_dir = Path(tmp)
        for entry in manifest["benchmarks"]:
            bid = entry["id"]
            if selected is not None and bid not in selected:
                continue
            src = ROOT / entry["file"]
            out_bin = tmp_dir / f"{bid}.bin"
            compile_ms, _, _ = run_cmd([dirt_bin, str(src), str(out_bin)])
            bin_bytes = out_bin.stat().st_size
            stats, stdout_val, sha12 = time_executable(
                [str(out_bin)], warmup=warmup, runs=runs
            )
            outputs_by_id[bid] = stdout_val

            rival_results: list[dict[str, Any]] = []
            if include_rivals:
                for rival in entry.get("rivals", []):
                    rname = rival["name"]
                    rkind = rival["kind"]
                    rsrc = ROOT / rival["file"]
                    rcmd: list[str] | None = None
                    r_compile_ms: float | None = None
                    r_bin_bytes: int | None = None

                    if rkind == "c":
                        if not cc:
                            continue
                        rbin = tmp_dir / f"{bid}_{rname}.bin"
                        r_compile_ms, _, _ = run_cmd(
                            [cc, "-O2", "-std=c11", str(rsrc), "-o", str(rbin)]
                        )
                        r_bin_bytes = rbin.stat().st_size
                        rcmd = [str(rbin)]
                    elif rkind == "blood":
                        if not blood_bin:
                            continue
                        bpkg = tmp_dir / f"blood_{bid}_{rname}"
                        (bpkg / "src").mkdir(parents=True, exist_ok=True)
                        (bpkg / "package.blood").write_text('Package { name: "bench" }\n', encoding="utf-8")
                        shutil.copyfile(rsrc, bpkg / "src" / "main.blood")
                        rbin = tmp_dir / f"{bid}_{rname}.bin"
                        r_compile_ms, _, _ = run_cmd(
                            [blood_bin, "build", "bench.main", "--release", "--opt=3", "-o", str(rbin)],
                            cwd=bpkg,
                        )
                        r_bin_bytes = rbin.stat().st_size
                        rcmd = [str(rbin)]
                    elif rkind == "node":
                        if not node_bin:
                            continue
                        rcmd = [node_bin, str(rsrc)]
                    elif rkind == "python":
                        rcmd = [py_bin, str(rsrc)]

                    if rcmd is None:
                        continue
                    rstats, r_out, r_sha = time_executable(
                        rcmd, warmup=warmup, runs=runs
                    )
                    parity_ok = r_out == stdout_val
                    if not parity_ok:
                        raise RuntimeError(
                            f"Parity mismatch for {bid} vs {rname}: "
                            f"dirt={stdout_val!r} rival={r_out!r}"
                        )
                    ratio = (
                        round(rstats["p50_ms"] / stats["p50_ms"], 2)
                        if stats["p50_ms"] > 0
                        else 0.0
                    )
                    rival_results.append(
                        {
                            "name": rname,
                            "compile_ms": round(r_compile_ms, 2)
                            if r_compile_ms is not None
                            else None,
                            "binary_bytes": r_bin_bytes,
                            **rstats,
                            "parity_ok": parity_ok,
                            "sha256_12": r_sha,
                            "speedup_vs_rival": ratio,
                        }
                    )

            results.append(
                {
                    "id": bid,
                    "category": entry["category"],
                    "workload": entry["workload"],
                    "compile_ms": round(compile_ms, 2),
                    "binary_bytes": bin_bytes,
                    **stats,
                    "stdout": stdout_val,
                    "sha256_12": sha12,
                    "parity_peer": entry.get("parity_peer"),
                    "rivals": rival_results,
                }
            )

    for r in results:
        peer = r.get("parity_peer")
        if peer and peer in outputs_by_id:
            if r["stdout"] != outputs_by_id[peer]:
                raise RuntimeError(
                    f"Peer parity mismatch: {r['id']} ({r['stdout']!r}) != {peer} ({outputs_by_id[peer]!r})"
                )
            r["peer_parity_ok"] = True

    return results


def run_toolchain_benchmarks(
    dirt_bin: str,
    runs: int,
) -> list[dict[str, Any]]:
    results: list[dict[str, Any]] = []
    tc_runs = max(3, min(runs, 5))

    with tempfile.TemporaryDirectory(prefix="dirt_tc_bench_") as tmp:
        tmp_dir = Path(tmp)

        eval_samples: list[float] = []
        run_cmd([dirt_bin, "run", "-e", "1.wrap_add(2).wrap_mul(7)"])
        for _ in range(tc_runs):
            ms, out, _ = run_cmd([dirt_bin, "run", "-e", "1.wrap_add(2).wrap_mul(7)"])
            if out != "21":
                raise RuntimeError(f"Unexpected dirt run -e output: {out!r}")
            eval_samples.append(ms)
        results.append(
            {
                "id": "dirt_eval",
                "workload": "dirt run -e '1.wrap_add(2).wrap_mul(7)'",
                **summarize_ms(eval_samples),
            }
        )

        comp_samples: list[float] = []
        src = ROOT / "bench" / "sum_tco.dirt"
        for i in range(tc_runs):
            out_bin = tmp_dir / f"sum_tco_{i}.bin"
            ms, _, _ = run_cmd([dirt_bin, str(src), str(out_bin)])
            comp_samples.append(ms)
        results.append(
            {
                "id": "compile_standalone",
                "workload": "dirt bench/sum_tco.dirt <tmp.bin>",
                **summarize_ms(comp_samples),
            }
        )

        laws_src = tmp_dir / "laws_bench.dirt"
        laws_src.write_text(
            "fn can_transfer(from_bal: U64, amount: U64) -> Bool { amount > 0 && from_bal >= amount }\n"
            "fn apply_debit(from_bal: U64, amount: U64) -> U64 { if can_transfer(from_bal, amount) { from_bal.sat_sub(amount) } else { from_bal } }\n"
            "fn apply_credit(from_bal: U64, to_bal: U64, amount: U64) -> U64 { if can_transfer(from_bal, amount) { to_bal.wrap_add(amount) } else { to_bal } }\n"
            "fn apply_idempotent(from_bal: U64, amount: U64, seen: Bool) -> U64 { if seen { from_bal } else { apply_debit(from_bal, amount) } }\n"
            "law conservation(a: U32, b: U32, amt: U32) -> { apply_debit(a.to_u64(), amt.to_u64()).wrap_add(apply_credit(a.to_u64(), b.to_u64(), amt.to_u64())) == a.to_u64().wrap_add(b.to_u64()) }\n"
            "law non_neg_debit(a: U64, amt: U64) -> { apply_debit(a, amt) <= a }\n"
            "law idempotent(a: U64, amt: U64) -> { apply_idempotent(a, amt, true) == a }\n"
            "law zero_noop(a: U64, b: U64) -> { apply_debit(a, 0) == a && apply_credit(a, b, 0) == b }\n"
            "fn main() -> U64 { apply_debit(100, 30) }\n",
            encoding="utf-8",
        )
        if laws_src.is_file():
            cold_samples: list[float] = []
            cached_samples: list[float] = []
            for i in range(tc_runs):
                db_path = tmp_dir / f"z3_{i}.db"
                env = os.environ.copy()
                env["DIRT_DB"] = str(db_path)
                run_cmd([dirt_bin, "init", str(db_path)], env=env)
                run_cmd([dirt_bin, "branch", "create", "bench"], env=env)
                env["DIRT_BRANCH"] = "bench"
                run_cmd(
                    [dirt_bin, "import", str(laws_src), "--msg", "bench"],
                    env=env,
                )
                cold_ms, cold_out, _ = run_cmd([dirt_bin, "check"], env=env)
                if "check: ok" not in cold_out or "law_pass:" not in cold_out:
                    raise RuntimeError(f"Unexpected cold check output:\n{cold_out}")
                cold_samples.append(cold_ms)

                cached_ms, cached_out, _ = run_cmd([dirt_bin, "check"], env=env)
                if "check: ok" not in cached_out or "law_cached:" not in cached_out:
                    raise RuntimeError(f"Unexpected cached check output:\n{cached_out}")
                cached_samples.append(cached_ms)

            results.append(
                {
                    "id": "z3_check_cold",
                    "workload": "cold dirt check (4 Z3 laws, isolated temp DB)",
                    **summarize_ms(cold_samples),
                }
            )
            results.append(
                {
                    "id": "z3_check_cached",
                    "workload": "cached dirt check (4 BLAKE3 verdict hits)",
                    **summarize_ms(cached_samples),
                }
            )

    return results


def print_table(runtime_res: list[dict[str, Any]], toolchain_res: list[dict[str, Any]]) -> None:
    print("\n=== Dirt Runtime Benchmarks ===")
    header = (
        f"{'Benchmark':<16} {'Cat':<11} {'Compile':>9} {'Size':>8} "
        f"{'Min':>9} {'p50':>9} {'p95':>9}  {'Parity / Rivals'}"
    )
    print(header)
    print("-" * len(header) + "-" * 26)
    by_id = {r["id"]: r for r in runtime_res}
    for r in runtime_res:
        size_kb = f"{r['binary_bytes'] / 1024:.1f} KB"
        notes: list[str] = []
        if r.get("parity_peer") and r["parity_peer"] in by_id:
            peer_p50 = by_id[r["parity_peer"]]["p50_ms"]
            overhead = (r["p50_ms"] / peer_p50) if peer_p50 > 0 else 1.0
            notes.append(f"{overhead:.2f}x vs {r['parity_peer']} (parity OK)")
        for rv in r.get("rivals", []):
            ratio = rv["speedup_vs_rival"]
            if ratio >= 1.0:
                notes.append(f"{ratio:.2f}x faster vs {rv['name']} ({rv['p50_ms']:.1f}ms)")
            else:
                slow = (1.0 / ratio) if ratio > 0 else 0.0
                notes.append(f"{slow:.2f}x slower vs {rv['name']} ({rv['p50_ms']:.1f}ms)")
        if not notes:
            notes.append(f"sha256:{r['sha256_12']}")
        print(
            f"{r['id']:<16} {r['category']:<11} {r['compile_ms']:>7.1f}ms {size_kb:>8} "
            f"{r['min_ms']:>7.2f}ms {r['p50_ms']:>7.2f}ms {r['p95_ms']:>7.2f}ms  "
            + " | ".join(notes)
        )

    if toolchain_res:
        print("\n=== Dirt Toolchain & Z3 Verification Microbenchmarks ===")
        th = f"{'Benchmark':<20} {'Min':>9} {'p50':>9} {'p95':>9}  {'Workload'}"
        print(th)
        print("-" * len(th) + "-" * 32)
        for t in toolchain_res:
            print(
                f"{t['id']:<20} {t['min_ms']:>7.1f}ms {t['p50_ms']:>7.1f}ms "
                f"{t['p95_ms']:>7.1f}ms  {t['workload']}"
            )
        tmap = {t["id"]: t for t in toolchain_res}
        if "z3_check_cold" in tmap and "z3_check_cached" in tmap:
            cold = tmap["z3_check_cold"]["p50_ms"]
            cached = tmap["z3_check_cached"]["p50_ms"]
            if cached > 0:
                print(f"\nZ3 BLAKE3 cache speedup: {cold / cached:.2f}x ({cold:.1f}ms cold -> {cached:.1f}ms cached)")


def main() -> int:
    parser = argparse.ArgumentParser(description="Dirt benchmark suite runner")
    parser.add_argument("--runs", type=int, default=5, help="Timed iterations per benchmark (default: 5)")
    parser.add_argument("--warmup", type=int, default=1, help="Warmup runs per benchmark (default: 1)")
    parser.add_argument("--suite", type=str, default="all", help="Comma-separated benchmark IDs or 'all'")
    parser.add_argument("--no-rivals", action="store_true", help="Skip C/Blood/Node/Python rival comparisons")
    parser.add_argument("--no-toolchain", action="store_true", help="Skip toolchain/Z3 microbenchmarks")
    parser.add_argument("--json", nargs="?", const="-", default=None, help="Write JSON report to path or '-' for stdout")
    args = parser.parse_args()

    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    dirt_bin = find_dirt_bin()
    selected = None if args.suite == "all" else {s.strip() for s in args.suite.split(",") if s.strip()}

    runtime_res = run_runtime_benchmarks(
        manifest,
        dirt_bin,
        selected,
        warmup=args.warmup,
        runs=args.runs,
        include_rivals=not args.no_rivals,
    )
    toolchain_res = (
        [] if (args.no_toolchain or selected is not None) else run_toolchain_benchmarks(dirt_bin, args.runs)
    )

    payload = {
        "schema": 1,
        "meta": {
            "platform": platform.platform(),
            "machine": platform.machine(),
            "python": platform.python_version(),
            "dirt_bin": dirt_bin,
            "runs": args.runs,
            "warmup": args.warmup,
        },
        "runtime": runtime_res,
        "toolchain": toolchain_res,
    }

    if args.json == "-":
        print(json.dumps(payload, indent=2))
    else:
        print_table(runtime_res, toolchain_res)
        if args.json:
            Path(args.json).write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
            print(f"\nWrote JSON report to {args.json}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
