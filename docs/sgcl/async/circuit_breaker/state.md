[sgcl](../../README.md) › [async](../README.md) › [circuit_breaker](README.md)

# sgcl::async::circuit_breaker::state

```cpp
circuit_state state() const noexcept;
```

The state of the circuit: [closed, open or half-open](../circuit_state.md). An open circuit whose `open_for` has passed
reads open until a call makes it half-open.

## Parameters

None.

## Return value

The state at the moment of the look.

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
    async::circuit_breaker b;
    println("{}", b.state() == async::circuit_state::closed);
    b.trip();
    println("{}", b.state() == async::circuit_state::open);
}
```

Output:

```text
true
true
```

## See also

- [allows](allows.md): whether a call would go through
- [sgcl::async::circuit_breaker](README.md)
