[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::throttle

```cpp
#include <sgcl/async/debounce.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class throttle
    : public mixin::pacer<throttle> {
    public:
        using families = sgcl::families<family::pacer>;

        friend bool operator==(const throttle& a, const throttle& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::throttle` thins calls to at most one a period: a [call](operator_call.md) when the period is free runs
the function at once and starts a period; the calls inside it are folded into one at its end. lodash's `throttle`
with its defaults, leading and trailing: a redraw at most once a frame that still draws the last state, progress
reported once a second whatever the rate of the events. A [debounce](../debounce/README.md) is the trailing call
alone, after the calls stop; a [rate_limiter](../rate_limiter/README.md) makes callers wait their turn rather than
folding their calls into one.

The state is the debounce's: the end of the period, a count of the calls and of the ones the function covered, and
whether a timer task runs. A call that finds the period free takes it with a compare-exchange and starts the function
in a task; one that finds it taken counts itself and starts the timer task when none runs, which sleeps to the
period's end and runs the function once for every call made meanwhile. The function runs in a task on the scheduler,
never in the caller.

## Rules

- A throttle is a handle: one word, a tracked word to its state, which copies share; [operator==](operator_cmp.md)
  says whether two are the same ([README: Handles](../README.md#handles)). Any thread or task may call it.
- A throttle takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<async::throttle>` and `atomic_ref<async::throttle>`, compared by identity.
- The function is a function of no arguments, or a coroutine function, whose task is awaited; what it throws goes to
  [on_unhandled](../on_unhandled.md), and the throttle goes on: under a handler that returns, the next call runs the
  function as before. So does the `std::system_error` of a timer whose thread cannot be started: the trailing call
  pending waits for the next call, which runs it or starts a timer again. A run of the function may overlap the next
  when it takes longer than the period.
- A stop of the token given to the constructor drops the trailing call pending and ends the timer; a call after it
  does nothing.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](throttle.md) | makes a throttle of a function and a period |
| [operator==](operator_cmp.md) | checks whether two throttles are the same |

#### Operations

| Function | Description |
|---|---|
| [operator()](operator_call.md) | a call: the function now when the period is free, else once at its end |

#### From async::mixin::pacer

The look at the call that waits and its drop, the same in a debounce and a throttle
([mixin::pacer](../mixin/pacer/README.md)).

| Function | Description |
|---|---|
| [pending](../mixin/pacer/pending.md) | checks whether a trailing call waits for the end of the period |
| [cancel](../mixin/pacer/cancel.md) | drops the trailing call pending |

## Complexity

A call: an atomic add and a look at the period; a compare-exchange and a task for a leading call, the start of the
timer task for the first trailing call of a period.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::manual_clock clock;
    clock.install();
    atomic<int> draws = 0;
    async::event both;
    async::throttle redraw(16ms, [&draws, both] {
        if (++draws == 2) {
            both.set();
        }
    });
    for (int event : range(100)) {
        redraw();          // a hundred events within one frame
    }
    clock.advance(16ms);   // the frame's end: the trailing draw
    both.wait();
    println("{} events, {} draws", 100, draws.load());
}
```

Output:

```text
100 events, 2 draws
```

## See also

- [debounce](../debounce/README.md): one call after the calls stop
- [rate_limiter](../rate_limiter/README.md): callers that wait their turn
- [every](../every.md): a call every period
- [family::pacer](../family/pacer.md),
  [mixin::pacer](../mixin/pacer/README.md): the family it declares and its provider
