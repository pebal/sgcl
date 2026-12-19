[sgcl](../../README.md) › [txt](../README.md) › [replacer](README.md)

# sgcl::txt::replacer::replace

```cpp
string replace(string_view text) const;
```

The text with every replacement made, in one pass: at each place from the left the first pair whose text starts there, and the text after it searched again only from its end.

The text is only read, so it is taken as a [string_view](../../core/aliases.md), the standard's view, and read where
it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. A
null pointer and an array without a NUL are not texts here, as for `std::string_view`. A string or a slice passed
costs no barrier at the call: its data and size are read.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |

## Return value

A new string.

## Complexity

Linear in the length of the text and of the result.

## Exceptions

`length_error` when the result is longer than 4294967295 bytes, the most a [string](../../core/string/README.md) holds.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::replacer r{{"a", "1"}, {"aaa", "3"}, {"", "|"}};
    println(r.replace("aaaa b"));
    println(txt::replacer{{"", "-"}}.replace("żab"));
}
```

Output:

```text
1111| |b|
-ż-a-b-
```

## See also

- [multi_searcher::replace](../multi_searcher/replace.md)
- [sgcl::txt::replacer](README.md)
