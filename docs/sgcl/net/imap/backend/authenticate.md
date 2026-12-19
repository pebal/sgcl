[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::authenticate

```cpp
bool authenticate(string_view user, string_view password) const;
```

Checks whether the password is the user's: the store's own `authenticate(user, password)`, called through the table.
The password is a view read for the call; a server zeroes its own copy once it has answered. A store without one
([has_authenticate](has_authenticate.md) `false`) throws.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `password` | the password, the bytes the client sent |

## Return value

`true` when the password is the user's.

## Complexity

One indirect call, then the store's own `authenticate`.

## Exceptions

- What the store's own `authenticate` throws.
- `std::logic_error` when the backend is empty (made of a null pointer), with the message
  `sgcl::net::imap::backend: an operation on an empty value (default-constructed)`.
- `std::logic_error` when the store has no `authenticate` of its own ([has_authenticate](has_authenticate.md) is
  `false`), with the message `sgcl::net::imap::backend: authenticate of a store that has none (has_authenticate() is
  false)`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::imap::backend b = mail;
    println("{} {}", b.authenticate("alice", "secret"), b.authenticate("alice", "guess"));
}
```

Output:

```text
true false
```

## See also

- [memory_backend::authenticate](../memory_backend/authenticate.md)
- [has_authenticate](has_authenticate.md)
- [sgcl::net::imap::backend](README.md)
