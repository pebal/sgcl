[sgcl](../../README.md) › [async](../README.md) › [watch](../watch/README.md) › [receiver](README.md)

# sgcl::async::watch\<T\>::receiver::receiver

```cpp
receiver(const receiver& other) noexcept;    // (1)
receiver(receiver&& other) noexcept;         // (2)
```

Copies a receiver: a cursor of its own over the same cell, at the version `other` has seen. The two move on apart.
A receiver is made by [subscribe](../watch/subscribe.md); there is no other constructor.

- (1–2) A move is a copy: `other` stays a receiver at its version.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the receiver whose cell and version are taken |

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
    async::watch<int> w(1);
    async::watch<int>::receiver a = w.subscribe();
    w.send(2);
    async::watch<int>::receiver b = a;
    println("{}", *a.load());
    println("{} {}", a.has_changed(), b.has_changed());
}
```

Output:

```text
2
false true
```

## See also

- [operator=](operator_assign.md): the cursor put where another's is
- [subscribe](../watch/subscribe.md): a receiver made
- [sgcl::async::watch\<T\>::receiver](README.md)
