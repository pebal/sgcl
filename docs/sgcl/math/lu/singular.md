[sgcl](../../README.md) › [math](../README.md) › [lu](README.md)

# sgcl::math::lu::singular

```cpp
bool singular() const noexcept;
```

Whether a pivot came out exactly zero: A is singular, [solve](solve.md) and [inverse](inverse.md) refuse it and the
[determinant](determinant.md) is 0. A matrix singular only to working precision usually gets a tiny pivot instead of
a zero one and is not reported here; [rcond](rcond.md) near or below the machine epsilon says that.

## Parameters

None.

## Return value

`true` when a pivot is zero.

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
    math::lu exact(math::matrix{{1, 2}, {2, 4}});
    math::lu nearly(math::matrix{{1, 2}, {1, 2 + 1e-15}});
    println("{} {}", exact.singular(), nearly.singular());
    println("{:.1e}", nearly.rcond());
}
```

Output:

```text
true false
7.4e-17
```

## See also

- [rcond](rcond.md): how close to singular
- [lu](README.md)
