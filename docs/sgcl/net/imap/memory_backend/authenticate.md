[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [memory_backend](README.md)

# sgcl::net::imap::memory_backend::authenticate

```cpp
bool authenticate(string_view user, string_view password) const;
```

Returns whether the password is the user's, as [add_user](add_user.md) set it: what a server without `check_password`
asks of LOGIN and AUTHENTICATE.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `password` | the password |

## Return value

`true` when it is; `false` for a user without a password or none at all. The passwords are compared through their
SHA-256 digests in constant time: how long a refusal takes tells nothing of how much of a guess was right, nor of
the length of the password kept.

## Complexity

Constant on average in the number of users; linear in the lengths of the passwords.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    println("{} {}", mail.authenticate("alice", "secret"), mail.authenticate("bob", ""));
}
```

Output:

```text
true false
```

## See also

- [add_user](add_user.md)
- [server](../server/README.md)'s `check_password`
- [memory_backend](README.md)
