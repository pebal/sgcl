[sgcl](../../README.md) › [async](../README.md) › [circuit_breaker](README.md)

# sgcl::async::circuit_breaker::circuit_breaker

```cpp
explicit circuit_breaker(circuit_options options = {});    // (1)
circuit_breaker(const circuit_breaker& other) noexcept;    // (2)
circuit_breaker(circuit_breaker&& other) noexcept;         // (3)
```

1. A breaker with the [options](../circuit_options.md), closed, its window empty.
- (2–3) The same breaker as `other`: a copy of its word. A move copies the word too, and `other` stays the same
  breaker.

## Parameters

| Parameter | Description |
|---|---|
| `options` | the thresholds, the window, the times and the callback of the breaker |
| `other` | the breaker shared |

## Complexity

- (1) Linear in `window`: the state and the ring of outcomes.
- (2–3) Constant.

## Exceptions

- (1) `invalid_argument` when `window` or `half_open_calls` is 0, or `half_open_calls` is over 16777215.
- (2–3) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::circuit_breaker a;
    async::circuit_breaker b({.failure_rate = 0.25, .window = 20, .open_for = 5s});
    async::circuit_breaker c = b;
    println("{} {} {}", a.options().window, b.options().window, b == c);
}
```

Output:

```text
100 20 true
```

## See also

- [circuit_options](../circuit_options.md): what the options say
- [sgcl::async::circuit_breaker](README.md)
