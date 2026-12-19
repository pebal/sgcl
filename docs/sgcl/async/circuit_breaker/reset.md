[sgcl](../../README.md) › [async](../README.md) › [circuit_breaker](README.md)

# sgcl::async::circuit_breaker::reset

```cpp
void reset() const;
```

Closes the circuit and clears the window: the calls let through before are not counted when they end. A breaker that
is closed already gets an empty window.

## Parameters

None.

## Return value

None.

## Complexity

Constant: the lock, and the state's change.

## Exceptions

What the `on_change` of the options throws when the state changes.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::circuit_breaker b;
    b.trip();
    b.reset();
    println("{}", b.state() == async::circuit_state::closed);
}
```

Output:

```text
true
```

## See also

- [trip](trip.md): the circuit opened by hand
- [sgcl::async::circuit_breaker](README.md)
