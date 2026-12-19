[sgcl](../../README.md) › [async](../README.md) › [watch](README.md)

# sgcl::async::watch\<T\>::load

```cpp
snapshot load() const noexcept;
```

The newest value, read without a lock: a `tracked_ptr<const T>` to the value in the cell. The value is never changed
in place, so the snapshot reads the same whatever is sent after, and it keeps the value alive while it is held. A
receiver's [load](../watch-receiver/load.md) reads the same and marks the version seen.

## Parameters

None.

## Return value

The newest value. On a closed watch, the last value sent.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `load()` gives an empty snapshot: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<string> mode(string("starting"));
    async::watch<string>::snapshot first = mode.load();
    mode.send("running");
    println("{} {}", *first, *mode.load());
}
```

Output:

```text
starting running
```

## See also

- [load](../watch-receiver/load.md): the same read by a receiver, marked seen
- [version](version.md): the version of the newest value
- [sgcl::async::watch\<T\>](README.md)
