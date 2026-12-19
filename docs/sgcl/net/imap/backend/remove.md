[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::remove

```cpp
expected<void, io::error> remove(string_view user, string_view name) const;
```

Removes a mailbox and its messages, those under it kept: the store's own `remove(user, name)`, called through
the table. A name that
is no mailbox is `errc::nonexistent`; one the store refuses (INBOX), `errc::cannot`.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |

## Return value

Nothing, or the error.

## Complexity

One indirect call, then the store's own `remove`.

## Exceptions

- What the store's own `remove` throws.
- `std::logic_error` when the backend is empty (made of a null pointer), with the message
  `sgcl::net::imap::backend: an operation on an empty value (default-constructed)`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::imap::backend b = mail;
    b.create("alice", "Old", "");
    auto gone = b.remove("alice", "Old");
    auto none = b.remove("alice", "Old");
    println("{} {}", bool(gone), none.error().code() == net::imap::errc::nonexistent);
}
```

Output:

```text
true true
```

## See also

- [memory_backend::remove](../memory_backend/remove.md)
- [create](create.md)
- [sgcl::net::imap::backend](README.md)
