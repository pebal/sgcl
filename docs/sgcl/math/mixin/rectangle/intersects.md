[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md) › [rectangle](README.md)

# sgcl::math::mixin::rectangle\<D\>::intersects

```cpp
constexpr bool intersects(const D& r) const noexcept;
```

Whether the two rectangles share a point. They are half-open, so two that only touch — one's right edge the other's
left — share none, as two tiles side by side do not overlap. An empty rectangle intersects nothing. The part they
share is the class's `intersection`.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the other rectangle, of the same class |

## Return value

`true` when neither is empty and they overlap in both directions.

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
    math::rect a(0, 0, 10, 10);
    println("{} {}", a.intersects(math::rect(9, 9, 5, 5)), a.intersects(math::rect(10, 0, 5, 5)));
    println("{}", a.intersects(math::rect(5, 5, 0, 0)));

    math::int_rect tile(0, 0, 256, 256);
    math::int_rect dirty(250, 100, 20, 20);
    math::int_rect both = tile.intersection(dirty);
    println("{} {} {} {}", tile.intersects(dirty), both.x, both.width, both.height);
}
```

Output:

```text
true false
false
true 250 6 20
```

## See also

- [contains](contains.md): whether one lies wholly inside the other
- [sgcl::math::mixin::rectangle\<D\>](README.md)
