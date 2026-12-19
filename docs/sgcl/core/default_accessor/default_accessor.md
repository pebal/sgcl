[sgcl](../../README.md) › [core](../README.md) › [default_accessor](README.md)

# sgcl::default_accessor\<T\>::default_accessor

```cpp
constexpr default_accessor() noexcept = default;                  // (1)
template<class OtherT>
constexpr default_accessor(default_accessor<OtherT>) noexcept;    // (2)
```

1. The accessor (it holds nothing).
2. From the accessor of another element type whose pointers convert to `T*` as arrays do: `int` to `const int`.

## Parameters

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    default_accessor<int> a;
    default_accessor<const int> c = a;
    int x[2] = {5, 6};
    println("{}", c.access(x, 1));
}
```

Output:

```text
6
```

## See also

- [sgcl::default_accessor\<T\>](README.md)
