[sgcl](../../README.md) › [concurrent](../README.md) › [counter](README.md)

# sgcl::concurrent::counter::sub

```cpp
void sub(int64_t n = 1) noexcept;
```

Subtracts `n` from the count: [add](add.md) of `n`'s negation in two's complement, computed in `uint64_t`. That is
`add(-n)` for every `n` but `INT64_MIN`, which is its own negation: `sub(INT64_MIN)` adds `INT64_MIN`, and on a
count of zero leaves −9223372036854775808. The count wraps as an add's does.

## Parameters

| Parameter | Description |
|---|---|
| `n` | what is subtracted, 1 by default |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::counter in_flight;
    in_flight.add(3);
    in_flight.sub();
    println("{}", in_flight.value());
}
```

Output:

```text
2
```

## See also

- [add](add.md): the add itself
- [sgcl::concurrent::counter](README.md)
