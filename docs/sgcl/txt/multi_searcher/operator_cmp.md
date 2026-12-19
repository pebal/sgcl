[sgcl](../../README.md) › [txt](../README.md) › [multi_searcher](README.md)

# sgcl::txt::operator== (sgcl::txt::multi_searcher)

```cpp
friend bool operator==(const multi_searcher& a, const multi_searcher& b) noexcept;
```

Whether two searchers share one automaton: a copy and the searcher it was copied from are equal, two searchers built
from the same patterns are not, nor two searchers of no patterns made apart. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the searchers compared |

## Return value

`true` when the two hold the same automaton.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::multi_searcher a{"he", "she"};
    txt::multi_searcher b = a;
    txt::multi_searcher c{"he", "she"};
    println("{} {} {}", a == b, a == c, txt::multi_searcher() == txt::multi_searcher());
}
```

Output:

```text
true false false
```

## See also

- [(constructor)](multi_searcher.md): a copy shares the automaton
- [sgcl::txt::multi_searcher](README.md)
