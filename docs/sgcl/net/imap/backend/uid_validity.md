[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::uid_validity

```cpp
expected<uint32_t, io::error> uid_validity(string_view user, string_view name) const;
```

The mailbox's UIDVALIDITY alone: the store's own `uid_validity(user, name)` where it has one, else the one its
[open](open.md) gives, the mailbox read whole for it.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |

## Return value

The UIDVALIDITY, or the error: `errc::nonexistent` for a name that is no mailbox.

## Complexity

One indirect call, then the store's own `uid_validity`; of a store without one, its `open`.

## Exceptions

- What the store's own `uid_validity` throws, or its `open`.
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
    uint32_t v = b.uid_validity("alice", "INBOX").value();
    println("{}", v == b.open("alice", "INBOX")->uid_validity);
}
```

Output:

```text
true
```

## See also

- [memory_backend::uid_validity](../memory_backend/uid_validity.md)
- [open](open.md)
- [sgcl::net::imap::backend](README.md)
