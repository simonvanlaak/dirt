#!/usr/bin/env bash
# Compare @dirt/jwt RS256 with OpenSSL, and check that both signing bags fail closed without the crypto image.
# Run from the repository root with the bootstrapped compiler on PATH.
set -euo pipefail

root=$PWD
work=$(mktemp -d "${TMPDIR:-/tmp}/apparent-dev-signing-ci-XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"

for bag in json/dirt_json jwt/dirt_jwt aws_sigv4/dirt_aws_sigv4; do
  sed '1,/^---BODY---$/d' "$root/bags/$bag.bag"
  echo
done > app.dirt
cat >> app.dirt <<'DIRT'
fn App.read(p: String) -> String needs { Fs } { match Fs.read_file(p) { Ok(s) => s, Err(_) => "" } }
fn App.show(r: Result<String, Jwt.Fault>) -> String {
    match r {
        Ok(s) => s,
        Err(f) => match f { Jwt.Fault::BadSignature => "BadSignature", Jwt.Fault::Unavailable { msg } => "Unavailable", _ => "other" },
    }
}
fn App.aws() -> String needs { Crypto } {
    let r = SigV4.Request {
        method: "GET", url: "https://h/", region: "r", service: "ec2", timestamp: "20130524T000000Z",
        payload_sha256: "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
    };
    match SigV4.headers(r, SigV4.Credentials { access_key: "A", secret_key: "s", session_token: "" }) {
        Ok(_) => "signed",
        Err(f) => match f { SigV4.Fault::Unavailable => "Unavailable", _ => "other" },
    }
}
fn main() -> u64 { provide { RealCrypto, RealFs, RealIo } {
    let claims = "{\"exp\":2000,\"sub\":\"é\"}";
    let secret = "0123456789abcdef0123456789abcdef";
    let rules = Jwt.at(1000, 0);
    let _1 = Io.println(App.show(Jwt.sign_rs256(claims, App.read("key.pem"))));
    let _2 = Io.println(App.show(Jwt.verify_rs256(App.read("rs256"), App.read("key.pub"), rules)));
    let _3 = Io.println(App.show(Jwt.sign_hs256(claims, secret)));
    let _4 = Io.println(App.show(Jwt.verify_hs256(App.read("hs256"), secret, rules)));
    let _5 = Io.println(App.aws());
    0
} }
DIRT

b64url() { openssl base64 -A | tr '+/' '-_' | tr -d '='; }
claims='{"exp":2000,"sub":"é"}'
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out key.pem 2>/dev/null
openssl pkey -in key.pem -pubout -out key.pub
rs="$(printf '{"alg":"RS256","typ":"JWT"}' | b64url).$(printf '%s' "$claims" | b64url)"
hs="$(printf '{"alg":"HS256","typ":"JWT"}' | b64url).$(printf '%s' "$claims" | b64url)"
printf '%s.%s' "$rs" "$(printf '%s' "$rs" | openssl dgst -sha256 -sign key.pem -binary | b64url)" > rs256
printf '%s.%s' "$hs" "$(printf '%s' "$hs" | openssl dgst -sha256 -hmac 0123456789abcdef0123456789abcdef -binary | b64url)" > hs256

dirt app.dirt app
diff <(printf '%s\n' "$(cat rs256)" "$claims" "$(cat hs256)" "$claims" signed) <(./app)

# Break the magic at the start of the embedded image, so the runtime finds no image.
python3 - <<'PY'
b = bytearray(open("app", "rb").read())
b[b.rindex(b"DIRTCRY1")] ^= 1
open("broken", "wb").write(b)
PY
chmod +x broken
diff <(printf '%s\n' Unavailable Unavailable Unavailable BadSignature Unavailable) <(./broken)
echo "signing bags: ok"
