[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::mailboxes

```cpp
expected<vector<list_entry>, io::error> mailboxes(string_view user) const;
```

The user's mailboxes: the store's own `mailboxes(user)`, called through the table. Each
[list_entry](../list_entry/README.md) has the mailbox's name and its attributes, its special use and `\Subscribed`
among them; a name subscribed without a mailbox is listed as `\NonExistent`.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |

## Return value

The mailboxes, or the error the store gives.

## Complexity

One indirect call, then the store's own `mailboxes`.

## Exceptions

- What the store's own `mailboxes` throws.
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
    mail.create("alice", "Sent", net::imap::special_use::sent);
    auto boxes = b.mailboxes("alice");
    for (const net::imap::list_entry& e : *boxes) {
        println("{} {}", e.name, e.attributes);
    }
}
```

Output:

```text
Sent ["\\Sent"]
INBOX []
```

## See also

- [memory_backend::mailboxes](../memory_backend/mailboxes.md): what the library's store gives
- [list_entry](../list_entry/README.md)
- [sgcl::net::imap::backend](README.md)
