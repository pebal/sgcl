[sgcl](../../README.md) › [concurrent](../README.md) › [counter](README.md)

# sgcl::concurrent::counter::reset

```cpp
int64_t reset() noexcept;
```

Takes the count and starts again from zero, Java's `sumThenReset`: each cell's count is taken with an exchange, so an
add that comes during the reset is counted either in what it returns or in the count after it, never lost and never
twice. What a metric reports per interval. The counts taken are summed as [value](value.md) sums them, wrapping in
two's complement.

## Parameters

None.

## Return value

The count taken.

## Complexity

Linear in the cells, at most 64.

## Exceptions

None.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::counter requests;
    requests += 120;
    println("{}", requests.reset());
    requests += 7;
    println("{} {}", requests.reset(), requests.value());
}
```

Output:

```text
120
7 0
```

## See also

- [value](value.md): the sum without the reset
- [sgcl::concurrent::counter](README.md)
