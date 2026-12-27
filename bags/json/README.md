# @dirt/json

A pure JSON reader for Dirt. The package requires no capabilities or native libraries.

```sh
dirt bag add @dirt/json
dirt run -e 'Json.items("[42, null]").len()'
dirt run -e 'Json.get_str(r#"{"name":"caf\u00e9"}"#, "name")'
```

Use a dot for bag functions. The compiler's older `Json::` functions are separate.

| Function | Result |
| --- | --- |
| `Json.get_raw(doc, key)` | `Option<String>` containing the first matching top-level value exactly as written, without surrounding whitespace |
| `Json.items(doc)` | `Vec<String>` containing each raw array element in order |
| `Json.get_str(doc, key)` | `Option<String>` containing the decoded string, including escaped Unicode and surrogate pairs |
| `Json.get_u64(doc, key)` | `Option<u64>` for an unsigned integer token within range |
| `Json.valid(doc)` | `bool` for a complete JSON text, including scalar roots |

Keys match after decoding. A missing key yields `None`. JSON null yields `Some("null")` from `get_raw`. Invalid documents and wrong root types give `None` or an empty vector. Use `valid` to distinguish a malformed array from an empty one. The reader rejects invalid UTF-8 and unpaired surrogates.

```dirt
fn names(doc: String) -> Vec<String> {
    let rows = match Json.get_raw(doc, "rows") { Some(raw) => Json.items(raw), None => Vec::new() };
    for result = Vec::new(); row in rows {
        match Json.get_str(row, "name") { Some(name) => result.push(name), None => result }
    }
}
```

## NUL bytes

With Dirt 0.145.0 or later and `@dirt/json` 0.1.1 or later, the JSON escape `\u0000` decodes to a zero byte in keys and string values. For example, `Json.get_str(r#"{"k":"a\u0000b"}"#, "k")` returns a three-byte string inside `Some`. `Json.get_raw` preserves the quotes and escape exactly as written.

A literal zero byte anywhere in the input makes the document invalid, even after a complete value such as `123`. Earlier Dirt versions can truncate input at the first zero byte. Upgrade before parsing untrusted files.

## Origin and checks

Adapted from [hhefesto-json 1.1.0.0 on Bend Hub](https://hub.bend-lang.com/0x17ed6969a461f3beadf325142f2bea6b/Json.bend). The port follows the reader's frame stack, token states, number phases, Unicode escapes and first-key lookup. It records source spans and rejects leading zeros, raw controls and unmatched surrogate halves. The Bend proofs remain specific to that implementation. The Dirt package checks its own laws and integration tests.

MIT License

Copyright (c) 2026 hhefesto

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## Release process

The [JSON bag workflow](../../.github/workflows/json-bag.yml) rebuilds the package from the first-party source mirror on changes to the mirror or packaging files. Pull requests verify without publishing. On main, the publisher checks the artifact digest and commits only the generated package against the verified revision. Unchanged package bodies keep their version. If main advances before publication, rerun the workflow on the new main revision.

For a local check, put the bootstrapped Dirt CLI on PATH and run `bash .github/scripts/build-json-bag.sh "$output"` at the repository root with an empty output directory and the source mirror available. On a sparse checkout, export the bags main branch into a temporary workspace with `dirt remote export` first.
