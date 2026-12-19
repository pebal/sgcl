[sgcl](../../README.md) › [io](../README.md) › [progress](README.md)

# sgcl::io::progress::done

```cpp
uint64_t done() const noexcept;
```

Returns the count done.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::progress bar(10);
    bar.add(3);
    println("{}", bar.done());
}
```

Output:

```text
3
```

## See also

- [total](total.md)
- [sgcl::io::progress](README.md)
