[sgcl](../README.md) › [async](README.md)

# sgcl::async::circuit_options

```cpp
#include <sgcl/async/circuit_breaker.h>   // or <sgcl/async.h>

namespace sgcl::async {
    struct circuit_options {
        double failure_rate = 0.5;
        double slow_rate = 1.0;
        duration slow_call = duration::zero();
        size_t window = 100;
        size_t minimum_calls = 10;
        duration open_for = 30s;
        size_t half_open_calls = 1;
        function<void(circuit_state)> on_change;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::circuit_options` is how a [circuit_breaker](circuit_breaker/README.md) judges the calls: the thresholds,
the window of calls they are measured over, how long the circuit stays open and how many trial calls the half-open
state lets through. resilience4j's defaults: half of the last hundred calls failing opens the circuit for thirty
seconds. Filled by designated initializers: `{.failure_rate = 0.25, .open_for = 10s}`.

## Member objects

| Member | Description |
|---|---|
| `failure_rate` | the share of failures among the calls of the window that opens the circuit. 0.5 by default |
| `slow_rate` | the share of slow calls that opens it. 1.0 by default: every call of the window slow |
| `slow_call` | a call that takes longer is slow; zero, the default, counts no call slow |
| `window` | the last calls the shares are measured over, at least 1. 100 by default |
| `minimum_calls` | the calls the window holds before the shares are judged. 10 by default |
| `open_for` | how long the circuit stays open before the next call is a trial. 30 s by default |
| `half_open_calls` | the trial calls of the half-open state, at least 1 and at most 16777215: all of them succeeding close the circuit, one failing opens it. 1 by default |
| `on_change` | told of every change of state, outside the lock; empty, the default, for nothing |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::circuit_breaker b({.window = 2, .minimum_calls = 1, .open_for = 1s,
                              .on_change = [](async::circuit_state s) {
                                  println("now {}", s == async::circuit_state::open ? "open" : "not open");
                              }});
    b.call([]() -> expected<int, int> { return unexpected(1); });
}
```

Output:

```text
now open
```

## See also

- [circuit_breaker](circuit_breaker/README.md): the breaker the options make
- [circuit_state](circuit_state.md): the states `on_change` is told of
