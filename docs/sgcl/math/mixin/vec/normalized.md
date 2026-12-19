[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md) › [vec](README.md)

# sgcl::math::mixin::vec\<D\>::normalized

```cpp
D normalized() const noexcept;
```

The vector of length one in the same direction, the vector divided by its [length](length.md): GLSL's and glm's
`normalize(v)`. A vector whose length is not above zero — the zero vector, or one with a NaN component — is returned
as it is, so the zero vector stays zero rather than becoming NaN. The result is of the class it is called on.

## Parameters

None.

## Return value

The unit vector; the vector itself when its length is 0 or NaN. A vector whose squared length overflows `float` (a
component beyond about 1.8·10¹⁹) has an infinite length and is divided by it: its finite components become zero.

## Complexity

Constant: [length](length.md) and a division of each component.

## Exceptions

None.

## Notes

A [quaternion](../../quaternion.md) normalizes zero to the identity, a rotation; a vector keeps zero, a quantity.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::vec2 d = math::vec2(3, 4).normalized();
    println("{} {} {}", d.x, d.y, d.length());
    math::vec3 up = math::vec3(0, 5, 0).normalized();
    println("{} {} {}", up.x, up.y, up.z);
    println("{}", math::vec4().normalized() == math::vec4());
}
```

Output:

```text
0.6 0.8 1
0 1 0
true
```

## See also

- [length](length.md): what it divides by
- [sgcl::math::mixin::vec\<D\>](README.md)
