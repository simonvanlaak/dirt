# @dirt/cf-host

The compiler consumes this subset of `@dirt/cf`. Publish it from the same `Cf.Host.` definitions as the full bag. Worker applications import only `@dirt/cf`. Both packages contain the same host definitions, so importing both in one application creates duplicate names.

`Cf.Host.render` generates the JSPI bridge and a v2 header listing the required binding names for the sliced Worker. It preserves streaming R2, D1, fetch and scheduled handlers. Keep the compiler and application bag in sync. A mismatched adapter fails the provider check.

Use `Cf.Host.observed(db,bucket)` with the same comma-separated binding
names as `Cf.Host.render` for structured fetch and scheduled logs. This
variant reports only operation, phase, duration and status. An unhandled
exception is reported and rethrown with a constant message.

`Crypto.rsa_sha256_sign` and `Crypto.rsa_sha256_verify` call WebCrypto. They
need a key of 2048 bits or more. A private key must be PKCS#8 PEM (`BEGIN
PRIVATE KEY`) and a public key SPKI PEM (`BEGIN PUBLIC KEY`), because WebCrypto
cannot import the older PKCS#1 form. Unusable keys and other failures give
`CryptoErr`.

The plain-text operations `sha256` and `hmac_sha256*` have no error result. When
WebCrypto refuses one of them, for example for an empty HMAC key, the exception
ends the request, so no wrong value is returned.

The host still answers the older `jwt_*`
and `url_encode` operations for compilers that emit them.
