[sgcl](../../README.md) › [core](../README.md) › [default_accessor](README.md)

# sgcl::default_accessor\<T\>::offset

```cpp
constexpr data_handle_type offset(data_handle_type p, size_t i) const noexcept;
```

The handle of element `i` of `p`: `p + i`, what a part of a view starts at.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the pointer |
| `i` | the offset |

## Return value

`p + i`.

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
    int x[3] = {1, 2, 3};
    default_accessor<int> a;
    println("{}", *a.offset(x, 1));
}
```

Output:

```text
2
```

## See also

- [sgcl::default_accessor\<T\>](README.md)
