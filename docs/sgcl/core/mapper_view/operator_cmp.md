[sgcl](../../README.md) › [core](../README.md) › [mapper_view](README.md)

# sgcl::operator== (sgcl::mapper_view)

```cpp
friend bool operator==(const mapper_view& a, const mapper_view& b) noexcept;
```

Compares two views by their state: equal when one is a copy of the other (a copy shares the state, and a move is
a copy), or both are the type's default view. Two views made apart with the same entries are not equal. `!=` is
its negation. A hidden friend, found by the arguments' type.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the views compared |

## Return value

`true` when the two share one state.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct point {
    double x = 0;
};

int main() {
    auto a = mapper_view<point>({{"x", &point::x}});
    auto b = a;
    auto c = std::move(a);
    auto d = mapper_view<point>({{"x", &point::x}});
    println("{} {} {}", a == b, b == c, c == d);
}
```

Output:

```text
true true false
```

## See also

- [mapper_view](mapper_view.md): copies and moves
- [sgcl::mapper_view](README.md)
