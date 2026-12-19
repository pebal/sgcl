[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::debounce

```cpp
#include <sgcl/async/debounce.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class debounce
    : public mixin::pacer<debounce> {
    public:
        using families = sgcl::families<family::pacer>;

        friend bool operator==(const debounce& a, const debounce& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::debounce` puts a call off until the calls stop coming: a [call](operator_call.md) starts a wait, a call
before the wait is over starts it again, and the function runs once, `wait` after the last call of a burst. lodash's
and RxJS's `debounce`: the search that asks the server once the typing pauses, the state saved after the last of a
series of changes, the reload after a burst of events from a source other than [io::watch](../../io/watch.md), whose
`coalesce` does it for files. The wait is the module's clock, so a [manual_clock](../manual_clock/README.md) drives it in
a test.

The state is one managed object: the deadline of the call pending and whether a timer task runs. A call stores the
deadline and starts the timer task only when none runs, so a burst of a million calls is a million stores and one
task; the timer sleeps until the deadline, sleeps again when a call moved it meanwhile, and runs the function when
it did not. The function runs in that task on the scheduler, never in the caller: a call returns at once whatever
the function costs. A call that comes while the function runs is a call of the next round.

## Rules

- A debounce is a handle: one word, a tracked word to its state, which copies share; [operator==](operator_cmp.md)
  says whether two are the same ([README: Handles](../README.md#handles)). Any thread or task may call it.
- A debounce takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<async::debounce>` and `atomic_ref<async::debounce>`, compared by identity.
- The function is a function of no arguments, or a coroutine function, whose task the timer awaits; what it throws
  goes to [on_unhandled](../on_unhandled.md), as a task nobody waits for, and the debounce goes on: under a handler
  that returns, the next call runs the function as before. So does the `std::system_error` of a timer whose thread
  cannot be started: the call pending waits for the next call, which starts a timer again.
- A stop of the token given to the constructor drops the call pending and ends the timer; a call after it does
  nothing.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](debounce.md) | makes a debounce of a function and a wait |
| [operator==](operator_cmp.md) | checks whether two debounces are the same |

#### Operations

| Function | Description |
|---|---|
| [operator()](operator_call.md) | a call: the function `wait` from now, unless another call comes first |

#### From async::mixin::pacer

The look at the call that waits and its drop, the same in a debounce and a throttle
([mixin::pacer](../mixin/pacer/README.md)).

| Function | Description |
|---|---|
| [pending](../mixin/pacer/pending.md) | checks whether a call waits for its time |
| [cancel](../mixin/pacer/cancel.md) | drops the call pending |

## Complexity

A call: a store, an atomic add and a look; the first of a round starts the timer task. The timer: a sleep per move of
the deadline it finds, and the function once.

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
    atomic<int> saves = 0;
    async::event saved;
    async::debounce save(500ms, [&saves, saved] {
        ++saves;
        saved.set();
    });
    for (int edit : range(10)) {
        save();             // every edit within the wait of the one before
        clock.advance(100ms);
    }
    clock.advance(500ms);   // half a second after the last edit
    saved.wait();
    println("{} edits, {} save", 10, saves.load());
}
```

Output:

```text
10 edits, 1 save
```

## See also

- [throttle](../throttle/README.md): at most one call a period
- [rate_limiter](../rate_limiter/README.md): the pace of calls that wait their turn
- [every](../every.md): a call every period
- [family::pacer](../family/pacer.md),
  [mixin::pacer](../mixin/pacer/README.md): the family it declares and its provider
