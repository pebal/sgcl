[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::store

```cpp
expected<change_result, io::error> store(string_view user, string_view name,
                                         const vector<flag_update>& changes,
                                         uint32_t uid_validity = 0) const;
```

Keeps new flags of messages by renaming their files (new keywords added to `sgcl-keywords`), all given one new
mod-sequence in the list; a file gone meanwhile is passed over.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `changes` | the messages and their [flags](../flag_update.md) |
| `uid_validity` | the UIDVALIDITY the UIDs are of; 0 for any |

## Return value

The mod-sequence given and the folder's revision just before and just after the change
([change_result](../change_result.md); an `after` of 0 when anything else changed the folder during it, such as another
program's delivery into `new/`); or the error: `errc::nonexistent` (no such folder, or a mailbox name that is not one of
a folder); `errc::limit` past 26 keywords (Maildir); `errc::cannot` for a user's name that is not one of a directory;
the lock's error when `sgcl-uidlist.lock` cannot be taken (nothing changed); `errc::validity_changed` when
`uid_validity` is not 0 and not the mailbox's: it was deleted (or renamed) and made again since, and nothing is changed;
a folder read with no list yet (a new one) or with one that does not read can also fail for its new UIDVALIDITY:
`errc::limit` past 32 bits, `errc::cannot` for a `sgcl-uidvalidity` that does not read as a number, the error of that
file or of its lock ([rules](README.md#rules)). A `sgcl-uidlist` that is there but cannot be read gives the error of
that read, never a new UIDVALIDITY.

## Complexity

Linear in the number of changes and messages.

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
- [maildir_backend](README.md)
