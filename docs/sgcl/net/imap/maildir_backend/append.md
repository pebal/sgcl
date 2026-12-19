[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::append

```cpp
expected<stored_message, io::error> append(string_view user, string_view name,
                                           string_view message, const vector<string>& flags = {},
                                           const time::datetime& date =
                                               time::datetime::from_unix(time::now().unix_seconds(),
                                                                         time::zone::utc())) const;
```

Delivers a message: written into `tmp/` (its line ends made CRLF), flushed to the disk, its time set to the internal
date, renamed into `cur/` with its flags in its name, given the next UID in the list. Safe beside other deliveries and
servers on the same directories; a server with the folder open tells its sessions at once.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `message` | the message |
| `flags` | its flags |
| `date` | its internal date; now by default |

## Return value

What the message became ([stored_message](../stored_message.md), with the folder's UIDVALIDITY and its revision just
before and just after the append, an `after` of 0 when anything else changed the folder during it, such as another
program's delivery into `new/`); or the error: `errc::nonexistent` (also for a mailbox name that is not one of a
folder), `errc::over_quota`, `errc::limit` past the UIDs or past 26 keywords, `errc::cannot` for a user's name that is
not one of a directory, the lock's error when `sgcl-uidlist.lock` cannot be taken (nothing written); a folder read with
no list yet (a new one) or with one that does not read can also fail for its new UIDVALIDITY: `errc::limit` past 32
bits, `errc::cannot` for a `sgcl-uidvalidity` that does not read as a number, the error of that file or of its lock
([rules](README.md#rules)). A `sgcl-uidlist` that is there but cannot be read gives the error of that read, never a new
UIDVALIDITY.

## Complexity

Linear in the message's size and in the folder's messages (the list rewritten).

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
    net::imap::stored_message m = mail.append("alice", "INBOX", "Subject: hi\r\n\r\nx\r\n",
                                              {net::imap::flag::draft});
    println("UID {}, {} bytes, {}", m.uid, m.size, m.flags);
}
```

Output:

```text
UID 1, 18 bytes, ["\\Draft"]
```

## See also

- [read](read.md)
- [client::append](../client/append.md): over IMAP
- [maildir_backend](README.md)
