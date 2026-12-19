[sgcl](../../README.md) › [async](../README.md) › [barrier](README.md)

# sgcl::async::barrier::expected

```cpp
size_t expected() const noexcept;
```

The participants the current phase waits for: `n` of the constructor less the drops so far. The arrivals of the phase
are not taken off.

## Parameters

None.

## Return value

The participants of the current phase.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::barrier b(4);
    println("{}", b.expected());
    b.arrive_and_drop();
    println("{}", b.expected());
}
```

Output:

```text
4
3
```

## See also

- [arrive_and_drop](arrive_and_drop.md): one participant fewer
- [sgcl::async::barrier](README.md)
