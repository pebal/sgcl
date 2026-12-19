[sgcl](../../README.md) › [math](../README.md) › [zipf](README.md)

# sgcl::math::zipf::v

```cpp
double v() const noexcept;
```

The offset the distribution was made with.

## Parameters

None.

## Return value

The offset.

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
    math::zipf z(1.5, 2, 10);
    println("{}", z.v());
}
```

Output:

```text
2
```

## See also

- [(constructor)](zipf.md)
- [sgcl::math::zipf](README.md)
