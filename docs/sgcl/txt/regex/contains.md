[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::contains

```cpp
bool contains(string_view text) const;
```

Checks whether the pattern matches somewhere in the text: Go's `MatchString`, `std::regex_search` without the
results. Where the groups and the place are not wanted it is cheaper than [find](find.md): only the edges of the
whole match are followed.

The text is only read, so it is taken as a [string_view](../../core/aliases.md), the standard's view, and read where
it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. A
null pointer and an array without a NUL are not texts here, as for `std::string_view`. A string or a slice passed
costs no barrier at the call: its data and size are read.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |

## Return value

`true` when the pattern matches some part of the text, the empty part included, `false` otherwise.

## Complexity

Linear in the length of the text times the length of the pattern.

## Exceptions

`std::logic_error` on an empty regex (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex word("\\bkot\\b");
    println("{} {}", word.contains("Ala ma kota"), word.contains("a kot ma Alę"));
}
```

Output:

```text
false true
```

## See also

- [full_match](full_match.md): whether the whole text matches
- [find](find.md): the first match, with its place and its groups
- [sgcl::txt::regex](README.md)
