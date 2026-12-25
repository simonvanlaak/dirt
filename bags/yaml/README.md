# @dirt/yaml

Parse YAML in Dirt without native libraries or effects. The bag preserves mapping order, distinguishes scalar types, and exposes scanner tokens for applications that restrict tags, anchors, or aliases.

## Install

Run this on a feature branch in the consumer database.

```sh
dirt bag add @dirt/yaml --ns Yaml
dirt bag list
```

In a project that declares topology, add `topology Yaml = platform;` once. The bag supplies the `Yaml` namespace. Skip installation in databases that already contain a standalone copy of those definitions.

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

`trigger("on: push")` returns `Some("push")`. Use `Yaml.load(src)` when only the first document matters. For single-document validation, check both `r.doc.err` and `r.documents` as shown above. The parser reports duplicate keys and syntax errors in `d.err`. Positions in `d.err_line` and `d.err_col` are zero-based when available. Parsing is limited to 1 MiB and 256 nesting levels.

### Traverse in source order

`Yaml.Value.kind(d, id)` returns 0 for null, 1 for boolean, 2 for integer, 3 for float, 4 for string, 5 for sequence, 6 for mapping, and 7 for a tagged wrapper.

* Iterate over `0..Yaml.Value.len(d, id)`. Use `Yaml.Value.seq_at(d, id, i)` for a sequence or `Yaml.Value.map_key_at(d, id, i)` and `Yaml.Value.map_val_at(d, id, i)` for a mapping. Invalid indices and incompatible collection kinds return `d.kinds.len()`, outside the valid node range.
* `Yaml.Value.raw(d, id)` gives the decoded scalar before type normalization. For `0x10`, it returns `"0x10"` and `Yaml.Value.text(d, id)` returns `"16"`. Keep the original source for exact quoting and escape spelling.
* `Yaml.Value.tag(d, id)` reads the stored tag. Check the token stream for all explicit tags. `Yaml.to_json(d)` and `Yaml.dump(d)` serialize the document. `Yaml.parse_flat(src)` is a separate convenience helper for simple key-value input.

### Inspect the token stream

After checking for errors, use `r.anchors`, `r.aliases`, and `r.tags` for counts. Iterate over `0..Yaml.Token.tok_count(r.meta)` and read `Yaml.Token.tok_kind(r.meta, i)`. Kinds 2 and 3 mark explicit document boundaries, 15 is an alias, 16 an anchor, 17 an explicit tag, and 18 a scalar. Read `r.texts.get_str(i)`, `Yaml.Token.tok_line(r.meta, i)`, `Yaml.Token.tok_col(r.meta, i)`, and `Yaml.Token.tok_style(r.meta, i)` for details.

## Maintain the package

From the Dirt repository root, use `DIRT_DB="$PWD/bags/dirt.db" ./bin/dirt -b main find --ns Yaml` to inspect the first-party definitions. The integration tests are `Test.Bags.selftest_yaml_api`, `Test.Bags.selftest_yaml_stream`, and `Test.Bags.selftest_yaml_block_sequence` in the same database. After a verified merge, publish a new package version with the following command.

```sh
./bin/dirt -b main bag publish bags/dirt.db main @dirt/yaml Yaml bags/yaml/dirt_yaml.bag
```

Use the prefix `Yaml` so the package includes root types such as `YamlDoc` and `YamlStream`. To test the generated artifact before pushing, set `DIRT_BAGS_DIR` to the absolute path of this repository’s `bags` directory and run the install command in a fresh consumer.
