[sgcl](../../README.md) › [txt](../README.md) › [multi_searcher](README.md)

# sgcl::txt::multi_searcher::find

```cpp
optional<literal_match> find(string_view text, size_t from = 0) const noexcept;
```

The leftmost occurrence of any pattern starting at or after the byte `from`; of those starting there, the first listed, or the longest when the searcher was built so.

The text is only read, so it is taken as a [string_view](../../core/aliases.md), the standard's view, and read where
it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. A
null pointer and an array without a NUL are not texts here, as for `std::string_view`. A string or a slice passed
costs no barrier at the call: its data and size are read.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, bytes (UTF-8 found in UTF-8 starts on a character) |
| `from` | where the search starts, a byte of the text |

## Return value

The occurrence, or nothing when there is none (and when `from` is past the text).

## Complexity

Linear in the length of the text from `from`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::multi_searcher s{"kot", "pies"};
    auto m = s.find("ala ma kota i psa", 0);
    println("{} {} {}", m->pattern, m->begin, m->end);
    println("{}", s.find("ala ma kota", 8).has_value());
}
```

Output:

```text
0 7 10
false
```

## See also

- [all](all.md): every occurrence
- [literal_match](../literal_match.md)
- [sgcl::txt::multi_searcher](README.md)
