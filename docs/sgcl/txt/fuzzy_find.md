[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::fuzzy_find

```cpp
optional<fuzzy_match> fuzzy_find(string_view pattern, string_view text,
                                 const fuzzy_options& o = {}) noexcept;
```

One pattern asked of one text, with the positions: `fuzzy_pattern(pattern, o).match(text)`. The text and the pattern
are taken as [fuzzy_score](fuzzy_score.md) takes them.

## Parameters

| Parameter | Description |
|---|---|
| `pattern` | the pattern |
| `text` | the text |
| `o` | how characters are compared |

## Return value

A [fuzzy_match](fuzzy_match.md), or nothing.

## Complexity

As [fuzzy_score](fuzzy_score.md).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto m = txt::fuzzy_find("fb", "foo_bar");
    println("{} {}", m->score, m->positions);
}
```

Output:

```text
56 [0, 4]
```

## See also

- [fuzzy_score](fuzzy_score.md)
- [fuzzy_pattern](fuzzy_pattern/README.md)
- [sgcl::txt](README.md)
