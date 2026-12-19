[sgcl](../../README.md) › [async](../README.md) › [watch](../watch/README.md) › [receiver](README.md)

# sgcl::async::watch\<T\>::receiver::operator=

```cpp
receiver& operator=(const receiver& other) noexcept;    // (1)
receiver& operator=(receiver&& other) noexcept;         // (2)
```

Puts this receiver's cursor where `other`'s is: the cell of `other`, which may be another watch's, and the version
`other` has seen.

- (1–2) A move is a copy: `other` stays a receiver at its version.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the receiver whose cell and version are taken |

## Return value

`*this`.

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
    async::watch<int>::receiver r = w.subscribe();
    w.send(2);
    println("{}", r.has_changed());
    r = w.subscribe();
    println("{}", r.has_changed());
}
```

Output:

```text
true
false
```

## See also

- [(constructor)](watch-receiver.md): a copy of a receiver
- [sgcl::async::watch\<T\>::receiver](README.md)
