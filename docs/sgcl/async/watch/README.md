[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::watch\<T\>

```cpp
#include <sgcl/async/watch.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class T>
    class watch {
    public:
        class receiver;

        friend bool operator==(const watch& a, const watch& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::watch<T>` is a cell with the latest value, tokio's `sync::watch`: [send](send.md) replaces the value,
every [receiver](../watch-receiver/README.md) reads the newest one without a lock and waits for the next change. It is
what a program hands its configuration, the state of a connection or a flag of health to many tasks by: a
[broadcast](../broadcast/README.md) gives every value to every subscription and keeps a ring of them, an
[event](../event/README.md) happens once, and [copy_on_write](../../concurrent/copy_on_write/README.md) tells nobody of a
change; a watch keeps only the newest value, so a receiver that is slow skips the versions between and never the
last one. Go has no type for it; its idiom is an atomic pointer and a channel closed per version, which this is
without the channel per send.

A receiver is waited on the three ways of the module: `r.changed().wait()` on a thread, `co_await r.changed()` in a
task, which holds no thread, and `r.on_changed(f)` as a case of a [select](../select.md).

## Rules

- A watch is a handle: one word, a tracked word to the cell, which copies share; [operator==](operator_cmp.md) says
  whether two are the same cell. It is made with its first value, version 0, and there is no empty watch
  ([README: Handles](../README.md#handles)).
- Any number of threads and tasks send and read at once. A send and an [update](update.md) are ordered by the one
  word: each version follows exactly one other, and an update that lost the race to another send is made again on
  the newer value.
- [close](close.md) is a version of the cell too: a send that comes after it gives `false` and stores nothing, and the
  last value stays readable.
- A snapshot of a value is a `tracked_ptr<const T>`: the value is never changed in place, and lives while a snapshot
  of it does.
- In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
  same sweep, every operation touches nothing of its state and wakes no one: a send gives `false` and stores nothing,
  as on a closed watch, an update gives `false` without calling `f`, a close does nothing, `subscribe()` gives an
  empty receiver that answers as one of a closed watch, and the queries answer closed, an empty snapshot or version 0;
  a receiver's operations as [its page](../watch-receiver/README.md) says. No `if_alive()` is needed, and the watch is
  used in place, never copied ([the rules of core](../../core/README.md#the-rules), rule 5).

## How it works

The cell is one atomic word to a managed object that holds the value and its version. A send makes the next one and
puts it in with one compare-exchange; a reader loads the word and reads the value, which nobody writes again. An old
value that a task read stays as it was and alive for as long as the task holds its [snapshot](load.md), whatever is
sent meanwhile: the collector keeps it, with no lock, no reference count and no scheme of reclamation. A receiver
that finds nothing newer waits on a round, a list of waits made by the first receiver that waits for the version and
closed by the next send, which wakes them all; a task's wait lies in its own frame and allocates nothing, and a send
nobody waits for costs its value's object, the compare-exchange and one load. A receiver keeps the value it read last
and reads the cell again only when the version has moved: a read of an unchanged value is one relaxed atomic load of
the version, beside the receiver's own fields and the test that the watch is not dying in a sweep, and writes
nothing.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the value: an object type, copy-constructible for [update](update.md). |

## Member types

| Type | Definition |
|---|---|
| `value_type` | `T` |
| `snapshot` | `tracked_ptr<const T>`, a value read |
| [receiver](../watch-receiver/README.md) | a cursor over the cell: the version it has seen, and the waits for the next |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](watch.md) | makes a watch with its first value |
| [operator==](operator_cmp.md) | checks whether two watches are the same cell |

#### Operations

| Function | Description |
|---|---|
| [send](send.md) | replaces the value and wakes the receivers that wait |
| [update](update.md) | publishes a changed copy of the value |
| [subscribe](subscribe.md) | a receiver that has seen the current version |
| [close](close.md) | ends the sends and the waits |

#### Observers

| Function | Description |
|---|---|
| [load](load.md) | the newest value |
| [version](version.md) | the number of versions sent after the first |
| [closed](closed.md) | checks whether the watch is closed |

## Complexity

- A send or an update: one managed object, a compare-exchange and one load; when receivers wait, the close of their
  round, which hands each of them to the scheduler or wakes its thread.
- A load: one atomic load and a tracked pointer made; a receiver's load of an unchanged value one atomic load, nothing
  written.
- A wait: the round, one managed object per version that receivers wait for, shared by all of them; a task's wait
  nothing more, a thread's a node, a select case a channel per round.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct settings {
    int workers;
    string mode;
};

async::task<tracked_ptr<const settings>> follow(async::watch<settings>::receiver config) {
    tracked_ptr<const settings> seen = config.load();
    while (co_await config.changed()) {  // no thread held between changes
        seen = config.load();
    }
    co_return seen;
}

int main() {
    async::watch<settings> config(settings{4, "fast"});
    auto follower = async::spawn(follow(config.subscribe()));
    config.send(settings{8, "fast"});
    config.update([](settings& s) { s.mode = "safe"; });
    config.close();
    tracked_ptr last = follower.wait();  // a receiver may skip a version, never the last
    println("{} {}", last->workers, last->mode);
}
```

Output:

```text
8 safe
```

## See also

- [receiver](../watch-receiver/README.md): the reading side
- [broadcast](../broadcast/README.md): every value to every subscription
- [event](../event/README.md): one signal, to any number of waiters
- [copy_on_write](../../concurrent/copy_on_write/README.md): a value replaced without a lock, with no notification
- [select](../select.md): a change as a case
