[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [memory_backend](README.md)

# sgcl::net::imap::operator== (sgcl::net::imap::memory_backend)

```cpp
friend bool operator==(const memory_backend& a, const memory_backend& b) noexcept;
```

Whether `a` and `b` are handles of one store: a copy equals its original, and two stores made apart differ. The mail
they hold is not compared.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the stores |

## Return value

`true` for the same store.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend a;
    net::imap::memory_backend b;
    net::imap::memory_backend copy = a;
    println("{} {}", copy == a, a == b);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](memory_backend.md)
- [memory_backend](README.md)
