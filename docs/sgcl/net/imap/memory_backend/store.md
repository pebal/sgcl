[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [memory_backend](README.md)

# sgcl::net::imap::memory_backend::store

```cpp
expected<change_result, io::error> store(string_view user, string_view name,
                                         const vector<flag_update>& changes,
                                         uint32_t uid_validity = 0) const;
```

Keeps new flags of messages, each change the whole set of a message's flags, all given one new mod-sequence; UIDs of
no message are passed over.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `changes` | the messages and their [flags](../flag_update.md) |
| `uid_validity` | the UIDVALIDITY the UIDs are of; 0 for any |

## Return value

The mod-sequence given and the mailbox's revision just before and just after the change
([change_result](../change_result.md)); or the error, `errc::nonexistent`, `errc::validity_changed` when `uid_validity`
is not 0 and not the mailbox's: it was deleted (or renamed) and made again since, and nothing is changed;
`errc::limit` when a change gives a message more than 128 keywords (one in two cases counted once), and nothing is
changed.

## Complexity

Linear in the number of changes, their flags and the messages.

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
    mail.store("alice", "INBOX", {{1, {net::imap::flag::seen, "$Work"}}});
    println("{}", mail.open("alice", "INBOX")->messages[0].flags);
}
```

Output:

```text
["\\Seen", "$Work"]
```

## See also

- [flag_update](../flag_update.md)
- [open](open.md)
- [memory_backend](README.md)
