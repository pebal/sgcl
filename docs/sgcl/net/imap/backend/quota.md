[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::quota

```cpp
expected<imap::quota, io::error> quota(string_view user) const;
```

What the user's mail takes against the store's limits: the store's own `quota(user)`, called through the table, what
QUOTA's GETQUOTAROOT answers. A store without one ([has_quota](has_quota.md) `false`) throws.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |

## Return value

The [quota](../quota.md), or the error.

## Complexity

One indirect call, then the store's own `quota`.

## Exceptions

- What the store's own `quota` throws.
- `std::logic_error` when the backend is empty (made of a null pointer), with the message
  `sgcl::net::imap::backend: an operation on an empty value (default-constructed)`.
- `std::logic_error` when the store has no `quota` of its own ([has_quota](has_quota.md) is `false`), with the message
  `sgcl::net::imap::backend: quota of a store that has none (has_quota() is false)`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::imap::backend b = mail;
    mail.set_quota("alice", 100, 10);
    mail.append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n");
    net::imap::quota q = b.quota("alice").value();
    println("{} of {} messages", q.messages_used, q.messages_limit);
}
```

Output:

```text
1 of 10 messages
```

## See also

- [memory_backend::quota](../memory_backend/quota.md)
- [has_quota](has_quota.md)
- [sgcl::net::imap::backend](README.md)
