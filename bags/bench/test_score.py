"""Exercise the installed native judge using a measured receipt and synthetic deltas."""

import copy
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile


def main(bundle: Path, receipt: Path) -> None:
    base = json.loads(receipt.read_text())
    width = len(base["rows"]) // base["repeats"]
    base["rows"] = [dict(row) for row in base["rows"][:width] * 3]
    base["repeats"] = 3
    for row in base["rows"]:
        row["wall_ms"] = 100
        row["rss_kb"] = 10000
    with tempfile.TemporaryDirectory(prefix="apparent-dev-bench-score-") as work:
        left, right = Path(work) / "a.json", Path(work) / "b.json"
        left.write_text(json.dumps(base, separators=(",", ":")))

        def judge(candidate, code, label, expected=None):
            right.write_text(json.dumps(candidate, separators=(",", ":")))
            run = subprocess.run(
                [str(bundle / "run"), "--compare", str(left), str(right)],
                capture_output=True, text=True, timeout=30
            )
            assert run.returncode == code and label in run.stdout, (run.stdout, run.stderr)
            if expected is not None:
                score = float(run.stdout.split("DirtScore ")[1].split()[0])
                assert math.isclose(score, expected, abs_tol=0.01), (score, expected)

        judge(base, 1, "TIE", 1000)
        fast = copy.deepcopy(base)
        fast["compiler"] = "a" * 64
        for row in fast["rows"]:
            row["wall_ms"] = 75
        # The fast profile renormalizes the 84% non-swarm weights.
        exponent = 38 / 84 if base["profile"] == "fast" else 0.42
        judge(fast, 0, "PROMOTE", 1000 * (100 / 75) ** exponent)
        # Every median improves, but only one complete pair wins.
        noisy = copy.deepcopy(fast)
        for i, row in enumerate(noisy["rows"]):
            slow_pair = 1 if row["pillar"] in {"compiler", "tooling"} else 2
            if i // width == slow_pair:
                row["wall_ms"] = 2400
        judge(noisy, 1, "TIE", 1000 * (100 / 75) ** exponent)
        # Two wins and one clear loss indicate unstable measurements.
        mixed = copy.deepcopy(fast)
        for row in mixed["rows"][:width]:
            row["wall_ms"] = 150
        judge(mixed, 1, "TIE", 1000 * (100 / 75) ** exponent)
        at_limit = copy.deepcopy(fast)
        for row in at_limit["rows"]:
            if row["pillar"] == "verifier":
                row["rss_kb"] = 10500
        judge(at_limit, 0, "PROMOTE")
        for row in at_limit["rows"]:
            if row["pillar"] == "verifier":
                row["rss_kb"] = 10501
        judge(at_limit, 2, "REJECT")
        for field, pillar in [("rss_kb", "verifier"), ("bytes", "compiler")]:
            regression = copy.deepcopy(fast)
            for row in regression["rows"]:
                if row["pillar"] == pillar and row[field]:
                    row[field] *= 2
                    break
            # A single bad sample cannot dominate the median.
            judge(regression, 0, "PROMOTE")
            idx = regression["rows"].index(row)
            regression["rows"][width + idx][field] = row[field]
            judge(regression, 2, "REJECT")
        judge(dict(fast, fixture="b" * 64), 2, "REJECT")
        judge(dict(fast, rows=fast["rows"][:-1]), 2, "REJECT")
        judge(dict(fast, rows=fast["rows"][::-1]), 2, "REJECT")
        print("Native score, medians, regression limits and receipt validation passed.")


if __name__ == "__main__":
    main(*(Path(arg).resolve() for arg in sys.argv[1:]))
