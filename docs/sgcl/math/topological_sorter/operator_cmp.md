[sgcl](../../README.md) › [math](../README.md) › [topological_sorter](README.md)

# sgcl::math::operator==, operator!= (sgcl::math::topological_sorter)

```cpp
friend bool operator==(const topological_sorter& a, const topological_sorter& b) noexcept;
```

Checks whether `a` and `b` are handles of the same sorter: copies of one handle, which hand out and take back the
nodes together, not two sorters made by two calls of [of](of.md), which go on apart. `a != b` is `!(a == b)`,
rewritten by the compiler.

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
    math::topological_sorter s = math::topological_sorter::of(g).value();
    math::topological_sorter copy = s;
    math::topological_sorter other = math::topological_sorter::of(g).value();
    println("{} {} {}", s == copy, s == other, s != other);
}
```

Output:

```text
true false true
```

## See also

- [of](of.md)
- [sgcl::math::topological_sorter](README.md)
