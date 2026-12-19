[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [memory_backend](README.md)

# sgcl::net::imap::memory_backend::expunge

```cpp
expected<change_result, io::error> expunge(string_view user, string_view name,
                                           const vector<uint32_t>& uids,
                                           uint32_t uid_validity = 0) const;
```

Removes the messages of the UIDs.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `uids` | the messages |
| `uid_validity` | the UIDVALIDITY the UIDs are of; 0 for any |

## Return value

The mod-sequence of the removal and the mailbox's revision just before and just after it
([change_result](../change_result.md)); or the error, `errc::nonexistent`, `errc::validity_changed` when `uid_validity`
is not 0 and not the mailbox's: it was deleted (or renamed) and made again since, and nothing is removed.

## Complexity

Linear in the number of messages.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    mail.append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n");
    mail.expunge("alice", "INBOX", {1});
    println("{}", mail.open("alice", "INBOX")->messages.size());
}
```

Output:

```text
0
```

## See also

- [store](store.md)
- [memory_backend](README.md)
