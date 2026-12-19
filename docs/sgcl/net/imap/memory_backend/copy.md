[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [memory_backend](README.md)

# sgcl::net::imap::memory_backend::copy

```cpp
expected<vector<stored_message>, io::error> copy(string_view user, string_view from,
                                                 const vector<uint32_t>& uids, string_view to,
                                                 uint32_t uid_validity = 0) const;
```

Copies messages into another mailbox, their flags and dates kept, each given the next UID there and one new
mod-sequence; UIDs of no message are passed over.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `from` | the mailbox of the messages |
| `uids` | the messages |
| `to` | the mailbox to copy to |
| `uid_validity` | the UIDVALIDITY of `from` the UIDs are of; 0 for any |

## Return value

What they became there, in the order of the UIDs, each with the target's UIDVALIDITY and its revision just before and
just after the copy; or the error, `errc::nonexistent`, `errc::over_quota`, `errc::limit` past the UIDs,
`errc::validity_changed` when `uid_validity` is not 0 and not that of `from`: it was deleted (or renamed) and made again
since, and nothing is copied.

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
    mail.append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n", {net::imap::flag::seen});
    mail.create("alice", "Archive", "");
    auto copied = mail.copy("alice", "INBOX", {1}, "Archive");
    println("UID {} {}", (*copied)[0].uid, (*copied)[0].flags);
}
```

Output:

```text
UID 1 ["\\Seen"]
```

## See also

- [client::copy](../client/copy.md)
- [memory_backend](README.md)
