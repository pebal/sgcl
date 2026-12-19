[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::read

```cpp
expected<string, io::error> read(string_view user, string_view name, uint32_t uid) const;
```

A message's bytes, with CRLF line ends: the store's own `read(user, name, uid)`, called through the table. A UID
of no message is `errc::expunged`.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `uid` | the message |

## Return value

The message, or the error.

## Complexity

One indirect call, then the store's own `read`. The store's is linear in the size of the message.

## Exceptions

- What the store's own `read` throws.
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
    mail.append("alice", "INBOX", "Subject: hi\r\n\r\nhello\r\n");
    println("{} bytes", b.read("alice", "INBOX", 1)->size());
    println("{}", b.read("alice", "INBOX", 9).error().code() == net::imap::errc::expunged);
}
```

Output:

```text
22 bytes
true
```

## See also

- [memory_backend::read](../memory_backend/read.md)
- [append](append.md)
- [sgcl::net::imap::backend](README.md)
