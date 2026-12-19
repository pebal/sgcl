[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::revision

```cpp
uint64_t revision(string_view user, string_view name) const;
```

A number that moves with every change of the mailbox: the store's own `revision(user, name)`, called through the
table. A server reads the mailbox again only when it moved. A store without one
([has_revision](has_revision.md) `false`) throws.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |

## Return value

The revision.

## Complexity

One indirect call, then the store's own `revision`.

## Exceptions

- What the store's own `revision` throws.
- `std::logic_error` when the backend is empty (made of a null pointer), with the message
  `sgcl::net::imap::backend: an operation on an empty value (default-constructed)`.
- `std::logic_error` when the store has no `revision` of its own ([has_revision](has_revision.md) is `false`), with
  the message `sgcl::net::imap::backend: revision of a store that has none (has_revision() is false)`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::imap::backend b = mail;
    uint64_t before = b.revision("alice", "INBOX");
    mail.append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n");
    println("{}", b.revision("alice", "INBOX") != before);
}
```

Output:

```text
true
```

## See also

- [memory_backend::revision](../memory_backend/revision.md)
- [has_revision](has_revision.md)
- [sgcl::net::imap::backend](README.md)
