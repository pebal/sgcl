[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::open

```cpp
expected<mailbox_contents, io::error> open(string_view user, string_view name) const;
```

The mailbox as a server selects it: the store's own `open(user, name)`, called through the table — its UIDVALIDITY,
the next UID, the highest mod-sequence and its messages in ascending order of UID
([mailbox_contents](../mailbox_contents.md)).

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |

## Return value

The [mailbox_contents](../mailbox_contents.md), or the error: `errc::nonexistent` for a name that is no mailbox.

## Complexity

One indirect call, then the store's own `open`. The store's is linear in the messages of the mailbox.

## Exceptions

- What the store's own `open` throws.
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
    mail.append("alice", "INBOX", "Subject: one\r\n\r\n1\r\n");
    mail.append("alice", "INBOX", "Subject: two\r\n\r\n2\r\n");
    net::imap::mailbox_contents c = b.open("alice", "INBOX").value();
    println("{} messages, next UID {}", c.messages.size(), c.uid_next);
}
```

Output:

```text
2 messages, next UID 3
```

## See also

- [memory_backend::open](../memory_backend/open.md)
- [mailbox_contents](../mailbox_contents.md)
- [uid_validity](uid_validity.md)
- [sgcl::net::imap::backend](README.md)
