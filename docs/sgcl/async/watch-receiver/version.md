[sgcl](../../README.md) › [async](../README.md) › [watch](../watch/README.md) › [receiver](README.md)

# sgcl::async::watch\<T\>::receiver::version

```cpp
uint64_t version() const noexcept;
```

The version this receiver has seen: the cell's version at its [subscribe](../watch/subscribe.md), moved on by every
[load](load.md) and every [changed](changed.md) that ends with a change.

## Parameters

None.

## Return value

The version seen; the watch's [version](../watch/version.md) is the newest.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<int> w;
    w.send(1);
    async::watch<int>::receiver r = w.subscribe();
    w.send(2);
    println("{} {}", r.version(), w.version());
    r.changed().wait();
    println("{} {}", r.version(), w.version());
}
```

Output:

```text
1 2
2 2
```

## See also

- [version](../watch/version.md): the newest version
- [has_changed](has_changed.md): whether a newer one is there
- [sgcl::async::watch\<T\>::receiver](README.md)
