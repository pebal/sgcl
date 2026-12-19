[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md) › [rectangle](README.md)

# sgcl::math::mixin::rectangle\<D\>::contains

```cpp
constexpr bool contains(const D& r) const noexcept;
```

Whether `r` lies wholly inside this rectangle: its left and top edges not before this one's, its right and bottom
edges not past this one's. A rectangle contains itself. An empty rectangle lies inside none, and none lies inside an
empty one. The point form, `contains(const point&)` of a [rect](../../rect.md) and `contains(const int_point&)` of
an [int_rect](../../int_rect.md), is the class's own, beside this one in the same overload set.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the other rectangle, of the same class |

## Return value

`true` when neither is empty and `r` lies within this one's edges.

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
    math::rect page(0, 0, 210, 297);
    println("{} {}", page.contains(math::rect(20, 20, 170, 257)),
            page.contains(math::rect(200, 0, 20, 10)));
    println("{} {}", page.contains(page), page.contains(math::rect(10, 10, 0, 5)));

    math::int_rect screen(0, 0, 1920, 1080);
    println("{} {}", screen.contains(math::int_rect(1900, 1000, 20, 80)),
            screen.contains(math::int_point(1920, 0)));
}
```

Output:

```text
true false
true false
true false
```

## See also

- [intersects](intersects.md): whether two share a point
- [sgcl::math::mixin::rectangle\<D\>](README.md)
