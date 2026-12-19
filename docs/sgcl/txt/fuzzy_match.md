[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::fuzzy_match

```cpp
#include <sgcl/txt/fuzzy.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct fuzzy_match {
        int score = 0;
        vector<size_t> positions;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::fuzzy_match` is a pattern found in a text by [fuzzy_pattern::match](fuzzy_pattern/match.md) and
[fuzzy_find](fuzzy_find.md): how well, and where — the byte of the text at which each character of the pattern was
matched, ascending, one a character of the pattern, so that a list can highlight them.

## Member objects

| Field | Description |
|---|---|
| `score` | the score of the placement, higher for a better match; 0 by default |
| `positions` | the byte of the text of each matched character, ascending; empty by default and for an empty pattern |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string name = "getName";
    txt::fuzzy_match m = *txt::fuzzy_find("gN", name);
    std::string marked;
    for (size_t i = 0, k = 0; i < name.size(); ++i) {
        bool hit = k < m.positions.size() && m.positions[k] == i;
        marked += hit ? "[" + std::string(1, name[i]) + "]" : std::string(1, name[i]);
        k += hit;
    }
    println("{} {}", m.score, marked);
}
```

Output:

```text
55 [g]et[N]ame
```

## See also

- [fuzzy_pattern](fuzzy_pattern/README.md)
- [sgcl::txt](README.md)
