[sgcl](../../README.md) › [async](../README.md) › [watch](README.md)

# sgcl::async::watch\<T\>::send

```cpp
bool send(const T& value) const;    // (1)
bool send(T&& value) const;         // (2)
```

Replaces the value of the cell: the next version, read by every [load](load.md) from then on, and every receiver
that waits for a change woken. The value goes into an object of its own, put in the cell with one compare-exchange;
the value it replaces is not touched, and lives on for as long as a snapshot of it does.

1. Sends a copy of `value`.
2. Sends `value`, moved.

Many threads and tasks may send at once: each send is one version, after exactly one other. A send never waits.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the new value |

## Return value

`true` when the value is the cell's newest; `false` when the watch is closed, and nothing is stored.

## Complexity

Constant: one managed object, a compare-exchange and one load; when receivers wait, the close of their round, which
hands each task to the scheduler and wakes each thread.

## Exceptions

- `std::system_error` when the send wakes a waiting task and the wake starts the scheduler's workers, one of which
  cannot be started. The value is sent all the same.
- What the copy (1) or the move constructor (2) of `T` throws, before anything is sent.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `send(v)` gives `false` and stores nothing, as on a closed watch: nothing of its state is read ([the rules
of core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<int> level(1);
    auto before = level.load();
    println("{}", level.send(2));
    println("{} {}", *before, *level.load());
    level.close();
    println("{} {}", level.send(3), *level.load());
}
```

Output:

```text
true
1 2
false 2
```

## See also

- [update](update.md): a change of the value, made on a copy
- [changed](../watch-receiver/changed.md): the wait of a receiver for the next send
- [sgcl::async::watch\<T\>](README.md)
