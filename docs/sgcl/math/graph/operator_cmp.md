[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::operator==, operator!= (sgcl::math::graph)

```cpp
friend bool operator==(const graph& a, const graph& b) noexcept;
```

Checks whether `a` and `b` are handles of the same graph: copies of one handle, which share its nodes and edges, not
two graphs made apart or a graph and its [clone](clone.md), however equal their nodes and edges. `a != b` is
`!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one state; `false` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::graph g;
    g.add("app", {"db"});
    math::graph copy = g;
    math::graph twin = g.clone();
    println("{} {} {}", g == copy, g == twin, g != twin);
}
```

Output:

```text
true false true
```

## See also

- [clone](clone.md)
- [sgcl::math::graph](README.md)
