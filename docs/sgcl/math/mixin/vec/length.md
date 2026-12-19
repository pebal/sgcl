[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md) › [vec](README.md)

# sgcl::math::mixin::vec\<D\>::length

```cpp
float length() const noexcept;
```

The Euclidean length of the vector, the square root of [length_squared](length_squared.md): GLSL's and glm's
`length(v)`. The square is not scaled first, so a vector with a component beyond about 1.8·10¹⁹ has an infinite
length; [norm](../../norm.md) is the form without overflow, over a span of doubles.

## Parameters

None.

## Return value

The length, 0 for the zero vector; infinity when the square passes the largest `float`, NaN when a component is
NaN.

## Complexity

Constant: [length_squared](length_squared.md) and one square root.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{} {} {}", math::vec2(3, 4).length(), math::vec3(2, 3, 6).length(),
            math::vec4(1, 1, 1, 1).length());
    println("{}", math::vec2().length());
}
```

Output:

```text
5 7 2
0
```

## See also

- [length_squared](length_squared.md): the square, no root
- [normalized](normalized.md): the vector divided by its length
- [sgcl::math::mixin::vec\<D\>](README.md)
