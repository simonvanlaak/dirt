# @dirt/url

Percent-encode text for a URL query value or path segment.

```sh
dirt bag add @dirt/url
```

`Url.encode(text)` keeps the RFC 3986 unreserved characters (letters, digits, `-`, `.`, `_`, `~`) and writes every other byte as `%XX` with uppercase digits. A space becomes `%20` and a slash becomes `%2F`. Encode each value on its own, then join the values with `&` and `=`.

The function is pure and needs no capability.
