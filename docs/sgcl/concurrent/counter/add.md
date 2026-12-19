[sgcl](../../README.md) › [concurrent](../README.md) › [counter](README.md)

# sgcl::concurrent::counter::add

```cpp
void add(int64_t n = 1) noexcept;
```

Adds `n` to the count; a negative `n` subtracts. Before the cells exist the add is a compare-exchange on the one
word; the first one that loses it to another thread's makes the cells, and every add after it goes to the cell of
the thread.

The count wraps in two's complement past `INT64_MAX` and `INT64_MIN`, as `atomic<int64_t>::fetch_add` does:
`add(INT64_MAX)` and then `add(1)` leave −9223372036854775808, `INT64_MIN`. The sum is computed in `uint64_t`, so
no add overflows a signed integer.

## Parameters

| Parameter | Description |
|---|---|
| `n` | what is added, 1 by default |

## Return value

None.

## Complexity

Constant: a compare-exchange, or a relaxed atomic add on the thread's cell.

## Exceptions

None.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::counter c;
    c.add();
    c.add(41);
    c.add(-2);
    println("{}", c.value());
}
```

Output:

```text
40
```

## See also

- [sub](sub.md), [operator+=](operator_arith.md), [operator++](operator_inc.md): the same add
- [sgcl::concurrent::counter](README.md)
