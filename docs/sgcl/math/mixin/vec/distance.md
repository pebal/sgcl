[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md) › [vec](README.md)

# sgcl::math::mixin::vec\<D\>::distance

```cpp
float distance(const D& v) const noexcept;
```

The distance between two vectors taken as points, the [length](length.md) of their difference, `(*this - v).length()`:
GLSL's and glm's `distance(a, b)`. Both are of one class: `vec2(1, 0).distance(vec3())` does not compile, and a
vector in braces, `a.distance({0, 0})`, is of `a`'s class.

## Parameters

| Parameter | Description |
|---|---|
| `v` | the other vector, of the same class |

## Return value

The length of the difference; 0 for two equal vectors.

## Complexity

Constant: a subtraction and [length](length.md).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::vec2 home(1, 1);
    math::vec2 shop(4, 5);
    println("{} {}", home.distance(shop), shop.distance(home));
    println("{}", math::vec3(1, 2, 2).distance({0, 0, 0}));
}
```

Output:

```text
5 5
3
```

## See also

- [length](length.md): the length of one vector
- [sgcl::math::mixin::vec\<D\>](README.md)
