[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::rename

```cpp
expected<void, io::error> rename(string_view user, string_view from, const string& to) const;
```

Renames a mailbox and those under it: the store's own `rename(user, from, to)`, called through the table. INBOX's
messages go into a new mailbox of the name `to`, and INBOX stays, empty.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `from` | the mailbox |
| `to` | its new name |

## Return value

Nothing, or the error.

## Complexity

One indirect call, then the store's own `rename`.

## Exceptions

- What the store's own `rename` throws.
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
    b.create("alice", "Drafts", "");
    b.rename("alice", "Drafts", "Notes");
    auto boxes = b.mailboxes("alice");
    for (const net::imap::list_entry& e : *boxes) {
        println("{}", e.name);
    }
}
```

Output:

```text
Notes
INBOX
```

## See also

- [memory_backend::rename](../memory_backend/rename.md)
- [mailboxes](mailboxes.md)
- [sgcl::net::imap::backend](README.md)
