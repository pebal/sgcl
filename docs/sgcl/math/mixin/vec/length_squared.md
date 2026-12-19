[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md) › [vec](README.md)

# sgcl::math::mixin::vec\<D\>::length_squared

```cpp
constexpr float length_squared() const noexcept;
```

The square of the vector's length, its `dot` with itself: the sum of the squares of the components, with no square
root. Lengths compare as their squares do, so `v.length_squared() < r * r` asks whether `v` is shorter than `r`
without the root that [length](length.md) takes. `constexpr`: a constant vector's is known at compile time.

## Parameters

None.

## Return value

The sum of the squares of the components, in `float`; infinity when it passes the largest `float` (a component
beyond about 1.8·10¹⁹), NaN when a component is NaN.

## Complexity

Constant: one multiplication a component.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    constexpr float squared = math::vec2(3, 4).length_squared();
    println("{}", squared);

    math::vec3 player(1, 0, 2);
    math::vec3 enemy(4, 0, 6);
    float reach = 6;
    println("{}", (enemy - player).length_squared() < reach * reach);
}
```

Output:

```text
25
true
```

## See also

- [length](length.md): the length itself
- [distance](distance.md): the length of a difference
- [sgcl::math::mixin::vec\<D\>](README.md)
