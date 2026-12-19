[sgcl](../../README.md) › [async](../README.md) › [circuit_breaker](README.md)

# sgcl::async::circuit_breaker::allows

```cpp
bool allows() const noexcept;
```

Checks whether a call would go through now: closed, or half-open with a trial call left, or open with `open_for`
passed (the next call is a trial). The look takes no trial call: a call made after it may still be refused by the
calls of other threads.

## Parameters

None.

## Return value

`true` when a call would go through now.

## Complexity

Constant: atomic loads, and a read of the clock when open.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::manual_clock clock;
    clock.install();
    async::circuit_breaker b({.open_for = 1s});
    println("{}", b.allows());
    b.trip();
    println("{}", b.allows());
    clock.advance(1s);
    println("{}", b.allows());
}
```

Output:

```text
true
false
true
```

## See also

- [state](state.md): the state itself
- [sgcl::async::circuit_breaker](README.md)
