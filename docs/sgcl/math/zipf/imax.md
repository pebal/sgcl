[sgcl](../../README.md) › [math](../README.md) › [zipf](README.md)

# sgcl::math::zipf::imax

```cpp
uint64_t imax() const noexcept;
```

The largest value the distribution was made with.

## Parameters

None.

## Return value

The largest value.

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
    println("{}", z.imax());
}
```

Output:

```text
10
```

## See also

- [(constructor)](zipf.md)
- [sgcl::math::zipf](README.md)
