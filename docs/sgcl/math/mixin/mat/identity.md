[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md) › [mat](README.md)

# sgcl::math::mixin::mat\<D\>::identity

```cpp
static constexpr D identity() noexcept;
```

The identity matrix of the class, ones on the diagonal and zeros elsewhere: the transform that moves nothing, and
the start of a product of transforms. It is what the class's default constructor makes, `D()`, named for a
reader: `math::mat4::identity()`. `constexpr`: a constant of the program.

## Parameters

None.

## Return value

The identity, of the class it is called on.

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
    constexpr math::mat3 i = math::mat3::identity();
    println("{} {} {}", i(0, 0), i(0, 1), i(2, 2));

    math::mat4 model = math::mat4::identity();
    model *= math::mat4::translation({1, 2, 3});
    math::vec3 p = model.transform_point({0, 0, 0});
    println("{} {} {}", p.x, p.y, p.z);
    println("{}", math::mat4::identity() == math::mat4());
}
```

Output:

```text
1 0 1
1 2 3
true
```

## See also

- [data](data.md): the floats of a matrix
- [sgcl::math::mixin::mat\<D\>](README.md)
