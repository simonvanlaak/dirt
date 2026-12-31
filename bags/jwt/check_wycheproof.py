"""Compare a compiled @dirt/jwt consumer with pinned Wycheproof vectors."""

import argparse
import base64
import collections
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path

REV = "cb2308fa39a7451e03405ef4796d62dc9924d82d"
DIGESTS = {
    "json_web_signature_test.json": "8e687a06fe8359f4ec51480f1a9f73c8faebd6f4c01b818b843b44eee54fd5d9",
    "rsa_signature_2048_sha256_test.json": "94a917b01ff50fb874cfc05bf29b4af44868d944a6558201cf18380da93fb393",
}
# Vectors where a strict JWT reader and Wycheproof differ. None of them is a forged signature that passes.
STRICTER = {
    263: "payload is not UTF-8",
    372: "token contains a character outside base64url",
    373: "token contains a character outside base64url",
}
SAME_TOKEN = {367: "same token text as valid vector 357", 370: "same token text as valid vector 357"}
SIGNATURE_PASSED = {"BadClaims", "Expired", "NotYetValid", "WrongIssuer", "WrongAudience"}
DRIVER = r"""
fn Vec.read(p: String) -> String needs { Fs } { match Fs.read_file(p) { Ok(s) => s, Err(_) => "" } }
fn Vec.fault(f: Jwt.Fault) -> String {
    match f {
        Jwt.Fault::Malformed => "Malformed", Jwt.Fault::WrongAlgorithm => "WrongAlgorithm", Jwt.Fault::WeakKey => "WeakKey",
        Jwt.Fault::BadSignature => "BadSignature", Jwt.Fault::BadClaims => "BadClaims", Jwt.Fault::Expired => "Expired",
        Jwt.Fault::NotYetValid => "NotYetValid", Jwt.Fault::WrongIssuer => "WrongIssuer", Jwt.Fault::WrongAudience => "WrongAudience",
        Jwt.Fault::Unavailable { msg } => "Unavailable ".concat(msg),
    }
}
fn Vec.verify(rsa: bool, key: String, token: String) -> String needs { Crypto } {
    let rules = Jwt.at(1000, 0);
    match if rsa { Jwt.verify_rs256(token, key, rules) } else { Jwt.verify_hs256(token, key, rules) } {
        Ok(s) => "OK ".concat(s), Err(f) => Vec.fault(f)
    }
}
fn Vec.raw(key: String, msg: String, sig: String) -> String needs { Crypto } {
    match Crypto.rsa_sha256_verify(key, msg, sig) { Ok(v) => v.to_string(), Err(e) => e.msg }
}
fn Vec.row(line: String) -> String needs { Crypto, Fs } {
    let a = line.split("\t");
    let key = Vec.read(a.get_str(1));
    if a.get_str(0) == "raw" { Vec.raw(key, Vec.read(a.get_str(2)), a.get_str(3)) }
    else { Vec.verify(a.get_str(0) == "RS256", key, a.get_str(2)) }
}
fn main() -> u64 { provide { RealFs, RealCrypto, RealIo } {
    for n = 0; line in Vec.read("rows").split("\n") { let _p = Io.println(Vec.row(line)); n }
} }
"""


def b64url(text):
    return base64.urlsafe_b64decode(text + "=" * (-len(text) % 4))


def der(tag, body):
    size = len(body)
    if size < 128:
        head = bytes([size])
    else:
        raw = size.to_bytes((size.bit_length() + 7) // 8, "big")
        head = bytes([128 + len(raw)]) + raw
    return bytes([tag]) + head + body


def rsa_pem(jwk):
    def integer(name):
        value = int.from_bytes(b64url(jwk[name]), "big")
        return der(2, value.to_bytes(value.bit_length() // 8 + 1, "big"))

    key = der(0x30, integer("n") + integer("e"))
    algorithm = der(0x30, bytes.fromhex("06092a864886f70d0101010500"))
    spki = der(0x30, algorithm + der(3, b"\0" + key))
    return b"-----BEGIN PUBLIC KEY-----\n" + base64.encodebytes(spki) + b"-----END PUBLIC KEY-----\n"


def load(folder, name):
    data = (folder / name).read_bytes()
    assert hashlib.sha256(data).hexdigest() == DIGESTS[name], f"{name} is not the file from {REV}"
    return json.loads(data)["testGroups"]


def build(bags, dirt, work):
    parts = [bag.read_text().split("---BODY---\n", 1)[1] for bag in bags]
    (work / "app.dirt").write_text("\n".join([*parts, DRIVER]))
    subprocess.run([dirt, work / "app.dirt", work / "app"], check=True, capture_output=True)


def run(work, rows):
    (work / "rows").write_text("\n".join("\t".join(row) for row in rows))
    out = subprocess.run([work / "app"], cwd=work, check=True, capture_output=True, text=True).stdout
    lines = out.split("\n")[: len(rows)]
    assert len(lines) == len(rows)
    return lines


def check_rsa(groups, work):
    rows, cases = [], []
    for g, group in enumerate(groups):
        (work / f"rsa{g}").write_text(group["publicKeyPem"])
        for case in group["tests"]:
            message = f"m{case['tcId']}"
            (work / message).write_bytes(bytes.fromhex(case["msg"]))
            rows.append(("raw", f"rsa{g}", message, case["sig"]))
            cases.append(case)
    got = run(work, rows)
    bad = [
        (case["tcId"], out)
        for case, out in zip(cases, got)
        if case["result"] != "acceptable" and out != ("1" if case["result"] == "valid" else "0")
    ]
    assert rows and not bad, bad
    print(f"rsa: {len(rows)} vectors ok")


def check_jws(groups, work):
    rows, cases = [], []
    for g, group in enumerate(groups):
        jwk = group.get("private") or group["public"]
        alg = jwk.get("alg")
        if alg not in ("HS256", "RS256"):
            continue
        (work / f"jws{g}").write_bytes(b64url(jwk["k"]) if alg == "HS256" else rsa_pem(jwk))
        for case in group["tests"]:
            if isinstance(case["jws"], str) and not set("\t\n") & set(case["jws"]):
                rows.append((alg, f"jws{g}", case["jws"]))
                cases.append(case)
    got = run(work, rows)
    odd = {
        case["tcId"]: out
        for case, out in zip(cases, got)
        if (case["result"] == "valid") != (out.startswith("OK") or out in SIGNATURE_PASSED)
    }
    assert rows and odd.keys() == STRICTER.keys() | SAME_TOKEN.keys(), odd
    assert all(odd[n] in ("Malformed", "BadSignature") for n in STRICTER), odd
    # The payloads are not claims, so no vector may come back as an accepted token.
    assert not any(out.startswith("OK") for out in got)
    print(f"jws: {len(rows)} vectors ok, {dict(collections.Counter(got))}")
    for number, reason in sorted((STRICTER | SAME_TOKEN).items()):
        print(f"  known difference {number}: {reason}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vectors", type=Path, help="folder with the two pinned JSON files")
    parser.add_argument("bags", type=Path, help="the bags folder of this repository")
    parser.add_argument("--dirt", default="dirt")
    args = parser.parse_args()
    jws, rsa = (load(args.vectors, name) for name in DIGESTS)
    with tempfile.TemporaryDirectory(prefix="apparent-dev-jwt-vectors-") as folder:
        work = Path(folder)
        build([args.bags / "json/dirt_json.bag", args.bags / "jwt/dirt_jwt.bag"], args.dirt, work)
        check_rsa(rsa, work)
        check_jws(jws, work)


if __name__ == "__main__":
    main()
