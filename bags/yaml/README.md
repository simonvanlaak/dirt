# @dirt/yaml

Parse YAML in Dirt without native libraries or effects. The bag preserves mapping order, distinguishes scalar types, and exposes scanner tokens for applications that restrict tags, anchors, or aliases.

## Install

Run this on a feature branch in the consumer database.

```sh
dirt bag add @dirt/yaml
dirt bag list
```

For a managed installation, use `dirt bag upgrade @dirt/yaml`. In a project that declares topology, add `topology Yaml = platform;` once. The bag supplies the `Yaml` namespace. Skip installation in databases that already contain a standalone copy of those definitions.

## Read a document

```dirt
fn trigger(src: String) -> Option<String> {
    let r = Yaml.inspect(src);
    let d = r.doc;
    if d.err != "" || r.documents != 1 {
        None
    } else {
        match Yaml.Value.get(d, d.root, "on") {
            Some(id) => if Yaml.Value.kind(d, id) == 4 { Some(Yaml.Value.text(d, id)) } else { None },
            None => None,
        }
    }
}
```

`trigger("on: push")` returns `Some("push")`. `Yaml.load(src)` returns the first document and reports errors from anywhere in the stream. This is stricter than 0.1.1. For single-document validation, check both `r.doc.err` and `r.documents` as shown above. The parser reports duplicate keys and syntax errors in `d.err`. Positions in `d.err_line` and `d.err_col` are zero-based when available. Parsing is limited to 1 MiB and 256 nesting levels.

### Read a stream

`Yaml.load_all(src)` returns `Yaml.Documents`. Check `err` before using `docs`, a vector of documents in input order. On failure it can contain a successfully parsed prefix. A document boundary resets anchors and tag handles. Comments alone produce zero documents. An explicit empty document produces a null node.

`Yaml.parse_stream(src)` preserves repeated mapping keys in order. Use it for syntax and event processing. The strict loaders reject duplicate keys. Both APIs still resolve scalars and aliases. Check `Yaml.valid_graph(doc)` to validate the node table lengths, root, child spans, node arities and strictly decreasing child IDs. This last property permits alias sharing and rules out cycles.

### Traverse in source order

`Yaml.Value.kind(d, id)` returns 0 for null, 1 for boolean, 2 for integer, 3 for float, 4 for string, 5 for sequence, 6 for mapping, and 7 for a tagged wrapper.

* Iterate over `0..Yaml.Value.len(d, id)`. Use `Yaml.Value.seq_at(d, id, i)` for a sequence or `Yaml.Value.map_key_at(d, id, i)` and `Yaml.Value.map_val_at(d, id, i)` for a mapping. Invalid indices and incompatible collection kinds return `d.kinds.len()`, outside the valid node range.
* `Yaml.Value.raw(d, id)` gives the decoded scalar before type normalization. For `0x10`, it returns `"0x10"` and `Yaml.Value.text(d, id)` returns `"16"`. Keep the original source for exact quoting and escape spelling.
* `Yaml.Value.tag(d, id)` reads the stored tag. Check the token stream for all explicit tags. `Yaml.to_json(d)` and `Yaml.dump(d)` serialize the document. `Yaml.parse_flat(src)` is a separate convenience helper for simple key-value input.

### Inspect the token stream

After checking for errors, use `r.anchors`, `r.aliases`, and `r.tags` for counts. Iterate over `0..Yaml.Token.tok_count(r.meta)` and read `Yaml.Token.tok_kind(r.meta, i)`. Kinds 2 and 3 mark explicit document boundaries, 15 is an alias, 16 an anchor, 17 an explicit tag, and 18 a scalar. Read `r.texts.get_str(i)`, `Yaml.Token.tok_line(r.meta, i)`, `Yaml.Token.tok_col(r.meta, i)`, and `Yaml.Token.tok_style(r.meta, i)` for details.

## Verification and limits

The parser targets UTF-8 input under [YAML 1.2.2](https://yaml.org/spec/1.2.2/). It limits source length to 1 MiB, nesting to 256 and alias expansion to 100,000 nodes per document. It rejects recursive aliases and escaped NUL because Dirt strings cannot represent embedded NUL. Keep the original bytes if you need to validate an input encoding before conversion to a Dirt string.

The design draws on NASA JPL’s [L4YAML character correspondences](https://github.com/nasa-jpl/L4YAML/blob/d5cf364dd623863b4c4ccae06bb6753e2c12df72/L4YAML/Spec/CharPredicates.lean), [directive state transitions](https://github.com/nasa-jpl/L4YAML/blob/d5cf364dd623863b4c4ccae06bb6753e2c12df72/L4YAML/Proofs/Scanner/DirectiveRuns.lean) and [structural soundness results](https://github.com/nasa-jpl/L4YAML/blob/d5cf364dd623863b4c4ccae06bb6753e2c12df72/L4YAML/Proofs/EndToEndCorrectness.lean). Those Lean proofs apply to L4YAML. Dirt has its own implementation and proof obligations.

* The bag contains 120 native Dirt laws. The authoring database also contains six YAML integration tests.
* [prove.py](prove.py) reads selected definitions from an installed bag through the Dirt CLI. It translates a restricted set of pure predicates over unsigned 64-bit integers and booleans into SMT-LIB. Z3 checks 17 properties, including lexical correspondences, directive transitions, safe child indexing and strict ordering of edges. This check trusts the translator and Z3. It does not establish that the entire scanner or parser implements the full grammar.
* [check_suite.py](check_suite.py) checks all 402 inputs in the [pinned YAML Test Suite](https://github.com/yaml/yaml-test-suite/tree/6ad3d2c62885d82fc349026c136ef560838fdf3d). All 94 error cases must fail. All 308 positive cases must match the ordered document, node, tag, alias identity and decoded scalar projections. This comparison omits presentation details such as flow style and explicit document delimiters. It also checks all 279 JSON fixtures. Strict loading must reject the duplicate keys in `2JQS` and `X38W`.
* One event expectation differs. [6CK3](https://github.com/yaml/yaml-test-suite/tree/6ad3d2c62885d82fc349026c136ef560838fdf3d/6CK3) expects a decoded exclamation mark in a tag URI. [Section 5.6](https://yaml.org/spec/1.2.2/#56-miscellaneous-characters) requires preserving `%21`. The harness reports this adjustment and verifies the preserved value. The other 307 positive event projections match without adjustment.

### Reproduce the checks

Use a checkout containing the package files, the bootstrapped Dirt CLI, Python 3 and the Z3 executable. Python and Z3 are needed only for these independent checks. The harness verifies a digest over the fixture inputs and expectations before running them.

```sh
work=$(mktemp -d /tmp/apparent-dev-yaml-suite-XXXXXX)
curl -fsSL https://codeload.github.com/yaml/yaml-test-suite/tar.gz/6ad3d2c62885d82fc349026c136ef560838fdf3d -o "$work/suite.tar.gz"
tar -xzf "$work/suite.tar.gz" --strip-components=1 -C "$work"
python3 bags/yaml/check_suite.py "$work" bags/yaml/dirt_yaml.bag --dirt ./bin/dirt
```

## Maintain the package

In the `bags` workspace run `../bin/dirt -b main find --ns Yaml`. After a verified merge, publish from the repository root with the prefix `Yaml` to include the root types.

```sh
./bin/dirt bag publish bags/dirt.db main @dirt/yaml Yaml bags/yaml/dirt_yaml.bag
```

Use the package generated from the authoring database for the release digest. Rehydrating an exported source mirror may change declaration order and therefore the bag digest even when all individual definition hashes match.
