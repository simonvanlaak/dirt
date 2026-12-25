#!/usr/bin/env python3
"""
Multi-agent Dirt swarm benchmark & hill-climbing harness.

Emulates concurrent coding agents working against a real, isolated atomic
snapshot of dirt.db (never touching the live DB, git repo, or bin/dirt).
Measures exact per-command wall/CPU/RSS/page-faults via wait4, true concurrent
aggregate RSS across the entire process tree (including Z3, clang/gcc, and
Stage 1/2/3 self-host compilers) via /proc sampling, SQLite WAL & table growth,
full-repo reference probes, and supports deterministic --compare verdicts for
hill-climbing.

Stdlib-only Python 3.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import platform
import random
import resource
import shutil
import signal
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path
from typing import Any


ROOT = Path(__file__).resolve().parent.parent
PAGE_SIZE = os.sysconf("SC_PAGE_SIZE")

PROFILES: dict[str, dict[str, Any]] = {
    "quick": {
        "writers": 2,
        "readers": 2,
        "rounds": 1,
        "do_merge": True,
        "do_probes": True,
        "do_prune": True,
        "description": "2 concurrent writer agents (orient->branch->tee-batch->check->patch->check->test->merge) + 2 continuous reader agents + full-repo probes",
    },
    "stress": {
        "writers": 4,
        "readers": 4,
        "rounds": 1,
        "do_merge": True,
        "do_probes": True,
        "do_prune": True,
        "description": "4 concurrent writer agents + 4 continuous reader agents + full-repo probes (saturation & contention stress test)",
    },
    "check-only": {
        "writers": 4,
        "readers": 2,
        "rounds": 1,
        "do_merge": False,
        "do_probes": False,
        "do_prune": True,
        "description": "Fast inner-loop: 4 concurrent writers (no merge/self-host promote) + 2 continuous readers",
    },
    "probes-only": {
        "writers": 0,
        "readers": 0,
        "rounds": 0,
        "do_merge": False,
        "do_probes": True,
        "do_prune": False,
        "description": "Single-process full-repo reference probes only (full_compile, uncached_check, status)",
    },
}

# Representative queries real coding agents issue constantly while exploring Dirt
READER_QUERY_DEFS = [
    "Db.Merge.merge_once",
    "Db.Vcs.db_status",
    "Emit.Core.std_prelude_for",
    "Ir.EmitSmt.mod",
    "Parse.Decls.collect_decls_loop",
    "Db.LawReq.check_gates",
    "Rt.Core.rt__str_len",
    "Db.Canon.blank_host_tests",
]

READER_GREP_PATTERNS = [
    "db_load_branch_src",
    "seed_is_stale",
    "DIRT_BRANCH",
    "check_snap",
    "with_buf",
    "needs { Sqlite }",
]

READER_FIND_PATTERNS = [
    "Db.Merge",
    "Ir.EmitSmt",
    "Rt.Core",
    "Emit.Core",
    "Parse.Decls",
    "Test.Self",
]


def find_git_common_root() -> Path:
    try:
        out = subprocess.check_output(
            ["git", "rev-parse", "--git-common-dir"],
            cwd=str(ROOT),
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
        p = Path(out)
        if not p.is_absolute():
            p = (ROOT / p).resolve()
        return p.parent
    except Exception:
        return ROOT


def find_dirt_bin(override: str | None = None) -> str:
    candidates: list[str | Path] = []
    if override:
        candidates.append(override)
    if os.environ.get("DIRT_BIN"):
        candidates.append(os.environ["DIRT_BIN"])
    common_root = find_git_common_root()
    candidates.extend([ROOT / "bin" / "dirt", common_root / "bin" / "dirt"])
    for cand in candidates:
        p = Path(cand)
        if p.is_file() and os.access(p, os.X_OK):
            return str(p.resolve())
    found = shutil.which("dirt")
    if found:
        return found
    raise RuntimeError(
        "Could not find 'dirt' binary (checked --dirt-bin, $DIRT_BIN, ./bin/dirt, <git-common-dir>/bin/dirt, PATH)"
    )


def find_source_db(override: str | None = None) -> Path:
    candidates: list[str | Path] = []
    if override:
        candidates.append(override)
    if os.environ.get("DIRT_DB"):
        candidates.append(os.environ["DIRT_DB"])
    common_root = find_git_common_root()
    candidates.extend([ROOT / "dirt.db", common_root / "dirt.db"])
    for cand in candidates:
        p = Path(cand)
        if p.is_file() and p.stat().st_size > 0:
            return p.resolve()
    raise RuntimeError(
        "Could not find non-empty dirt.db (checked --db, $DIRT_DB, ./dirt.db, <git-common-dir>/dirt.db)"
    )


def git_head_sha() -> str:
    try:
        return subprocess.check_output(
            ["git", "rev-parse", "--short=12", "HEAD"],
            cwd=str(ROOT),
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
    except Exception:
        return "unknown"


def sha256_file(path: str | Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()[:16]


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


def median(vals: list[float]) -> float:
    if not vals:
        return 0.0
    return percentile(sorted(vals), 50.0)


def atomic_snapshot_db(src_db: Path, dst_db: Path, *, strip_remotes: bool = True, checkpoint: bool = False) -> None:
    """Create a crash-consistent snapshot of src_db even while live agents write in WAL mode."""
    dst_db.parent.mkdir(parents=True, exist_ok=True)
    if dst_db.exists():
        dst_db.unlink()
    for suf in ("-wal", "-shm"):
        side = Path(str(dst_db) + suf)
        if side.exists():
            side.unlink()

    src_uri = f"file:{src_db}?mode=ro"
    src_conn = sqlite3.connect(src_uri, uri=True, timeout=30.0)
    dst_conn = sqlite3.connect(str(dst_db), timeout=30.0)
    try:
        dst_conn.execute("PRAGMA synchronous=OFF")
        dst_conn.execute("PRAGMA journal_mode=OFF")
        src_conn.backup(dst_conn, pages=0)
        if strip_remotes:
            cur = dst_conn.execute(
                "SELECT 1 FROM sqlite_master WHERE type='table' AND name='remotes'"
            )
            if cur.fetchone():
                dst_conn.execute("DELETE FROM remotes")
                dst_conn.commit()
        if checkpoint:
            dst_conn.execute("VACUUM")
        dst_conn.execute("PRAGMA journal_mode=WAL")
        dst_conn.execute("PRAGMA synchronous=NORMAL")
        dst_conn.commit()
    finally:
        dst_conn.close()
        src_conn.close()


def inspect_db_stats(db_path: Path) -> dict[str, Any]:
    stats: dict[str, Any] = {
        "db_bytes": db_path.stat().st_size if db_path.exists() else 0,
        "wal_bytes": Path(str(db_path) + "-wal").stat().st_size
        if Path(str(db_path) + "-wal").exists()
        else 0,
    }
    conn = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True, timeout=15.0)
    try:
        stats["main_defs"] = conn.execute(
            "SELECT COUNT(*) FROM defs WHERE branch = 'main'"
        ).fetchone()[0]
        stats["main_src_bytes"] = (
            conn.execute(
                "SELECT COALESCE(SUM(LENGTH(src)), 0) FROM defs WHERE branch = 'main'"
            ).fetchone()[0]
            or 0
        )
        stats["total_defs"] = conn.execute("SELECT COUNT(*) FROM defs").fetchone()[0]
        stats["branches"] = conn.execute("SELECT COUNT(*) FROM branches").fetchone()[0]
        for tbl in ("check_snap", "def_iface", "test_cov_b"):
            has = conn.execute(
                "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", (tbl,)
            ).fetchone()
            if has:
                stats[f"{tbl}_rows"] = conn.execute(f"SELECT COUNT(*) FROM {tbl}").fetchone()[0]
                stats[f"{tbl}_orphans"] = conn.execute(
                    f"SELECT COUNT(*) FROM {tbl} WHERE branch NOT IN (SELECT name FROM branches)"
                ).fetchone()[0]
            else:
                stats[f"{tbl}_rows"] = 0
                stats[f"{tbl}_orphans"] = 0
        stats["freelist_pages"] = conn.execute("PRAGMA freelist_count").fetchone()[0]
        stats["page_size"] = conn.execute("PRAGMA page_size").fetchone()[0]
    finally:
        conn.close()
    stats["leaked_rows"] = (
        stats["check_snap_orphans"] + stats["def_iface_orphans"] + stats["test_cov_b_orphans"]
    )
    return stats


def pick_existing_defs(
    db_path: Path,
    dirt_bin: str,
    sandbox_dir: Path,
    base_env: dict[str, str],
    target_count: int = 8,
) -> list[str]:
    """Select real defs from main whose cat/deps/callers/context all fit Dirt's output budget."""
    conn = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True, timeout=15.0)
    try:
        rows = conn.execute(
            """
            SELECT d.name
            FROM defs d
            WHERE d.branch = 'main'
              AND d.kind = 'fn'
              AND LENGTH(d.src) BETWEEN 100 AND 480
              AND (
                d.name LIKE 'Cli.%' OR d.name LIKE 'Boot.%' OR d.name LIKE 'Lsp.%'
                OR d.name LIKE 'Mcp.%' OR d.name LIKE 'Shovel.%' OR d.name LIKE 'Yaml.%'
                OR d.name LIKE 'Db.Merge.%' OR d.name LIKE 'Db.Canon.%'
              )
            ORDER BY d.name
            LIMIT 40
            """
        ).fetchall()
        candidates = [r[0] for r in rows]
        if not candidates:
            candidates = [
                r[0]
                for r in conn.execute(
                    "SELECT name FROM defs WHERE branch = 'main' AND kind = 'fn' ORDER BY LENGTH(src) ASC LIMIT 30"
                ).fetchall()
            ]
    finally:
        conn.close()

    env_main = make_agent_env(base_env, db_path, "main", "setup")
    verified: list[str] = []
    for name in candidates:
        ok = True
        for verb in ("cat", "deps", "callers", "context"):
            p = subprocess.run(
                [dirt_bin, verb, name],
                cwd=str(sandbox_dir),
                env=env_main,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            if p.returncode != 0:
                ok = False
                break
        if ok:
            verified.append(name)
            if len(verified) >= target_count:
                break
    return verified if verified else candidates[:target_count]


class ProcessTreeSampler:
    """Samples aggregate RSS across all active child/descendant processes + SQLite WAL size."""

    def __init__(self, wal_path: Path, interval_ms: int = 50) -> None:
        self.wal_path = wal_path
        self.interval_s = max(0.01, interval_ms / 1000.0)
        self._lock = threading.Lock()
        self._root_pids: set[int] = set()
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self._t0 = 0.0
        self.samples: list[dict[str, float]] = []
        self.peak_agg_rss_mb = 0.0
        self.peak_active_procs = 0
        self.peak_wal_mb = 0.0

    def register_pid(self, pid: int) -> None:
        with self._lock:
            self._root_pids.add(pid)

    def unregister_pid(self, pid: int) -> None:
        with self._lock:
            self._root_pids.discard(pid)

    def active_pids_snapshot(self) -> set[int]:
        with self._lock:
            return set(self._root_pids)

    def _sample_once(self) -> tuple[float, int, float]:
        roots = self.active_pids_snapshot()
        wal_mb = 0.0
        try:
            if self.wal_path.exists():
                wal_mb = self.wal_path.stat().st_size / (1024.0 * 1024.0)
        except OSError:
            pass

        if not roots:
            return 0.0, 0, wal_mb

        children: dict[int, list[int]] = {}
        rss_pages_by_pid: dict[int, int] = {}
        try:
            entries = os.listdir("/proc")
        except OSError:
            return 0.0, 0, wal_mb

        for name in entries:
            if not name.isdigit():
                continue
            pid = int(name)
            try:
                with open(f"/proc/{pid}/stat", "rb") as f:
                    raw = f.read()
                rparen = raw.rfind(b")")
                if rparen < 0:
                    continue
                fields = raw[rparen + 2 :].split()
                if len(fields) < 22:
                    continue
                ppid = int(fields[1])
                rss_pages = int(fields[21])
                children.setdefault(ppid, []).append(pid)
                rss_pages_by_pid[pid] = rss_pages
            except OSError:
                continue

        visited: set[int] = set()
        stack = list(roots)
        total_pages = 0
        active_count = 0
        while stack:
            p = stack.pop()
            if p in visited:
                continue
            visited.add(p)
            if p in rss_pages_by_pid:
                total_pages += rss_pages_by_pid[p]
                active_count += 1
            for ch in children.get(p, ()):
                if ch not in visited:
                    stack.append(ch)

        agg_rss_mb = (total_pages * PAGE_SIZE) / (1024.0 * 1024.0)
        return agg_rss_mb, active_count, wal_mb

    def _run(self) -> None:
        while not self._stop.is_set():
            agg_mb, n_procs, wal_mb = self._sample_once()
            t_ms = (time.perf_counter() - self._t0) * 1000.0
            if agg_mb > self.peak_agg_rss_mb:
                self.peak_agg_rss_mb = agg_mb
            if n_procs > self.peak_active_procs:
                self.peak_active_procs = n_procs
            if wal_mb > self.peak_wal_mb:
                self.peak_wal_mb = wal_mb
            self.samples.append(
                {
                    "t_ms": round(t_ms, 1),
                    "agg_rss_mb": round(agg_mb, 2),
                    "active_procs": n_procs,
                    "wal_mb": round(wal_mb, 2),
                }
            )
            self._stop.wait(self.interval_s)

    def start(self) -> None:
        self._t0 = time.perf_counter()
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=2.0)

    def mean_agg_rss_mb(self) -> float:
        active = [s["agg_rss_mb"] for s in self.samples if s["active_procs"] > 0]
        if not active:
            return 0.0
        return sum(active) / len(active)

    def compact_timeline(self, max_points: int = 240) -> list[dict[str, float]]:
        if len(self.samples) <= max_points:
            return self.samples
        step = len(self.samples) / max_points
        out = []
        idx = 0.0
        while int(idx) < len(self.samples) and len(out) < max_points:
            out.append(self.samples[int(idx)])
            idx += step
        return out


