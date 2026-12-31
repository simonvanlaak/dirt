# @dirt/aws-sigv4

Sign an AWS request with Signature Version 4. The bag builds the canonical request in safe Dirt and takes SHA-256 and HMAC-SHA256 from the `Crypto` effect.

## Install

```sh
dirt bag add @dirt/aws-sigv4
```

## Use

```dirt
fn headers(url: String, now: String, keys: SigV4.Credentials) -> Result<String, SigV4.Fault> needs { Crypto } {
    let request = SigV4.Request {
        method: "GET", url: url, region: "eu-central-1", service: "s3",
        payload_sha256: Crypto.sha256(""), timestamp: now
    };
    SigV4.headers(request, keys)
}
```

`Ok` holds the header lines to add to the request, one per line, in the form that the `headers` argument of `HttpClient` takes. The result contains `x-amz-date`, `Authorization`, `x-amz-security-token` when `session_token` is set, and `x-amz-content-sha256` for S3.

## Rules

* `timestamp` has the form `20261231T120000Z`, in UTC.
* `payload_sha256` is the lowercase hex SHA-256 of the body. S3 also accepts `UNSIGNED-PAYLOAD`.
* `session_token` is `""` for long-term keys.
* Send the URL that you signed. Host and port are signed as written, so leave out a default port that your client leaves out.
* Percent-encode the path and query first, for example with [`@dirt/url`](../url/README.md). A raw space, a character outside ASCII, a broken `%` escape, a fragment, user information, or a raw `+` in the query gives `BadUrl`. Write `%20` for a space and `%2B` for a plus sign.
* The signature covers the decoded path, encoded again in one fixed form, because AWS does the same before it compares. `/a%41` and `/aA` name the same object and get the same signature. For services other than S3 the path is encoded a second time.
* A path with a `.` or `..` segment gives `BadUrl`, because HTTP clients remove those segments after signing. S3 keys that contain them cannot be signed. Services other than S3 also refuse empty segments.
* `BadInput` names the first field that is not usable.

Only headers from this bag are signed. Presigned URLs, chunked uploads and SigV4A are not supported.

## Verification

`Test.Signing.selftest_sigv4` in `bags/bags.dirt` checks signatures that AWS published and the refused inputs. CI runs it.
