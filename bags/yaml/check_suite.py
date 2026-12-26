"""Compare a compiled @dirt/yaml consumer with the pinned YAML Test Suite."""

import argparse
import hashlib
import json
import os
import re
import subprocess
import tempfile
from decimal import Decimal
from pathlib import Path

from prove import prove

REV = "6ad3d2c62885d82fc349026c136ef560838fdf3d"
DIGEST = "ff9e7ddbb89695581236272867285148686ecde05dce229295459aa1cbd01352"
DRIVER = """
fn main() -> u64 {
    provide { RealIo } { provide { RealFs } {
        match Fs.read_file(Io.read_line()) {
            Ok(src) => {
                let parsed = Yaml.parse_stream(src);
                let strict = Yaml.load_all(src);
                let _ = Io.println(parsed.to_json());
                let _ = Io.println(strict.err.json_escape());
                0
            },
            Err(e) => 1,
        }
    } }
}
"""


def unescape(text):
    return re.sub(
        r"\\([nrtb\\])",
        lambda m: {"n": "\n", "r": "\r", "t": "\t", "b": "\b", "\\": "\\"}[m[1]],
        text,
    )


def verify_events(docs, events):
    """Match event order and decoded scalar values, resolving aliases by node ID."""
    lines = iter(events.split("\n"))
    assert next(lines) == "+STR"

    def visit(i):
        line = next(lines)
        assert 0 <= i < len(doc["kinds"])
        if line.startswith("=ALI "):
            assert refs[line[6:]] == i, (line, i, refs)
            return
        op, _, props = line.partition(" ")
        if props.startswith(("[]", "{}")):
            props = props[2:].lstrip()
        if props.startswith("&"):
            name, _, props = props[1:].partition(" ")
            refs[name] = i
        tag = ""
        if props.startswith("<"):
            tag, _, props = props[1:].partition(">")
            props = props.lstrip()
        assert doc["tags"][i] == tag, (line, doc["tags"][i])
        if doc["kinds"][i] == 7:
            i = doc["children"][doc["child_starts"][i]]
        kind = doc["kinds"][i]
        if op == "=VAL":
            assert kind <= 4 and props[0] in ":'\"|>", (line, kind)
            assert doc["raws"][i] == unescape(props[1:]), (line, doc["raws"][i])
            return
        assert (op, kind) in (("+MAP", 6), ("+SEQ", 5)), (line, kind)
        start = doc["child_starts"][i]
        for j in range(doc["child_counts"][i]):
            visit(doc["children"][start + j])
        assert next(lines) == "-" + op[1:]

    for doc in docs:
        assert next(lines).startswith("+DOC")
        refs = {}
        visit(doc["root"])
        assert next(lines).startswith("-DOC")
    assert next(lines) == "-STR"
    assert not any(lines)


def digest(root, files):
    h = hashlib.sha256()
    for path in files:
        for name in ("in.yaml", "test.event", "error", "in.json"):
            f = path.parent / name
            if f.is_file():
                h.update(str(f.relative_to(root)).encode() + b"\0")
                h.update(hashlib.sha256(f.read_bytes()).digest())
    return h.hexdigest()


def number(text):
    # JSON has one numeric type. Keep numbers distinct from booleans.
    return ("number", Decimal(text))


def as_value(doc, i):
    kind = doc["kinds"][i]
    text = doc["texts"][i]
    start = doc["child_starts"][i]
    children = doc["children"][start : start + doc["child_counts"][i]]
    if kind == 7:
        return as_value(doc, children[0])
    if kind == 6:
        return {
            str(as_value(doc, k)): as_value(doc, v)
            for k, v in zip(children[::2], children[1::2])
        }
    if kind == 5:
        return [as_value(doc, child) for child in children]
    if kind == 4:
        return text
    if kind == 3:
        return number(text)
    if kind == 2:
        return number(text)
    if kind == 1:
        return text == "true"
    assert kind == 0
    return None


