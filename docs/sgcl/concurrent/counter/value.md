[sgcl](../../README.md) › [concurrent](../README.md) › [counter](README.md)

# sgcl::concurrent::counter::value

```cpp
int64_t value() const noexcept;
```

The sum of the adds: the one word and every cell, read one after the other. While other threads add it is the sum at
no single moment, a count between the one before the first read and the one after the last, as `LongAdder.sum()`;
once the adds have ended it is exact. The sum wraps in two's complement as the adds do, computed in `uint64_t`: cells
whose counts pass `INT64_MAX` together give the count an `int64_t` that wrapped would hold, not an overflow.

## Parameters

None.

## Return value

The count.

## Complexity

Linear in the cells, at most 64.

## Exceptions

None.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <thread>

using namespace sgcl;

int main() {
    concurrent::counter c;
    auto count = [&c] {
        for (int i : range(1000)) {
            c.add();
        }
    };
    std::thread a(count);
    std::thread b(count);
    a.join();
    b.join();
    println("{}", c.value());
}
```

Output:

```text
2000
```

## See also

- [reset](reset.md): the sum taken and cleared
- [sgcl::concurrent::counter](README.md)
