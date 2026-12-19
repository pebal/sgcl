[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::quota

```cpp
expected<imap::quota, io::error> quota(string_view user) const;
```

Returns what the user's mail takes (every folder read) against the limits [set_quota](set_quota.md) set, root `""`.
A folder that cannot be read (its lock not taken, its list not read, a UIDVALIDITY refused) is left out of the count.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |

## Return value

The [quota](../quota.md), or the error.

## Complexity

Linear in the user's messages.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::maildir_backend mail("mail");  // a directory of the program's
    mail.add_user("alice", "secret");
    mail.set_quota("alice", 100, 10);
    mail.append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n");
    net::imap::quota q = mail.quota("alice");
    println("{} of {} messages, {} of {} KiB", q.messages_used, q.messages_limit, q.storage_used,
            q.storage_limit);
}
```

Output:

```text
1 of 10 messages, 1 of 100 KiB
```

## See also

- [set_quota](set_quota.md)
- [client::quota](../client/quota.md)
- [maildir_backend](README.md)
