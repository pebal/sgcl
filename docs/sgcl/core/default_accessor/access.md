[sgcl](../../README.md) › [core](../README.md) › [default_accessor](README.md)

# sgcl::default_accessor\<T\>::access

```cpp
constexpr reference access(data_handle_type p, size_t i) const noexcept;
```

The element `i` of `p`: `p[i]`.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the pointer |
| `i` | the offset |

## Return value

`p[i]`.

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
    a.access(x, 2) = 30;
    println("{}", x[2]);
}
```

Output:

```text
30
```

## See also

- [sgcl::default_accessor\<T\>](README.md)
