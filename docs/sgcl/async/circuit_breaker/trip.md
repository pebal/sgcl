[sgcl](../../README.md) › [async](../README.md) › [circuit_breaker](README.md)

# sgcl::async::circuit_breaker::trip

```cpp
void trip() const;
```

Opens the circuit now, for `open_for` from now, whatever the window says: a service the program knows is down (a
health check failed, a maintenance window). A breaker open already starts its `open_for` again.

## Parameters

None.

## Return value

None.

## Complexity

Constant: the lock, a read of the clock and the state's change.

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
    auto r = b.call([] { return 1; });
    println("{}", r.has_value());
}
```

Output:

```text
false
```

## See also

- [reset](reset.md): the circuit closed by hand
- [sgcl::async::circuit_breaker](README.md)
