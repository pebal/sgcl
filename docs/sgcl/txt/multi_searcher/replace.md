[sgcl](../../README.md) › [txt](../README.md) › [multi_searcher](README.md)

# sgcl::txt::multi_searcher::replace

```cpp
string replace(string_view text, span<const string> with) const;               // (1)
string replace(string_view text, std::initializer_list<string> with) const;    // (2)
```

Every occurrence [all](all.md) gives replaced by the text at its pattern's index in `with`, and by nothing where
`with` has no text of that index; the rest of the text as it was. [replacer](../replacer/README.md) holds the pairs
together.

The text is any text, as [find](find.md) takes it.

1. The replacements are only read: any contiguous strings, a [vector](../../core/vector/README.md), a
   [slice](../../core/slice/README.md), a [dynamic_array](../../core/dynamic_array/README.md) or an array on the
   stack.
2. A list written in the call, `s.replace(text, {"&amp;", "&lt;"})`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, bytes (UTF-8 found in UTF-8 starts on a character) |
| `with` | the replacement of each pattern, by its index, only read |

## Return value

A new string.

## Complexity

As [all](all.md), and linear in the length of the result.

## Exceptions

`length_error` when the result is longer than 4294967295 bytes, the most a [string](../../core/string/README.md) holds.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::multi_searcher s{"&", "<", ">"};
    println(s.replace("a < b & c", {"&amp;", "&lt;", "&gt;"}));
}
```

Output:

```text
a &lt; b &amp; c
```

## See also

- [replacer](../replacer/README.md): the pairs held together
- [sgcl::txt::multi_searcher](README.md)
