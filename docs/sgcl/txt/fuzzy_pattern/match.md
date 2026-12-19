[sgcl](../../README.md) › [txt](../README.md) › [fuzzy_pattern](README.md)

# sgcl::txt::fuzzy_pattern::match

```cpp
optional<fuzzy_match> match(string_view text) const;
```

The score and the positions of the best placement: the byte of the text at which each character of the pattern was matched, one a character of the pattern, ascending — what a list highlights. Past 2^20 for the pattern's length times the text's, the positions are those of the leftmost placement and the score still the best one's.

The text is any text, as [score](score.md) takes it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 (a byte that is not is a code point of its own) |

## Return value

A [fuzzy_match](../fuzzy_match.md), or nothing when the pattern's characters are not all in the text in order.

## Complexity

As [score](score.md).

## Exceptions

`std::logic_error` on an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto m = txt::fuzzy_pattern("od").match("Łódź");
    println("{} {}", m->score, m->positions);
}
```

Output:

```text
37 [2, 4]
```

## See also

- [score](score.md)
- [fuzzy_match](../fuzzy_match.md)
- [sgcl::txt::fuzzy_pattern](README.md)
