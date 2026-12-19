[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md) › [mat](README.md)

# sgcl::math::mixin::mat\<D\>::data

```cpp
const float* data() const noexcept;
```

The address of the matrix's floats, column after column with no gap: nine for a [mat3](../../mat3.md), sixteen for
a [mat4](../../mat4.md), in the order `glUniformMatrix4fv` takes without transposing and a buffer of a `mat4` or a
`float4x4` holds. A `mat3` is packed: a uniform buffer of std140 and Metal's `float3x3` give each column four floats,
which the program writes itself.

## Parameters

None.

## Return value

A pointer to the first float of the first column, valid while the matrix is; the floats are the matrix's own, not
a copy.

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
    math::mat4 move = math::mat4::translation({7, 8, 9});
    const float* floats = move.data();  // the last column: the move
    println("{} {} {} {}", floats[12], floats[13], floats[14], floats[15]);
    println("{} {}", math::mat3().data()[4], math::mat3().data()[5]);
}
```

Output:

```text
7 8 9 1
1 0
```

## See also

- [identity](identity.md): the identity matrix
- [sgcl::math::mixin::mat\<D\>](README.md)
