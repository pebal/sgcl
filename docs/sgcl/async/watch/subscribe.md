[sgcl](../../README.md) › [async](../README.md) › [watch](README.md)

# sgcl::async::watch\<T\>::subscribe

```cpp
receiver subscribe() const noexcept;
```

A receiver of the cell that has seen the current version: its [changed](../watch-receiver/changed.md) waits for the
next send. A receiver is a cursor, the version it has seen beside the cell's word, and costs nothing to make; there
is no count of the receivers and no limit to them.

## Parameters

None.

## Return value

A [receiver](../watch-receiver/README.md) at the current version.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `subscribe()` gives an empty receiver, which answers as one of a closed watch (closed, no change, an empty
snapshot), the state's word not copied: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<int> w(1);
    async::watch<int>::receiver r = w.subscribe();
    println("{}", r.has_changed());
    w.send(2);
    println("{} {}", r.has_changed(), *r.load());
}
```

Output:

```text
false
true 2
```

## See also

- [receiver](../watch-receiver/README.md): the reading side
- [changed](../watch-receiver/changed.md): the wait for the next change
- [sgcl::async::watch\<T\>](README.md)
