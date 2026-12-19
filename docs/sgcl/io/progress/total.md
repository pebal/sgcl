[sgcl](../../README.md) › [io](../README.md) › [progress](README.md)

# sgcl::io::progress::total

```cpp
uint64_t total() const noexcept;
```

Returns the total, 0 when it is not known.

## Parameters

None.

## Return value

The total.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::progress(77).total());
}
```

Output:

```text
77
```

## See also

- [set_total](set_total.md)
- [sgcl::io::progress](README.md)
