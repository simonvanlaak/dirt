# @dirt/jwt

Sign and verify JSON Web Tokens with HS256 or RS256. The bag parses tokens and checks claims in safe Dirt. All cryptography goes through the `Crypto` effect, so native programs use libcrypto and Workers use WebCrypto.

## Install

```sh
dirt bag add @dirt/jwt
```

This also installs [`@dirt/json`](../json/), which reads the claims.

## Use

```dirt
fn user(token: String, secret: String, now: u64) -> Result<String, Jwt.Fault> needs { Crypto } {
    let rules = Jwt.expect(Jwt.at(now, 30), "https://issuer.example", "my-api");
    Jwt.verify_hs256(token, secret, rules)
}
```

`Ok` holds the claims as JSON text. Read them with `Json.get_str` and the other `Json` functions.

* `Jwt.sign_hs256(claims, secret)` and `Jwt.sign_rs256(claims, private_pem)` return the token. `claims` must be a JSON object.
* `Jwt.verify_hs256(token, secret, rules)` and `Jwt.verify_rs256(token, public_pem, rules)` check the signature first and the claims second.
* `Jwt.at(now, leeway)` makes rules without an issuer or audience. `Jwt.expect(rules, issuer, audience)` requires both. Fill in `Jwt.Rules` to require only one. Times are in whole seconds.

## Rules

* You choose the algorithm by choosing the function. A token with another `alg`, including `none`, gives `WrongAlgorithm`. A token signed with HS256 therefore fails in `Jwt.verify_rs256`. Keep HMAC secrets and RSA keys apart: `Jwt.verify_hs256` accepts any text of 32 bytes or more as the secret, even a public key.
* `exp` is required. Signing does not add or check it, so put it in the claims. `nbf` is checked when present. Both must be whole numbers.
* A token that names an audience is refused unless the rules expect one of its audiences. This is what RFC 7519 requires. An audience list may hold only strings.
* With `issuer: None` the issuer is not checked. The claims are still returned, so check `iss` yourself when you accept more than one issuer.
* HS256 secrets need 32 bytes or more. RSA keys need 2048 bits or more, in PEM form. For keys on Workers, see [`@dirt/cf-host`](../cf_host/README.md).
* Tokens with padding, characters outside base64url, a non-canonical last character, text that is not UTF-8, or a `crit` header give `Malformed` or `BadSignature`.
* A header or claims object with a duplicate top-level name is refused, because readers disagree on which one counts. Names are compared after decoding escapes. Duplicates inside nested objects are not checked.
* `Unavailable` means that the cryptographic operation could not run, for example because libcrypto or a usable RSA key is missing. A missing libcrypto makes HS256 verification return `BadSignature`.

The bag does not fetch keys, choose a key by `kid`, encrypt tokens, or support other algorithms.

## Verification

`Test.Signing` in `bags/bags.dirt` holds the regression tests, and CI runs them. CI also compares RS256 signing with OpenSSL and checks that every call fails when libcrypto is missing. [check_wycheproof.py](check_wycheproof.py) also runs 259 RSA and 273 token vectors from [Project Wycheproof](https://github.com/C2SP/wycheproof) at a pinned commit. Five token vectors differ, and the script lists the reason for each. Two are byte-identical to a vector that is marked valid, and three are valid vectors that the bag refuses.

```sh
work=$(mktemp -d /tmp/apparent-dev-wycheproof-XXXXXX)
rev=cb2308fa39a7451e03405ef4796d62dc9924d82d
for name in json_web_signature_test rsa_signature_2048_sha256_test; do
  curl -fsSL "https://raw.githubusercontent.com/C2SP/wycheproof/$rev/testvectors_v1/$name.json" -o "$work/$name.json"
done
python3 bags/jwt/check_wycheproof.py "$work" bags
```
