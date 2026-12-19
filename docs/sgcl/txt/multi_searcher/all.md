[sgcl](../../README.md) › [txt](../README.md) › [multi_searcher](README.md)

# sgcl::txt::multi_searcher::all

```cpp
vector<literal_match> all(string_view text) const noexcept;
```

Every occurrence, left to right, never overlapping: each [find](find.md) starts where the occurrence before it ends. After an occurrence of an empty pattern, a longer pattern may still start at the same place, and the empty one is next found a code point on.

The text is any text, as [find](find.md) takes it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, bytes (UTF-8 found in UTF-8 starts on a character) |

## Return value

The occurrences, in the order they stand in the text.

## Complexity

Linear in the length of the text, which is read once for all the occurrences.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::multi_searcher vars{"{name}", "{city}"};
    for (auto m : vars.all("{name} z {city}, {name}")) {
        println("{} {}", m.pattern, m.begin);
    }
}
```

Output:

```text
0 0
1 9
0 17
```

## See also

- [count](count.md)
- [replace](replace.md)
- [sgcl::txt::multi_searcher](README.md)
