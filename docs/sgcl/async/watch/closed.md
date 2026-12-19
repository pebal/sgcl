[sgcl](../../README.md) › [async](../README.md) › [watch](README.md)

# sgcl::async::watch\<T\>::closed

```cpp
bool closed() const noexcept;
```

Checks whether the watch is closed. The last value of a closed watch is still read.

## Parameters

None.

## Return value

`true` once [close](close.md) was called, `false` before.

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
    async::watch<int> w(7);
    println("{}", w.closed());
    w.close();
    println("{} {}", w.closed(), *w.load());
}
```

Output:

```text
false
true 7
```

## See also

- [close](close.md): closes the watch
- [closed](../watch-receiver/closed.md): the same question asked of a receiver
- [sgcl::async::watch\<T\>](README.md)