class CommandRecorder:
    def __init__(self, sampler: ProcessTreeSampler) -> None:
        self.sampler = sampler
        self._lock = threading.Lock()
        self.records: list[dict[str, Any]] = []

    def run(
        self,
        *,
        agent: str,
        op: str,
        cmd: list[str],
        cwd: Path,
        env: dict[str, str],
        stdin_text: str | None = None,
        timeout_s: float = 300.0,
    ) -> dict[str, Any]:
        t0 = time.perf_counter()
        proc = subprocess.Popen(
            cmd,
            cwd=str(cwd),
            env=env,
            stdin=subprocess.PIPE if stdin_text is not None else subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        self.sampler.register_pid(proc.pid)

        out_chunks: list[bytes] = []
        err_chunks: list[bytes] = []

        def drain(stream: Any, bucket: list[bytes]) -> None:
            try:
                bucket.append(stream.read())
            finally:
                stream.close()

        t_out = threading.Thread(target=drain, args=(proc.stdout, out_chunks), daemon=True)
        t_err = threading.Thread(target=drain, args=(proc.stderr, err_chunks), daemon=True)
        t_out.start()
        t_err.start()

        if stdin_text is not None and proc.stdin is not None:
            try:
                proc.stdin.write(stdin_text.encode("utf-8"))
                proc.stdin.close()
            except BrokenPipeError:
                pass

        timed_out = False
        ru = None
        exit_code = -1

        def kill_on_timeout() -> None:
            nonlocal timed_out
            timed_out = True
            try:
                proc.kill()
            except OSError:
                pass

        timer = threading.Timer(timeout_s, kill_on_timeout)
        timer.daemon = True
        timer.start()
        try:
            _, status, ru = os.wait4(proc.pid, 0)
            if os.WIFEXITED(status):
                exit_code = os.WEXITSTATUS(status)
            elif os.WIFSIGNALED(status):
                exit_code = 128 + os.WTERMSIG(status)
            else:
                exit_code = 1
        finally:
            timer.cancel()
            self.sampler.unregister_pid(proc.pid)

        t_out.join(timeout=5.0)
        t_err.join(timeout=5.0)
        wall_ms = (time.perf_counter() - t0) * 1000.0

        stdout = (out_chunks[0] if out_chunks else b"").decode("utf-8", errors="replace")
        stderr = (err_chunks[0] if err_chunks else b"").decode("utf-8", errors="replace")
        combined = stdout + "\n" + stderr
        is_busy = ("database is locked" in combined.lower()) or ("sqlite_busy" in combined.lower())
        is_oom = (exit_code == 137) or ("OutOfMemory" in combined)

        # On Linux ru_maxrss is in KiB; on macOS it is bytes.
        max_rss_mb = 0.0
        cpu_ms = 0.0
        minflt = 0
        majflt = 0
        if ru is not None:
            if sys.platform == "darwin":
                max_rss_mb = ru.ru_maxrss / (1024.0 * 1024.0)
            else:
                max_rss_mb = ru.ru_maxrss / 1024.0
            cpu_ms = (ru.ru_utime + ru.ru_stime) * 1000.0
            minflt = ru.ru_minflt
            majflt = ru.ru_majflt

        rec = {
            "agent": agent,
            "op": op,
            "exit_code": exit_code,
            "ok": (exit_code == 0 and not timed_out),
            "timed_out": timed_out,
            "is_busy": is_busy,
            "is_oom": is_oom,
            "wall_ms": round(wall_ms, 2),
            "cpu_ms": round(cpu_ms, 2),
            "max_rss_mb": round(max_rss_mb, 2),
            "minflt": minflt,
            "majflt": majflt,
            "err_snippet": ""
            if (exit_code == 0 and not timed_out)
            else (combined.strip()[-280:]),
        }
        with self._lock:
            self.records.append(rec)
        return rec


def make_agent_env(base_env: dict[str, str], db_path: Path, branch: str, agent_id: str) -> dict[str, str]:
    env = base_env.copy()
    env["DIRT_DB"] = str(db_path)
    env["DIRT_BRANCH"] = branch
    env["DIRT_ACTOR"] = agent_id
    env["DIRT_MODEL"] = "swarm-emulator"
    env["DIRT_HARNESS"] = "agent_swarm.py"
    return env


def build_agent_batch_src(mod: str, mul_const: int, add_const: int, nonce: int | None = None) -> str:
    """
    Generate realistic, zero-comment Dirt code (2 pure fns + 2 native-provable laws
    + 1 host_test) in an enabling Test.* namespace. Every operator/comparison/constant
    mutant is strictly non-equivalent and killed by the laws + host_test.
    """
    m1 = 2 * mul_const + 5 + add_const
    m2 = add_const + 1
    nonce_line = f"        let nonce = {nonce};\n" if nonce is not None else ""
    nonce_stmt = (
        '        let +e6 = e5.wrap_add(assert(nonce > 0, "run nonce"));\n        e6\n'
        if nonce is not None
        else "        e5\n"
    )
    return (
        f"fn {mod}.clamp_step(x: U64, hi: U64) -> U64 {{\n"
        f"    if x < hi {{ x.wrap_add(1) }} else {{ hi }}\n"
        f"}}\n\n"
        f"fn {mod}.mix_step(acc: U64, x: U64) -> U64 {{\n"
        f"    acc.wrap_mul({mul_const}).wrap_add(x).wrap_add({add_const})\n"
        f"}}\n\n"
        f"law {mod}.clamp_step_spec(x: U64, hi: U64) -> {{\n"
        f"    (if x < hi {{ {mod}.clamp_step(x, hi) == x.wrap_add(1) }} else {{ {mod}.clamp_step(x, hi) == hi }})\n"
        f"        && {mod}.clamp_step(10, 30) == 11\n"
        f"        && {mod}.clamp_step(30, 30) == 30\n"
        f"        && {mod}.clamp_step(50, 30) == 30\n"
        f"}}\n\n"
        f"law {mod}.mix_step_exact(a: U64, x: U64) -> {{\n"
        f"    {mod}.mix_step(a, x) == a.wrap_mul({mul_const}).wrap_add(x).wrap_add({add_const})\n"
        f"}}\n\n"
        f"host_test {mod}.selftest_ops() {{\n"
        f"    provide {{ RealEnv }} {{\n"
        f"        let +_actor = Env.get(\"DIRT_ACTOR\");\n"
        f"{nonce_line}"
        f"        let a = {mod}.clamp_step(10, 100);\n"
        f"        let b = {mod}.clamp_step(130, 100);\n"
        f"        let c = {mod}.clamp_step(30, 30);\n"
        f"        let d = {mod}.clamp_step(0, 0);\n"
        f"        let r1 = {mod}.mix_step(2, 5);\n"
        f"        let r2 = {mod}.mix_step(0, 1);\n"
        f"        let +e0 = assert_eq(a, 11, \"below cap\");\n"
        f"        let +e1 = e0.wrap_add(assert_eq(b, 100, \"above cap\"));\n"
        f"        let +e2 = e1.wrap_add(assert_eq(c, 30, \"at cap\"));\n"
        f"        let +e3 = e2.wrap_add(assert_eq(d, 0, \"zero cap\"));\n"
        f"        let +e4 = e3.wrap_add(assert_eq(r1, {m1}, \"mix_step 2,5\"));\n"
        f"        let +e5 = e4.wrap_add(assert_eq(r2, {m2}, \"mix_step 0,1\"));\n"
        f"{nonce_stmt}"
        f"    }}\n"
        f"}}\n"
    )


def run_writer_agent(
    *,
    writer_idx: int,
    rounds: int,
    do_merge: bool,
    dirt_bin: str,
    sandbox_dir: Path,
    db_path: Path,
    base_env: dict[str, str],
    recorder: CommandRecorder,
    query_defs: list[str],
    seed: int,
    run_nonce: int,
) -> dict[str, Any]:
    agent_id = f"writer-{writer_idx}"
    rng = random.Random(seed * 1009 + writer_idx * 97)
    t_agent0 = time.perf_counter()
    merges_attempted = 0
    merges_succeeded = 0
    round_times_s: list[float] = []

    for r in range(rounds):
        t_r0 = time.perf_counter()
        branch = f"bench-w{writer_idx}-r{r}"
        mod = f"Rt.SwarmBenchW{writer_idx}R{r}"
        mul_c = 29 + (writer_idx * 2) + r
        add_c0 = 13 + writer_idx * 3 + r
        add_c1 = add_c0 + 4

        env_main = make_agent_env(base_env, db_path, "main", agent_id)
        env_br = make_agent_env(base_env, db_path, branch, agent_id)

        # 1. Agent orientation: status, find, grep, cat, deps, callers
        qdef = query_defs[(writer_idx + r) % len(query_defs)]
        qpat = READER_GREP_PATTERNS[(writer_idx + r) % len(READER_GREP_PATTERNS)]
        qfind = READER_FIND_PATTERNS[(writer_idx + r) % len(READER_FIND_PATTERNS)]

        recorder.run(agent=agent_id, op="status", cmd=[dirt_bin, "status"], cwd=sandbox_dir, env=env_main)
        recorder.run(agent=agent_id, op="find", cmd=[dirt_bin, "find", qfind], cwd=sandbox_dir, env=env_main)
        recorder.run(agent=agent_id, op="grep", cmd=[dirt_bin, "grep", qpat], cwd=sandbox_dir, env=env_main)
        recorder.run(agent=agent_id, op="cat", cmd=[dirt_bin, "cat", qdef], cwd=sandbox_dir, env=env_main)
        recorder.run(agent=agent_id, op="deps", cmd=[dirt_bin, "deps", qdef], cwd=sandbox_dir, env=env_main)
        recorder.run(agent=agent_id, op="callers", cmd=[dirt_bin, "callers", qdef], cwd=sandbox_dir, env=env_main)

        # 2. Create isolated feature branch
        br_res = recorder.run(
            agent=agent_id,
            op="branch_create",
            cmd=[dirt_bin, "branch", "create", branch],
            cwd=sandbox_dir,
            env=env_main,
        )
        if not br_res["ok"]:
            round_times_s.append(time.perf_counter() - t_r0)
            continue

        # 3. Author initial implementation + Z3 laws + host_test via tee-batch
        # Include a fixed-width 10-digit run nonce inside writer 0 round 0's host_test
        # so repeated runs never hit stale /tmp/dirt_sh2_<hash> artifacts while still
        # exercising incremental check slicing.
        src0 = build_agent_batch_src(
            mod, mul_c, add_c0, nonce=(run_nonce if (writer_idx == 0 and r == 0) else None)
        )
        tb_res = recorder.run(
            agent=agent_id,
            op="tee_batch",
            cmd=[dirt_bin, "tee-batch", "-", "--msg", f"bench {mod} init"],
            cwd=sandbox_dir,
            env=env_br,
            stdin_text=src0,
        )
        if not tb_res["ok"]:
            round_times_s.append(time.perf_counter() - t_r0)
            continue

        # 4. First incremental check (proves new Z3 laws + checks budgets/types)
        recorder.run(
            agent=agent_id,
            op="check",
            cmd=[dirt_bin, "check"],
            cwd=sandbox_dir,
            env=env_br,
        )

        # 5. Iterative refinement via dirt patch (fn + law + host_test)
        old_m1 = 2 * mul_c + 5 + add_c0
        new_m1 = 2 * mul_c + 5 + add_c1
        old_m2 = add_c0 + 1
        new_m2 = add_c1 + 1

        recorder.run(
            agent=agent_id,
            op="patch",
            cmd=[
                dirt_bin,
                "patch",
                f"{mod}.mix_step",
                f".wrap_add({add_c0})",
                f".wrap_add({add_c1})",
                "--msg",
                f"bench {mod} tune add_const",
            ],
            cwd=sandbox_dir,
            env=env_br,
        )
        recorder.run(
            agent=agent_id,
            op="patch",
            cmd=[
                dirt_bin,
                "patch",
                f"{mod}.mix_step_exact",
                f".wrap_add({add_c0})",
                f".wrap_add({add_c1})",
                "--msg",
                f"bench {mod} update law",
            ],
            cwd=sandbox_dir,
            env=env_br,
        )
        recorder.run(
            agent=agent_id,
            op="patch",
            cmd=[
                dirt_bin,
                "patch",
                f"{mod}.selftest_ops",
                f'assert_eq(r1, {old_m1}, "mix_step 2,5")',
                f'assert_eq(r1, {new_m1}, "mix_step 2,5")',
                "--msg",
                f"bench {mod} update test r1",
            ],
            cwd=sandbox_dir,
            env=env_br,
        )
        recorder.run(
            agent=agent_id,
            op="patch",
            cmd=[
                dirt_bin,
                "patch",
                f"{mod}.selftest_ops",
                f'assert_eq(r2, {old_m2}, "mix_step 0,1")',
                f'assert_eq(r2, {new_m2}, "mix_step 0,1")',
                "--msg",
                f"bench {mod} update test r2",
            ],
            cwd=sandbox_dir,
            env=env_br,
        )

        # 6. Second incremental check (hits cached verdicts for unchanged clamp_step laws!)
        recorder.run(
            agent=agent_id,
            op="check",
            cmd=[dirt_bin, "check"],
            cwd=sandbox_dir,
            env=env_br,
        )

        # 7. Targeted host test run
        recorder.run(
            agent=agent_id,
            op="test_only",
            cmd=[dirt_bin, "test", "--only", f"{mod}.selftest_ops"],
            cwd=sandbox_dir,
            env=env_br,
        )

        # 8. Concurrent merge into main (slotted verify + sliced mutation + commit-only lock + promote)
        if do_merge:
            # Tiny deterministic jitter (0..120ms) so agents overlap realistically without artificial lockstep
            time.sleep(rng.uniform(0.0, 0.12))
            merges_attempted += 1
            m_res = recorder.run(
                agent=agent_id,
                op="merge",
                cmd=[dirt_bin, "merge"],
                cwd=sandbox_dir,
                env=env_br,
                timeout_s=600.0,
            )
            if m_res["ok"]:
                merges_succeeded += 1

        round_times_s.append(time.perf_counter() - t_r0)

    return {
        "agent": agent_id,
        "wall_s": round(time.perf_counter() - t_agent0, 3),
        "round_times_s": [round(x, 3) for x in round_times_s],
        "merges_attempted": merges_attempted,
        "merges_succeeded": merges_succeeded,
    }


def run_reader_agent(
    *,
    reader_idx: int,
    stop_event: threading.Event,
    dirt_bin: str,
    sandbox_dir: Path,
    db_path: Path,
    base_env: dict[str, str],
    recorder: CommandRecorder,
    query_defs: list[str],
    seed: int,
) -> dict[str, Any]:
    agent_id = f"reader-{reader_idx}"
    rng = random.Random(seed * 7919 + reader_idx * 131)
    env_main = make_agent_env(base_env, db_path, "main", agent_id)
    queries = 0
    t0 = time.perf_counter()

    ops_cycle = ["status", "grep", "find", "cat", "context", "deps", "callers", "log"]
    step = reader_idx
    while not stop_event.is_set():
        op = ops_cycle[step % len(ops_cycle)]
        step += 1
        qdef = rng.choice(query_defs)
        if op == "status":
            cmd = [dirt_bin, "status"]
        elif op == "grep":
            cmd = [dirt_bin, "grep", rng.choice(READER_GREP_PATTERNS)]
        elif op == "find":
            cmd = [dirt_bin, "find", rng.choice(READER_FIND_PATTERNS)]
        elif op == "cat":
            cmd = [dirt_bin, "cat", qdef]
        elif op == "context":
            cmd = [dirt_bin, "context", qdef]
        elif op == "deps":
            cmd = [dirt_bin, "deps", qdef]
        elif op == "callers":
            cmd = [dirt_bin, "callers", qdef]
        else:
            cmd = [dirt_bin, "log", "-n", "10"]

        recorder.run(
            agent=agent_id,
            op=f"reader_{op}",
            cmd=cmd,
            cwd=sandbox_dir,
            env=env_main,
            timeout_s=60.0,
        )
        queries += 1
        # Small think pause (~40ms) matching rapid tool-calling agent exploration
        stop_event.wait(0.04)

    elapsed = max(0.001, time.perf_counter() - t0)
    return {
        "agent": agent_id,
        "queries": queries,
        "wall_s": round(elapsed, 3),
        "qps": round(queries / elapsed, 2),
    }


def run_reference_probes(
    *,
    dirt_bin: str,
    sandbox_dir: Path,
    db_path: Path,
    base_env: dict[str, str],
    sampler: ProcessTreeSampler,
) -> dict[str, Any]:
    """Single-process full-repo reference probes on the isolated sandbox DB."""
    probe_rec = CommandRecorder(sampler)
    env_main = make_agent_env(base_env, db_path, "main", "probe")

    # 1. Status probe
    st = probe_rec.run(
        agent="probe",
        op="probe_status",
        cmd=[dirt_bin, "status"],
        cwd=sandbox_dir,
        env=env_main,
    )

    # 2. Export full main source and run full native self-compile
    export_src = sandbox_dir / "probe_main.dirt"
    compile_bin = sandbox_dir / "probe_main_bin"
    exp = probe_rec.run(
        agent="probe",
        op="probe_export",
        cmd=[dirt_bin, "export", str(db_path), "main", str(export_src)],
        cwd=sandbox_dir,
        env=env_main,
    )
    comp = probe_rec.run(
        agent="probe",
        op="probe_full_compile",
        cmd=[dirt_bin, str(export_src), str(compile_bin)],
        cwd=sandbox_dir,
        env=env_main,
        timeout_s=300.0,
    )

    # 3. Cold uncached full check-only (using a separate temp DB copy with empty check_snap/verdicts)
    cold_db = sandbox_dir / "probe_cold.db"
    atomic_snapshot_db(db_path, cold_db, strip_remotes=True)
    conn = sqlite3.connect(str(cold_db), timeout=30.0)
    try:
        for tbl in ("check_snap", "verdicts", "action_cache"):
            has = conn.execute(
                "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", (tbl,)
            ).fetchone()
            if has:
                conn.execute(f"DELETE FROM {tbl}")
        conn.commit()
    finally:
        conn.close()

    env_cold = make_agent_env(base_env, cold_db, "main", "probe")
    chk = probe_rec.run(
        agent="probe",
        op="probe_uncached_check",
        cmd=[dirt_bin, "check-only", str(cold_db), "main"],
        cwd=sandbox_dir,
        env=env_cold,
        timeout_s=300.0,
    )

    # Clean up probe artifacts immediately
    for p in (export_src, compile_bin, cold_db, Path(str(cold_db) + "-wal"), Path(str(cold_db) + "-shm")):
        if p.exists():
            try:
                p.unlink()
            except OSError:
                pass

    probe_errors = sum(1 for r in (st, exp, comp, chk) if not r["ok"])
    return {
        "errors": probe_errors,
        "status_ms": st["wall_ms"],
        "status_rss_mb": st["max_rss_mb"],
        "full_compile_s": round(comp["wall_ms"] / 1000.0, 3),
        "full_compile_cpu_s": round(comp["cpu_ms"] / 1000.0, 3),
        "full_compile_rss_mb": comp["max_rss_mb"],
        "full_compile_ok": comp["ok"],
        "uncached_check_s": round(chk["wall_ms"] / 1000.0, 3),
        "uncached_check_cpu_s": round(chk["cpu_ms"] / 1000.0, 3),
        "uncached_check_rss_mb": chk["max_rss_mb"],
        "uncached_check_ok": chk["ok"],
        "error_snippets": [
            {"op": r["op"], "exit_code": r["exit_code"], "err": r["err_snippet"]}
            for r in (st, exp, comp, chk)
            if not r["ok"]
        ],
    }


def summarize_commands(records: list[dict[str, Any]]) -> dict[str, dict[str, Any]]:
    by_op: dict[str, list[dict[str, Any]]] = {}
    for rec in records:
        by_op.setdefault(rec["op"], []).append(rec)

    summary: dict[str, dict[str, Any]] = {}
    for op, recs in sorted(by_op.items()):
        walls = sorted(r["wall_ms"] for r in recs)
        rss = sorted(r["max_rss_mb"] for r in recs)
        cpus = [r["cpu_ms"] for r in recs]
        summary[op] = {
            "count": len(recs),
            "errors": sum(1 for r in recs if not r["ok"]),
            "busy_errors": sum(1 for r in recs if r["is_busy"]),
            "oom_errors": sum(1 for r in recs if r["is_oom"]),
            "min_ms": round(walls[0], 2),
            "p50_ms": round(percentile(walls, 50.0), 2),
            "p95_ms": round(percentile(walls, 95.0), 2),
            "max_ms": round(walls[-1], 2),
            "total_cpu_ms": round(sum(cpus), 2),
            "mean_rss_mb": round(sum(rss) / len(rss), 2),
            "max_rss_mb": round(rss[-1], 2),
        }
    return summary


def run_single_iteration(
    *,
    dirt_bin: str,
    src_db: Path,
    writers: int,
    readers: int,
    rounds: int,
    do_merge: bool,
    do_probes: bool,
    do_prune: bool,
    sample_ms: int,
    seed: int,
    keep_sandbox: bool,
) -> dict[str, Any]:
    sandbox_parent = Path(tempfile.mkdtemp(prefix="dirt_swarm_bench_"))
    db_path = sandbox_parent / "dirt.db"
    wal_path = Path(str(db_path) + "-wal")
    base_env = os.environ.copy()

    # Fixed-width 10-digit nonce so every iteration has identical byte size & AST
    # while never hitting stale /tmp/dirt_sh2_<hash> artifacts from earlier runs.
    run_nonce = 1_000_000_000 + (int(time.time_ns()) % 8_999_999_999)

    try:
        t_snap0 = time.perf_counter()
        atomic_snapshot_db(src_db, db_path, strip_remotes=True)
        snapshot_ms = round((time.perf_counter() - t_snap0) * 1000.0, 1)

        db_before = inspect_db_stats(db_path)
        query_defs = pick_existing_defs(db_path, dirt_bin, sandbox_parent, base_env)

        # Optional reference probes BEFORE swarm (pure single-process baseline on exact snapshot)
        probes: dict[str, Any] = {}
        if do_probes:
            probe_sampler = ProcessTreeSampler(wal_path, interval_ms=sample_ms)
            probe_sampler.start()
            try:
                probes = run_reference_probes(
                    dirt_bin=dirt_bin,
                    sandbox_dir=sandbox_parent,
                    db_path=db_path,
                    base_env=base_env,
                    sampler=probe_sampler,
                )
            finally:
                probe_sampler.stop()

        # Run concurrent swarm
        sampler = ProcessTreeSampler(wal_path, interval_ms=sample_ms)
        recorder = CommandRecorder(sampler)
        writer_results: list[dict[str, Any]] = []
        reader_results: list[dict[str, Any]] = []
        makespan_s = 0.0

        if writers > 0 or readers > 0:
            stop_readers = threading.Event()
            sampler.start()
            t_swarm0 = time.perf_counter()
            try:
                with ThreadPoolExecutor(max_workers=max(1, writers + readers)) as pool:
                    reader_futs = [
                        pool.submit(
                            run_reader_agent,
                            reader_idx=i,
                            stop_event=stop_readers,
                            dirt_bin=dirt_bin,
                            sandbox_dir=sandbox_parent,
                            db_path=db_path,
                            base_env=base_env,
                            recorder=recorder,
                            query_defs=query_defs,
                            seed=seed,
                        )
                        for i in range(readers)
                    ]
                    writer_futs = [
                        pool.submit(
                            run_writer_agent,
                            writer_idx=i,
                            rounds=rounds,
                            do_merge=do_merge,
                            dirt_bin=dirt_bin,
                            sandbox_dir=sandbox_parent,
                            db_path=db_path,
                            base_env=base_env,
                            recorder=recorder,
                            query_defs=query_defs,
                            seed=seed,
                            run_nonce=run_nonce,
                        )
                        for i in range(writers)
                    ]

                    if writers > 0:
                        for fut in as_completed(writer_futs):
                            writer_results.append(fut.result())
                        stop_readers.set()
                    else:
                        # Reader-only burst for 10 seconds
                        time.sleep(10.0)
                        stop_readers.set()

                    for fut in as_completed(reader_futs):
                        reader_results.append(fut.result())
            finally:
                makespan_s = time.perf_counter() - t_swarm0
                sampler.stop()

        # Post-swarm DB hygiene check: dirt branch prune
        prune_rec = None
        if do_prune:
            env_main = make_agent_env(base_env, db_path, "main", "hygiene")
            prune_rec = recorder.run(
                agent="hygiene",
                op="branch_prune",
                cmd=[dirt_bin, "branch", "prune"],
                cwd=sandbox_parent,
                env=env_main,
            )

        db_after = inspect_db_stats(db_path)

        # Aggregate scorecard
        all_recs = recorder.records
        by_cmd = summarize_commands(all_recs)

        error_count = sum(1 for r in all_recs if not r["ok"])
        busy_error_count = sum(1 for r in all_recs if r["is_busy"])
        oom_error_count = sum(1 for r in all_recs if r["is_oom"])
        merges_attempted = sum(w["merges_attempted"] for w in writer_results)
        merges_succeeded = sum(w["merges_succeeded"] for w in writer_results)

        total_cpu_s = sum(r["cpu_ms"] for r in all_recs) / 1000.0
        total_cmd_wall_s = sum(r["wall_ms"] for r in all_recs) / 1000.0
        peak_single_rss_mb = max((r["max_rss_mb"] for r in all_recs), default=0.0)
        if probes:
            peak_single_rss_mb = max(
                peak_single_rss_mb,
                probes.get("full_compile_rss_mb", 0.0),
                probes.get("uncached_check_rss_mb", 0.0),
            )

        # True aggregate peak RSS is at least the max single-process RSS observed during swarm
        swarm_single_max = max((r["max_rss_mb"] for r in all_recs), default=0.0)
        peak_agg_rss_mb = max(sampler.peak_agg_rss_mb, swarm_single_max)
        mean_agg_rss_mb = sampler.mean_agg_rss_mb()

        writer_cycles = sorted(t for w in writer_results for t in w["round_times_s"])
        reader_recs = [r for r in all_recs if r["op"].startswith("reader_")]
        reader_walls = sorted(r["wall_ms"] for r in reader_recs)
        total_reader_queries = sum(r["queries"] for r in reader_results)
        reader_qps = (total_reader_queries / makespan_s) if makespan_s > 0 and readers > 0 else 0.0

        merges_per_min = (merges_succeeded / (makespan_s / 60.0)) if makespan_s > 0 and merges_succeeded > 0 else 0.0
        total_agents = writers + readers
        concurrency_eff = (
            (total_cmd_wall_s / (total_agents * makespan_s))
            if (total_agents > 0 and makespan_s > 0)
            else 0.0
        )

        # Primary hill-climbing cost metric (GB-seconds of concurrent RAM-time, lower is better)
        # In probes-only mode (no swarm), derive from compile + uncached check GB-seconds.
        if writers > 0 or readers > 0:
            hillclimb_cost = makespan_s * (peak_agg_rss_mb / 1024.0)
        elif probes:
            hillclimb_cost = (
                probes.get("full_compile_s", 0.0) * (probes.get("full_compile_rss_mb", 0.0) / 1024.0)
                + probes.get("uncached_check_s", 0.0) * (probes.get("uncached_check_rss_mb", 0.0) / 1024.0)
            )
        else:
            hillclimb_cost = 0.0

        probe_errors = probes.get("errors", 0) if probes else 0
        guardrails = {
            "passed": (
                error_count == 0
                and probe_errors == 0
                and merges_succeeded == merges_attempted
                and oom_error_count == 0
                and peak_single_rss_mb < 3500.0
            ),
            "error_count": error_count,
            "probe_errors": probe_errors,
            "busy_error_count": busy_error_count,
            "oom_error_count": oom_error_count,
            "merges_ok": merges_succeeded == merges_attempted,
            "rss_under_3500mb": peak_single_rss_mb < 3500.0,
        }

        scorecard = {
            "hillclimb_cost_gb_s": round(hillclimb_cost, 3),
            "makespan_s": round(makespan_s, 3),
            "peak_aggregate_rss_mb": round(peak_agg_rss_mb, 1),
            "mean_aggregate_rss_mb": round(mean_agg_rss_mb, 1),
            "peak_single_proc_rss_mb": round(peak_single_rss_mb, 1),
            "peak_active_procs": sampler.peak_active_procs,
            "total_cpu_s": round(total_cpu_s, 2),
            "concurrency_efficiency": round(concurrency_eff, 3),
            "writer_cycle_p50_s": round(percentile(writer_cycles, 50.0), 3),
            "writer_cycle_p95_s": round(percentile(writer_cycles, 95.0), 3),
            "merges_attempted": merges_attempted,
            "merges_succeeded": merges_succeeded,
            "merges_per_min": round(merges_per_min, 2),
            "reader_queries": total_reader_queries,
            "reader_qps": round(reader_qps, 2),
            "reader_p50_ms": round(percentile(reader_walls, 50.0), 2),
            "reader_p95_ms": round(percentile(reader_walls, 95.0), 2),
            "peak_wal_mb": round(sampler.peak_wal_mb, 2),
            "db_before_mb": round(db_before["db_bytes"] / (1024.0 * 1024.0), 2),
            "db_after_mb": round(db_after["db_bytes"] / (1024.0 * 1024.0), 2),
            "db_growth_mb": round((db_after["db_bytes"] - db_before["db_bytes"]) / (1024.0 * 1024.0), 2),
            "leaked_rows_after_prune": db_after["leaked_rows"],
            "leaked_rows_delta": db_after["leaked_rows"] - db_before["leaked_rows"],
            "branch_prune_ms": prune_rec["wall_ms"] if prune_rec else 0.0,
            "snapshot_ms": snapshot_ms,
        }

        failed_cmds = [
            {
                "agent": r["agent"],
                "op": r["op"],
                "exit_code": r["exit_code"],
                "is_busy": r["is_busy"],
                "is_oom": r["is_oom"],
                "err": r["err_snippet"],
            }
            for r in all_recs
            if not r["ok"]
        ]

        return {
            "guardrails": guardrails,
            "scorecard": scorecard,
            "probes": probes,
            "by_command": by_cmd,
            "db_before": db_before,
            "db_after": db_after,
            "writers": writer_results,
            "readers": reader_results,
            "failed_commands": failed_cmds[:20],
            "timeline": sampler.compact_timeline(),
            "sandbox_dir": str(sandbox_parent) if keep_sandbox else "",
        }
    finally:
        if not keep_sandbox:
            shutil.rmtree(sandbox_parent, ignore_errors=True)


def aggregate_repeats(iters: list[dict[str, Any]]) -> dict[str, Any]:
    if len(iters) == 1:
        return iters[0]

    # Pick median iteration by hillclimb_cost for timeline/writers/readers,
    # and aggregate scalar scorecard/probe/by_command values by median.
    ordered = sorted(iters, key=lambda x: x["scorecard"]["hillclimb_cost_gb_s"])
    rep = ordered[len(ordered) // 2]

    sc_keys = list(rep["scorecard"].keys())
    agg_sc: dict[str, Any] = {}
    for k in sc_keys:
        vals = [it["scorecard"][k] for it in iters]
        if isinstance(vals[0], (int, float)):
            m = median([float(v) for v in vals])
            agg_sc[k] = int(round(m)) if isinstance(vals[0], int) else round(m, 3)
        else:
            agg_sc[k] = rep["scorecard"][k]

    agg_probes: dict[str, Any] = {}
    if rep["probes"]:
        for k, v in rep["probes"].items():
            if isinstance(v, (int, float)) and not isinstance(v, bool):
                vals = [float(it["probes"][k]) for it in iters if k in it["probes"]]
                m = median(vals)
                agg_probes[k] = int(round(m)) if isinstance(v, int) else round(m, 3)
            elif isinstance(v, bool):
                agg_probes[k] = all(bool(it["probes"].get(k, False)) for it in iters)
            else:
                agg_probes[k] = v

    agg_cmd: dict[str, dict[str, Any]] = {}
    all_ops = sorted({op for it in iters for op in it["by_command"].keys()})
    for op in all_ops:
        entries = [it["by_command"][op] for it in iters if op in it["by_command"]]
        agg_cmd[op] = {
            "count": int(round(median([e["count"] for e in entries]))),
            "errors": sum(e["errors"] for e in entries),
            "busy_errors": sum(e["busy_errors"] for e in entries),
            "oom_errors": sum(e["oom_errors"] for e in entries),
            "min_ms": round(median([e["min_ms"] for e in entries]), 2),
            "p50_ms": round(median([e["p50_ms"] for e in entries]), 2),
            "p95_ms": round(median([e["p95_ms"] for e in entries]), 2),
            "max_ms": round(median([e["max_ms"] for e in entries]), 2),
            "total_cpu_ms": round(median([e["total_cpu_ms"] for e in entries]), 2),
            "mean_rss_mb": round(median([e["mean_rss_mb"] for e in entries]), 2),
            "max_rss_mb": round(median([e["max_rss_mb"] for e in entries]), 2),
        }

    agg_guard = {
        "passed": all(it["guardrails"]["passed"] for it in iters),
        "error_count": sum(it["guardrails"]["error_count"] for it in iters),
        "probe_errors": sum(it["guardrails"]["probe_errors"] for it in iters),
        "busy_error_count": sum(it["guardrails"]["busy_error_count"] for it in iters),
        "oom_error_count": sum(it["guardrails"]["oom_error_count"] for it in iters),
        "merges_ok": all(it["guardrails"]["merges_ok"] for it in iters),
        "rss_under_3500mb": all(it["guardrails"]["rss_under_3500mb"] for it in iters),
    }

    return {
        "guardrails": agg_guard,
        "scorecard": agg_sc,
        "probes": agg_probes,
        "by_command": agg_cmd,
        "db_before": rep["db_before"],
        "db_after": rep["db_after"],
        "writers": rep["writers"],
        "readers": rep["readers"],
        "failed_commands": [f for it in iters for f in it["failed_commands"]][:20],
        "timeline": rep["timeline"],
        "sandbox_dir": rep["sandbox_dir"],
        "repeat_costs": [it["scorecard"]["hillclimb_cost_gb_s"] for it in iters],
    }


def print_report(payload: dict[str, Any]) -> None:
    meta = payload["meta"]
    sc = payload["scorecard"]
    gr = payload["guardrails"]
    probes = payload.get("probes") or {}
    by_cmd = payload.get("by_command") or {}

    status_tag = "PASS" if gr["passed"] else "FAIL (GUARDRAIL VIOLATION)"
    print("\n=== Dirt Multi-Agent Swarm Benchmark ===")
    print(
        f"Profile: {meta['profile']}  |  Writers: {meta['writers']} x {meta['rounds']}r"
        f"  |  Readers: {meta['readers']}  |  Merge: {meta['do_merge']}"
        f"  |  Repeats: {meta['repeats']}"
    )
    print(
        f"Binary:  {meta['dirt_bin']} (sha256:{meta['dirt_bin_sha256']})"
        f"  |  DB defs: {payload['db_before']['main_defs']} ({payload['db_before']['main_src_bytes']/1024:.1f} KB)"
    )
    print(f"Status:  {status_tag}")

    print("\n--- Hill-Climbing Scorecard ---")
    print(f"  Hill-climb cost (RAM x Time):  {sc['hillclimb_cost_gb_s']:>8.3f} GB-s   (lower is better)")
    if meta["writers"] > 0 or meta["readers"] > 0:
        print(f"  Swarm makespan:                {sc['makespan_s']:>8.2f} s")
        print(
            f"  Peak aggregate RSS (swarm):    {sc['peak_aggregate_rss_mb']:>8.1f} MB"
            f"  (mean: {sc['mean_aggregate_rss_mb']:.1f} MB, peak procs: {sc['peak_active_procs']})"
        )
        print(f"  Peak single-proc RSS:          {sc['peak_single_proc_rss_mb']:>8.1f} MB  (cap: 4096 MB)")
        print(
            f"  Total CPU time:                {sc['total_cpu_s']:>8.2f} s"
            f"  (concurrency eff: {sc['concurrency_efficiency']:.2f}x)"
        )
        if meta["writers"] > 0:
            print(
                f"  Writer cycle p50 / p95:        {sc['writer_cycle_p50_s']:>8.2f} s / {sc['writer_cycle_p95_s']:.2f} s"
            )
        if meta["do_merge"] and meta["writers"] > 0:
            print(
                f"  Concurrent merges:             {sc['merges_succeeded']}/{sc['merges_attempted']}"
                f"  ({sc['merges_per_min']:.2f} merges/min)"
            )
        if meta["readers"] > 0:
            print(
                f"  Reader throughput / p95:       {sc['reader_qps']:>8.2f} qps"
                f"  (p50: {sc['reader_p50_ms']:.1f} ms, p95: {sc['reader_p95_ms']:.1f} ms, total: {sc['reader_queries']})"
            )
        print(
            f"  SQLite WAL peak / DB delta:    {sc['peak_wal_mb']:>8.2f} MB WAL"
            f"  |  DB {sc['db_before_mb']:.1f} -> {sc['db_after_mb']:.1f} MB"
            f"  |  orphan delta: {sc['leaked_rows_delta']:+d}"
        )
        if meta["do_prune"]:
            print(f"  Post-swarm branch prune:       {sc['branch_prune_ms']:>8.1f} ms")

    if probes:
        print("\n--- Full-Repo Reference Probes ---")
        print(
            f"  Full self-compile:             {probes['full_compile_s']:>8.2f} s"
            f"  |  CPU: {probes['full_compile_cpu_s']:.2f} s"
            f"  |  Peak RSS: {probes['full_compile_rss_mb']:.1f} MB"
            f"  |  ok={probes['full_compile_ok']}"
        )
        print(
            f"  Uncached full check-only:      {probes['uncached_check_s']:>8.2f} s"
            f"  |  CPU: {probes['uncached_check_cpu_s']:.2f} s"
            f"  |  Peak RSS: {probes['uncached_check_rss_mb']:.1f} MB"
            f"  |  ok={probes['uncached_check_ok']}"
        )
        print(
            f"  dirt status:                   {probes['status_ms']:>8.1f} ms"
            f"  |  Peak RSS: {probes['status_rss_mb']:.1f} MB"
        )

    if by_cmd:
        print("\n--- Per-Command Breakdown ---")
        hdr = f"{'Command':<18} {'Cnt':>4} {'Err':>4} {'p50 ms':>9} {'p95 ms':>9} {'Max ms':>9} {'CPU ms':>9} {'Max RSS':>9}"
        print(hdr)
        print("-" * len(hdr))
        for op, st in by_cmd.items():
            print(
                f"{op:<18} {st['count']:>4} {st['errors']:>4}"
                f" {st['p50_ms']:>9.1f} {st['p95_ms']:>9.1f} {st['max_ms']:>9.1f}"
                f" {st['total_cpu_ms']:>9.1f} {st['max_rss_mb']:>7.1f}MB"
            )

    if payload.get("failed_commands"):
        print("\n--- Failed Commands (first 10) ---")
        for fc in payload["failed_commands"][:10]:
            print(
                f"  [{fc['agent']}] {fc['op']} exit={fc['exit_code']}"
                f" busy={fc['is_busy']} oom={fc['is_oom']}: {fc['err']}"
            )
    if payload.get("sandbox_dir"):
        print(f"\nKept sandbox directory: {payload['sandbox_dir']}")


def compare_reports(
    base: dict[str, Any],
    cand: dict[str, Any],
    *,
    max_regress_pct: float = 5.0,
    min_improve_pct: float = 2.0,
) -> int:
    print("\n=== Hill-Climb Comparison (Baseline vs Candidate) ===")
    bm, cm = base["meta"], cand["meta"]
    print(f"Baseline:  {bm.get('dirt_bin')} (sha:{bm.get('dirt_bin_sha256')}, defs:{base['db_before']['main_defs']})")
    print(f"Candidate: {cm.get('dirt_bin')} (sha:{cm.get('dirt_bin_sha256')}, defs:{cand['db_before']['main_defs']})")

    mismatch = []
    for k in ("profile", "writers", "readers", "rounds", "do_merge", "do_probes"):
        if bm.get(k) != cm.get(k):
            mismatch.append(f"{k}: {bm.get(k)} vs {cm.get(k)}")
    if mismatch:
        print(f"WARNING: Benchmark configuration mismatch: {', '.join(mismatch)}")

    # Pillars: (label, path, lower_is_better, gate_regression)
    pillars: list[tuple[str, tuple[str, str], bool, bool]] = [
        ("Hill-climb cost (GB-s)", ("scorecard", "hillclimb_cost_gb_s"), True, True),
        ("Swarm makespan (s)", ("scorecard", "makespan_s"), True, True),
        ("Peak aggregate RSS (MB)", ("scorecard", "peak_aggregate_rss_mb"), True, True),
        ("Peak single-proc RSS (MB)", ("scorecard", "peak_single_proc_rss_mb"), True, True),
        ("Total CPU time (s)", ("scorecard", "total_cpu_s"), True, True),
        ("Writer cycle p50 (s)", ("scorecard", "writer_cycle_p50_s"), True, False),
        ("Reader p95 latency (ms)", ("scorecard", "reader_p95_ms"), True, True),
        ("Peak SQLite WAL (MB)", ("scorecard", "peak_wal_mb"), True, False),
        ("Full self-compile (s)", ("probes", "full_compile_s"), True, True),
        ("Full self-compile RSS (MB)", ("probes", "full_compile_rss_mb"), True, True),
        ("Uncached check-only (s)", ("probes", "uncached_check_s"), True, True),
        ("Uncached check RSS (MB)", ("probes", "uncached_check_rss_mb"), True, True),
    ]

    hdr = f"\n{'Metric':<28} {'Baseline':>11} {'Candidate':>11} {'Delta':>10} {'Factor':>9}  {'Status'}"
    print(hdr)
    print("-" * (len(hdr) + 12))

    regressions: list[str] = []
    improvements: list[str] = []

    for label, (sec, key), lower_better, gated in pillars:
        bv = (base.get(sec) or {}).get(key)
        cv = (cand.get(sec) or {}).get(key)
        if bv is None or cv is None or (bv == 0 and cv == 0):
            continue
        bv_f, cv_f = float(bv), float(cv)
        pct = ((cv_f - bv_f) / bv_f * 100.0) if bv_f > 0 else 0.0
        improved_pct = -pct if lower_better else pct
        factor = (bv_f / cv_f) if (lower_better and cv_f > 0) else ((cv_f / bv_f) if bv_f > 0 else 1.0)

        tag = "flat"
        if improved_pct >= min_improve_pct:
            tag = "BETTER"
            improvements.append(f"{label} ({improved_pct:+.1f}%)")
        elif improved_pct <= -max_regress_pct:
            tag = "REGRESSED" if gated else "slower"
            if gated:
                regressions.append(f"{label} ({pct:+.1f}%)")

        print(f"{label:<28} {bv_f:>11.2f} {cv_f:>11.2f} {pct:>+9.1f}% {factor:>8.2f}x  {tag}")

    # Per-command p50 & max_rss diff
    b_cmds = base.get("by_command") or {}
    c_cmds = cand.get("by_command") or {}
    common_ops = sorted(set(b_cmds.keys()) & set(c_cmds.keys()))
    if common_ops:
        print(f"\n{'Command':<18} {'Base p50':>9} {'Cand p50':>9} {'p50 Δ':>8} {'Base RSS':>9} {'Cand RSS':>9} {'RSS Δ':>8}")
        print("-" * 76)
        for op in common_ops:
            bp, cp = b_cmds[op]["p50_ms"], c_cmds[op]["p50_ms"]
            br, cr = b_cmds[op]["max_rss_mb"], c_cmds[op]["max_rss_mb"]
            dp = ((cp - bp) / bp * 100.0) if bp > 0 else 0.0
            dr = ((cr - br) / br * 100.0) if br > 0 else 0.0
            print(f"{op:<18} {bp:>8.1f}m {cp:>8.1f}m {dp:>+7.1f}% {br:>7.1f}MB {cr:>7.1f}MB {dr:>+7.1f}%")

    base_gr = base["guardrails"]
    cand_gr = cand["guardrails"]
    base_cost = float(base["scorecard"]["hillclimb_cost_gb_s"])
    cand_cost = float(cand["scorecard"]["hillclimb_cost_gb_s"])
    cost_improve = ((base_cost - cand_cost) / base_cost * 100.0) if base_cost > 0 else 0.0

    print("\n--- Verdict ---")
    if not cand_gr["passed"]:
        print(f"VERDICT: REJECT (candidate failed guardrails: {cand_gr})")
        return 2
    if not base_gr["passed"]:
        print(
            f"VERDICT: PROMOTE (candidate passed all guardrails, resolving baseline failure: {base_gr})"
        )
        return 0
    if regressions:
        print(f"VERDICT: REJECT (gated regressions > {max_regress_pct:.1f}%: {', '.join(regressions)})")
        return 2
    if cost_improve >= min_improve_pct:
        print(
            f"VERDICT: PROMOTE (hill-climb cost improved by {cost_improve:.1f}%, "
            f"{base_cost:.3f} -> {cand_cost:.3f} GB-s, zero gated regressions)"
        )
        return 0
    if improvements:
        print(
            f"VERDICT: INCONCLUSIVE / TIE (overall cost {cost_improve:+.1f}% within {min_improve_pct:.1f}% noise band; "
            f"notable wins: {', '.join(improvements[:4])})"
        )
        return 1
    print(f"VERDICT: TIE / KEEP BASELINE (cost delta {cost_improve:+.1f}%)")
    return 1


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Emulate concurrent coding agents working with Dirt for profiling & hill-climbing."
    )
    parser.add_argument(
        "--profile",
        choices=sorted(PROFILES.keys()),
        default="quick",
        help="Workload preset (default: quick)",
    )
    parser.add_argument("--writers", type=int, default=None, help="Override number of concurrent writer agents")
    parser.add_argument("--readers", type=int, default=None, help="Override number of continuous reader agents")
    parser.add_argument("--rounds", type=int, default=None, help="Override dev-cycle rounds per writer agent")
    parser.add_argument("--no-merge", action="store_true", help="Skip dirt merge (check/test/patch loop only)")
    parser.add_argument("--no-probes", action="store_true", help="Skip single-process full-repo reference probes")
    parser.add_argument("--no-prune", action="store_true", help="Skip post-swarm dirt branch prune")
    parser.add_argument("--db", type=str, default=None, help="Source dirt.db or frozen fixture DB path")
    parser.add_argument(
        "--snapshot-save",
        type=str,
        default=None,
        help="Save a frozen, isolated fixture DB snapshot from live dirt.db to this path and exit",
    )
    parser.add_argument("--dirt-bin", type=str, default=None, help="Path to dirt binary to benchmark")
    parser.add_argument("--repeats", type=int, default=1, help="Number of benchmark repeats (takes median; default: 1)")
    parser.add_argument("--sample-ms", type=int, default=50, help="/proc RSS & WAL sampling interval in ms (default: 50)")
    parser.add_argument("--seed", type=int, default=42, help="Deterministic RNG seed (default: 42)")
    parser.add_argument("--json", nargs="?", const="-", default=None, help="Write JSON report to path or '-' for stdout")
    parser.add_argument(
        "--compare",
        nargs="+",
        metavar="JSON",
        default=None,
        help="Compare 2 JSON reports (--compare base.json cand.json) OR run now and compare against 1 baseline (--compare base.json)",
    )
    parser.add_argument(
        "--max-regress-pct",
        type=float,
        default=5.0,
        help="Max tolerated regression %% on gated pillars in --compare (default: 5.0)",
    )
    parser.add_argument(
        "--keep-sandbox",
        action="store_true",
        help="Keep temporary sandbox directory on disk for inspection",
    )
    args = parser.parse_args()

    # Pure offline comparison mode: --compare base.json cand.json
    if args.compare and len(args.compare) == 2:
        base = json.loads(Path(args.compare[0]).read_text(encoding="utf-8"))
        cand = json.loads(Path(args.compare[1]).read_text(encoding="utf-8"))
        return compare_reports(base, cand, max_regress_pct=args.max_regress_pct)
    if args.compare and len(args.compare) > 2:
        print("error: --compare accepts 1 (baseline vs live run) or 2 (baseline vs candidate) JSON files", file=sys.stderr)
        return 1

    src_db = find_source_db(args.db)

    if args.snapshot_save:
        dst = Path(args.snapshot_save).resolve()
        t0 = time.perf_counter()
        atomic_snapshot_db(src_db, dst, strip_remotes=True, checkpoint=True)
        elapsed = time.perf_counter() - t0
        st = inspect_db_stats(dst)
        print(
            f"Saved frozen fixture DB to {dst} in {elapsed:.2f}s "
            f"({st['db_bytes']/(1024*1024):.1f} MB, {st['main_defs']} main defs, remotes stripped)"
        )
        return 0

    dirt_bin = find_dirt_bin(args.dirt_bin)
    preset = PROFILES[args.profile]
    writers = preset["writers"] if args.writers is None else args.writers
    readers = preset["readers"] if args.readers is None else args.readers
    rounds = preset["rounds"] if args.rounds is None else args.rounds
    do_merge = False if args.no_merge else preset["do_merge"]
    do_probes = False if args.no_probes else preset["do_probes"]
    do_prune = False if args.no_prune else preset["do_prune"]

    iterations: list[dict[str, Any]] = []
    for rep_idx in range(max(1, args.repeats)):
        if args.repeats > 1:
            print(f"[repeat {rep_idx + 1}/{args.repeats}] running profile={args.profile} ...", file=sys.stderr)
        it = run_single_iteration(
            dirt_bin=dirt_bin,
            src_db=src_db,
            writers=writers,
            readers=readers,
            rounds=rounds,
            do_merge=do_merge,
            do_probes=do_probes,
            do_prune=do_prune,
            sample_ms=args.sample_ms,
            seed=args.seed + rep_idx,
            keep_sandbox=args.keep_sandbox,
        )
        iterations.append(it)

    agg = aggregate_repeats(iterations)
    payload: dict[str, Any] = {
        "schema": 1,
        "kind": "dirt_agent_swarm_benchmark",
        "meta": {
            "timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "git_sha": git_head_sha(),
            "platform": platform.platform(),
            "machine": platform.machine(),
            "cpu_count": os.cpu_count() or 1,
            "python": platform.python_version(),
            "dirt_bin": dirt_bin,
            "dirt_bin_sha256": sha256_file(dirt_bin),
            "source_db": str(src_db),
            "profile": args.profile,
            "writers": writers,
            "readers": readers,
            "rounds": rounds,
            "do_merge": do_merge,
            "do_probes": do_probes,
            "do_prune": do_prune,
            "repeats": max(1, args.repeats),
            "sample_ms": args.sample_ms,
            "seed": args.seed,
        },
        **agg,
    }

    if args.json == "-":
        print(json.dumps(payload, indent=2))
    else:
        print_report(payload)
        if args.json:
            out_p = Path(args.json)
            out_p.parent.mkdir(parents=True, exist_ok=True)
            out_p.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
            print(f"\nWrote JSON report to {out_p}")

    if args.compare and len(args.compare) == 1:
        base = json.loads(Path(args.compare[0]).read_text(encoding="utf-8"))
        return compare_reports(base, payload, max_regress_pct=args.max_regress_pct)

    return 0 if payload["guardrails"]["passed"] else 2


if __name__ == "__main__":
    signal.signal(signal.SIGINT, signal.default_int_handler)
    raise SystemExit(main())
