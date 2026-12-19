[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::append

```cpp
expected<stored_message, io::error> append(string_view user, string_view name,
                                           const string& message, const vector<string>& flags,
                                           const time::datetime& date) const;
```

Adds a message to a mailbox: the store's own `append(user, name, message, flags, date)`, called through the table.
The store gives it its UID and a mod-sequence, and says the mailbox's revision around the append and its UIDVALIDITY
([stored_message](../stored_message.md)). A store of the library tells the servers that serve it at once, so their
idling sessions see the message.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `message` | the message, CRLF line ends |
| `flags` | its flags |
| `date` | its internal date |

## Return value

The message as stored, or the error: `errc::over_quota` past a quota.

## Complexity

One indirect call, then the store's own `append`. The store's is linear in the size of the message.

## Exceptions

- What the store's own `append` throws.
- `std::logic_error` when the backend is empty (made of a null pointer), with the message
  `sgcl::net::imap::backend: an operation on an empty value (default-constructed)`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::imap::backend b = mail;
    auto added = b.append("alice", "INBOX", "Subject: hi\r\n\r\nhello\r\n", {"$Work"},
                          time::datetime::from_unix(0, time::zone::utc()));
    println("UID {} {}", added->uid, b.open("alice", "INBOX")->messages[0].flags);
}
```

Output:

```text
UID 1 ["$Work"]
```

## See also

- [memory_backend::append](../memory_backend/append.md)
- [read](read.md)
- [stored_message](../stored_message.md)
- [sgcl::net::imap::backend](README.md)