def verify(root, exe):
    files = sorted(root.rglob("in.yaml"))
    if digest(root, files) != DIGEST:
        raise SystemExit(f"Expected yaml/yaml-test-suite data snapshot {REV}")
    failed = []
    errors = 0
    decisions = 0
    differences = []
    matches = 0
    typed = 0
    for path in files:
        name = str(path.parent.relative_to(root))
        try:
            out = subprocess.run(
                [exe],
                input=str(path).encode() + b"\n",
                capture_output=True,
                check=True,
                timeout=10,
            ).stdout
            parsed, strict, _ = out.decode().split("\n", 2)
            result = json.loads(parsed, strict=False)
            if (path.parent / "error").exists():
                errors += 1
                assert result["err"] and strict, "accepted invalid syntax"
            else:
                assert not result["err"], result["err"]
                if name in ("2JQS", "X38W"):
                    assert "duplicate key" in strict, strict
                else:
                    assert not strict, strict
            decisions += 1
            if not (path.parent / "error").exists():
                events = (path.parent / "test.event").read_text()
                if name == "6CK3":
                    # YAML 1.2.2 §5.6 forbids decoding percent escapes in tag URIs.
                    original = "<tag:example.com,2000:app/tag!>"
                    assert events.count(original) == 1
                    events = events.replace(
                        original, "<tag:example.com,2000:app/tag%21>"
                    )
                    differences.append(name)
                verify_events(result["docs"], events)
                if name != "6CK3":
                    matches += 1
                json_path = path.parent / "in.json"
                if json_path.exists():
                    text = json_path.read_text().strip()
                    decoder = json.JSONDecoder(parse_int=number, parse_float=number)
                    expected = []
                    while text:
                        value, end = decoder.raw_decode(text)
                        expected.append(value)
                        text = text[end:].lstrip()
                    actual = [as_value(d, d["root"]) for d in result["docs"]]
                    assert actual == expected, (actual, expected)
                    typed += 1
        except (
            AssertionError,
            KeyError,
            ValueError,
            IndexError,
            StopIteration,
            subprocess.SubprocessError,
        ) as exc:
            failed.append(name)
            print(name, repr(exc))
    print(
        f"{decisions}/{len(files)} syntax decisions, {errors} expected errors, {typed} JSON comparisons"
    )
    print(f"{matches} unadjusted positive event projections matched")
    print("Spec deviations from fixture expectations (escaped tag URI):", differences)
    if failed:
        raise SystemExit(1)


def main():
    if not __debug__:
        raise SystemExit("Assertions are required. Run Python without -O.")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", type=Path)
    parser.add_argument("bag", type=Path)
    parser.add_argument("--dirt", type=Path, default=Path("bin/dirt"))
    args = parser.parse_args()
    for key in ("DIRT_BRANCH", "DIRT_DB", "DIRT_BAGS_DIR"):
        os.environ.pop(key, None)
    with tempfile.TemporaryDirectory(
        prefix="apparent-dev-yaml-suite-", dir="/tmp"
    ) as tmp:
        exe = Path(tmp) / "check"

        def dirt(*command, input=None):
            subprocess.run(
                [args.dirt.resolve(), *command],
                cwd=tmp,
                input=input,
                text=True,
                check=True,
            )

        dirt("init")
        dirt("branch", "create", "suite")
        dirt("-b", "suite", "bag", "import", str(args.bag.resolve()), "Yaml")

        def definition(name):
            # Select the full definition from the installed module through Dirt.
            query = f"""WITH code AS (
                SELECT substr(src, instr(src, 'fn {name}(')) AS body
                FROM defs WHERE branch='suite' AND name='Yaml.bundle')
                SELECT substr(body,1,instr(body,char(10)||'}}')+1) FROM code"""
            return subprocess.check_output(
                [args.dirt.resolve(), "-b", "suite", "db", "sql", query],
                cwd=tmp,
                text=True,
            )

        prove(definition)
        dirt(
            "-b",
            "suite",
            "tee",
            "--msg",
            "Compare parsed documents to YAML test events",
            input=DRIVER,
        )
        dirt("-b", "suite", "build", str(exe))
        verify(args.suite.resolve(), exe)


if __name__ == "__main__":
    main()
