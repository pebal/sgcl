[sgcl](../../README.md) › [async](../README.md) › [watch](../watch/README.md) › [receiver](README.md)

# sgcl::async::watch\<T\>::receiver::load

```cpp
const snapshot& load() noexcept;
```

The newest value, read without a lock, and its version marked seen: a [changed](changed.md) after it waits for a
later send. What is returned is the receiver's own snapshot, a `tracked_ptr<const T>`: the next load or changed of
this receiver puts a newer value in it, and a copy (`auto s = r.load();`) keeps the value as it was, alive while the
copy is held.

## How it works

The receiver keeps the value it read last, of the version it has seen, and reads the cell again only when the cell's
version has moved past it. A read of an unchanged value is one relaxed atomic load of that version, beside a read of
the receiver's own fields and the test that the watch is not dying in a sweep, and writes nothing. A read of a changed
value loads the cell's word, replaces the receiver's snapshot with the newer value and marks the version it read
seen.

## Parameters

None.

## Return value

The receiver's snapshot of the newest value, valid while the receiver lives; on a closed watch, the last value sent.

## Complexity

Constant: one atomic load, nothing written, when the value has not changed since the last load; otherwise the load of
the cell and a tracked pointer made.

## Exceptions

None.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `load()` gives the snapshot the receiver read last: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<int> w(1);
    async::watch<int>::receiver r = w.subscribe();
    w.send(2);
    w.send(3);
    println("{} {}", r.has_changed(), r.version());
    println("{}", *r.load());
    println("{} {}", r.has_changed(), r.version());
}
```

Output:

```text
true 0
3
false 2
```

## See also

- [changed](changed.md): the wait for the next change
- [load](../watch/load.md): the same read without a receiver
- [sgcl::async::watch\<T\>::receiver](README.md)
