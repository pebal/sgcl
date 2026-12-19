[sgcl](../../README.md) › [txt](../README.md) › [punycode](README.md)

# sgcl::txt::punycode::encode

```cpp
optional<string> encode(string_view label);
```

Returns one label written in punycode, by [RFC 3492](https://www.rfc-editor.org/rfc/rfc3492), without the `xn--`
prefix: the ASCII code points of the label first, then a `-` when there were any, then the others encoded as
deltas. A label of ASCII alone is itself with a `-` after it. Nothing is mapped or checked: the case, the
normalization and the rules of a domain name are [idna](../idna/README.md)'s.

## Parameters

| Parameter | Description |
|---|---|
| `label` | one label, UTF-8; an invalid byte is read as `U+FFFD` |

## Return value

The label in punycode, or nothing when a delta passes the 2³² the RFC gives it, which a label of some thousands of
characters with a supplementary code point in it reaches.

## Complexity

Linear in the length of the label times the number of its distinct code points above ASCII up to 64 code points,
the RFC's own loop; past 64, O(n log n) in its n code points: the deltas are counted with a tree of the places
already taken rather than by a pass over the label for each distinct code point.

## Exceptions

`length_error` when the result would pass the [max_size()](../../core/string/max_size.md) of a string.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    for (auto label : {"bücher", "faß", "münchen", "abc", "日本語"}) {
        println("{} -> {}", label, txt::punycode::encode(label).value());
    }
}
```

Output:

```text
bücher -> bcher-kva
faß -> fa-hia
münchen -> mnchen-3ya
abc -> abc-
日本語 -> wgv71a119e
```

## See also

- [decode](decode.md): the other way
- [to_ascii](../idna/to_ascii.md): a whole name, with the prefix
- [sgcl::txt::punycode](README.md)
