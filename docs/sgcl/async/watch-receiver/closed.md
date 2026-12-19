[sgcl](../../README.md) › [async](../README.md) › [watch](../watch/README.md) › [receiver](README.md)

# sgcl::async::watch\<T\>::receiver::closed

```cpp
bool closed() const noexcept;
```

Checks whether the watch of this receiver is closed. A receiver that has not seen the last value of a closed watch
still gets it from [changed](changed.md).

## Parameters

None.

## Return value

`true` once the watch's [close](../watch/close.md) was called, `false` before.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `closed()` gives `true`: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<int> w;
    async::watch<int>::receiver r = w.subscribe();
    w.send(5);
    w.close();
    println("{} {}", r.closed(), r.changed().wait());
    println("{}", r.changed().wait());
}
```

Output:

```text
true true
false
```

## See also

- [closed](../watch/closed.md): the same question asked of the watch
- [sgcl::async::watch\<T\>::receiver](README.md)
