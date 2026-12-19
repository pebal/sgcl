[sgcl](../../README.md) › [async](../README.md) › mixin

# sgcl::async::mixin

```cpp
#include <sgcl/async/mixin/pacer.h>        // namespace sgcl::async::mixin; or <sgcl/async.h>
#include <sgcl/async/mixin/task_queue.h>   // namespace sgcl::async::mixin; or <sgcl/async.h>
```

The types of async that offer the same operations with the same meaning form families
([the families of async](../family/README.md)): the calls paced on the module's clock, the queues of tasks run by
their own rule, and five more. A **mixin** of async is a **provider**: a base class its members name themselves as
the argument of (`class strand : public mixin::task_queue<strand>`), which carries the methods whose body is the same
in every member, once — `pending` and `cancel` of a pacer, `go` of a task and `spawn` and `go` of a coroutine
function on a queue of tasks. It is the pattern of the [mixins of core](../../core/mixin/README.md) and of
[hash](../../hash/mixin/README.md): a flat CRTP base, no virtual method, no state.

A provider declares nothing: the class lists its family in its own line,
`using families = sgcl::families<async::family::pacer>;`, and that line, with the contract, is what a function asks
for ([req::declares](../../core/req/declares.md)). The other five families —
[completion](../family/completion.md), [receiver](../family/receiver.md), [lockable](../family/lockable.md),
[lock_guard](../family/lock_guard.md), [stoppable_source](../family/stoppable_source.md) — have no provider: every
body follows its member, a channel's receive and a subscription's cursor into its ring, a task's frame and a
promise's set, a mutex's channel of one signal and a shared mutex's word of readers and a writer.

## The rules

- A provider is a base of the class it names, `D`, reaches the class through `self()`, a cast of itself to `D`, and
  calls `D`'s members by name: [task_queue](task_queue/README.md) the class's `spawn` of a task, and
  [pacer](pacer/README.md) the library's state of a paced call, which `D` gives it alone.
- **The class's own method wins.** A class whose own form is better hides the provider's with a member of the same
  name, as C++ hides a base's name. An [executor](../executor/README.md) and a [strand](../strand/README.md) keep
  their own [spawn](../executor/spawn.md) of a task and name the provider's beside it with
  `using task_queue::spawn;`, so `s.spawn(t)` and `s.spawn(f)` are one overload set.
- **A carried method calls the member's own.** `pending` and `cancel` are one compiled function each over the state
  a debounce and a throttle share; the `go` and the `spawn` of a function that a queue of tasks carries are built
  over the member's own `spawn` of a task, inline, and cost what the member's own forms did. A call through a
  provider is a static call.
- **An empty base.** A member keeps its size, its layout and its manners: a debounce and a strand stay one word, an
  executor 32 bytes; its copies and moves are as `noexcept` as they were.
- **Nothing taken by value.** The provider's default constructor is public and its copy constructor and assignment
  protected, so that a provider is never copied apart from its class.
- **A derived class** derives the provider through its base, `mixin::pacer<debounce>` for a class derived from a
  debounce, and inherits the base's line: it is a member of the family, and the provider's methods serve it.
- **Written with `async::`.** The providers stand in `sgcl::async::mixin`, beside core's `sgcl::mixin`: under
  `using namespace sgcl;` they are `async::mixin::pacer`. A file that also writes `using namespace sgcl::async;` finds
  a bare `mixin::` ambiguous, and writes `async::mixin::` in full.
- The library writes the bases one per line, in alphabetical order of the provider's name.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [pacer](pacer/README.md) | `sgcl/async/mixin/pacer.h` | `pending()` and `cancel()` of the call that waits, over the library's state of a paced call; the provider of [family::pacer](../family/pacer.md) |
| [task_queue](task_queue/README.md) | `sgcl/async/mixin/task_queue.h` | `go` of a task, `spawn` and `go` of a coroutine function, over the class's `spawn` of a task; the provider of [family::task_queue](../family/task_queue.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| [debounce](../debounce/README.md) | pacer | `pending()`, `cancel()` |
| [executor](../executor/README.md) | task_queue | `go(t)`, `spawn(f)`, `go(f)`; its own `spawn(t)` |
| [strand](../strand/README.md) | task_queue | `go(t)`, `spawn(f)`, `go(f)`; its own `spawn(t)` |
| [throttle](../throttle/README.md) | pacer | `pending()`, `cancel()` |

## See also

- [the families of async](../family/README.md): the contracts, and what each class declares
- [the mixins of core](../../core/mixin/README.md): the same pattern for containers
- [sgcl::async](../README.md)
- `tests/async/families.cpp`: every member, the families both ways, the sizes, the providers' methods and the inputs
  that take any member
