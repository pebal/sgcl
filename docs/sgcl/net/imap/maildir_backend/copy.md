[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::copy

```cpp
expected<vector<stored_message>, io::error> copy(string_view user, string_view from,
                                                 const vector<uint32_t>& uids, string_view to,
                                                 uint32_t uid_validity = 0) const;
```

Copies messages into another folder by hard links (a copy of the file where a link cannot be made), their flags and
dates kept, given UIDs there.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `from` | the mailbox of the messages |
| `uids` | the messages |
| `to` | the mailbox to copy to |
| `uid_validity` | the UIDVALIDITY of `from` the UIDs are of; 0 for any |

## Return value

What they became there, in the order of the UIDs, each with the target folder's UIDVALIDITY and its revision just before
and just after the copy (an `after` of 0 when anything else changed it during the copy, such as another program's
delivery into its `new/`); or the error: `errc::nonexistent` (also for a mailbox name that is not one of a folder),
`errc::over_quota`, `errc::limit` past 26 keywords in the folder copied to, `errc::cannot` for a user's name that is not
one of a directory, the lock's error when `sgcl-uidlist.lock` cannot be taken of the folder copied to, or of the folder
copied from when its list must change (a new file to number), `errc::validity_changed` when `uid_validity` is not 0 and
not that of `from`: it was deleted (or renamed) and made again since, and nothing is copied; a folder read with no list
yet (a new one) or with one that does not read can also fail for its new UIDVALIDITY: `errc::limit` past 32 bits,
`errc::cannot` for a `sgcl-uidvalidity` that does not read as a number, the error of that file or of its lock
([rules](README.md#rules)). A `sgcl-uidlist` that is there but cannot be read gives the error of that read, never a new
UIDVALIDITY.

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
    net::imap::maildir_backend mail("mail");  // a directory of the program's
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
- [maildir_backend](README.md)
