[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::circuit_breaker

```cpp
#include <sgcl/async/circuit_breaker.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class circuit_breaker {
    public:
        friend bool operator==(const circuit_breaker& a, const circuit_breaker& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::circuit_breaker` stops calls to a service that is failing for a while, instead of letting them pile up
on it: resilience4j's `CircuitBreaker`, Go's `sony/gobreaker`, Polly's in .NET. [call](call.md) runs a function
through it. Closed, every call goes through and its outcome, a failure or a success, slow or not, is counted in a
window of the last calls; when the share of failures, or of slow calls, reaches its threshold once the window holds
a minimum of calls, the circuit opens. Open, every call is refused at once with [circuit_open](../circuit_open/README.md),
without calling anything, until `open_for` has passed; then it is half-open and lets a few trial calls through: all of
them succeeding closes it again, any of them failing opens it for another `open_for`. A [retry](../retry.md) around
the calls spaces the attempts at a service that fails now and then; the breaker stops the attempts at one that is
down.

The state, its generation and the trial calls of the half-open state are one atomic word that every call reads without a
lock; a trial is a compare-exchange of that word, so it is taken only in the period its caller read. The window is a
ring of the last outcomes with the counts of the failures and the slow calls beside it, under a small lock taken once at
the end of a call, as gobreaker and resilience4j take theirs. A call carries the generation of the state it was let
through in, so the outcome of a call that ends after the state changed (a call let through closed that fails after the
circuit opened) is not counted. The time is the library's clock: a [manual_clock](../manual_clock/README.md) moves
`open_for` in a test.

## Rules

- A circuit breaker is a handle: one word, a tracked word to its state, which copies share;
  [operator==](operator_cmp.md) says whether two are the same ([README: Handles](../README.md#handles)).
- Any number of threads and tasks call through one breaker at once.
- A failure is an `expected` holding an error, an exception (counted, then rethrown to the caller), or what the
  predicate given to [call](call.md) says of the result. A refused call is neither a failure nor a success.
- The open state ends at the first call after `open_for`, which is the first trial: no timer runs for it.
- `on_change` of the options is told of every change of state, outside the lock, on the thread whose call made it.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](circuit_breaker.md) | makes a breaker with its options |
| [operator==](operator_cmp.md) | checks whether two breakers are the same |

#### Operations

| Function | Description |
|---|---|
| [call](call.md) | calls a function through the breaker, or refuses it |
| [reset](reset.md) | closes the circuit and clears the window |
| [trip](trip.md) | opens the circuit now |

#### Observers

| Function | Description |
|---|---|
| [state](state.md) | the state of the circuit |
| [allows](allows.md) | checks whether a call would go through now |
| [options](options.md) | the options it was made with |

## Complexity

A call through a closed circuit: one atomic load before the call, the clock read twice when slow calls are counted,
and the lock for an update of the ring after it. A refused call: one atomic load and, when open, a read of the clock.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

struct down {
    string message() const {
        return "connection refused";
    }
};

expected<int, down> fetch(int i) {
    if (i < 6) {
        return unexpected(down());  // the service is down for the first six calls
    }
    return i;
}

int main() {
    async::manual_clock clock;
    clock.install();
    async::circuit_breaker service({.window = 4, .minimum_calls = 4, .open_for = 10s});
    for (int i : range(10)) {
        if (i == 8) {
            clock.advance(10s);  // the service is back, and the circuit's time is up
        }
        auto r = service.call([i] { return fetch(i); });
        if (!r) {
            println("{}: refused", i);
        } else if (!*r) {
            println("{}: failed", i);
        } else {
            println("{}: {}", i, **r);
        }
    }
}
```

Output:

```text
0: failed
1: failed
2: failed
3: failed
4: refused
5: refused
6: refused
7: refused
8: 8
9: 9
```

## See also

- [circuit_options](../circuit_options.md): the thresholds, the window and the times
- [circuit_state](../circuit_state.md): closed, open, half-open
- [circuit_open](../circuit_open/README.md): the error of a refused call
- [retry](../retry.md): attempts spaced by a policy
- [rate_limiter](../rate_limiter/README.md): the pace of the calls rather than their outcome
