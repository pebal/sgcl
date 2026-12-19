[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::operator== (sgcl::net::imap::maildir_backend)

```cpp
friend bool operator==(const maildir_backend& a, const maildir_backend& b) noexcept;
```

Whether `a` and `b` are handles of one store: a copy equals its original, and two stores made apart differ, even two of
one root. The mail they hold is not compared.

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
    net::imap::maildir_backend a("mail");
    net::imap::maildir_backend b("mail");
    net::imap::maildir_backend copy = a;
    println("{} {}", copy == a, a == b);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](maildir_backend.md)
- [maildir_backend](README.md)
