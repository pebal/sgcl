[sgcl](../../README.md) › [async](../README.md) › [watch](../watch/README.md)

# sgcl::async::watch\<T\>::receiver

```cpp
#include <sgcl/async/watch.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class T>
    class watch {
    public:
        class receiver;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::watch<T>::receiver` is the reading side of a [watch](../watch/README.md): a cursor over the cell, made by
[subscribe](../watch/subscribe.md), that holds the cell's word and the version it has seen. [load](load.md) reads the
newest value and marks it seen; [changed](changed.md) waits for a version newer than the one seen, and marks the
newest seen when it comes. A receiver that is slower than the sends skips the versions between and never the last
one: tokio's `watch::Receiver`, a cursor with a version where a [broadcast](../broadcast/README.md)'s subscription
has a place in a ring. It is waited on the three ways of the module: a thread writes `r.changed().wait()` and blocks,
a task writes `co_await r.changed()` and holds no thread, a [select](../select.md) takes `r.on_changed(f)` as a case.

## Rules

- A receiver is a value: a copy is a cursor of its own at the same version, and the two move on apart. It is made
  only by [subscribe](../watch/subscribe.md), and there is no empty receiver.
- A receiver is read by one thread or task at a time, its version being its own. Any number of receivers of one
  watch are read at once.
- A task that awaits a change must have a managed frame ([README: Coroutines](../README.md#coroutines)).
- In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
  same sweep, every operation of a receiver touches nothing of its state and wakes no one: `changed().wait()` gives
  `false` at once, a select's case is served with no change, `load()` gives the snapshot read last, `has_changed()`
  gives `false` and `closed()` gives `true` ([the rules of core](../../core/README.md#the-rules), rule 5).

## How it works

The receiver keeps the value it read last, of the version it has seen, and [load](load.md) reads the cell again only
when the cell's version has moved past it: a read of an unchanged value is one relaxed atomic load of that version,
beside a read of the receiver's own fields and the test that the watch is not dying in a sweep, and writes nothing. A
read of a changed value loads the cell's word, replaces the receiver's snapshot and marks the version it read seen.

A receiver that finds nothing newer waits on a round: a list of waits put in the cell by the first receiver that waits
for the version and closed by the next send or the close, every receiver waiting for it woken by that one close. A
task's wait is a node in its own frame, so a wait allocates nothing but the round, which its waiters share. The
receiver looks at the version once more after it has the round, and the sender at the round after its
compare-exchange, so a send is never missed.

## Member types

| Type | Definition |
|---|---|
| `changed_op` | the awaiter of a wait in a task ([changed](changed.md)) |
| `changed_case<F>` | a case of a select ([on_changed](on_changed.md)) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](watch-receiver.md) | copies a receiver: a cursor of its own at the same version |
| [operator=](operator_assign.md) | puts the cursor where another receiver's is |

#### Operations

| Function | Description |
|---|---|
| [load](load.md) | the newest value, marked seen |
| [changed](changed.md) | waits for a version newer than the one seen |

#### Select cases

| Function | Description |
|---|---|
| [on_changed](on_changed.md) | a case of a select served by a change or by the close |

#### Observers

| Function | Description |
|---|---|
| [has_changed](has_changed.md) | checks whether a version newer than the one seen is there |
| [version](version.md) | the version seen |
| [closed](closed.md) | checks whether the watch is closed |

## Complexity

A load of an unchanged value: one atomic load, nothing written; of a changed one, the cell's load and a tracked pointer
made. A look: one atomic load. A wait that finds a change: two loads. A wait that waits: the round when no receiver
waits for the version yet; a task's wait allocates nothing else, a thread's a node.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<int> temperature(20);
    async::watch<int>::receiver display = temperature.subscribe();
    temperature.send(21);
    temperature.send(23);
    temperature.close();
    while (display.changed().wait()) {
        println("{} (version {})", *display.load(), display.version());
    }
}
```

Output:

```text
23 (version 2)
```

## See also

- [watch](../watch/README.md): the cell
- [subscribe](../watch/subscribe.md): makes a receiver
- [select](../select.md): a change as a case
- [broadcast](../broadcast/README.md): every value to every subscription
