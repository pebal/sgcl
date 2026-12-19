[sgcl](../../README.md) › [io](../README.md) › [progress](README.md)

# sgcl::io::progress::set_total

```cpp
void set_total(uint64_t total) noexcept;
```

Sets the total, once it is known (a response's length after its headers); 0 makes it not known again.

## Parameters

| Parameter | Description |
|---|---|
| `total` | the total |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::progress bar;
    bar.set_total(1 << 20);
    println("{}", bar.total());
}
```

Output:

```text
1048576
```

## See also

- [total](total.md)
- [sgcl::io::progress](README.md)
