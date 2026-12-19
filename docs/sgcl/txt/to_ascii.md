[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::to_ascii

```cpp
#include <sgcl/txt/transliterate.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    expected<string, transform_error> to_ascii(const string& text);
}
```

A slug or a search key: the text by `Any-Latin`, then `Latin-ASCII` ([transliterator](transliterator/README.md)),
lowercased, every run of characters other than ASCII letters and digits one `-`, none at either end. Django's
`slugify` with `unidecode` does the same with a table of its own. The chain's bounds are those of
[transform](transliterator/transform.md), and a text that passes one is the error, as there: a program that wants the
slug reads `.value()`, or tests the result first. Every built-in transform, these two among them, has been run over
the whole of Unicode and makes at most 21 code points of one at any step, under the growth bound of 32 times the text,
so U+FDFA repeated to any length gets its whole slug; that is a measurement, not a promise, and
[transliterate](transliterate.md) says why the result is an `expected`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |

## Return value

The slug: ASCII letters, digits and single hyphens between them; empty for a text of none. Or a
[transform_error](transform_error/README.md) of the reason `limit_exceeded`, its offset a byte of `text`, when the
chain passed a bound.

## Complexity

As [transform](transliterator/transform.md), and linear in its result.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    for (const char* text : {"Zażółć gęślą jaźń", "  Привет, мир!  ", "北京欢迎你", "C++ & Rust"}) {
        if (auto slug = txt::to_ascii(text)) {
            println("{}", *slug);
        } else {
            println("{}", slug.error().message());
        }
    }
    return 0;
}
```

Output:

```text
zazolc-gesla-jazn
privet-mir
bei-jing-huan-ying-ni
c-rust
```

## See also

- [transliterate](transliterate.md)
- [transform_error](transform_error/README.md)
