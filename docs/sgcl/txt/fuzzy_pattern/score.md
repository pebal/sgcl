[sgcl](../../README.md) › [txt](../README.md) › [fuzzy_pattern](README.md)

# sgcl::txt::fuzzy_pattern::score

```cpp
optional<int> score(string_view text) const;
```

How well the text matches: the score of the best placement of the pattern's characters in it, in order (the rules on the [class's page](README.md)), or nothing when they are not all there in that order. An empty pattern scores 0 in any text. A text that does not hold the pattern's characters in order is refused in one pass before any alignment.

The text is only read, so it is taken as a [string_view](../../core/aliases.md), the standard's view, and read where
it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. A
null pointer and an array without a NUL are not texts here, as for `std::string_view`. A string or a slice passed
costs no barrier at the call: its data and size are read.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 (a byte that is not is a code point of its own) |

## Return value

The score, higher for a better match, or nothing.

## Complexity

Linear in the length of the text times the length of the pattern.

## Exceptions

`std::logic_error` on an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::fuzzy_pattern p("fb");
    println("{} {} {}", *p.score("foo_bar"), *p.score("fabric"), p.score("bar").has_value());
}
```

Output:

```text
56 49 false
```

## See also

- [match](match.md): where, too
- [sgcl::txt::fuzzy_pattern](README.md)
